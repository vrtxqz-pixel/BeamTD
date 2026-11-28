// Soft-body cars (BeamNG JBeam vehicles converted by tools/beam_convert.py into .sbc files).
//
// A car is BeamNG's node-and-beam structure run here at the substep rate the converter chose
// (symplectic Euler, about 3.4 kHz for the Covet): normal, bounded (shocks) and support beams with
// plastic deformation and breaking (break groups), steering hydros, anti-roll torsion bars, and
// per wheel a tyre on the two hub nodes (spring and damper against the ground, slip friction,
// spin, brakes) with a simplified automatic drivetrain (torque curve, gears, final drive to the
// driven wheels). Nodes collide with the world through a local voxel grid the caller fills once a
// frame (World): a node that enters a solid cell is put back on the face it came through and loses
// its inward speed, with Coulomb friction along the face. Hard hits are reported (impacts) for the
// caller to carve and to push the bodies they hit.
//
// The look is BeamNG's own meshes and textures (version 2: the MSH1 section below), every vertex
// bound to three nodes like a flexbody vertex, bent on the GPU from the node positions each frame
// (native/softbody_gl.h), so panels dent and tear as the structure does. Version 1's voxel-piece
// fields and code (PieceDef, visuals' re-voxelizing) remain but are empty for a version 2 car; the
// mesh's wheel poses come from renderNodes.
//
// Engine independent (tools/test_softbody.cpp); fp_shim.cpp glues it to the engine
// (native/softbody_glue.h). No C++ library: malloc/free and plain arrays.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace sb {

struct V3 { float x, y, z; };
inline V3 v3(float x, float y, float z) { return V3{x, y, z}; }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline float len(V3 a) { return sqrtf(dot(a, a)); }
inline V3 unit(V3 a) { float l = len(a); return l > 1e-12f ? a * (1.0f / l) : v3(0, 0, 0); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Q { float x, y, z, w; };
inline Q qmul(Q a, Q b) {
    return Q{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q qnorm(Q q) {
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-12f ? Q{q.x / l, q.y / l, q.z / l, q.w / l} : Q{0, 0, 0, 1};
}
// columns of the rotation matrix of q
inline void qcols(Q q, V3* c0, V3* c1, V3* c2) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    *c0 = v3(1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w));
    *c1 = v3(2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w));
    *c2 = v3(2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y));
}
inline V3 qrot(Q q, V3 v) {
    V3 u = v3(q.x, q.y, q.z);
    V3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}
inline Q qconj(Q q) { return Q{-q.x, -q.y, -q.z, q.w}; }
// rotation matrix (columns) -> quaternion
inline Q qfromCols(V3 c0, V3 c1, V3 c2) {
    float m00 = c0.x, m11 = c1.y, m22 = c2.z, t = m00 + m11 + m22;
    Q q;
    if (t > 0) {
        float s = sqrtf(t + 1) * 2;
        q = Q{(c1.z - c2.y) / s, (c2.x - c0.z) / s, (c0.y - c1.x) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1 + m00 - m11 - m22) * 2;
        q = Q{0.25f * s, (c1.x + c0.y) / s, (c2.x + c0.z) / s, (c1.z - c2.y) / s};
    } else if (m11 > m22) {
        float s = sqrtf(1 + m11 - m00 - m22) * 2;
        q = Q{(c1.x + c0.y) / s, 0.25f * s, (c2.y + c1.z) / s, (c2.x - c0.z) / s};
    } else {
        float s = sqrtf(1 + m22 - m00 - m11) * 2;
        q = Q{(c2.x + c0.z) / s, (c2.y + c1.z) / s, 0.25f * s, (c0.y - c1.x) / s};
    }
    return qnorm(q);
}

// ---- the file (tools/beam_convert.py writes it; little-endian, packed as below) ---------------
enum { B_NORMAL = 0, B_ANISOTROPIC = 1, B_BOUNDED = 2, B_PRESSURED = 3, B_LBEAM = 4, B_HYDRO = 6, B_SUPPORT = 7 };
const uint16_t kNoGroup = 0xFFFF;
struct NodeDef { float pos[3]; float mass, fric; uint8_t flags, pad[3]; };  // flags 1 collision
struct BeamDef {
    uint16_t a, b; uint8_t type, flags; uint16_t group;
    float k, c, deform, strength, precomp, longB, shortB, limK, limC, cReb, limCReb, defLim, defLimExp;
};
struct HydroDef {
    uint16_t a, b, group; uint8_t input, pad;
    float factor, inLim, outLim, inRate, outRate, centerRate, k, c, deform, strength, precomp;
};
struct TorsDef { uint16_t n[4]; uint16_t group, pad; float k, c, deform, strength; };
// a node held on a rail (a polyline of up to 8 nodes) by a spring towards its nearest point
struct SlideDef { uint16_t node; uint8_t nRail, flags; uint16_t rail[8]; float k, strength, tol; };  // flags 1 looped, 2 capped
struct WheelDef {
    int16_t n1, n2, arm; uint8_t powered, pad;
    float radius, width, fric, slideFric, brake, park, ratio, mass, psi; int32_t shape;
};
struct PieceDef { float origin[3]; int32_t dims[3]; uint32_t firstPoint, nPoints, firstFit, nFit; };
struct FitDef { uint16_t node, weight; };
struct PointDef { float pos[3]; uint16_t n[3]; uint8_t pal, pad; float c[3]; };
static_assert(sizeof(NodeDef) == 24 && sizeof(BeamDef) == 60 && sizeof(HydroDef) == 52 && sizeof(TorsDef) == 28, "sbc layout");
static_assert(sizeof(WheelDef) == 48 && sizeof(PieceDef) == 40 && sizeof(FitDef) == 4 && sizeof(PointDef) == 32, "sbc layout");
static_assert(sizeof(SlideDef) == 32, "sbc layout");

struct WheelShape { int32_t dims[3]; float centre[3]; const uint8_t* vox; };
const int kMaxWheels = 16, kMaxTorque = 64, kMaxGears = 16;

// ---- the look (version 2: the MSH1 section, tools/beam_render.py) ----
// A vertex: three nodes and coefficients, p = n0 + c0 e1 + c1 e2 + c2 e3 (e1 = n1 - n0, e2 = n2 - n0,
// e3 = (e1 x e2) / sqrt|e1 x e2|), and the normal covector m (snorm16): the normal is
// m0 (e2 x e3) + m1 (e3 x e1) + m2 (e1 x e2). Nodes past the car's are the wheels' pseudo-nodes:
// wheel w's hub centre, centre + axle, centre + spoke at nNodes + 3w, +1, +2 (renderNodes).
struct MeshVert { uint16_t n[3], pad; float c[3]; int16_t m[3], pad2; float uv[2]; };
// tex: -1 none; flags 1 glass (alpha: opacity), 2 cutout (alpha < 0.5: hole), 4 paint (alpha: how
// much is paint), 8 two-sided (BeamNG's doubleSided; every other material's back faces are culled,
// as BeamNG draws them); colour multiplies the texture (sRGB-like, as BeamNG's); base and paint:
// reflectivity, shininess, metallic, emissive (the engine's material channels), mixed by the paint alpha.
struct MeshMat { int32_t tex; uint32_t flags; float colour[4], base[4], paint[4]; };
struct SubMesh { uint32_t first, count, mat, wheel; };  // wheel 0xFFFFFFFF: the body
struct MeshTex { int w, h, format, levels; const uint8_t* data[14]; uint32_t size[14]; };
enum { MAT_GLASS = 1, MAT_CUTOUT = 2, MAT_PAINT = 4, MAT_TWO_SIDED = 8 };
const uint32_t kEtc2Srgba = 0x9279;  // GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
static_assert(sizeof(MeshVert) == 36 && sizeof(MeshMat) == 56 && sizeof(SubMesh) == 16, "sbc layout");

struct Def {
    uint8_t* blob = nullptr;  // the file, owned; the arrays point into it
    char name[64] = "";
    float voxel = 0.05f, rate = 2000;
    float paint[4] = {};
    int nNodes = 0, nBeams = 0, nHydros = 0, nTors = 0, nWheels = 0, nPieces = 0, nPoints = 0, nFit = 0, nSlides = 0;
    const NodeDef* nodes = nullptr;
    const BeamDef* beams = nullptr;
    const HydroDef* hydros = nullptr;
    const TorsDef* tors = nullptr;
    const SlideDef* slides = nullptr;
    const WheelDef* wheels = nullptr;
    int nTorque = 0, nGears = 0;
    float idleRpm = 800, maxRpm = 6500, revLimit = 6500, engInertia = 0.1f, engFriction = 10, engBrake = 30;
    float gears[kMaxGears] = {};
    float torque[kMaxTorque][2] = {};
    int ref[4] = {-1, -1, -1, -1};  // ref, back, left, up
    const uint8_t* palette = nullptr;  // 256 x 34 B, the scene file's palette entries
    const PieceDef* pieces = nullptr;
    const FitDef* fit = nullptr;
    const PointDef* points = nullptr;
    WheelShape wshape[kMaxWheels] = {};
    int nTex = 0, nMat = 0, nVert = 0, nIdx = 0, nSub = 0;
    MeshTex* tex = nullptr;  // owned
    const MeshMat* mats = nullptr;
    const MeshVert* verts = nullptr;
    const uint32_t* idx = nullptr;
    const SubMesh* subs = nullptr;
};

inline void defFree(Def& d) {
    free(d.blob);
    free(d.tex);
    d = Def();
}

struct Reader {
    const uint8_t* p; size_t n, at; bool bad;
    const uint8_t* take(size_t k) {
        if (bad || k > n - at) { bad = true; return nullptr; }
        const uint8_t* r = p + at;
        at += k;
        return r;
    }
    template <class T> bool get(T* v) { const uint8_t* r = take(sizeof(T)); if (r) memcpy(v, r, sizeof(T)); return r != nullptr; }
};

// Parses and checks a .sbc (every index in range). Copies the data; err gets a reason on failure.
inline bool defLoad(Def& d, const uint8_t* data, size_t n, char* err, size_t errn) {
    defFree(d);
    auto fail = [&](const char* m) { snprintf(err, errn, "%s", m); defFree(d); return false; };
    if (n < 136 || n > (64u << 20)) return fail("not a soft-body car (size)");
    d.blob = (uint8_t*)malloc(n);
    if (!d.blob) return fail("out of memory");
    memcpy(d.blob, data, n);
    Reader r{d.blob, n, 0, false};
    const uint8_t* m = r.take(4);
    if (!m || memcmp(m, "SBC1", 4)) return fail("not a soft-body car (magic)");
    uint32_t ver = 0, flags = 0, cnt[9];
    r.get(&ver); r.get(&flags); r.get(&d.voxel); r.get(&d.rate);
    for (int i = 0; i < 9; ++i) r.get(&cnt[i]);
    for (int i = 0; i < 4; ++i) r.get(&d.paint[i]);
    const uint8_t* nm = r.take(64);
    if (!r.bad && ver == 1) return fail("this car was converted for voxels: convert it again with the current beam_convert.py");
    if (r.bad || ver != 2) return fail("unsupported soft-body car version");
    memcpy(d.name, nm, 63);
    d.name[63] = 0;
    if (!(d.voxel >= 0.01f && d.voxel <= 0.5f) || !(d.rate >= 500 && d.rate <= 8000)) return fail("bad voxel size or rate");
    if (cnt[0] < 3 || cnt[0] > 60000 || cnt[1] > 200000 || cnt[2] > 1000 || cnt[3] > 1000 || cnt[4] > (uint32_t)kMaxWheels ||
        cnt[5] > 4000 || cnt[6] > 2000000 || cnt[7] > 400000 || cnt[8] > 1000)
        return fail("soft-body car too large");
    d.nNodes = (int)cnt[0]; d.nBeams = (int)cnt[1]; d.nHydros = (int)cnt[2]; d.nTors = (int)cnt[3];
    d.nWheels = (int)cnt[4]; d.nPieces = (int)cnt[5]; d.nPoints = (int)cnt[6]; d.nFit = (int)cnt[7]; d.nSlides = (int)cnt[8];
    d.nodes = (const NodeDef*)r.take(sizeof(NodeDef) * d.nNodes);
    d.beams = (const BeamDef*)r.take(sizeof(BeamDef) * d.nBeams);
    d.hydros = (const HydroDef*)r.take(sizeof(HydroDef) * d.nHydros);
    d.tors = (const TorsDef*)r.take(sizeof(TorsDef) * d.nTors);
    d.slides = (const SlideDef*)r.take(sizeof(SlideDef) * d.nSlides);
    d.wheels = (const WheelDef*)r.take(sizeof(WheelDef) * d.nWheels);
    uint32_t nt = 0, ng = 0;
    float e[6];
    r.get(&nt);
    for (int i = 0; i < 6; ++i) r.get(&e[i]);
    r.get(&ng);
    if (r.bad || nt < 2 || nt > (uint32_t)kMaxTorque || ng < 3 || ng > (uint32_t)kMaxGears) return fail("bad drivetrain");
    d.nTorque = (int)nt; d.nGears = (int)ng;
    d.idleRpm = e[0]; d.maxRpm = e[1]; d.revLimit = e[2]; d.engInertia = e[3]; d.engFriction = e[4]; d.engBrake = e[5];
    for (int i = 0; i < d.nGears; ++i) r.get(&d.gears[i]);
    for (int i = 0; i < d.nTorque; ++i) { r.get(&d.torque[i][0]); r.get(&d.torque[i][1]); }
    for (int i = 0; i < 4; ++i) r.get(&d.ref[i]);
    d.palette = r.take(256 * 34);
    d.pieces = (const PieceDef*)r.take(sizeof(PieceDef) * d.nPieces);
    d.fit = (const FitDef*)r.take(sizeof(FitDef) * d.nFit);
    d.points = (const PointDef*)r.take(sizeof(PointDef) * d.nPoints);
    if (r.bad) return fail("truncated soft-body car");
    // the arrays are only 4-byte aligned in the blob (malloc + multiples of 4): fine for float/uint16 reads
    for (int i = 0; i < d.nWheels; ++i) {
        if (d.wheels[i].shape < 0) continue;
        WheelShape& ws = d.wshape[i];
        for (int k = 0; k < 3; ++k) r.get(&ws.dims[k]);
        for (int k = 0; k < 3; ++k) r.get(&ws.centre[k]);
        if (r.bad || ws.dims[0] < 1 || ws.dims[1] < 1 || ws.dims[2] < 1 || ws.dims[0] > 256 || ws.dims[1] > 256 || ws.dims[2] > 256)
            return fail("bad wheel shape");
        ws.vox = r.take((size_t)ws.dims[0] * ws.dims[1] * ws.dims[2]);
        if (r.bad) return fail("truncated wheel shape");
    }
    // the look: BeamNG's meshes bound to the nodes
    const uint8_t* ms = r.take(4);
    if (!ms || memcmp(ms, "MSH1", 4)) return fail("no mesh in the soft-body car");
    uint32_t mc[5];
    for (int i = 0; i < 5; ++i) r.get(&mc[i]);
    if (r.bad || mc[0] > 256 || mc[1] > 4096 || mc[2] > (4u << 20) || mc[3] > (24u << 20) || mc[3] % 3 || mc[4] > 4096 || !mc[2] || !mc[4])
        return fail("bad mesh size");
    d.nTex = (int)mc[0]; d.nMat = (int)mc[1]; d.nVert = (int)mc[2]; d.nIdx = (int)mc[3]; d.nSub = (int)mc[4];
    d.tex = (MeshTex*)calloc(d.nTex ? d.nTex : 1, sizeof(MeshTex));
    if (!d.tex) return fail("out of memory");
    for (int t = 0; t < d.nTex; ++t) {
        MeshTex& mt = d.tex[t];
        uint32_t hd[4];
        for (int k = 0; k < 4; ++k) r.get(&hd[k]);
        if (r.bad || hd[0] < 1 || hd[0] > 4096 || hd[1] < 1 || hd[1] > 4096 || hd[2] != kEtc2Srgba || hd[3] < 1 || hd[3] > 14)
            return fail("bad mesh texture");
        mt.w = (int)hd[0]; mt.h = (int)hd[1]; mt.format = (int)hd[2]; mt.levels = (int)hd[3];
        for (int l = 0; l < mt.levels; ++l) {
            uint32_t sz = 0;
            r.get(&sz);
            uint32_t lw = (uint32_t)mt.w >> l, lh = (uint32_t)mt.h >> l;
            lw = lw ? lw : 1; lh = lh ? lh : 1;
            if (r.bad || sz != ((lw + 3) / 4) * ((lh + 3) / 4) * 16) return fail("bad mesh texture level");
            mt.size[l] = sz;
            mt.data[l] = r.take(sz);
            r.take((4 - sz % 4) % 4);
        }
        if (r.bad) return fail("truncated mesh texture");
    }
    d.mats = (const MeshMat*)r.take(sizeof(MeshMat) * (size_t)d.nMat);
    d.verts = (const MeshVert*)r.take(sizeof(MeshVert) * (size_t)d.nVert);
    d.idx = (const uint32_t*)r.take(sizeof(uint32_t) * (size_t)d.nIdx);
    d.subs = (const SubMesh*)r.take(sizeof(SubMesh) * (size_t)d.nSub);
    if (r.bad) return fail("truncated mesh");
    for (int i = 0; i < d.nMat; ++i)
        if (d.mats[i].tex < -1 || d.mats[i].tex >= d.nTex) return fail("mesh material texture out of range");
    const uint32_t nAll = (uint32_t)d.nNodes + 3u * (uint32_t)d.nWheels;
    for (int i = 0; i < d.nVert; ++i)
        for (int k = 0; k < 3; ++k)
            if (d.verts[i].n[k] >= nAll) return fail("mesh vertex node out of range");
    for (int i = 0; i < d.nIdx; ++i)
        if (d.idx[i] >= (uint32_t)d.nVert) return fail("mesh index out of range");
    for (int i = 0; i < d.nSub; ++i) {
        const SubMesh& s = d.subs[i];
        if (s.first % 3 || s.count % 3 || (uint64_t)s.first + s.count > (uint64_t)d.nIdx || s.mat >= (uint32_t)d.nMat ||
            (s.wheel != 0xFFFFFFFFu && s.wheel >= (uint32_t)d.nWheels))
            return fail("bad submesh");
    }
    for (int i = 0; i < d.nBeams; ++i)
        if (d.beams[i].a >= d.nNodes || d.beams[i].b >= d.nNodes) return fail("beam node out of range");
    for (int i = 0; i < d.nHydros; ++i)
        if (d.hydros[i].a >= d.nNodes || d.hydros[i].b >= d.nNodes) return fail("hydro node out of range");
    for (int i = 0; i < d.nTors; ++i)
        for (int k = 0; k < 4; ++k)
            if (d.tors[i].n[k] >= d.nNodes) return fail("torsion bar node out of range");
    for (int i = 0; i < d.nSlides; ++i) {
        const SlideDef& s = d.slides[i];
        if (s.node >= d.nNodes || s.nRail < 2 || s.nRail > 8) return fail("bad slide node");
        for (int k = 0; k < s.nRail; ++k)
            if (s.rail[k] >= d.nNodes) return fail("rail node out of range");
    }
    for (int i = 0; i < d.nWheels; ++i)
        if (d.wheels[i].n1 < 0 || d.wheels[i].n1 >= d.nNodes || d.wheels[i].n2 < 0 || d.wheels[i].n2 >= d.nNodes) return fail("wheel node out of range");
    for (int i = 0; i < 4; ++i)
        if (d.ref[i] >= d.nNodes) return fail("ref node out of range");
    for (int i = 0; i < d.nPieces; ++i) {
        const PieceDef& p = d.pieces[i];
        if (p.dims[0] < 1 || p.dims[1] < 1 || p.dims[2] < 1 || p.dims[0] > 256 || p.dims[1] > 256 || p.dims[2] > 256) return fail("bad piece size");
        if ((uint64_t)p.firstPoint + p.nPoints > (uint64_t)d.nPoints || (uint64_t)p.firstFit + p.nFit > (uint64_t)d.nFit || !p.nFit)
            return fail("piece out of range");
    }
    for (int i = 0; i < d.nFit; ++i)
        if (d.fit[i].node >= d.nNodes) return fail("fit node out of range");
    for (int i = 0; i < d.nPoints; ++i)
        for (int k = 0; k < 3; ++k)
            if (d.points[i].n[k] >= d.nNodes) return fail("point node out of range");
    for (int i = 0; i < d.nNodes; ++i)
        if (!(d.nodes[i].mass > 0) || !(d.nodes[i].mass < 1e5f)) return fail("bad node mass");
    return true;
}

// ---- the world as the car sees it -------------------------------------------------------------
// A box of cells (world aligned, `cell` metres, normally the level's voxel size and lattice) that
// the caller fills once a frame around the car: 0 empty, else 1 + the index of what is there in
// the caller's list (for impacts on movable bodies). Outside the box is empty.
struct World {
    float org[3] = {0, 0, 0};
    float cell = 0.1f;
    int dims[3] = {0, 0, 0};
    const uint16_t* cells = nullptr;
    float friction = 1.0f;     // the ground's friction factor (BeamNG node friction is multiplied by it)
    float gravity = 9.81f;
    inline uint16_t at(int x, int y, int z) const {
        if ((unsigned)x >= (unsigned)dims[0] || (unsigned)y >= (unsigned)dims[1] || (unsigned)z >= (unsigned)dims[2]) return 0;
        return cells[(size_t)x + (size_t)dims[0] * ((size_t)y + (size_t)dims[1] * z)];
    }
    inline uint16_t atP(V3 p, int* ci) const {
        ci[0] = (int)floorf((p.x - org[0]) / cell);
        ci[1] = (int)floorf((p.y - org[1]) / cell);
        ci[2] = (int)floorf((p.z - org[2]) / cell);
        return at(ci[0], ci[1], ci[2]);
    }
    // Distance along unit d from o to the first solid cell's face (exact for the grid), or -1.
    float ray(V3 o, V3 d, float maxd, uint16_t* who = nullptr) const {
        if (!cells) return -1;
        float p[3] = {(o.x - org[0]) / cell, (o.y - org[1]) / cell, (o.z - org[2]) / cell};
        float dd[3] = {d.x, d.y, d.z};
        int c[3], step[3];
        float tmax[3], tdel[3];
        for (int k = 0; k < 3; ++k) {
            c[k] = (int)floorf(p[k]);
            if (dd[k] > 1e-9f) { step[k] = 1; tdel[k] = 1.0f / dd[k]; tmax[k] = ((float)c[k] + 1 - p[k]) / dd[k]; }
            else if (dd[k] < -1e-9f) { step[k] = -1; tdel[k] = -1.0f / dd[k]; tmax[k] = (p[k] - (float)c[k]) / -dd[k]; }
            else { step[k] = 0; tdel[k] = 1e30f; tmax[k] = 1e30f; }
        }
        float t = 0, tmaxCells = maxd / cell;
        uint16_t w = at(c[0], c[1], c[2]);
        if (w) { if (who) *who = w; return 0; }
        for (int it = 0; it < 4096; ++it) {
            int k = tmax[0] < tmax[1] ? (tmax[0] < tmax[2] ? 0 : 2) : (tmax[1] < tmax[2] ? 1 : 2);
            t = tmax[k];
            if (t > tmaxCells) return -1;
            c[k] += step[k];
            tmax[k] += tdel[k];
            w = at(c[0], c[1], c[2]);
            if (w) { if (who) *who = w; return t * cell; }
        }
        return -1;
    }
};

// ---- the running car -------------------------------------------------------------------------
struct Impact { V3 at, normal; float speed, mass; uint16_t who; };
const int kMaxImpacts = 32;
const float kMaxRel = 60.0f;  // m/s, a node's speed relative to the car (crashes stay well below)

struct PieceState {
    V3 pos;            // world position of the piece's grid corner (engine shape pose)
    Q q;               // world rotation
    V3 cRest;          // fit centroid at rest (car frame)
    uint8_t* vox;      // current voxels (dims), what the caller uploads when dirty
    int count;         // non-empty voxels
    bool dirty;
};

struct Car {
    const Def* d = nullptr;
    int n = 0;
    float *x = nullptr, *y, *z, *vx, *vy, *vz, *fx, *fy, *fz, *im, *mass;
    float *L0 = nullptr, *Lmin, *Lmax;  // beam rest length now (plastic) and its limits
    float* cS = nullptr;                // beam damping scale (carInit)
    uint8_t* broken = nullptr;          // beams
    uint8_t* bent = nullptr;            // beams that have deformed at least once
    float* hL0 = nullptr;               // hydro rest length at rest
    uint8_t* hBroken = nullptr;
    float* tTheta0 = nullptr;           // torsion bar rest angle
    uint8_t* tBroken = nullptr;
    uint8_t* sBroken = nullptr;         // slide nodes torn off their rail
    uint8_t* groupBroken = nullptr;     // break groups seen broken (index = group)
    int nGroups = 0;
    V3* restPos = nullptr;              // node rest positions (car frame)
    // wheels
    float wOmega[kMaxWheels] = {}, wAngle[kMaxWheels] = {}, wLoad[kMaxWheels] = {}, wSlip[kMaxWheels] = {};
    float wSign[kMaxWheels] = {};  // +1 when spinning up (about n1->n2) rolls the car forward
    bool wContact[kMaxWheels] = {};
    float wPrevPen[kMaxWheels] = {};
    // drivetrain
    int gear = 1;            // index into Def::gears (0 reverse, 1 neutral, 2.. forward)
    float rpm = 800, shiftT = 0;
    V3 vel = {0, 0, 0};  // mass-weighted mean velocity (updateFrame)
    // inputs (set by the caller every frame)
    float throttle = 0, brake = 0, steer = 0;
    bool handbrake = true;
    float steerState = 0;    // hydro command after its rate limit
    // time
    float acc = 0;           // substep accumulator
    float timeScale = 1;     // < 1 when the frame budget made it run slow
    int maxSteps = 140;      // substeps per frame at most
    // sleeping
    float stillT = 0;
    bool asleep = false;
    bool dead = false;       // blew up numerically (NaN or absurd speed): the caller removes it
    // impacts since the caller last took them
    Impact impacts[kMaxImpacts];
    int nImpacts = 0;
    float maxImpact = 0;
    // visuals
    PieceState* piece = nullptr;
    uint32_t* pointCell = nullptr;      // cell index each point was last put in (per point)
    V3 wPos[kMaxWheels];                // wheel shape poses
    Q wQ[kMaxWheels];
    // car frame
    V3 origin = {0, 0, 0}, fwd = {0, 0, -1}, up = {0, 1, 0}, right = {1, 0, 0};
    float speed = 0;          // along fwd, m/s
    int beamsBroken = 0, beamsDeformed = 0;
    float deformation = 0;    // sum of |plastic change| over beams (m)
};

inline void carFree(Car& c) {
    free(c.x);
    free(c.L0);
    free(c.broken);
    free(c.bent);
    free(c.hL0);
    free(c.hBroken);
    free(c.tTheta0);
    free(c.tBroken);
    free(c.sBroken);
    free(c.groupBroken);
    free(c.restPos);
    if (c.piece)
        for (int i = 0; i < c.d->nPieces; ++i) free(c.piece[i].vox);
    free(c.piece);
    free(c.pointCell);
    c = Car();
}

inline V3 nodeP(const Car& c, int i) { return v3(c.x[i], c.y[i], c.z[i]); }
inline V3 nodeV(const Car& c, int i) { return v3(c.vx[i], c.vy[i], c.vz[i]); }

// Dihedral angle of 1-2-3-4 about the 2-3 axis, signed as Blondel & Karplus (1996) define it, whose
// gradient the torsion bars use (tools/test_softbody.cpp checks one against the other).
inline float dihedral(V3 p1, V3 p2, V3 p3, V3 p4) {
    V3 b1 = p2 - p1, b2 = p3 - p2, b3 = p4 - p3;
    V3 n1 = cross(b1, b2), n2 = cross(b2, b3);
    return atan2f(dot(cross(n1, n2), unit(b2)), dot(n1, n2));
}
// Its gradient with respect to each of the four nodes.
inline void dihedralGrad(V3 p1, V3 p2, V3 p3, V3 p4, V3* g) {
    V3 b1 = p2 - p1, b2 = p3 - p2, b3 = p4 - p3;
    V3 n1 = cross(b1, b2), n2 = cross(b2, b3);
    float n1s = fmaxf(dot(n1, n1), 1e-12f), n2s = fmaxf(dot(n2, n2), 1e-12f), b2s = fmaxf(dot(b2, b2), 1e-12f), b2l = sqrtf(b2s);
    g[0] = n1 * (-b2l / n1s);
    g[3] = n2 * (b2l / n2s);
    float f12 = -dot(b1, b2) / b2s, f34 = -dot(b3, b2) / b2s;  // (p1-p2).(p3-p2), (p4-p3).(p2-p3) over |b2|^2
    g[1] = g[0] * (f12 - 1.0f) - g[3] * f34;
    g[2] = g[3] * (f34 - 1.0f) - g[0] * f12;
}

inline void framePiece(Car& c, int pi);
inline void voxelizePiece(Car& c, int pi, bool force);
inline void updateFrame(Car& c);

// Places the car with its rest shape at world position `at` (its node frame's origin), turned
// `yaw` about +Y. Allocates everything; false on out of memory.
inline bool carInit(Car& c, const Def& d, V3 at, float yaw) {
    carFree(c);
    c.d = &d;
    c.n = d.nNodes;
    size_t nn = (size_t)d.nNodes;
    c.x = (float*)calloc(nn * 11, sizeof(float));
    c.L0 = (float*)calloc((size_t)d.nBeams * 4 + 1, sizeof(float));
    c.broken = (uint8_t*)calloc((size_t)d.nBeams + 1, 1);
    c.bent = (uint8_t*)calloc((size_t)d.nBeams + 1, 1);
    c.hL0 = (float*)calloc((size_t)d.nHydros + 1, sizeof(float));
    c.hBroken = (uint8_t*)calloc((size_t)d.nHydros + 1, 1);
    c.tTheta0 = (float*)calloc((size_t)d.nTors + 1, sizeof(float));
    c.tBroken = (uint8_t*)calloc((size_t)d.nTors + 1, 1);
    c.sBroken = (uint8_t*)calloc((size_t)d.nSlides + 1, 1);
    c.nGroups = 1;
    for (int i = 0; i < d.nBeams; ++i) if (d.beams[i].group != kNoGroup && d.beams[i].group + 1 > c.nGroups) c.nGroups = d.beams[i].group + 1;
    for (int i = 0; i < d.nHydros; ++i) if (d.hydros[i].group != kNoGroup && d.hydros[i].group + 1 > c.nGroups) c.nGroups = d.hydros[i].group + 1;
    for (int i = 0; i < d.nTors; ++i) if (d.tors[i].group != kNoGroup && d.tors[i].group + 1 > c.nGroups) c.nGroups = d.tors[i].group + 1;
    c.groupBroken = (uint8_t*)calloc((size_t)c.nGroups, 1);
    c.restPos = (V3*)calloc(nn, sizeof(V3));
    c.piece = (PieceState*)calloc((size_t)d.nPieces + 1, sizeof(PieceState));
    c.pointCell = (uint32_t*)calloc((size_t)d.nPoints + 1, sizeof(uint32_t));
    if (!c.x || !c.L0 || !c.broken || !c.bent || !c.hL0 || !c.hBroken || !c.tTheta0 || !c.tBroken || !c.sBroken || !c.groupBroken || !c.restPos || !c.piece || !c.pointCell) {
        carFree(c);
        return false;
    }
    c.y = c.x + nn; c.z = c.y + nn; c.vx = c.z + nn; c.vy = c.vx + nn; c.vz = c.vy + nn;
    c.fx = c.vz + nn; c.fy = c.fx + nn; c.fz = c.fy + nn; c.im = c.fz + nn; c.mass = c.im + nn;
    c.Lmin = c.L0 + d.nBeams;
    c.Lmax = c.Lmin + d.nBeams;
    c.cS = c.Lmax + d.nBeams;
    Q q = {0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)};
    for (int i = 0; i < d.nNodes; ++i) {
        V3 r = v3(d.nodes[i].pos[0], d.nodes[i].pos[1], d.nodes[i].pos[2]);
        c.restPos[i] = r;
        V3 p = at + qrot(q, r);
        c.x[i] = p.x; c.y[i] = p.y; c.z[i] = p.z;
        c.mass[i] = d.nodes[i].mass;
        c.im[i] = (d.nodes[i].flags & 4) ? 0.0f : 1.0f / d.nodes[i].mass;
    }
    for (int i = 0; i < d.nBeams; ++i) {
        const BeamDef& b = d.beams[i];
        float L = len(c.restPos[b.b] - c.restPos[b.a]);
        c.L0[i] = L * (b.precomp > 0 ? b.precomp : 1.0f);
        float lim = b.defLim < 1e30f ? b.defLim : 1e30f, limx = b.defLimExp < 1e30f ? b.defLimExp : 1e30f;
        c.Lmin[i] = lim < 1e29f ? c.L0[i] * fmaxf(0.02f, 1.0f - lim) : 0.0f;
        c.Lmax[i] = limx < 1e29f ? c.L0[i] * (1.0f + limx) : 1e30f;
        if (b.k <= 0 && b.type != B_BOUNDED) c.broken[i] = 2;  // springless rows (BeamNG skips them too)
    }
    {   // Explicit damping diverges once a node's dampers sum past 2 m / h, which a crushed car reaches
        // when its beams line up (the rest-shape rate check cannot see it): each node's dampers are
        // scaled to at most 0.75 m / h together, and a beam takes the smaller scale of its two nodes.
        float h = 1.0f / d.rate;
        float* D = (float*)calloc(nn, sizeof(float));
        if (!D) { carFree(c); return false; }
        for (int i = 0; i < d.nBeams; ++i) {
            const BeamDef& b = d.beams[i];
            float cb = fmaxf(fmaxf(b.c, b.type == B_BOUNDED ? b.cReb : 0.0f), 0.0f);
            D[b.a] += cb;
            D[b.b] += cb;
        }
        for (size_t i = 0; i < nn; ++i) D[i] = D[i] * h > 0.75f * c.mass[i] ? 0.75f * c.mass[i] / (D[i] * h) : 1.0f;
        for (int i = 0; i < d.nBeams; ++i) c.cS[i] = fminf(D[d.beams[i].a], D[d.beams[i].b]);
        free(D);
    }
    for (int i = 0; i < d.nHydros; ++i) {
        const HydroDef& h = d.hydros[i];
        c.hL0[i] = len(c.restPos[h.b] - c.restPos[h.a]) * (h.precomp > 0 ? h.precomp : 1.0f);
    }
    for (int i = 0; i < d.nTors; ++i) {
        const TorsDef& t = d.tors[i];
        c.tTheta0[i] = dihedral(c.restPos[t.n[0]], c.restPos[t.n[1]], c.restPos[t.n[2]], c.restPos[t.n[3]]);
        if (!(t.k > 0)) c.tBroken[i] = 2;
    }
    c.gear = 1;
    c.rpm = d.idleRpm;
    for (int i = 0; i < d.nWheels; ++i) {
        // the hub axes of a car's two sides point opposite ways: spin that rolls it forward differs in sign
        V3 ax = unit(c.restPos[d.wheels[i].n2] - c.restPos[d.wheels[i].n1]);
        c.wSign[i] = dot(cross(ax, v3(0, 1, 0)), v3(0, 0, -1)) >= 0 ? 1.0f : -1.0f;
    }
    // visuals: rest voxels, pose
    for (int pi = 0; pi < d.nPieces; ++pi) {
        const PieceDef& p = d.pieces[pi];
        PieceState& s = c.piece[pi];
        s.vox = (uint8_t*)calloc((size_t)p.dims[0] * p.dims[1] * p.dims[2], 1);
        if (!s.vox) { carFree(c); return false; }
        V3 cr = v3(0, 0, 0);
        float wsum = 0;
        for (uint32_t k = 0; k < p.nFit; ++k) {
            const FitDef& f = d.fit[p.firstFit + k];
            cr = cr + c.restPos[f.node] * (float)f.weight;
            wsum += f.weight;
        }
        s.cRest = cr * (1.0f / fmaxf(wsum, 1e-6f));
        s.q = Q{0, 0, 0, 1};
        for (uint32_t k = 0; k < p.nPoints; ++k) c.pointCell[p.firstPoint + k] = 0xFFFFFFFFu;
    }
    for (int pi = 0; pi < d.nPieces; ++pi) {
        c.piece[pi].q = q;
        framePiece(c, pi);
        voxelizePiece(c, pi, true);
    }
    updateFrame(c);
    return true;
}

inline void breakGroup(Car& c, uint16_t g) {
    if (g == kNoGroup || g >= c.nGroups || c.groupBroken[g]) return;
    c.groupBroken[g] = 1;
    const Def& d = *c.d;
    for (int i = 0; i < d.nBeams; ++i)
        if (d.beams[i].group == g && !c.broken[i]) { c.broken[i] = 1; ++c.beamsBroken; }
    for (int i = 0; i < d.nHydros; ++i)
        if (d.hydros[i].group == g) c.hBroken[i] = 1;
    for (int i = 0; i < d.nTors; ++i)
        if (d.tors[i].group == g && !c.tBroken[i]) c.tBroken[i] = 1;
}

inline float engineTorque(const Def& d, float rpm) {
    if (rpm <= d.torque[0][0]) return d.torque[0][1];
    for (int i = 1; i < d.nTorque; ++i)
        if (rpm <= d.torque[i][0]) {
            float t = (rpm - d.torque[i - 1][0]) / fmaxf(d.torque[i][0] - d.torque[i - 1][0], 1e-3f);
            return d.torque[i - 1][1] + (d.torque[i][1] - d.torque[i - 1][1]) * t;
        }
    return d.torque[d.nTorque - 1][1];
}

// The car's frame from its ref nodes (or its node cloud), and its speed along it.
inline void updateFrame(Car& c) {
    const Def& d = *c.d;
    V3 o = v3(0, 0, 0), vel = v3(0, 0, 0);
    float msum = 0;
    for (int i = 0; i < c.n; ++i) {
        o = o + nodeP(c, i) * c.mass[i];
        vel = vel + nodeV(c, i) * c.mass[i];
        msum += c.mass[i];
    }
    o = o * (1.0f / msum);
    vel = vel * (1.0f / msum);
    c.origin = o;
    if (d.ref[0] >= 0 && d.ref[1] >= 0 && d.ref[2] >= 0 && d.ref[3] >= 0) {
        V3 r = nodeP(c, d.ref[0]);
        V3 back = unit(nodeP(c, d.ref[1]) - r), left = unit(nodeP(c, d.ref[2]) - r);
        V3 up = unit(cross(back, left));  // back x left = up (engine axes: back +Z, left -X)
        if (dot(up, nodeP(c, d.ref[3]) - r) < 0) up = up * -1.0f;
        c.fwd = back * -1.0f;
        c.up = up;
        c.right = unit(cross(c.fwd, c.up));
    }
    c.speed = dot(vel, c.fwd);
    c.vel = vel;
}

// ---- one substep ------------------------------------------------------------------------------
inline void substep(Car& c, const World& w, float dt) {
    const Def& d = *c.d;
    const int n = c.n;
    float g = w.gravity;
    for (int i = 0; i < n; ++i) { c.fx[i] = 0; c.fy[i] = -g * c.mass[i]; c.fz[i] = 0; }
    float* X = c.x; float* Y = c.y; float* Z = c.z;
    float* VX = c.vx; float* VY = c.vy; float* VZ = c.vz;
    // beams
    for (int i = 0; i < d.nBeams; ++i) {
        if (c.broken[i]) continue;
        const BeamDef& b = d.beams[i];
        int a = b.a, e = b.b;
        float dx = X[e] - X[a], dy = Y[e] - Y[a], dz = Z[e] - Z[a];
        float L2 = dx * dx + dy * dy + dz * dz;
        if (L2 < 1e-12f) continue;
        float L = sqrtf(L2), inv = 1.0f / L;
        dx *= inv; dy *= inv; dz *= inv;
        float vr = (VX[e] - VX[a]) * dx + (VY[e] - VY[a]) * dy + (VZ[e] - VZ[a]) * dz, vd = vr * c.cS[i];  // vd: for the dampers
        float L0 = c.L0[i];
        float ext = L - L0, F;
        if (b.type == B_SUPPORT) {
            if (ext >= 0) {
                if (L > L0 * (1.0f + b.longB) && b.longB < 1e29f) { c.broken[i] = 1; ++c.beamsBroken; breakGroup(c, b.group); }
                continue;
            }
            F = b.k * ext + b.c * vd;
            if (F > 0) F = 0;  // pushes only
        } else if (b.type == B_BOUNDED) {
            float damp = vr > 0 ? b.cReb : b.c;
            F = b.k * ext + damp * vd;
            float hi = L0 * (1.0f + b.longB), lo = L0 * (1.0f - b.shortB);
            if (L > hi) F += b.limK * (L - hi) + (vr > 0 ? b.limCReb : b.limC) * vd;
            else if (L < lo) F += b.limK * (L - lo) + (vr < 0 ? b.limC : b.limCReb) * vd;
        } else {
            F = b.k * ext + b.c * vd;
        }
        float Fs = b.k * ext;  // the spring part decides deformation and breaking
        if (b.type != B_BOUNDED) {
            float af = fabsf(Fs);
            if (af > b.strength) {
                c.broken[i] = 1;
                ++c.beamsBroken;
                breakGroup(c, b.group);
                continue;
            }
            if (af > b.deform) {
                // plastic flow: the rest length moves until the spring holds exactly beamDeform
                float nl = ext > 0 ? L - b.deform / b.k : L + b.deform / b.k;
                nl = clampf(nl, c.Lmin[i], c.Lmax[i]);
                if (!c.bent[i]) { c.bent[i] = 1; ++c.beamsDeformed; }
                c.deformation += fabsf(nl - c.L0[i]);
                c.L0[i] = nl;
            }
        }
        float fxv = F * dx, fyv = F * dy, fzv = F * dz;
        c.fx[a] += fxv; c.fy[a] += fyv; c.fz[a] += fzv;
        c.fx[e] -= fxv; c.fy[e] -= fyv; c.fz[e] -= fzv;
    }
    // steering hydros: length ratio 1 -/+ |factor| with the steering input
    for (int i = 0; i < d.nHydros; ++i) {
        if (c.hBroken[i]) continue;
        const HydroDef& h = d.hydros[i];
        float cmd = c.steerState * h.factor;
        float ratio = cmd >= 0 ? 1.0f + cmd * (h.outLim - 1.0f) : 1.0f + cmd * (1.0f - h.inLim);
        float L0 = c.hL0[i] * ratio;
        int a = h.a, e = h.b;
        V3 dv = nodeP(c, e) - nodeP(c, a);
        float L = len(dv);
        if (L < 1e-6f) continue;
        V3 u = dv * (1.0f / L);
        float vr = dot(nodeV(c, e) - nodeV(c, a), u);
        float Fs = h.k * (L - L0);
        if (fabsf(Fs) > h.strength) { c.hBroken[i] = 1; breakGroup(c, h.group); continue; }
        float F = Fs + h.c * vr;
        c.fx[a] += F * u.x; c.fy[a] += F * u.y; c.fz[a] += F * u.z;
        c.fx[e] -= F * u.x; c.fy[e] -= F * u.y; c.fz[e] -= F * u.z;
    }
    // torsion bars: a torque about the 2-3 axis against the change of the 1-2-3-4 dihedral angle
    for (int i = 0; i < d.nTors; ++i) {
        if (c.tBroken[i]) continue;
        const TorsDef& t = d.tors[i];
        V3 p1 = nodeP(c, t.n[0]), p2 = nodeP(c, t.n[1]), p3 = nodeP(c, t.n[2]), p4 = nodeP(c, t.n[3]);
        V3 b1 = p2 - p1, b2 = p3 - p2, b3 = p4 - p3;
        V3 n1 = cross(b1, b2), n2 = cross(b2, b3);
        if (dot(n1, n1) < 1e-10f || dot(n2, n2) < 1e-10f || dot(b2, b2) < 1e-10f) continue;
        float th = dihedral(p1, p2, p3, p4);
        float dth = th - c.tTheta0[i];
        while (dth > 3.14159265f) dth -= 6.2831853f;
        while (dth < -3.14159265f) dth += 6.2831853f;
        V3 gs[4];
        dihedralGrad(p1, p2, p3, p4, gs);
        // angular rate from the node velocities through the same gradient
        float rate = dot(gs[0], nodeV(c, t.n[0])) + dot(gs[1], nodeV(c, t.n[1])) + dot(gs[2], nodeV(c, t.n[2])) + dot(gs[3], nodeV(c, t.n[3]));
        if (fabsf(t.k * dth) > t.strength) { c.tBroken[i] = 1; breakGroup(c, t.group); continue; }
        if (fabsf(t.k * dth) > t.deform) c.tTheta0[i] = th - (dth > 0 ? t.deform : -t.deform) / t.k;
        const int ids[4] = {t.n[0], t.n[1], t.n[2], t.n[3]};
        // A bar folded onto its axis (a crushed corner) pulls on its nodes with a gradient that grows
        // without bound: its spring and damper act no stiffer on a node than one substep can carry.
        float ks = 1.0f, cs = 1.0f;
        for (int k = 0; k < 4; ++k) {
            float g2 = dot(gs[k], gs[k]), m = c.mass[ids[k]];
            if (g2 * t.k * dt * dt > 0.5f * m) ks = fminf(ks, 0.5f * m / (g2 * t.k * dt * dt));
            if (g2 * t.c * dt > 0.25f * m) cs = fminf(cs, 0.25f * m / (g2 * t.c * dt));
        }
        float tau = t.k * ks * dth + t.c * cs * rate;
        for (int k = 0; k < 4; ++k) {
            c.fx[ids[k]] -= tau * gs[k].x;
            c.fy[ids[k]] -= tau * gs[k].y;
            c.fz[ids[k]] -= tau * gs[k].z;
        }
    }
    // slide nodes: pulled onto the nearest point of their rail; the rail's two nodes take the reaction
    for (int i = 0; i < d.nSlides; ++i) {
        if (c.sBroken[i]) continue;
        const SlideDef& s = d.slides[i];
        V3 p = nodeP(c, s.node);
        int segs = s.nRail - 1 + ((s.flags & 1) ? 1 : 0);
        float bestD2 = 1e30f, bt = 0;
        int ba = -1, bb = -1;
        for (int j = 0; j < segs; ++j) {
            int a = s.rail[j], e = s.rail[(j + 1) % s.nRail];
            V3 pa = nodeP(c, a), ab = nodeP(c, e) - pa;
            float l2 = dot(ab, ab);
            float t = l2 > 1e-12f ? dot(p - pa, ab) / l2 : 0.0f;
            if (t < 0 || t > 1) {
                bool end = !(s.flags & 1) && ((t < 0 && j == 0) || (t > 1 && j == segs - 1));
                if (end && !(s.flags & 2)) continue;  // off an uncapped end: free
                t = clampf(t, 0, 1);
            }
            V3 q = pa + ab * t;
            float d2 = dot(p - q, p - q);
            if (d2 < bestD2) { bestD2 = d2; bt = t; ba = a; bb = e; }
        }
        if (ba < 0) continue;
        float dist = sqrtf(bestD2);
        if (dist <= s.tol || dist < 1e-7f) continue;
        V3 q = nodeP(c, ba) * (1 - bt) + nodeP(c, bb) * bt;
        V3 u = (p - q) * (1.0f / dist);
        V3 vq = nodeV(c, ba) * (1 - bt) + nodeV(c, bb) * bt;
        float vr = dot(nodeV(c, s.node) - vq, u);
        float Fs = s.k * (dist - s.tol);
        if (Fs > s.strength) { c.sBroken[i] = 1; continue; }
        float cdamp = 0.05f * sqrtf(s.k * c.mass[s.node]);
        float F = Fs + cdamp * vr;
        c.fx[s.node] -= F * u.x; c.fy[s.node] -= F * u.y; c.fz[s.node] -= F * u.z;
        c.fx[ba] += F * u.x * (1 - bt); c.fy[ba] += F * u.y * (1 - bt); c.fz[ba] += F * u.z * (1 - bt);
        c.fx[bb] += F * u.x * bt; c.fy[bb] += F * u.y * bt; c.fz[bb] += F * u.z * bt;
    }
    // drivetrain (torque at the driven wheels, shared equally: an open differential)
    int nDriven = 0;
    float omegaDriven = 0;
    for (int i = 0; i < d.nWheels; ++i)
        if (d.wheels[i].powered) { ++nDriven; omegaDriven += c.wSign[i] * c.wOmega[i] * d.wheels[i].ratio; }
    float gr = d.gears[c.gear];
    float wheelTorque = 0;  // per driven wheel, before its own ratio
    if (nDriven) {
        omegaDriven /= nDriven;
        float engineOmega = omegaDriven * gr;  // gearbox input speed from the wheels
        float rpmWheels = fabsf(engineOmega) * 9.5492966f;
        float launch = d.idleRpm + c.throttle * (0.35f * (d.maxRpm - d.idleRpm));
        c.rpm = fmaxf(rpmWheels, gr != 0 ? launch : d.idleRpm + c.throttle * (d.maxRpm - d.idleRpm));
        c.rpm = fminf(c.rpm, d.maxRpm * 1.05f);
        if (gr != 0 && c.shiftT <= 0) {
            float te = c.throttle > 0 && c.rpm < d.revLimit ? engineTorque(d, c.rpm) * c.throttle : 0.0f;
            if (c.throttle <= 0.01f && rpmWheels > d.idleRpm) te = -d.engBrake * clampf(rpmWheels / d.maxRpm, 0, 1);
            wheelTorque = te * gr * 0.9f / nDriven;
        }
    }
    // wheels: tyre against the ground, spin, brakes
    for (int i = 0; i < d.nWheels; ++i) {
        const WheelDef& wd = d.wheels[i];
        int a = wd.n1, e = wd.n2;
        V3 p1 = nodeP(c, a), p2 = nodeP(c, e);
        V3 axis = unit(p2 - p1);
        V3 ctr = (p1 + p2) * 0.5f;
        V3 vc = (nodeV(c, a) + nodeV(c, e)) * 0.5f;
        float I = fmaxf(0.5f * wd.mass * wd.radius * wd.radius, 0.05f);
        // the ground: rays fanned in the wheel plane around "down"
        V3 down = v3(0, -1, 0);
        down = unit(down - axis * dot(down, axis));
        if (dot(down, down) < 0.5f) down = unit(c.up * -1.0f - axis * dot(c.up * -1.0f, axis));
        V3 fwdw = unit(cross(axis, down * -1.0f));
        float best = 0;
        V3 nrm = v3(0, 1, 0);
        uint16_t who = 0;
        const float angs[5] = {0.0f, 0.35f, -0.35f, 0.7f, -0.7f};
        for (int k = 0; k < 5; ++k) {
            V3 dir = unit(down * cosf(angs[k]) + fwdw * sinf(angs[k]));
            uint16_t ww = 0;
            float hit = w.ray(ctr, dir, wd.radius + 0.02f, &ww);
            if (hit < 0) continue;
            float pen = wd.radius - hit;
            if (pen > best) { best = pen; nrm = dir * -1.0f; who = ww; }
        }
        (void)who;
        float torque = wd.powered ? c.wSign[i] * wheelTorque * wd.ratio : 0.0f;
        float brakeT = wd.brake * c.brake + (c.handbrake ? fmaxf(wd.park, wd.brake * 0.5f) : 0.0f);
        float Flong = 0;
        c.wContact[i] = best > 0;
        if (best > 0) {
            float kt = 1.9e5f * clampf(wd.psi / 28.0f, 0.4f, 2.0f), ct = 1600.0f;
            // The world can change under a wheel between frames (a carved hole, debris, a wall it was
            // pushed into): a 10 cm jump in one substep must not read as a 300 m/s compression.
            float penRate = clampf((best - c.wPrevPen[i]) / dt, -6.0f, 6.0f);
            float Fn = fminf(kt * best + ct * penRate, 6.0e4f);
            if (Fn < 0) Fn = 0;
            c.wLoad[i] = Fn;
            V3 f = unit(cross(axis, nrm));
            V3 l = unit(cross(nrm, f));
            float vlong = dot(vc, f), vlat = dot(vc, l);
            float sl = c.wOmega[i] * wd.radius - vlong;
            float sa = -vlat;
            float s = sqrtf(sl * sl + sa * sa);
            float mu = wd.fric * w.friction * (1.15f - 0.25f * clampf(Fn / 6000.0f, 0, 1));
            float Fmax = mu * Fn;
            const float s0 = 0.35f;
            float mag = s < s0 ? Fmax * s / s0 : Fmax * fmaxf(0.75f, 1.0f - 0.08f * (s - s0));
            float Fl = s > 1e-6f ? mag * sl / s : 0.0f;
            float Fa = s > 1e-6f ? mag * sa / s : 0.0f;
            c.wSlip[i] = s;
            Flong = Fl;
            V3 F = nrm * Fn + f * Fl + l * Fa;
            c.fx[a] += F.x * 0.5f; c.fy[a] += F.y * 0.5f; c.fz[a] += F.z * 0.5f;
            c.fx[e] += F.x * 0.5f; c.fy[e] += F.y * 0.5f; c.fz[e] += F.z * 0.5f;
        } else {
            c.wLoad[i] = 0;
            c.wSlip[i] = 0;
        }
        c.wPrevPen[i] = best;
        float om = c.wOmega[i] + dt * (torque - Flong * wd.radius) / I;
        float dmax = brakeT * dt / I;
        if (fabsf(om) <= dmax) om = 0;
        else om -= om > 0 ? dmax : -dmax;
        om *= 1.0f - 0.02f * dt;  // bearing drag
        c.wOmega[i] = om;
        c.wAngle[i] += om * dt;
        if (c.wAngle[i] > 6.2831853f) c.wAngle[i] -= 6.2831853f;
        if (c.wAngle[i] < -6.2831853f) c.wAngle[i] += 6.2831853f;
    }
    // integrate; collide with the grid
    float fr = w.friction;
    for (int i = 0; i < n; ++i) {
        float im = c.im[i];
        float vxn = VX[i] + c.fx[i] * im * dt, vyn = VY[i] + c.fy[i] * im * dt, vzn = VZ[i] + c.fz[i] * im * dt;
        {   // last guard against runaway energy: no node leaves the car faster than kMaxRel
            float rx = vxn - c.vel.x, ry = vyn - c.vel.y, rz = vzn - c.vel.z, r2 = rx * rx + ry * ry + rz * rz;
            if (r2 > kMaxRel * kMaxRel) {
                float s = kMaxRel / sqrtf(r2);
                vxn = c.vel.x + rx * s; vyn = c.vel.y + ry * s; vzn = c.vel.z + rz * s;
            }
        }
        float ox = X[i], oy = Y[i], oz = Z[i];
        float nx = ox + vxn * dt, ny = oy + vyn * dt, nz = oz + vzn * dt;
        if ((d.nodes[i].flags & 1) && w.cells) {
            int ci[3];
            uint16_t who = w.atP(v3(nx, ny, nz), ci);
            int pc[3];
            // Already inside: the world changed round the node (a carved hole's debris, a body pushed
            // into the car). Shoving it out half a cell in one substep would blow the car up; it
            // collides again once it is out.
            if (who && !w.atP(v3(ox, oy, oz), pc)) {
                uint16_t was = 0;
                // the face it came through: the axis whose cell changed (largest move first)
                float mv[3] = {nx - ox, ny - oy, nz - oz};
                int axisHit = -1;
                if (!was) {
                    float bestT = -1;
                    for (int k = 0; k < 3; ++k) {
                        if (ci[k] == pc[k] || fabsf(mv[k]) < 1e-9f) continue;
                        // entry time through the face between the two cells on axis k
                        float face = w.org[k] + w.cell * (float)(mv[k] > 0 ? ci[k] : ci[k] + 1);
                        float o = k == 0 ? ox : (k == 1 ? oy : oz);
                        float t = (face - o) / mv[k];
                        if (t > bestT) { bestT = t; axisHit = k; }
                    }
                }
                V3 nrmv = v3(0, 0, 0);
                float push[3] = {nx, ny, nz};
                if (axisHit >= 0) {
                    float face = w.org[axisHit] + w.cell * (float)(mv[axisHit] > 0 ? ci[axisHit] : ci[axisHit] + 1);
                    float s = mv[axisHit] > 0 ? -1.0f : 1.0f;
                    push[axisHit] = face + s * 1e-4f;
                    (&nrmv.x)[axisHit] = s;
                } else {
                    // already inside: out through the nearest open face of its cell
                    float bestD = 1e30f;
                    int bk = 1, bs = 1;
                    for (int k = 0; k < 3; ++k)
                        for (int s = -1; s <= 1; s += 2) {
                            int nb[3] = {ci[0], ci[1], ci[2]};
                            nb[k] += s;
                            if (w.at(nb[0], nb[1], nb[2])) continue;
                            float lo = w.org[k] + w.cell * (float)ci[k];
                            float pk = push[k];
                            float dd = s > 0 ? lo + w.cell - pk : pk - lo;
                            if (dd < bestD) { bestD = dd; bk = k; bs = s; }
                        }
                    if (bestD < 1e29f) {
                        float lo = w.org[bk] + w.cell * (float)ci[bk];
                        push[bk] = bs > 0 ? lo + w.cell + 1e-4f : lo - 1e-4f;
                        (&nrmv.x)[bk] = (float)bs;
                    } else {
                        nrmv = v3(0, 1, 0);
                        push[0] = ox; push[1] = oy; push[2] = oz;
                    }
                }
                nx = push[0]; ny = push[1]; nz = push[2];
                float vn = vxn * nrmv.x + vyn * nrmv.y + vzn * nrmv.z;
                if (vn < 0) {
                    if (-vn > 4.0f && c.nImpacts < kMaxImpacts) {
                        Impact& ip = c.impacts[c.nImpacts++];
                        ip.at = v3(nx, ny, nz); ip.normal = nrmv; ip.speed = -vn; ip.mass = c.mass[i]; ip.who = who;
                    }
                    if (-vn > c.maxImpact) c.maxImpact = -vn;
                    vxn -= vn * nrmv.x; vyn -= vn * nrmv.y; vzn -= vn * nrmv.z;
                    // Coulomb friction along the face
                    float tl = sqrtf(vxn * vxn + vyn * vyn + vzn * vzn);
                    float dv = d.nodes[i].fric * fr * -vn;
                    if (tl > 1e-6f) {
                        float k = tl > dv ? (tl - dv) / tl : 0.0f;
                        vxn *= k; vyn *= k; vzn *= k;
                    }
                }
            }
        }
        VX[i] = vxn; VY[i] = vyn; VZ[i] = vzn;
        X[i] = nx; Y[i] = ny; Z[i] = nz;
    }
}

// Runs the car for dt seconds of game time (substeps at the car's rate, at most maxSteps a call:
// a slower frame runs in slow motion rather than falling apart). Inputs are read from the car.
inline void step(Car& c, const World& w, float dt) {
    if (!c.d || c.dead || dt <= 0) return;
    const Def& d = *c.d;
    dt = fminf(dt, 0.1f);
    float h = 1.0f / d.rate;
    // steering command with the hydros' rate (input units per second)
    float rate = d.nHydros ? (fabsf(c.steer) > fabsf(c.steerState) ? d.hydros[0].outRate : d.hydros[0].centerRate) : 2.0f;
    float ds = c.steer - c.steerState, mx = rate * dt;
    c.steerState += clampf(ds, -mx, mx);
    // automatic gearbox: reverse when asked, up and down by road speed (wheel spin is not speed)
    c.shiftT -= dt;
    int top = d.nGears - 1;
    if (c.throttle < -0.01f && c.gear != 0 && c.speed < 1.0f) { c.gear = 0; c.shiftT = 0.3f; }
    if (c.throttle > 0.01f && c.gear < 2 && c.speed > -1.0f) { c.gear = 2; c.shiftT = 0.25f; }
    if (c.gear >= 2 && c.shiftT <= 0) {
        float rsum = 0, ratio = 0;
        int nd = 0;
        for (int i = 0; i < d.nWheels; ++i)
            if (d.wheels[i].powered) { rsum += d.wheels[i].radius; ratio += d.wheels[i].ratio; ++nd; }
        float rpmRoad = nd ? fabsf(c.speed) / (rsum / nd) * (ratio / nd) * fabsf(d.gears[c.gear]) * 9.5492966f : c.rpm;
        if (rpmRoad > d.maxRpm * 0.88f && c.gear < top) { ++c.gear; c.shiftT = 0.3f; }
        else if (rpmRoad < d.maxRpm * 0.38f && c.gear > 2) { --c.gear; c.shiftT = 0.3f; }
    }
    // sleeping: parked, nobody driving and everything still
    bool input = c.throttle != 0 || c.brake > 0 || c.steer != 0 || !c.handbrake;
    if (c.asleep && !input) return;
    c.asleep = false;
    c.acc += dt;
    int steps = (int)(c.acc / h);
    c.timeScale = 1;
    if (steps > c.maxSteps) { c.timeScale = (float)c.maxSteps / (float)steps; steps = c.maxSteps; c.acc = 0; }
    else c.acc -= steps * h;
    float throttle = c.throttle;
    c.throttle = fabsf(throttle);
    if (c.gear == 0 && throttle > 0) c.throttle = 0;
    for (int s = 0; s < steps; ++s) substep(c, w, h);
    c.throttle = throttle;
    // blown up?
    float vmax = 0;
    for (int i = 0; i < c.n; ++i) {
        float v2 = c.vx[i] * c.vx[i] + c.vy[i] * c.vy[i] + c.vz[i] * c.vz[i];
        if (!(v2 == v2) || !(c.x[i] == c.x[i])) { c.dead = true; return; }
        if (v2 > vmax) vmax = v2;
    }
    if (vmax > 200.0f * 200.0f) { c.dead = true; return; }
    updateFrame(c);
    if (!input && sqrtf(vmax) < 0.06f) c.stillT += dt; else c.stillT = 0;
    if (c.stillT > 2.0f) c.asleep = true;
}

// A blast at `at` of the engine's size (App::explode): nodes within reach are kicked away. The kick
// is a speed, not an impulse (BeamNG's lightest nodes would leave at hundreds of m/s and the car
// would blow up numerically): the car flies, and dents where the kick changes fast across it.
inline void explode(Car& c, V3 at, float size) {
    if (!c.d || size <= 0) return;
    float R = 3.0f + 3.0f * size;
    for (int i = 0; i < c.n; ++i) {
        V3 dv = nodeP(c, i) - at;
        float dist = len(dv);
        if (dist > R) continue;
        float f = 1.0f - dist / R;
        float k = fminf(18.0f * size * f * f, 40.0f);  // m/s
        V3 u = dist > 1e-3f ? dv * (1.0f / dist) : v3(0, 1, 0);
        c.vx[i] += u.x * k; c.vy[i] += u.y * k + 0.3f * k; c.vz[i] += u.z * k;
    }
    c.asleep = false;
}

// ---- visuals ------------------------------------------------------------------------------------
inline V3 pointPos(const Car& c, const PointDef& p) {
    V3 a = nodeP(c, p.n[0]);
    V3 e1 = nodeP(c, p.n[1]) - a, e2 = nodeP(c, p.n[2]) - a;
    V3 cr = cross(e1, e2);
    float l = len(cr);
    V3 e3 = l > 1e-12f ? cr * (1.0f / sqrtf(l)) : v3(0, 0, 0);
    return a + e1 * p.c[0] + e2 * p.c[1] + e3 * p.c[2];
}

// Rigid pose of piece pi that best fits its nodes (rotation from Mueller et al. 2016's polar
// iteration, warm started from the last frame).
inline void framePiece(Car& c, int pi) {
    const Def& d = *c.d;
    const PieceDef& p = d.pieces[pi];
    PieceState& s = c.piece[pi];
    V3 cc = v3(0, 0, 0);
    float wsum = 0;
    for (uint32_t k = 0; k < p.nFit; ++k) {
        const FitDef& f = d.fit[p.firstFit + k];
        cc = cc + nodeP(c, f.node) * (float)f.weight;
        wsum += f.weight;
    }
    cc = cc * (1.0f / fmaxf(wsum, 1e-6f));
    // A = sum w (x - cc)(r - cr)^T as columns a0..a2
    V3 a0 = v3(0, 0, 0), a1 = v3(0, 0, 0), a2 = v3(0, 0, 0);
    for (uint32_t k = 0; k < p.nFit; ++k) {
        const FitDef& f = d.fit[p.firstFit + k];
        V3 xx = (nodeP(c, f.node) - cc) * (float)f.weight;
        V3 rr = c.restPos[f.node] - s.cRest;
        a0 = a0 + xx * rr.x;
        a1 = a1 + xx * rr.y;
        a2 = a2 + xx * rr.z;
    }
    Q q = s.q;
    for (int it = 0; it < 8; ++it) {
        V3 r0, r1, r2;
        qcols(q, &r0, &r1, &r2);
        V3 om = cross(r0, a0) + cross(r1, a1) + cross(r2, a2);
        float den = fabsf(dot(r0, a0) + dot(r1, a1) + dot(r2, a2)) + 1e-9f;
        om = om * (1.0f / den);
        float wl = len(om);
        if (wl < 1e-6f) break;
        V3 ax = om * (1.0f / wl);
        float sh = sinf(wl * 0.5f);
        q = qnorm(qmul(Q{ax.x * sh, ax.y * sh, ax.z * sh, cosf(wl * 0.5f)}, q));
    }
    s.q = q;
    // the grid corner: origin is the corner in the car frame, cRest the fit centroid there
    V3 o = v3(p.origin[0], p.origin[1], p.origin[2]);
    s.pos = cc + qrot(q, o - s.cRest);
}

// Puts piece pi's points into its grid in its current pose; dirty when any voxel changed. A point
// keeps its cell until it is a tenth of a voxel past the cell's edge (no flicker on a boundary).
inline void voxelizePiece(Car& c, int pi, bool force) {
    const Def& d = *c.d;
    const PieceDef& p = d.pieces[pi];
    PieceState& s = c.piece[pi];
    float inv = 1.0f / d.voxel;
    Q qi = qconj(s.q);
    bool changed = force;
    int dx = p.dims[0], dy = p.dims[1], dz = p.dims[2];
    for (uint32_t k = 0; k < p.nPoints; ++k) {
        const PointDef& pt = d.points[p.firstPoint + k];
        V3 wp = pointPos(c, pt);
        V3 lp = qrot(qi, wp - s.pos) * inv;  // grid units from the corner
        uint32_t old = c.pointCell[p.firstPoint + k];
        if (old != 0xFFFFFFFFu) {
            int ox = (int)(old % (uint32_t)dx), oy = (int)((old / (uint32_t)dx) % (uint32_t)dy), oz = (int)(old / ((uint32_t)dx * (uint32_t)dy));
            if (lp.x > ox - 0.1f && lp.x < ox + 1.1f && lp.y > oy - 0.1f && lp.y < oy + 1.1f && lp.z > oz - 0.1f && lp.z < oz + 1.1f) continue;
        }
        int cx = (int)floorf(lp.x), cy = (int)floorf(lp.y), cz = (int)floorf(lp.z);
        cx = cx < 0 ? 0 : (cx >= dx ? dx - 1 : cx);
        cy = cy < 0 ? 0 : (cy >= dy ? dy - 1 : cy);
        cz = cz < 0 ? 0 : (cz >= dz ? dz - 1 : cz);
        uint32_t idx = (uint32_t)cx + (uint32_t)dx * ((uint32_t)cy + (uint32_t)dy * (uint32_t)cz);
        if (idx != old) { c.pointCell[p.firstPoint + k] = idx; changed = true; }
    }
    if (!changed) return;
    size_t cells = (size_t)dx * dy * dz;
    memset(s.vox, 0, cells);
    int count = 0;
    for (uint32_t k = 0; k < p.nPoints; ++k) {
        const PointDef& pt = d.points[p.firstPoint + k];
        uint32_t idx = c.pointCell[p.firstPoint + k];
        if (idx >= cells || !pt.pal) continue;
        uint8_t cur = s.vox[idx];
        // glass never covers what is already there (a pane against the body keeps the body)
        if (cur && d.palette[pt.pal * 34] == 1) continue;
        if (!cur) ++count;
        s.vox[idx] = pt.pal;
    }
    s.count = count;
    s.dirty = true;
}

// Every frame after step(): piece poses, re-voxelized pieces (dirty), wheel poses.
inline void visuals(Car& c) {
    if (!c.d) return;
    const Def& d = *c.d;
    for (int pi = 0; pi < d.nPieces; ++pi) {
        framePiece(c, pi);
        voxelizePiece(c, pi, false);
    }
    for (int i = 0; i < d.nWheels; ++i) {
        const WheelDef& wd = d.wheels[i];
        V3 p1 = nodeP(c, wd.n1), p2 = nodeP(c, wd.n2);
        V3 ax = unit(p2 - p1);
        V3 u0 = unit(c.up - ax * dot(c.up, ax));
        V3 w0 = cross(ax, u0);
        float ca = cosf(c.wAngle[i]), sa = sinf(c.wAngle[i]);
        V3 u = u0 * ca + w0 * sa;
        V3 ww = cross(ax, u);
        Q q = qfromCols(ax, u, ww);
        c.wQ[i] = q;
        const WheelShape& ws = d.wshape[i];
        V3 ctr = (p1 + p2) * 0.5f;
        c.wPos[i] = ctr - qrot(q, v3(ws.centre[0], ws.centre[1], ws.centre[2]));
    }
}

// The nodes the mesh is bound to (MeshVert), 4 floats each: the car's, then three per wheel - its
// hub centre, centre + axle, centre + spoke, the spoke turned by the wheel's angle (as visuals()).
inline int renderNodeCount(const Def& d) { return d.nNodes + 3 * d.nWheels; }
inline void renderNodes(const Car& c, float* out) {
    const Def& d = *c.d;
    for (int i = 0; i < c.n; ++i) {
        out[4 * i] = c.x[i]; out[4 * i + 1] = c.y[i]; out[4 * i + 2] = c.z[i]; out[4 * i + 3] = 1.0f;
    }
    for (int i = 0; i < d.nWheels; ++i) {
        const WheelDef& wd = d.wheels[i];
        V3 p1 = nodeP(c, wd.n1), p2 = nodeP(c, wd.n2);
        V3 ax = unit(p2 - p1);
        V3 u0 = unit(c.up - ax * dot(c.up, ax));
        V3 w0 = cross(ax, u0);
        float ca = cosf(c.wAngle[i]), sa = sinf(c.wAngle[i]);
        V3 ctr = (p1 + p2) * 0.5f;
        V3 q[3] = {ctr, ctr + ax, ctr + (u0 * ca + w0 * sa)};
        for (int k = 0; k < 3; ++k) {
            float* o = out + 4 * (c.n + 3 * i + k);
            o[0] = q[k].x; o[1] = q[k].y; o[2] = q[k].z; o[3] = 1.0f;
        }
    }
}

// A bound vertex's position and unit normal for renderNodes' nodes: what the vertex shader does
// (native/softbody_gl.h), for the tests.
inline V3 skinVertex(const float* rn, const MeshVert& v, V3* normal) {
    V3 a = v3(rn[4 * v.n[0]], rn[4 * v.n[0] + 1], rn[4 * v.n[0] + 2]);
    V3 e1 = v3(rn[4 * v.n[1]], rn[4 * v.n[1] + 1], rn[4 * v.n[1] + 2]) - a;
    V3 e2 = v3(rn[4 * v.n[2]], rn[4 * v.n[2] + 1], rn[4 * v.n[2] + 2]) - a;
    V3 cr = cross(e1, e2);
    float l = len(cr);
    V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : v3(0, 0, 0);
    if (normal) {
        const float s = 1.0f / 32767.0f;
        *normal = unit(cross(e2, e3) * (v.m[0] * s) + cross(e3, e1) * (v.m[1] * s) + cr * (v.m[2] * s));
    }
    return a + e1 * v.c[0] + e2 * v.c[1] + e3 * v.c[2];
}

// Takes the impacts reported since the last call.
inline int takeImpacts(Car& c, Impact* out, int maxn) {
    int n = c.nImpacts < maxn ? c.nImpacts : maxn;
    memcpy(out, c.impacts, sizeof(Impact) * (size_t)n);
    c.nImpacts = 0;
    return n;
}

// The car's mass and its world bounding box (nodes), for the caller's grid.
inline void bounds(const Car& c, V3* lo, V3* hi) {
    *lo = v3(1e30f, 1e30f, 1e30f);
    *hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < c.n; ++i) {
        lo->x = fminf(lo->x, c.x[i]); lo->y = fminf(lo->y, c.y[i]); lo->z = fminf(lo->z, c.z[i]);
        hi->x = fmaxf(hi->x, c.x[i]); hi->y = fmaxf(hi->y, c.y[i]); hi->z = fmaxf(hi->z, c.z[i]);
    }
}

}  // namespace sb
