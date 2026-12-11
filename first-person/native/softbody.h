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

#include "weather.h"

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
struct NodeDef { float pos[3]; float mass, fric; uint8_t flags, pad[3]; };  // flags 1 collision, 2 self collision, 4 fixed, 8 a door's (v97)
struct BeamDef {
    uint16_t a, b; uint8_t type, flags; uint16_t group;
    float k, c, deform, strength, precomp, longB, shortB, limK, limC, cReb, limCReb, defLim, defLimExp;
};
// BeamDef::flags (v97, tools/beam_convert.py door_beams): a door's latch and its hinges, which give way
// where BeamNG's would whatever the damage setting (substep), and its check strap (door_stops: a bounded
// beam slack until the door stands about 70 degrees open); 0 in older files
enum { kBeamDoorLatch = 1, kBeamDoorHinge = 2, kBeamDoorStop = 4 };
struct HydroDef {
    uint16_t a, b, group; uint8_t input, pad;  // input 0: steering; 2 (v98): the lights (lowhighbeam); else (a tailgate's struts) held at rest length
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
// v98 (DIF1): a differential between two wheels; type 0 open, 1 limited-slip (BeamNG's lsdPreload Nm + lsdLockCoef x
// the torque into it, passed from the faster wheel to the slower), 2 locked
struct DiffDef { uint8_t a, b, type, pad; float preload, lock; };
static_assert(sizeof(DiffDef) == 12, "sbc layout");
const int kMaxDiffs = 8;

// ---- the look (version 2: the MSH1 section, tools/beam_render.py) ----
// A vertex: three nodes and coefficients, p = n0 + c0 e1 + c1 e2 + c2 e3 (e1 = n1 - n0, e2 = n2 - n0,
// e3 = (e1 x e2) / sqrt|e1 x e2|), and the normal covector m (snorm16): the normal is
// m0 (e2 x e3) + m1 (e3 x e1) + m2 (e1 x e2). Nodes past the car's are the wheels' pseudo-nodes:
// wheel w's hub centre, centre + axle, centre + spoke at nNodes + 3w, +1, +2 (renderNodes).
struct MeshVert { uint16_t n[3], prop; float c[3]; int16_t m[3], pad2; float uv[2]; };  // prop (v94): its PRP1 slot + 1, 0 none
// tex: -1 none; flags 1 glass (alpha: opacity), 2 cutout (alpha < 0.5: hole), 4 paint (alpha: how
// much is paint), 8 two-sided (BeamNG's doubleSided; every other material's back faces are culled,
// as BeamNG draws them); colour multiplies the texture (sRGB-like, as BeamNG's); base and paint:
// reflectivity, shininess, metallic, emissive (the engine's material channels), mixed by the paint alpha.
struct MeshMat { int32_t tex; uint32_t flags; float colour[4], base[4], paint[4]; };
struct SubMesh { uint32_t first, count, mat, wheel; };  // wheel 0xFFFFFFFF: the body
struct MeshTex { int w, h, format, levels; const uint8_t* data[14]; uint32_t size[14]; };
enum { MAT_GLASS = 1, MAT_CUTOUT = 2, MAT_PAINT = 4, MAT_TWO_SIDED = 8 };
const uint32_t kEtc2Srgba = 0x9279;  // GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
const uint32_t kEtc2Rgba = 0x9278;   // GL_COMPRESSED_RGBA8_ETC2_EAC (v93: the detail maps, linear)
const int kMaxDetail = 64;
static_assert(sizeof(MeshVert) == 36 && sizeof(MeshMat) == 56 && sizeof(SubMesh) == 16, "sbc layout");
// A collision triangle (the optional TRI1 section after the mesh): three nodes and the break group
// that removes it (0xFFFF none).
struct TriDef { uint16_t n[3], group; };
static_assert(sizeof(TriDef) == 8, "sbc layout");
// Deform groups (the optional DFG1 section, tools/beam_convert.py): BeamNG's windows and lamp lenses.
// When a trigger beam's rest length has changed by more than its ratio, or it broke, the group goes
// off once and for good: each switch then draws its submeshes' material `mat` as `damaged` instead
// of `intact` (-1: nothing; the windshield's crack lines are hidden until then).
struct DgGroup { char name[32]; uint8_t sound, shatter; uint16_t pad; float volume; };  // sound: SND1 set (0xFF none); shatter 2 pane, 1 lens, 0 crack
struct DgSwitch { uint16_t group, mat; int16_t intact, damaged; };
struct DgTrigger { uint16_t beam, group; float ratio; };
static_assert(sizeof(DgGroup) == 40 && sizeof(DgSwitch) == 8 && sizeof(DgTrigger) == 8, "sbc layout");
// Sounds (the optional SND1 section, last): BeamNG's own, as Ogg Vorbis (native/sb_audio.h decodes and
// mixes them). An engine band is one sample at a reference rpm, on or off load, faded in over
// [in0, in1] rpm and out over [out0, out1] (-1: no fade on that side), pitched by rpm / ref.
struct SndSample { char name[48]; uint32_t rate, bytes; const uint8_t* data; };
struct SndBand { uint16_t sample; uint8_t layer, load; float ref, in0, in1, out0, out1, trimDb; };  // layer 0 engine, 1 exhaust; load 1 on
struct SndSet { char name[16]; float gain; int n; const uint16_t* samples; };
static_assert(sizeof(SndBand) == 28, "sbc layout");
const int kMaxSndSamples = 256, kMaxSndSets = 32;
// Lamps (the optional LMP1 section after SND1, v89, tools/beam_convert.py): BeamNG's glowMap. A lamp is a
// mesh material drawn as its lit material (opaque, the engine's emissive set) while the sum of its
// electrics x factors (BeamNG's simpleFunction) is over 0.0001: `on` below 0.5, `intense` from there. It
// goes dark for good once a trigger beam of its group has bent past its ratio or broken (as DFG1's). Its
// light (kinds HEAD to SIGNAL) is cast from its lens, bound to three nodes like a vertex
// (p = n0 + c0 e1 + c1 e2 + c2 e3), facing dir in the same frame.
enum Elec { E_LOWBEAM, E_HIGHBEAM, E_LOWHIGHBEAM, E_BRAKE, E_REVERSE, E_SIGNAL_L, E_SIGNAL_R, E_HAZARD,
            E_PARKINGBRAKE, E_AUTO_P, E_AUTO_R, E_AUTO_N, E_AUTO_D, E_COUNT };  // tools/beam_render.py ELECTRICS
enum LampKind { LAMP_DASH, LAMP_HEAD, LAMP_TAIL, LAMP_REVERSE, LAMP_SIGNAL, LAMP_OTHER };
struct LampDef {
    uint16_t mat;        // the lamp's mesh material
    int16_t lit;         // drawn instead while it is on (-1: it only casts light)
    uint16_t group;      // its lamp group, 0xFFFF none
    uint8_t kind, nE;    // LampKind; electrics terms
    uint8_t e[4];        // Elec
    float w[4];          // their factors
    float on, intense;   // emissive strength
    float colour[3];     // its light's colour (kinds HEAD to SIGNAL)
    uint16_t n[3], pad;
    float c[3], dir[3];
};
struct LampTrig { uint16_t beam, group; float ratio; };
static_assert(sizeof(LampDef) == 80 && sizeof(LampTrig) == 8, "sbc layout");
const int kMaxLamps = 128, kMaxLampGroups = 64;
// v93 sections after LMP1, each a tag and its byte size (older games stop reading at LMP1).
// CAM1: BeamNG's inside cameras (the jbeam's camerasInternal; "dash" is the driver's eye), each bound
// to its nodes like a lamp's point (p = n0 + c0 e1 + c1 e2 + c2 e3), so it moves with the cab and its
// crash damage; pos: where it is at rest (car frame), fov: BeamNG's vertical field of view (degrees).
struct CamDef { char name[16]; float pos[3]; uint16_t n[3], pad; float c[3], fov; };
static_assert(sizeof(CamDef) == 52, "sbc layout");
const int kMaxCams = 8;
// PRP1 (v94): BeamNG's props, the parts that move by an electric (the steering wheel, the gauges' needles, the
// pedals, the stalks). A prop's vertices carry its slot + 1 (MeshVert::prop) and are bound to its three nodes;
// it turns deg x value degrees about axis (the car's frame at rest) through pivot (the three nodes' frame
// coefficients at rest) and moves trans x value, where value = clamp(electric x mult, lo, hi) + offset (BeamNG's
// props.lua). The electric by PropFunc (tools/beam_convert.py PROP_FUNCS; PF_NONE: held at 0).
enum PropFunc { PF_NONE, PF_STEERING, PF_WHEELSPEED, PF_RPM, PF_FUEL, PF_WATERTEMP, PF_OILTEMP, PF_THROTTLE, PF_BRAKE, PF_CLUTCH,
                PF_TURNSIGNAL, PF_PARKINGBRAKE, PF_COUNT };
struct PropDef { uint8_t func, pad; uint16_t n[3]; float pivot[3], axis[3], trans[3], deg, lo, hi, offset, mult; };
static_assert(sizeof(PropDef) == 64, "sbc layout");
const int kMaxProps = 16;
const int kSkinCand = 8192;  // v93: a car's (collision triangle, map mesh triangle) pairs a frame at most (mapTrisNear)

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
    int nTris = 0;                    // TRI1: BeamNG's collision triangles (none in older files)
    const TriDef* tris = nullptr;
    int nDg = 0, nDgSwitch = 0, nDgTrig = 0;  // DFG1: windows and lenses (none before v76)
    const DgGroup* dg = nullptr;
    const DgSwitch* dgSwitch = nullptr;
    const DgTrigger* dgTrig = nullptr;
    int nSnd = 0, nBand = 0, nSet = 0;  // SND1: sounds (none in cars converted without --audio)
    float engGainDb = 0, exhGainDb = 0;
    SndSample snd[kMaxSndSamples] = {};
    const SndBand* bands = nullptr;
    SndSet sets[kMaxSndSets] = {};
    int nLamp = 0, nLampGroup = 0, nLampTrig = 0;  // LMP1: lamps (none before v89)
    const LampDef* lamps = nullptr;
    const char (*lampGroupName)[32] = nullptr;
    const LampTrig* lampTrig = nullptr;
    int16_t* lampOf = nullptr;  // owned: each material's lamp, or -1 (null without lamps)
    struct LensPatch* lens = nullptr;  // owned (v92): each lamp's front glass, kLensPatches each (lampLenses)
    LampDef* lampsOwned = nullptr;     // owned (v93): the lamps rewired by lampRoles (lamps points here then)
    uint8_t* lampRole = nullptr;       // owned (v93): each lamp's LampRole (null: none rewired)
    int nCam = 0, eyeCam = -1;         // CAM1 (v93): inside cameras; the driver's eye ("dash"), or -1
    const CamDef* cams = nullptr;
    const uint8_t* ao = nullptr;       // LOK1 (v93): each render vertex's ambient occlusion (255 open), or null
    MeshTex* detail = nullptr;         // LOK1 v2 (v93): detail textures (owned array; data in the blob)
    const int32_t* matDetail = nullptr; // each material's detail texture, -1 none (null: none at all)
    int nDetail = 0;
    const PropDef* props = nullptr;    // PRP1 (v94): the props, or null
    int nProps = 0;
    const DiffDef* diffs = nullptr;    // DIF1 (v98): the differentials that are not open, or null
    int nDiffs = 0;
    float steerLock = 450;             // the steering wheel's turn at full lock, degrees
};

inline void defFree(Def& d) {
    free(d.blob);
    free(d.tex);
    free(d.lampOf);
    free(d.lens);
    free(d.lampsOwned);
    free(d.lampRole);
    free(d.detail);
    d = Def();
}

// ---- the lamps' front glass (v92) ----
// The converter puts each lamp at the area-weighted centroid of its material's triangles, 1-4 cm behind
// the glass the camera sees in BeamNG's cars (the outer lens is often another lamp layer, glass itself), so
// seen from above a flare there sat over its lens. The flares belong on that glass, where the camera sees
// it: the front glass is the material hit farthest out from the lamp's point along its facing within
// kLensReach (the car's glass or the lamp's own; none: the lamp's own), its triangles near the lamp split
// into up to kLensPatches patches by the way they face (a lens wrapping round a corner shows its back from
// behind, its side from the side). Kept like a vertex in the lamp's frame (as LampDef::c and dir), each
// frame the flare is the patches' centres weighted by the area each shows the eye (lensAt).
const float kLensReach = 0.1f;
const int kLensPatches = 4;
struct LensPatch { float c[3], dir[3], area; };  // area 0: unused
// A vertex bound to three nodes (p = n0 + c0 e1 + c1 e2 + c2 e3), at rest; false on the wheels' pseudo-nodes.
inline bool restAt(const Def& d, const uint16_t* n, const float* c, V3* p, V3* frame = nullptr) {
    if (n[0] >= d.nNodes || n[1] >= d.nNodes || n[2] >= d.nNodes) return false;
    const float *q0 = d.nodes[n[0]].pos, *q1 = d.nodes[n[1]].pos, *q2 = d.nodes[n[2]].pos;
    const V3 a = v3(q0[0], q0[1], q0[2]), e1 = v3(q1[0], q1[1], q1[2]) - a, e2 = v3(q2[0], q2[1], q2[2]) - a;
    const V3 cr = cross(e1, e2);
    const float l = len(cr);
    const V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : v3(0, 0, 0);
    *p = a + e1 * c[0] + e2 * c[1] + e3 * c[2];
    if (frame) frame[0] = e1, frame[1] = e2, frame[2] = e3;
    return true;
}
// The ray p + t f against triangle a b c, either face: t, or -1 when it misses.
inline float rayTri(V3 p, V3 f, V3 a, V3 b, V3 c) {
    const V3 e1 = b - a, e2 = c - a, h = cross(f, e2);
    const float det = dot(e1, h);
    if (fabsf(det) < 1e-12f) return -1;
    const float inv = 1.0f / det;
    const V3 s = p - a;
    const float u = dot(s, h) * inv;
    if (u < 0 || u > 1) return -1;
    const V3 q = cross(s, e1);
    const float v = dot(f, q) * inv;
    if (v < 0 || u + v > 1) return -1;
    return dot(e2, q) * inv;
}
inline bool lampLenses(Def& d) {
    if (!d.nLamp) return true;
    d.lens = (LensPatch*)calloc((size_t)d.nLamp * kLensPatches, sizeof(LensPatch));
    V3* rest = (V3*)malloc(sizeof(V3) * (size_t)d.nVert);
    uint8_t* bound = (uint8_t*)malloc((size_t)d.nVert);
    if (!d.lens || !rest || !bound) { free(rest); free(bound); return false; }
    for (int i = 0; i < d.nVert; ++i) bound[i] = restAt(d, d.verts[i].n, d.verts[i].c, &rest[i]);
    for (int l = 0; l < d.nLamp; ++l) {
        const LampDef& L = d.lamps[l];
        LensPatch* P = d.lens + (size_t)l * kLensPatches;
        V3 p, fr[3];
        if (!restAt(d, L.n, L.c, &p, fr)) continue;
        const float* q0 = d.nodes[L.n[0]].pos;
        const V3 a = v3(q0[0], q0[1], q0[2]);
        const V3 D = fr[0] * L.dir[0] + fr[1] * L.dir[1] + fr[2] * L.dir[2];
        const V3 r0 = cross(fr[1], fr[2]), r1 = cross(fr[2], fr[0]), r2 = cross(fr[0], fr[1]);  // the frame's inverse x det
        const float dl = len(D), det = dot(fr[0], r0);
        if (dl < 1e-9f || fabsf(det) < 1e-12f) continue;
        const V3 f = D * (1.0f / dl);
        // the front glass: the material hit farthest out along the facing (else the lamp's own); the lamp's size
        float hit = -1, size = 0;
        uint32_t glass = L.mat;
        for (int s = 0; s < d.nSub; ++s) {
            const SubMesh& sm = d.subs[s];
            const bool own = sm.mat == L.mat;
            if (sm.wheel != 0xFFFFFFFFu || !(own || (d.mats[sm.mat].flags & MAT_GLASS))) continue;
            for (uint32_t k = sm.first; k < sm.first + sm.count; k += 3) {
                const uint32_t i0 = d.idx[k], i1 = d.idx[k + 1], i2 = d.idx[k + 2];
                if (!bound[i0] || !bound[i1] || !bound[i2]) continue;
                if (own) size = fmaxf(size, fmaxf(len(rest[i0] - p), fmaxf(len(rest[i1] - p), len(rest[i2] - p))));
                const float t = rayTri(p, f, rest[i0], rest[i1], rest[i2]);
                if (t >= 0 && t <= kLensReach && t > hit) hit = t, glass = sm.mat;
            }
        }
        // its triangles within the lamp's size (+5 cm) of its point, each facing out (along the facing)
        auto each = [&](auto&& fn) {
            for (int s = 0; s < d.nSub; ++s) {
                const SubMesh& sm = d.subs[s];
                if (sm.wheel != 0xFFFFFFFFu || sm.mat != glass) continue;
                for (uint32_t k = sm.first; k < sm.first + sm.count; k += 3) {
                    const uint32_t i0 = d.idx[k], i1 = d.idx[k + 1], i2 = d.idx[k + 2];
                    if (!bound[i0] || !bound[i1] || !bound[i2]) continue;
                    const V3 ctr = (rest[i0] + rest[i1] + rest[i2]) * (1.0f / 3.0f), cr = cross(rest[i1] - rest[i0], rest[i2] - rest[i0]);
                    const float ar = 0.5f * len(cr);
                    if (ar < 1e-10f || len(ctr - p) > size + 0.05f) continue;
                    fn(ctr, dot(cr, f) < 0 ? cr * (-0.5f / ar) : cr * (0.5f / ar), ar);
                }
            }
        };
        // patches by the way the triangles face: the mean, then the farthest from those already taken while
        // over 15 degrees off, four rounds of k-means
        V3 anchor[kLensPatches], sumN = v3(0, 0, 0);
        each([&](V3, V3 n, float ar) { sumN = sumN + n * ar; });
        if (len(sumN) < 1e-12f) continue;
        anchor[0] = unit(sumN);
        int na = 1;
        while (na < kLensPatches) {
            float worst = 0.966f;
            V3 far = v3(0, 0, 0);
            each([&](V3, V3 n, float) {
                float best = -1;
                for (int k = 0; k < na; ++k) best = fmaxf(best, dot(n, anchor[k]));
                if (best < worst) worst = best, far = n;
            });
            if (len(far) < 0.5f) break;
            anchor[na++] = far;
        }
        V3 sc[kLensPatches], sn[kLensPatches];
        float sa[kLensPatches];
        for (int round = 0; round < 4; ++round) {
            for (int k = 0; k < na; ++k) sc[k] = sn[k] = v3(0, 0, 0), sa[k] = 0;
            each([&](V3 ctr, V3 n, float ar) {
                int b = 0;
                for (int k = 1; k < na; ++k) if (dot(n, anchor[k]) > dot(n, anchor[b])) b = k;
                sc[b] = sc[b] + ctr * ar, sn[b] = sn[b] + n * ar, sa[b] += ar;
            });
            for (int k = 0; k < na; ++k) if (sa[k] > 0 && len(sn[k]) > 1e-12f) anchor[k] = unit(sn[k]);
        }
        float total = 0;
        for (int k = 0; k < na; ++k) total += sa[k];
        int np = 0;
        for (int k = 0; k < na; ++k) {
            if (!(sa[k] > 0.03f * total) || len(sn[k]) < 1e-12f) continue;  // a sliver: left out
            const V3 c = sc[k] * (1.0f / sa[k]) - a, n = unit(sn[k]);
            LensPatch& o = P[np++];
            o.c[0] = dot(r0, c) / det; o.c[1] = dot(r1, c) / det; o.c[2] = dot(r2, c) / det;
            o.dir[0] = dot(r0, n) / det; o.dir[1] = dot(r1, n) / det; o.dir[2] = dot(r2, n) / det;
            o.area = sa[k];
        }
    }
    free(rest);
    free(bound);
    return true;
}

// ---- amber rear indicators (v93) ----
// BeamNG's US trucks (the Gavril D-Series) have red stop / turn tail lamps: each section runs on signal_L or
// signal_R and the brake, so the rear indicators blink red with the brake lamps. The user wants them amber,
// apart from the brake lamps. On a car with no rear indicator of its own, a side whose stop / turn lamps come
// in sections with and without the tail light (lowhighbeam) is split: the sections without it become amber
// indicators (the signal alone, LAMP_SIGNAL), those with it stay red tail and brake lamps (no signal). A side
// with one kind of section keeps BeamNG's red stop / turn lamps. Done on a copy of the lamp table, so every
// lamp user sees the rewired lamps.
enum LampRole : uint8_t { ROLE_AS_IS, ROLE_AMBER_TURN, ROLE_TAIL_BRAKE };
const float kAmber[3] = {1.0f, 0.5f, 0.06f};  // tools/beam_render.py LAMP_LIGHT[LAMP_SIGNAL]
inline bool lampHas(const LampDef& L, int e) {
    for (int k = 0; k < L.nE; ++k) if (L.e[k] == e) return true;
    return false;
}
inline bool lampRoles(Def& d) {
    if (!d.nLamp) return true;
    V3 head = v3(0, 0, 0), tail = v3(0, 0, 0);
    int nh = 0, nt = 0;
    for (int l = 0; l < d.nLamp; ++l) {
        V3 p;
        if (!restAt(d, d.lamps[l].n, d.lamps[l].c, &p)) continue;
        if (d.lamps[l].kind == LAMP_HEAD) head = head + p, ++nh;
        if (d.lamps[l].kind == LAMP_TAIL) tail = tail + p, ++nt;
    }
    if (!nh || !nt) return true;
    head = head * (1.0f / (float)nh);
    tail = tail * (1.0f / (float)nt);
    // a side's rear indicators: indicator lamps nearer the tail lamps than the headlights
    bool rear[2] = {false, false};
    int withTail[2] = {0, 0}, without[2] = {0, 0};
    for (int l = 0; l < d.nLamp; ++l) {
        const LampDef& L = d.lamps[l];
        V3 p;
        if (!restAt(d, L.n, L.c, &p)) continue;
        if (L.kind == LAMP_SIGNAL && len(p - tail) < len(p - head)) {
            rear[0] = rear[0] || lampHas(L, E_SIGNAL_L) || lampHas(L, E_HAZARD);
            rear[1] = rear[1] || lampHas(L, E_SIGNAL_R) || lampHas(L, E_HAZARD);
        }
        if (L.kind != LAMP_TAIL || !lampHas(L, E_BRAKE)) continue;
        const int side = lampHas(L, E_SIGNAL_L) ? 0 : lampHas(L, E_SIGNAL_R) ? 1 : -1;
        if (side >= 0) ++(lampHas(L, E_LOWHIGHBEAM) ? withTail : without)[side];
    }
    const bool split[2] = {!rear[0] && withTail[0] && without[0], !rear[1] && withTail[1] && without[1]};
    // Some glowMap sections use the opposite side's signal material (Bolide right tail).
    // Pick the circuit by the mounted lens; leave centre-mounted and shared lamps alone.
    auto circuit = [&](const LampDef& L) -> int {
        V3 p;
        if (L.kind != LAMP_SIGNAL || lampHas(L, E_SIGNAL_L) == lampHas(L, E_SIGNAL_R) ||
            !restAt(d, L.n, L.c, &p) || fabsf(p.x) < 0.1f) return -1;
        return p.x < 0 ? E_SIGNAL_L : E_SIGNAL_R;
    };
    bool rewire = false;
    for (int l = 0; l < d.nLamp; ++l) {
        const int side = circuit(d.lamps[l]);
        if (side >= 0 && !lampHas(d.lamps[l], side)) rewire = true;
    }
    if (!split[0] && !split[1] && !rewire) return true;
    d.lampsOwned = (LampDef*)malloc(sizeof(LampDef) * (size_t)d.nLamp);
    d.lampRole = (uint8_t*)calloc((size_t)d.nLamp, 1);
    if (!d.lampsOwned || !d.lampRole) return false;
    memcpy(d.lampsOwned, d.lamps, sizeof(LampDef) * (size_t)d.nLamp);
    for (int l = 0; l < d.nLamp; ++l) {
        LampDef& L = d.lampsOwned[l];
        const int wired = circuit(L);
        if (wired >= 0)
            for (int k = 0; k < L.nE; ++k)
                if (L.e[k] == E_SIGNAL_L || L.e[k] == E_SIGNAL_R) L.e[k] = (uint8_t)wired;
        if (L.kind != LAMP_TAIL || !lampHas(L, E_BRAKE)) continue;
        const int side = lampHas(L, E_SIGNAL_L) ? 0 : lampHas(L, E_SIGNAL_R) ? 1 : -1;
        if (side < 0 || !split[side]) continue;
        const bool amber = !lampHas(L, E_LOWHIGHBEAM);
        int n = 0;
        for (int k = 0; k < L.nE; ++k) {
            const bool signal = L.e[k] == E_SIGNAL_L || L.e[k] == E_SIGNAL_R || L.e[k] == E_HAZARD;
            if (signal != amber) continue;  // an indicator keeps only its signal, a tail lamp all but it
            L.e[n] = L.e[k];
            L.w[n++] = L.w[k];
        }
        for (int k = n; k < 4; ++k) L.e[k] = 0, L.w[k] = 0;
        L.nE = (uint8_t)n;
        if (amber) {
            L.kind = LAMP_SIGNAL;
            memcpy(L.colour, kAmber, sizeof L.colour);
        }
        d.lampRole[l] = amber ? ROLE_AMBER_TURN : ROLE_TAIL_BRAKE;
    }
    d.lamps = d.lampsOwned;
    return true;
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
    // optional collision triangles after the mesh (cars converted before them have none)
    if (r.n - r.at >= 8 && !memcmp(r.p + r.at, "TRI1", 4)) {
        r.take(4);
        uint32_t nt = 0;
        r.get(&nt);
        if (r.bad || nt > 20000) return fail("bad collision triangles");
        d.tris = (const TriDef*)r.take(sizeof(TriDef) * (size_t)nt);
        if (r.bad) return fail("truncated collision triangles");
        d.nTris = (int)nt;
        for (int i = 0; i < d.nTris; ++i)
            for (int k = 0; k < 3; ++k)
                if (d.tris[i].n[k] >= d.nNodes) return fail("collision triangle node out of range");
    }
    // optional deform groups (DFG1) and sounds (SND1) after them: cars converted before v76 have neither
    if (r.n - r.at >= 16 && !memcmp(r.p + r.at, "DFG1", 4)) {
        r.take(4);
        uint32_t ng = 0, ns = 0, nt = 0;
        r.get(&ng); r.get(&ns); r.get(&nt);
        if (r.bad || ng > 1024 || ns > 4096 || nt > 65535) return fail("bad deform groups");
        d.dg = (const DgGroup*)r.take(sizeof(DgGroup) * (size_t)ng);
        d.dgSwitch = (const DgSwitch*)r.take(sizeof(DgSwitch) * (size_t)ns);
        d.dgTrig = (const DgTrigger*)r.take(sizeof(DgTrigger) * (size_t)nt);
        if (r.bad) return fail("truncated deform groups");
        d.nDg = (int)ng; d.nDgSwitch = (int)ns; d.nDgTrig = (int)nt;
        for (int i = 0; i < d.nDgSwitch; ++i) {
            const DgSwitch& s = d.dgSwitch[i];
            if (s.group >= ng || s.mat >= d.nMat || s.intact < -1 || s.intact >= d.nMat || s.damaged < -1 || s.damaged >= d.nMat)
                return fail("deform group switch out of range");
        }
        for (int i = 0; i < d.nDgTrig; ++i)
            if (d.dgTrig[i].beam >= d.nBeams || d.dgTrig[i].group >= ng || !(d.dgTrig[i].ratio >= 0)) return fail("deform group trigger out of range");
    }
    if (r.n - r.at >= 32 && !memcmp(r.p + r.at, "SND1", 4)) {
        r.take(4);
        uint32_t ns = 0, nb = 0, nset = 0;
        float lim[2];
        r.get(&ns); r.get(&nb); r.get(&nset); r.get(&d.engGainDb); r.get(&d.exhGainDb); r.get(&lim);
        if (r.bad || ns > (uint32_t)kMaxSndSamples || nb > 1024 || nset > (uint32_t)kMaxSndSets) return fail("bad sounds");
        for (uint32_t i = 0; i < ns; ++i) {
            SndSample& s = d.snd[i];
            const uint8_t* nm = r.take(48);
            r.get(&s.rate); r.get(&s.bytes);
            if (r.bad || s.bytes > (64u << 20) || s.rate < 4000 || s.rate > 192000) return fail("bad sound sample");
            memcpy(s.name, nm, 47);
            s.name[47] = 0;
            s.data = r.take(s.bytes);
            r.take((4 - s.bytes % 4) % 4);
        }
        d.bands = (const SndBand*)r.take(sizeof(SndBand) * (size_t)nb);
        for (uint32_t i = 0; i < nset && !r.bad; ++i) {
            SndSet& s = d.sets[i];
            const uint8_t* nm = r.take(16);
            uint32_t n = 0;
            r.get(&s.gain); r.get(&n);
            if (r.bad || n > 256) return fail("bad sound set");
            memcpy(s.name, nm, 15);
            s.name[15] = 0;
            s.n = (int)n;
            s.samples = (const uint16_t*)r.take(2 * (size_t)n);
            r.take((2 * (size_t)n) % 4);
            for (uint32_t k = 0; k < n && s.samples; ++k)
                if (s.samples[k] >= ns) return fail("sound set sample out of range");
        }
        if (r.bad) return fail("truncated sounds");
        d.nSnd = (int)ns; d.nBand = (int)nb; d.nSet = (int)nset;
        for (int i = 0; i < d.nBand; ++i)
            if (d.bands[i].sample >= ns || !(d.bands[i].ref > 0)) return fail("engine band out of range");
        for (int i = 0; i < d.nDg; ++i)
            if (d.dg[i].sound != 0xFF && d.dg[i].sound >= nset) return fail("deform group sound out of range");
    }
    // optional lamps (LMP1, v89) last
    if (r.n - r.at >= 20 && !memcmp(r.p + r.at, "LMP1", 4)) {
        r.take(4);
        uint32_t nl = 0, ng = 0, nt = 0, reserved = 0;
        r.get(&nl); r.get(&ng); r.get(&nt); r.get(&reserved);
        if (r.bad || nl > (uint32_t)kMaxLamps || ng > (uint32_t)kMaxLampGroups || nt > 65535) return fail("bad lamps");
        d.lamps = (const LampDef*)r.take(sizeof(LampDef) * (size_t)nl);
        d.lampGroupName = (const char(*)[32])r.take(32 * (size_t)ng);
        d.lampTrig = (const LampTrig*)r.take(sizeof(LampTrig) * (size_t)nt);
        if (r.bad) return fail("truncated lamps");
        for (uint32_t i = 0; i < nl; ++i) {
            const LampDef& L = d.lamps[i];
            bool ok = L.mat < d.nMat && L.lit >= -1 && L.lit < d.nMat && (L.group == 0xFFFF || L.group < ng) && L.kind <= LAMP_OTHER &&
                      L.nE <= 4 && L.on >= 0 && L.on <= 1 && L.intense >= 0 && L.intense <= 1;
            for (int k = 0; k < L.nE && ok; ++k) ok = L.e[k] < E_COUNT && fabsf(L.w[k]) < 1e6f;
            for (int k = 0; k < 3 && ok; ++k) ok = L.n[k] < d.nNodes && fabsf(L.c[k]) < 1e6f && fabsf(L.dir[k]) < 1e6f;
            if (!ok) return fail("lamp out of range");
        }
        for (uint32_t i = 0; i < nt; ++i)
            if (d.lampTrig[i].beam >= d.nBeams || d.lampTrig[i].group >= ng || !(d.lampTrig[i].ratio >= 0)) return fail("lamp trigger out of range");
        d.lampOf = (int16_t*)malloc(sizeof(int16_t) * (size_t)(d.nMat > 0 ? d.nMat : 1));
        if (!d.lampOf) return fail("out of memory");
        for (int i = 0; i < d.nMat; ++i) d.lampOf[i] = -1;
        for (uint32_t i = 0; i < nl; ++i) d.lampOf[d.lamps[i].mat] = (int16_t)i;
        d.nLamp = (int)nl; d.nLampGroup = (int)ng; d.nLampTrig = (int)nt;
        if (!lampLenses(d) || !lampRoles(d)) return fail("out of memory");
    }
    // v93 sections, each tag + byte size; unknown ones are skipped
    while (r.n - r.at >= 8) {
        const uint8_t* h = r.p + r.at;
        uint32_t size;
        memcpy(&size, h + 4, 4);
        if (size > r.n - r.at - 8) return fail("truncated section");
        r.at += 8;
        const size_t end = r.at + size;
        if (!memcmp(h, "CAM1", 4)) {
            uint32_t nc = 0;
            r.get(&nc);
            if (r.bad || nc > (uint32_t)kMaxCams || 4 + sizeof(CamDef) * (size_t)nc > size) return fail("bad cameras");
            d.cams = (const CamDef*)r.take(sizeof(CamDef) * (size_t)nc);
            if (r.bad) return fail("truncated cameras");
            for (uint32_t i = 0; i < nc; ++i) {
                const CamDef& C = d.cams[i];
                bool ok = C.fov > 1 && C.fov < 170;
                for (int k = 0; k < 3 && ok; ++k) ok = C.n[k] < d.nNodes && fabsf(C.c[k]) < 1e6f;
                if (!ok) return fail("camera out of range");
                if (d.eyeCam < 0 && !strncmp(C.name, "dash", 4)) d.eyeCam = (int)i;
            }
            d.nCam = (int)nc;
        } else if (!memcmp(h, "LOK1", 4)) {
            // LOK1 (v93): version, vertex count, then (v1) reserved or (v2) material and detail texture counts;
            // each render vertex's ambient occlusion byte (padded to 4); v2: each material's detail texture
            // (-1 none) and the detail textures (linear ETC2 RGBA: RG the normal, B the spec map)
            uint32_t ver = 0, nv = 0, nm = 0, nd = 0;
            r.get(&ver); r.get(&nv); r.get(&nm);
            if (ver >= 2) r.get(&nd);
            if (r.bad || (ver >= 2 ? 16 : 12) + (size_t)nv > size) return fail("bad look section");
            if (nv == (uint32_t)d.nVert) {
                d.ao = r.take(nv);
                r.take((4 - nv % 4) % 4);
            }
            if (ver >= 2 && nv == (uint32_t)d.nVert && nm == (uint32_t)d.nMat && nd <= (uint32_t)kMaxDetail) {
                const int32_t* md = (const int32_t*)r.take(4 * (size_t)nm);
                MeshTex* dt = (MeshTex*)calloc(nd ? nd : 1, sizeof(MeshTex));
                if (!dt) return fail("out of memory");
                d.detail = dt;
                for (uint32_t t = 0; t < nd; ++t) {
                    MeshTex& mt = dt[t];
                    uint32_t hd[4];
                    for (int k = 0; k < 4; ++k) r.get(&hd[k]);
                    if (r.bad || hd[0] < 4 || hd[0] > 2048 || hd[1] < 4 || hd[1] > 2048 || hd[2] != kEtc2Rgba || hd[3] < 1 || hd[3] > 14)
                        return fail("bad detail texture");
                    mt.w = (int)hd[0]; mt.h = (int)hd[1]; mt.format = (int)hd[2]; mt.levels = (int)hd[3];
                    for (int l = 0; l < mt.levels; ++l) {
                        uint32_t sz = 0;
                        r.get(&sz);
                        uint32_t lw = (uint32_t)mt.w >> l, lh = (uint32_t)mt.h >> l;
                        lw = lw ? lw : 1; lh = lh ? lh : 1;
                        if (r.bad || sz != ((lw + 3) / 4) * ((lh + 3) / 4) * 16) return fail("bad detail texture level");
                        mt.size[l] = sz;
                        mt.data[l] = r.take(sz);
                        r.take((4 - sz % 4) % 4);
                    }
                }
                if (r.bad || !md) return fail("truncated look section");
                for (uint32_t i = 0; i < nm; ++i)
                    if (md[i] < -1 || md[i] >= (int32_t)nd) return fail("detail texture out of range");
                d.matDetail = md;
                d.nDetail = (int)nd;
            }
            if (r.bad || r.at > end) return fail("truncated look section");
        } else if (!memcmp(h, "DIF1", 4)) {
            // DIF1 (v98): count, then the differentials (DiffDef)
            uint32_t nf = 0;
            r.get(&nf);
            if (r.bad || nf > (uint32_t)kMaxDiffs || 4 + sizeof(DiffDef) * (size_t)nf > size) return fail("bad differentials");
            d.diffs = (const DiffDef*)r.take(sizeof(DiffDef) * (size_t)nf);
            if (r.bad) return fail("truncated differentials");
            for (uint32_t i = 0; i < nf; ++i) {
                const DiffDef& D = d.diffs[i];
                if (D.a >= d.nWheels || D.b >= d.nWheels || D.a == D.b || D.type > 2 || !(D.preload >= 0 && D.preload < 1e5f) ||
                    !(D.lock >= 0 && D.lock < 100))
                    return fail("differential out of range");
            }
            d.nDiffs = (int)nf;
        } else if (!memcmp(h, "PRP1", 4)) {
            // PRP1 (v94): count, the steering wheel's lock, the props; a vertex's slot past the count is a bad file
            uint32_t np = 0;
            float lock = 0;
            r.get(&np);
            r.get(&lock);
            if (r.bad || np > (uint32_t)kMaxProps || 8 + sizeof(PropDef) * (size_t)np > size) return fail("bad props");
            d.props = (const PropDef*)r.take(sizeof(PropDef) * (size_t)np);
            if (r.bad) return fail("truncated props");
            for (uint32_t i = 0; i < np; ++i) {
                const PropDef& P = d.props[i];
                bool ok = P.func < PF_COUNT && P.lo <= P.hi && fabsf(P.deg) < 1e4f;
                for (int k = 0; k < 3 && ok; ++k) ok = P.n[k] < d.nNodes && fabsf(P.pivot[k]) < 1e6f && fabsf(P.axis[k]) <= 1.001f;
                if (!ok) return fail("prop out of range");
            }
            for (int v = 0; v < d.nVert; ++v)
                if (d.verts[v].prop > np) return fail("vertex of a missing prop");
            d.nProps = (int)np;
            d.steerLock = lock > 0 && lock < 3600 ? lock : 450.0f;
        }
        r.at = end;
    }
    return true;
}

// ---- the world as the car sees it -------------------------------------------------------------
// A box of cells (world aligned, `cell` metres, normally the level's voxel size and lattice) that
// the caller fills once a frame around the car: 0 empty, else 1 + the index of what is there in
// the caller's list (for impacts on movable bodies). Outside the box is empty.
// ---- a BeamNG mesh map's surfaces (native/bmap.h, gathered by native/bmap_glue.h) -------------
// Not voxels: the map's triangles near the car, gathered once a frame and binned in cells over the
// car's box, and its terrain through a height query (solid below it). A node stops where its move
// crosses a triangle (either face) or goes under the terrain; a tyre rolls on each triangle's point
// nearest its hub as on a solid cell's. A contact with the map is who kWhoMap: it carves nothing and
// pushes no body, so the map can never be damaged.
const uint16_t kWhoMap = 0xffff;
struct MapTri {
    V3 a, e1, e2, n;              // corner, edges to the other two, unit normal
    float d00, d01, d11, inv;     // for barycentric coordinates
    float lo[3], hi[3];
    int c0[3];                    // its first bin (a triangle in several bins is visited once)
    bool terrain;
};
struct MapSurf {
    const MapTri* tri = nullptr;
    int nTri = 0;
    float org[3] = {0, 0, 0}, cell = 0.5f;
    int dims[3] = {0, 0, 0};
    const int* start = nullptr;   // dims[0] * dims[1] * dims[2] + 1
    const int* list = nullptr;
    float terTop = -1e30f;        // the terrain's highest point in the box: nodes above it skip the query
    const void* ctx = nullptr;    // the terrain: height and unit normal at x, z, false where there is none
    bool (*ground)(const void* ctx, float x, float z, float* y, V3* n) = nullptr;
    inline int bin(V3 p) const {
        int x = (int)floorf((p.x - org[0]) / cell), y = (int)floorf((p.y - org[1]) / cell), z = (int)floorf((p.z - org[2]) / cell);
        if ((unsigned)x >= (unsigned)dims[0] || (unsigned)y >= (unsigned)dims[1] || (unsigned)z >= (unsigned)dims[2]) return -1;
        return x + dims[0] * (y + dims[1] * z);
    }
};
// The storage behind a MapSurf, kept between frames (release() frees it).
struct MapStore {
    MapSurf s;
    MapTri* tri = nullptr;
    int* start = nullptr;
    int* list = nullptr;
    int capTri = 0, capStart = 0, capList = 0;
};
inline void release(MapStore& st) {
    free(st.tri);
    free(st.start);
    free(st.list);
    st = MapStore();
}
template <class T> inline bool grow(T*& p, int& cap, int need) {
    if (need <= cap) return true;
    int c = need + need / 2 + 16;
    T* q = (T*)realloc(p, sizeof(T) * (size_t)c);
    if (!q) return false;
    p = q;
    cap = c;
    return true;
}
const float kMapBin = 0.5f, kMapPad = 0.1f;
// Builds st.s over the box lo..hi from n triangles: get(i, v[9], &terrain). False (st.s empty)
// when memory runs out.
template <class F> inline bool buildMapSurf(MapStore& st, V3 lo, V3 hi, int n, F get) {
    MapSurf& s = st.s;
    s = MapSurf();
    if (n <= 0) return true;
    const float cell = kMapBin;
    s.cell = cell;
    s.org[0] = floorf(lo.x / cell) * cell; s.org[1] = floorf(lo.y / cell) * cell; s.org[2] = floorf(lo.z / cell) * cell;
    s.dims[0] = (int)ceilf((hi.x - s.org[0]) / cell) + 1;
    s.dims[1] = (int)ceilf((hi.y - s.org[1]) / cell) + 1;
    s.dims[2] = (int)ceilf((hi.z - s.org[2]) / cell) + 1;
    for (int k = 0; k < 3; ++k) s.dims[k] = s.dims[k] < 1 ? 1 : (s.dims[k] > 96 ? 96 : s.dims[k]);
    const int cells = s.dims[0] * s.dims[1] * s.dims[2];
    if (!grow(st.tri, st.capTri, n) || !grow(st.start, st.capStart, cells + 1)) { s = MapSurf(); return false; }
    int nt = 0;
    long entries = 0;
    for (int i = 0; i < n; ++i) {
        float v[9];
        bool ter = false;
        get(i, v, &ter);
        MapTri& t = st.tri[nt];
        t.a = v3(v[0], v[1], v[2]);
        t.e1 = v3(v[3], v[4], v[5]) - t.a;
        t.e2 = v3(v[6], v[7], v[8]) - t.a;
        V3 cr = cross(t.e1, t.e2);
        float l = len(cr);
        if (!(l > 1e-9f)) continue;  // degenerate
        t.n = cr * (1.0f / l);
        t.d00 = dot(t.e1, t.e1); t.d01 = dot(t.e1, t.e2); t.d11 = dot(t.e2, t.e2);
        float den = t.d00 * t.d11 - t.d01 * t.d01;
        if (!(den > 1e-12f)) continue;
        t.inv = 1.0f / den;
        t.terrain = ter;
        int c1[3];
        bool in = true;
        for (int k = 0; k < 3; ++k) {
            t.lo[k] = fminf(fminf(v[k], v[3 + k]), v[6 + k]);
            t.hi[k] = fmaxf(fmaxf(v[k], v[3 + k]), v[6 + k]);
            int a = (int)floorf((t.lo[k] - kMapPad - s.org[k]) / cell), b = (int)floorf((t.hi[k] + kMapPad - s.org[k]) / cell);
            if (b < 0 || a >= s.dims[k]) in = false;
            t.c0[k] = a < 0 ? 0 : a;
            c1[k] = b >= s.dims[k] ? s.dims[k] - 1 : b;
        }
        if (!in) continue;
        if (ter) s.terTop = fmaxf(s.terTop, t.hi[1]);
        entries += (long)(c1[0] - t.c0[0] + 1) * (c1[1] - t.c0[1] + 1) * (c1[2] - t.c0[2] + 1);
        ++nt;
    }
    if (entries > (1L << 22) || !grow(st.list, st.capList, (int)entries + 1)) { s = MapSurf(); return false; }
    int* start = st.start;
    memset(start, 0, sizeof(int) * (size_t)(cells + 1));
    auto range = [&](const MapTri& t, int* c1) {
        for (int k = 0; k < 3; ++k) {
            int b = (int)floorf((t.hi[k] + kMapPad - s.org[k]) / cell);
            c1[k] = b >= s.dims[k] ? s.dims[k] - 1 : b;
        }
    };
    int c1[3];
    for (int i = 0; i < nt; ++i) {
        const MapTri& t = st.tri[i];
        range(t, c1);
        for (int z = t.c0[2]; z <= c1[2]; ++z)
            for (int y = t.c0[1]; y <= c1[1]; ++y)
                for (int x = t.c0[0]; x <= c1[0]; ++x) ++start[x + s.dims[0] * (y + s.dims[1] * z) + 1];
    }
    for (int i = 0; i < cells; ++i) start[i + 1] += start[i];
    // fill from the back of each bin's range (start[] ends up as each bin's first entry again)
    for (int i = nt - 1; i >= 0; --i) {
        const MapTri& t = st.tri[i];
        range(t, c1);
        for (int z = t.c0[2]; z <= c1[2]; ++z)
            for (int y = t.c0[1]; y <= c1[1]; ++y)
                for (int x = t.c0[0]; x <= c1[0]; ++x) st.list[--start[x + s.dims[0] * (y + s.dims[1] * z) + 1]] = i;
    }
    // each bin's end was counted down to its first entry: start[b + 1] is now bin b's first
    for (int i = 0; i < cells; ++i) start[i] = start[i + 1];
    start[cells] = (int)entries;
    s.tri = st.tri;
    s.nTri = nt;
    s.start = start;
    s.list = st.list;
    return true;
}

// v2: the point less the triangle's corner a
inline bool inMapTri(const MapTri& t, V3 v2) {
    float d20 = dot(v2, t.e1), d21 = dot(v2, t.e2);
    float v = (t.d11 * d20 - t.d01 * d21) * t.inv, w = (t.d00 * d21 - t.d01 * d20) * t.inv;
    return v >= -1e-4f && w >= -1e-4f && v + w <= 1.0001f;
}

// (p + sh) - a in double, then float: p relative to a car's anchor sh, a in the world.
inline V3 offFrom(V3 p, V3 sh, V3 a) {
    return v3((float)((double)p.x + sh.x - a.x), (float)((double)p.y + sh.y - a.y), (float)((double)p.z + sh.z - a.z));
}

// The point of triangle t nearest p (Ericson, Real-Time Collision Detection 5.1.5).
inline V3 nearestOnMapTri(const MapTri& t, V3 p) {
    V3 a = t.a, ab = t.e1, ac = t.e2, ap = p - a;
    float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    V3 b = a + ab, bp = p - b;
    float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    V3 c = a + ac, cp = p - c;
    float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    float den = 1.0f / (va + vb + vc);
    return a + ab * (vb * den) + ac * (vc * den);
}

// nearestOnMapTri(t, p + sh) - (p + sh), in double (p relative to a car's anchor sh): a wheel's depth is
// this vector's length, and in float a kilometre-wide triangle (Grid Map's ground plane) or a map far
// from the origin put up to millimetres of rounding on it.
inline V3 nearestOffsetMapTri(const MapTri& t, V3 p, V3 sh) {
    struct D3 { double x, y, z; };
    auto sub = [](D3 u, D3 v) { return D3{u.x - v.x, u.y - v.y, u.z - v.z}; };
    auto dt3 = [](D3 u, D3 v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
    auto at = [](D3 o, D3 u, double s, D3 v, double r) { return D3{o.x + u.x * s + v.x * r, o.y + u.y * s + v.y * r, o.z + u.z * s + v.z * r}; };
    const D3 a{t.a.x, t.a.y, t.a.z}, ab{t.e1.x, t.e1.y, t.e1.z}, ac{t.e2.x, t.e2.y, t.e2.z};
    const D3 pp{(double)p.x + sh.x, (double)p.y + sh.y, (double)p.z + sh.z};
    const D3 b = at(a, ab, 1, ac, 0), c = at(a, ab, 0, ac, 1);
    D3 q;
    D3 ap = sub(pp, a), bp = sub(pp, b), cp = sub(pp, c);
    double d1 = dt3(ab, ap), d2 = dt3(ac, ap), d3 = dt3(ab, bp), d4 = dt3(ac, bp), d5 = dt3(ab, cp), d6 = dt3(ac, cp);
    double vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
    if (d1 <= 0 && d2 <= 0) q = a;
    else if (d3 >= 0 && d4 <= d3) q = b;
    else if (vc <= 0 && d1 >= 0 && d3 <= 0) q = at(a, ab, d1 / (d1 - d3), ac, 0);
    else if (d6 >= 0 && d5 <= d6) q = c;
    else if (vb <= 0 && d2 >= 0 && d6 <= 0) q = at(a, ab, 0, ac, d2 / (d2 - d6));
    else if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) q = at(b, sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6)), ac, 0);
    else {
        double den = 1.0 / (va + vb + vc);
        q = at(a, ab, vb * den, ac, vc * den);
    }
    return v3((float)(q.x - pp.x), (float)(q.y - pp.y), (float)(q.z - pp.z));
}

// A node's move o -> *p against the map: 0 nothing; 1 it hit a face and *p is back on it (n: the
// face's normal on the side it came from); 2 it is under the terrain at both ends (n: up the
// slope, *depth below it): led out by the caller at a bounded speed. o and *p are relative to the
// car's anchor sh; the map is in the world's frame.
inline int mapNode(const MapSurf& m, V3 sh, V3 o, V3* p, V3* n, float* depth) {
    const V3 pw = *p + sh, ow = o + sh;  // float is enough for the terrain's height and the bins
    if (m.ground && pw.y < m.terTop + 0.05f) {
        float h;
        V3 tn;
        if (m.ground(m.ctx, pw.x, pw.z, &h, &tn) && pw.y < h) {
            float ho;
            V3 to;
            bool above = !m.ground(m.ctx, ow.x, ow.z, &ho, &to) || ow.y >= ho - 0.25f;
            *n = tn;
            *depth = (float)(((double)h - ((double)p->y + sh.y)) * tn.y);
            if (!above) return 2;
            *p = *p + tn * (*depth + 1e-4f);
            return 1;
        }
    }
    int b = m.bin(pw);
    if (b < 0 || m.start[b] == m.start[b + 1]) return 0;
    int got = 0;
    const MapTri* last = nullptr;
    for (int pass = 0; pass < 2; ++pass) {  // the push off one face can land behind another (a corner)
        float bestT = 2.0f, side = 1.0f;
        const MapTri* hit = nullptr;
        for (int k = m.start[b]; k < m.start[b + 1]; ++k) {
            const MapTri& t = m.tri[m.list[k]];
            if (t.terrain || &t == last) continue;
            const V3 oa = offFrom(o, sh, t.a), pa = offFrom(*p, sh, t.a);
            float so = dot(oa, t.n), sp = dot(pa, t.n);
            if ((so >= 0) == (sp >= 0)) continue;
            float tt = so / (so - sp);
            if (tt >= bestT || !inMapTri(t, oa + (pa - oa) * tt)) continue;
            bestT = tt;
            hit = &t;
            side = so >= 0 ? 1.0f : -1.0f;
        }
        if (!hit) break;
        V3 ns = hit->n * side;
        *p = *p + ns * (1e-4f - dot(offFrom(*p, sh, hit->a), ns));
        *n = got ? unit(*n + ns) : ns;
        last = hit;
        got = 1;
    }
    return got;
}

// Each map triangle near a tyre (its box: ctr +- ext; ctr relative to the car's anchor sh), once: f(the
// vector from ctr to its nearest point).
template <class F> inline void mapNear(const MapSurf& m, V3 ctr, V3 sh, const float* ext, F f) {
    const float cv[3] = {ctr.x + sh.x, ctr.y + sh.y, ctr.z + sh.z};
    int b0[3], b1[3];
    for (int k = 0; k < 3; ++k) {
        b0[k] = (int)floorf((cv[k] - ext[k] - m.org[k]) / m.cell);
        b1[k] = (int)floorf((cv[k] + ext[k] - m.org[k]) / m.cell);
        if (b0[k] < 0) b0[k] = 0;
        if (b1[k] >= m.dims[k]) b1[k] = m.dims[k] - 1;
        if (b0[k] > b1[k]) return;
    }
    for (int z = b0[2]; z <= b1[2]; ++z)
        for (int y = b0[1]; y <= b1[1]; ++y)
            for (int x = b0[0]; x <= b1[0]; ++x) {
                int b = x + m.dims[0] * (y + m.dims[1] * z);
                for (int k = m.start[b]; k < m.start[b + 1]; ++k) {
                    const MapTri& t = m.tri[m.list[k]];
                    if (x != (t.c0[0] > b0[0] ? t.c0[0] : b0[0]) || y != (t.c0[1] > b0[1] ? t.c0[1] : b0[1]) ||
                        z != (t.c0[2] > b0[2] ? t.c0[2] : b0[2]))
                        continue;
                    if (t.hi[0] < cv[0] - ext[0] || t.lo[0] > cv[0] + ext[0] || t.hi[1] < cv[1] - ext[1] || t.lo[1] > cv[1] + ext[1] ||
                        t.hi[2] < cv[2] - ext[2] || t.lo[2] > cv[2] + ext[2])
                        continue;
                    f(nearestOffsetMapTri(t, ctr, sh));
                }
            }
}

struct World {
    float org[3] = {0, 0, 0};
    float cell = 0.1f;
    int dims[3] = {0, 0, 0};
    const uint16_t* cells = nullptr;
    const MapSurf* map = nullptr;  // a BeamNG mesh map's surfaces near the car, or none
    float friction = 1.0f;     // the ground's friction factor (BeamNG node friction is multiplied by it)
    float wet = 0, puddles = 0;  // v95: the rain on the ground (weather.h wx::grip on the tyres)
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
    // The way out of solid cell ci for a point p inside it: the axis direction to the nearest open
    // cell within 6 cells, up and `toward` (unit) winning near ties; *dist is how far its face is.
    bool exitDir(V3 p, const int* ci, V3 toward, V3* dir, float* dist) const {
        const float pk[3] = {p.x, p.y, p.z}, tw[3] = {toward.x, toward.y, toward.z};
        float best = 1e30f, bd = 0;
        int bk = -1, bs = 0;
        for (int k = 0; k < 3; ++k)
            for (int s = -1; s <= 1; s += 2) {
                int nb[3] = {ci[0], ci[1], ci[2]};
                for (int j = 1; j <= 6; ++j) {
                    nb[k] = ci[k] + s * j;
                    if (at(nb[0], nb[1], nb[2])) continue;
                    float face = org[k] + cell * (float)(s > 0 ? ci[k] + j : ci[k] - j + 1);
                    float dd = s > 0 ? face - pk[k] : pk[k] - face;
                    float score = dd - (k == 1 && s > 0 ? 0.06f : 0.0f) - (tw[k] * (float)s > 0.3f ? 0.04f : 0.0f);
                    if (score < best) { best = score; bk = k; bs = s; bd = dd; }
                    break;
                }
            }
        if (bk < 0) return false;
        *dir = v3(0, 0, 0);
        (&dir->x)[bk] = (float)bs;
        *dist = fmaxf(bd, 0.0f);
        return true;
    }
};

// ---- the running car -------------------------------------------------------------------------
// carIn: how fast the car as a whole (its mean velocity this frame) moved into the face.
struct Impact { V3 at, normal; float speed, mass, carIn; uint16_t who; };
const int kMaxImpacts = 32;
const float kMaxRel = 60.0f;  // m/s, a node's speed relative to the car (crashes stay well below)
const float kOutSpeed = 3.0f;  // m/s, the fastest a node inside the level is led out
// The damage setting (the Spawn panel; Car::deformScale): what share of its beamDeform a beam holds once
// it has given (substep). With BeamNG's own values this physics crumples less than BeamNG's (closed) core
// does: its glass thresholds, set for BeamNG, are reached later, and the Covet's front crushed 0.2 m into a
// wall at 50 km/h where a real compact car's crushes about 0.4. Normal is set so that crash crushes it
// about 0.38 m and cracks its windshield; Low keeps BeamNG's values; High is softer still.
const float kDamageLow = 1.0f, kDamageNormal = 0.4f, kDamageHigh = 0.2f;
// v97: below Low, how far out of true a door's latch beam may be bent (its rest length over its length at spawn,
// stretched or squeezed) before it lets go (substep). v98 (the user: doors open "not enough"): 1.25 -> 1.10
// (knocks and 3 m drops bend a latch 1.02 at most, side hits from 30 km/h 1.11 and more)
const float kLatchGive = 1.10f;
// v98: below Low a door's latch also lets go once the body at its opening has been bent out of shape (the rest
// lengths of the body's beams there, DoorWatch::frame, moved kFrameBent in all) and the door is pulled kLatchPull
// off its striker (a latch beam's length over its length at spawn), checked every substep (substep). The pull alone
// could not tell a crash from a drop: the latches are only stretched, never bent, in frontal crashes, and the Civetta
// Bolide's 2.5 cm latch beam stretched further landing a 3 m drop (22 %) than in an 80 km/h wall crash (11 %); the
// opening's bending does (summed, the five cars: 3 m drops 30-66 mm, 15 km/h knocks 49, 50 km/h into a wall 11-252,
// 64 km/h 106-788, 80 km/h 157-2185; the struck door's at 50 km/h side on 189-496)
const float kLatchPull = 1.04f;
const float kFrameBent = 0.15f;   // m
const float kFrameReach = 0.25f;  // m: a body beam is at a door's opening when both its ends were this near a door node at spawn

// What a hit breaks (the radius the caller carves, 0 none). The car itself must be moving into it: a
// crushed node ringing at the speed cap on a parked wreck dug the car through the floor and into
// walls. Never the ground under the car (BeamNG leaves terrain alone).
inline float carveRadius(const Impact& ip) {
    if (ip.normal.y > 0.6f) return 0.0f;
    float v = fminf(ip.speed, ip.carIn + 2.0f);
    return v > 9.0f ? fminf(0.2f + 0.025f * (v - 9.0f), 0.55f) : 0.0f;
}
// The speed a hit pushes a loose body with: the same limit.
inline float pushSpeed(const Impact& ip) { return fmaxf(0.0f, fminf(ip.speed, ip.carIn + 4.0f)); }

// Car-to-car contact: a node of this car near a collision triangle of another car (stepTogether).
struct Contact { uint16_t node, tri; uint8_t other; int8_t side; };

struct PieceState {
    V3 pos;            // world position of the piece's grid corner (engine shape pose)
    Q q;               // world rotation
    V3 cRest;          // fit centroid at rest (car frame)
    uint8_t* vox;      // current voxels (dims), what the caller uploads when dirty
    int count;         // non-empty voxels
    bool dirty;
};

// v98: what the latch rule below Low watches of each door (doorWatchInit; substep, kFrameBent)
struct DoorWatch {
    uint16_t group = kNoGroup;  // its latch's break group
    uint16_t nLatch = 0, nFrame = 0;
    uint16_t latch[16];         // its latch beams
    uint16_t frame[256];        // the body's beams at its opening (kFrameReach)
    float lastDef = -1, bent = 0;  // Car::deformation when `bent` (their rest lengths' change, summed) was added up
};
const int kMaxDoorWatch = 8;

struct Car {
    const Def* d = nullptr;
    int n = 0;
    float *x = nullptr, *y, *z, *vx, *vy, *vz, *fx, *fy, *fz, *im, *mass;
    float *L0 = nullptr, *Lmin, *Lmax;  // beam rest length now (plastic) and its limits
    float* cS = nullptr;                // beam damping scale (carInit)
    float* L0s = nullptr;               // beam rest length at spawn (BeamNG's hardening is measured from it)
    float *rr = nullptr, *rri = nullptr;  // L0 / L0s as the yield test takes it, and its inverse (restRatio)
    float deformScale = 1.0f;           // every beam's beamDeform times this (the player's damage setting)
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
    float wSide[kMaxWheels] = {};  // v98: each tyre's sideways slip, m/s, eased over about 20 ms (tractionThrottle)
    float wSign[kMaxWheels] = {};  // +1 when spinning up (about n1->n2) rolls the car forward
    bool wContact[kMaxWheels] = {};
    float wPrevPen[kMaxWheels] = {};
    float wPrevRim[kMaxWheels] = {};  // the tyre's side or top against a wall (rim contacts)
    // drivetrain
    int gear = 1;            // index into Def::gears (0 reverse, 1 neutral, 2.. forward)
    bool manual = false;     // the driving HUD's + / - chose the gear (shiftGear): no automatic shifts
    float rpm = 800, shiftT = 0;
    V3 vel = {0, 0, 0};  // mass-weighted mean velocity (updateFrame)
    // inputs (set by the caller every frame)
    float throttle = 0, brake = 0, steer = 0;
    bool handbrake = true;
    float steerState = 0;    // hydro command after its rate limit
    float steerRate = 8;     // that limit, input units a second (stepBegin), applied every substep
    float wheelShown = 0;    // v95: the steering wheel as drawn (PRP1), turned at a driver's pace (stepBegin)
    float lights = 0;        // v98: the light switch (0 off, 1 low or high beam), set by the caller every frame
    float lightsState = 0;   // v98: what the hydros that follow it (HydroDef::input 2) see, moved at their rate (substep)
    float launchEase = 1;    // v98: the touch throttle's share the launch assist lets through (tractionThrottle)
    DoorWatch doorW[kMaxDoorWatch];  // v98: its doors (doorWatchInit)
    int nDoorW = 0;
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
    // contacts with other cars (stepTogether), rebuilt every few substeps
    Contact* cc = nullptr;
    int nCc = 0, capCc = 0;
    int carHits = 0;          // car-to-car contacts pushed apart since the caller last looked
    // visuals
    PieceState* piece = nullptr;
    uint32_t* pointCell = nullptr;      // cell index each point was last put in (per point)
    V3 wPos[kMaxWheels];                // wheel shape poses
    Q wQ[kMaxWheels];
    // car frame
    V3 origin = {0, 0, 0}, fwd = {0, 0, -1}, up = {0, 1, 0}, right = {1, 0, 0};
    // x, y, z are relative to this (whole metres; 0 within kAnchorNear of the world's origin). A float
    // 1.5 km out moves in 0.12 mm steps: a node there could not move slower than about 0.2 m/s at 3400
    // substeps a second, and the stiff beams (a steering rack's 7 MN/m) felt each step as 800 N.
    V3 anchor = {0, 0, 0};
    float speed = 0;          // along fwd, m/s
    int beamsBroken = 0, beamsDeformed = 0;
    // v93: its collision triangles near a BeamNG map's mesh this frame (mapTrisNear), for mapTriContacts
    int32_t* triMap = nullptr;
    float* xo = nullptr;  // v93: each node where the substep began (x, y, z; mapTriContacts), scratch
    int nTriMap = 0;
    int skinTick = 0;     // v93: kept for the copies (carCopy); unused
    int skinPhase = 0;    // v94: substeps since mapTriContacts last ran (c.xo: where the nodes were then)
    int skinEvery = 1;    // v94: the substeps until the next pass (skinEveryFor)
    float bodyR = 0;      // v94: the farthest node from the rest centre of mass + 2 m (bodyBounds)
    int32_t *cand = nullptr, *candAt = nullptr;  // v93: each near triangle's mesh triangles (mapTrisNear)
    V3* candA = nullptr;
    V3* candB = nullptr;                      // v94: each candidate's box (lo, hi), anchored: a substep skips the far ones
    uint8_t* skinHit = nullptr;               // v93: the near triangles pushed in mapTriContacts' last pass
    float structuralLength = 0;   // total spawn length of the load-bearing beams that can yield
    double retainedCrush = 0, peakCrush = 0; // net departure from spawn; cycling a bent beam cannot wear out the engine
    float deformation = 0;    // sum of |plastic change| over beams (m)
    // deform groups (DFG1): which windows have gone, and those that went since the caller last looked
    uint8_t* dgOn = nullptr;
    float* dgRest = nullptr;  // each trigger beam's rest length at spawn
    struct DgEvent { uint16_t group; V3 at, normal; };
    DgEvent dgEvents[8];
    int nDgEvents = 0;
};

// Five percent permanent shortening/stretch across the car is a wreck. Keep the old
// 30 m allowance as a floor for small rigs. Repeated flex at the same dent costs nothing.
inline float health(const Car& c) {
    return fmaxf(0.0f, 100.0f * (1.0f - (float)c.peakCrush / fmaxf(30.0f, 0.05f * c.structuralLength)));
}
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
    free(c.dgOn);
    free(c.dgRest);
    free(c.restPos);
    if (c.piece)
        for (int i = 0; i < c.d->nPieces; ++i) free(c.piece[i].vox);
    free(c.piece);
    free(c.pointCell);
    free(c.cc);
    free(c.triMap);
    free(c.xo);
    free(c.cand);
    free(c.candAt);
    free(c.candA);
    free(c.candB);
    free(c.skinHit);
    c = Car();
}

// A node in the world, and relative to the car's anchor (the solver's own forces use the latter).
inline V3 nodeP(const Car& c, int i) { return v3(c.x[i] + c.anchor.x, c.y[i] + c.anchor.y, c.z[i] + c.anchor.z); }
inline V3 nodeL(const Car& c, int i) { return v3(c.x[i], c.y[i], c.z[i]); }
inline V3 nodeV(const Car& c, int i) { return v3(c.vx[i], c.vy[i], c.vz[i]); }

// Cars within this of the world's origin keep anchor 0; one further out is anchored at its spawn
// and anchored again once it is kAnchorFar from that (rebase).
const float kAnchorNear = 64.0f, kAnchorFar = 128.0f;
inline V3 anchorFor(V3 p) {
    if (fabsf(p.x) < kAnchorNear && fabsf(p.y) < kAnchorNear && fabsf(p.z) < kAnchorNear) return v3(0, 0, 0);
    return v3(floorf(p.x + 0.5f), floorf(p.y + 0.5f), floorf(p.z + 0.5f));
}
// Moves the anchor to the car when it has driven kAnchorFar from it (exact: whole metres off
// coordinates under 2 * kAnchorFar).
inline void rebase(Car& c) {
    if (!c.x) return;
    V3 o = c.origin - c.anchor;
    if (fabsf(o.x) < kAnchorFar && fabsf(o.y) < kAnchorFar && fabsf(o.z) < kAnchorFar) return;
    V3 na = anchorFor(c.origin), dv = na - c.anchor;
    for (int i = 0; i < c.n; ++i) { c.x[i] -= dv.x; c.y[i] -= dv.y; c.z[i] -= dv.z; }
    c.anchor = na;
}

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

// Beam i's rest length against its spawn length, kept whenever L0 moves: the substep's yield test
// reads it rather than dividing (two divisions a beam were a quarter of a step).
inline void restRatio(Car& c, int i) {
    const float r = fmaxf(c.L0s[i] > 1e-6f ? c.L0[i] / c.L0s[i] : 1.0f, 1e-3f);
    c.rr[i] = r;
    c.rri[i] = 1.0f / r;
}

// dst takes src's whole state and keeps its own buffers: both carInit'ed from the same Def, a version 2
// car (no voxel pieces). softbody_glue.h runs a frame's step on such a copy on a worker thread and copies
// the result back. The car-to-car contacts (cc) stay with the copy the step runs on. False: not copied.
inline bool carCopy(Car& dst, const Car& src) {
    if (!src.d || dst.d != src.d || src.d->nPieces || !dst.x || !src.x || dst.nGroups != src.nGroups) return false;
    const Def& d = *src.d;
    const size_t nn = (size_t)d.nNodes, nb = (size_t)d.nBeams;
    memcpy(dst.x, src.x, nn * 11 * sizeof(float));
    memcpy(dst.L0, src.L0, (nb * 7 + 1) * sizeof(float));
    memcpy(dst.broken, src.broken, nb + 1);
    memcpy(dst.bent, src.bent, nb + 1);
    memcpy(dst.hL0, src.hL0, ((size_t)d.nHydros + 1) * sizeof(float));
    memcpy(dst.hBroken, src.hBroken, (size_t)d.nHydros + 1);
    memcpy(dst.tTheta0, src.tTheta0, ((size_t)d.nTors + 1) * sizeof(float));
    memcpy(dst.tBroken, src.tBroken, (size_t)d.nTors + 1);
    memcpy(dst.sBroken, src.sBroken, (size_t)d.nSlides + 1);
    memcpy(dst.groupBroken, src.groupBroken, (size_t)src.nGroups);
    memcpy(dst.dgOn, src.dgOn, (size_t)d.nDg + 1);
    memcpy(dst.dgRest, src.dgRest, ((size_t)d.nDgTrig + 1) * sizeof(float));
    memcpy(dst.restPos, src.restPos, nn * sizeof(V3));
    memcpy(dst.pointCell, src.pointCell, ((size_t)d.nPoints + 1) * sizeof(uint32_t));
    if (dst.triMap && src.triMap) memcpy(dst.triMap, src.triMap, ((size_t)d.nTris + 1) * sizeof(int32_t));
    const Car keep = dst;
    dst = src;  // every field that is not a buffer
    dst.triMap = keep.triMap;
    dst.xo = keep.xo;
    dst.cand = keep.cand; dst.candA = keep.candA; dst.candB = keep.candB; dst.candAt = keep.candAt; dst.skinHit = keep.skinHit;
    if (!dst.cand) dst.nTriMap = 0;
    if (!dst.triMap) dst.nTriMap = 0;
    dst.x = keep.x; dst.y = keep.y; dst.z = keep.z; dst.vx = keep.vx; dst.vy = keep.vy; dst.vz = keep.vz;
    dst.fx = keep.fx; dst.fy = keep.fy; dst.fz = keep.fz; dst.im = keep.im; dst.mass = keep.mass;
    dst.L0 = keep.L0; dst.Lmin = keep.Lmin; dst.Lmax = keep.Lmax; dst.cS = keep.cS; dst.L0s = keep.L0s;
    dst.rr = keep.rr; dst.rri = keep.rri;
    dst.broken = keep.broken; dst.bent = keep.bent; dst.hL0 = keep.hL0; dst.hBroken = keep.hBroken;
    dst.tTheta0 = keep.tTheta0; dst.tBroken = keep.tBroken; dst.sBroken = keep.sBroken; dst.groupBroken = keep.groupBroken;
    dst.restPos = keep.restPos; dst.piece = keep.piece; dst.pointCell = keep.pointCell;
    dst.dgOn = keep.dgOn; dst.dgRest = keep.dgRest;
    dst.cc = keep.cc; dst.nCc = keep.nCc; dst.capCc = keep.capCc;
    return true;
}

// Places the car with its rest shape at world position `at` (its node frame's origin), turned
// `yaw` about +Y. Allocates everything; false on out of memory.
inline void doorWatchInit(Car& c);
inline bool carInit(Car& c, const Def& d, V3 at, float yaw) {
    carFree(c);
    c.d = &d;
    c.n = d.nNodes;
    size_t nn = (size_t)d.nNodes;
    c.x = (float*)calloc(nn * 11, sizeof(float));
    c.L0 = (float*)calloc((size_t)d.nBeams * 7 + 1, sizeof(float));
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
    c.dgOn = (uint8_t*)calloc((size_t)d.nDg + 1, 1);
    c.dgRest = (float*)calloc((size_t)d.nDgTrig + 1, sizeof(float));
    c.restPos = (V3*)calloc(nn, sizeof(V3));
    c.piece = (PieceState*)calloc((size_t)d.nPieces + 1, sizeof(PieceState));
    c.pointCell = (uint32_t*)calloc((size_t)d.nPoints + 1, sizeof(uint32_t));
    c.triMap = (int32_t*)calloc((size_t)d.nTris + 1, sizeof(int32_t));
    c.xo = (float*)calloc(nn * 3 + 1, sizeof(float));
    c.cand = (int32_t*)calloc(kSkinCand + 1, sizeof(int32_t));
    c.candA = (V3*)calloc(kSkinCand + 1, sizeof(V3));
    c.candB = (V3*)calloc(2 * (kSkinCand + 1), sizeof(V3));
    c.candAt = (int32_t*)calloc((size_t)d.nTris + 2, sizeof(int32_t));
    c.skinHit = (uint8_t*)calloc((size_t)d.nTris + 1, 1);
    if (!c.x || !c.L0 || !c.broken || !c.bent || !c.hL0 || !c.hBroken || !c.tTheta0 || !c.tBroken || !c.sBroken || !c.groupBroken || !c.restPos || !c.piece || !c.pointCell || !c.triMap || !c.xo || !c.cand || !c.candA || !c.candB || !c.candAt || !c.skinHit ||
        !c.dgOn || !c.dgRest) {
        carFree(c);
        return false;
    }
    c.y = c.x + nn; c.z = c.y + nn; c.vx = c.z + nn; c.vy = c.vx + nn; c.vz = c.vy + nn;
    c.fx = c.vz + nn; c.fy = c.fx + nn; c.fz = c.fy + nn; c.im = c.fz + nn; c.mass = c.im + nn;
    c.Lmin = c.L0 + d.nBeams;
    c.Lmax = c.Lmin + d.nBeams;
    c.cS = c.Lmax + d.nBeams;
    c.L0s = c.cS + d.nBeams;
    c.rr = c.L0s + d.nBeams;
    c.rri = c.rr + d.nBeams;
    Q q = {0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)};
    c.anchor = anchorFor(at);
    const V3 atL = at - c.anchor;  // exact: whole metres off a float within a factor of two
    for (int i = 0; i < d.nNodes; ++i) {
        V3 r = v3(d.nodes[i].pos[0], d.nodes[i].pos[1], d.nodes[i].pos[2]);
        c.restPos[i] = r;
        V3 p = atL + qrot(q, r);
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
        c.L0s[i] = c.L0[i];
        if (b.k > 0 && b.type != B_BOUNDED && b.deform < 1e29f) c.structuralLength += c.L0s[i];
        restRatio(c, i);
        if (b.k <= 0 && b.type != B_BOUNDED) c.broken[i] = 2;  // springless rows (BeamNG skips them too)
    }
    for (int t = 0; t < d.nDgTrig; ++t) c.dgRest[t] = c.L0[d.dgTrig[t].beam];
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
    {   // v94: how far the car's own nodes reach from its centre of mass at rest (bodyBounds)
        V3 cm = v3(0, 0, 0);
        float ms = 0;
        for (int i = 0; i < d.nNodes; ++i) { cm = cm + c.restPos[i] * c.mass[i]; ms += c.mass[i]; }
        cm = cm * (1.0f / (ms > 0 ? ms : 1.0f));
        float r = 0;
        for (int i = 0; i < d.nNodes; ++i) r = fmaxf(r, len(c.restPos[i] - cm));
        c.bodyR = r + 2.0f;
    }
    updateFrame(c);
    doorWatchInit(c);
    return true;
}

// v98: a door's hinge line, the two nodes its sprung hinge beams (kBeamDoorHinge) turn it about. BeamNG hangs a
// door either from two body nodes (the Covet: d1, d2, d7, d8 to f1rr and f6rr) or by two door nodes, each held
// in a cage of body nodes (the Pessima's front doors, the D-Series' and K-Series': d1 and d7 to six or seven); the
// side with fewer distinct ends holds it (v97 took the two body ends used most, which for a cage ran across the
// floor). Most used first, then the lower node; tools/beam_convert.py door_stops picks the same.
template <class OnDoor, class Skip>
inline void hingeLine(const Def& d, OnDoor onDoor, Skip skip, int axis[2]) {
    int ends[2][32], uses[2][32], nEnds[2] = {0, 0};  // [0] body ends, [1] door ends
    for (int i = 0; i < d.nBeams; ++i) {
        const BeamDef& b = d.beams[i];
        if (!(b.flags & kBeamDoorHinge) || b.k <= 0 || skip(i) || onDoor(b.a) == onDoor(b.b)) continue;
        const int ns[2] = {onDoor(b.a) ? b.b : b.a, onDoor(b.a) ? b.a : b.b};
        for (int s = 0; s < 2; ++s) {
            int k = 0;
            while (k < nEnds[s] && ends[s][k] != ns[s]) ++k;
            if (k == nEnds[s] && nEnds[s] < 32) { ends[s][k] = ns[s]; uses[s][k] = 0; ++nEnds[s]; }
            if (k < nEnds[s]) ++uses[s][k];
        }
    }
    const int s = nEnds[1] >= 2 && nEnds[1] < nEnds[0] ? 1 : 0;
    axis[0] = axis[1] = -1;
    for (int a = 0; a < 2; ++a) {
        int best = -1;
        for (int k = 0; k < nEnds[s]; ++k)
            if (ends[s][k] != axis[0] && (best < 0 || uses[s][k] > uses[s][best] || (uses[s][k] == uses[s][best] && ends[s][k] < ends[s][best]))) best = k;
        axis[a] = best >= 0 ? ends[s][best] : -1;
    }
}

// v98 (the user, of v97's doors: "not enough"): a door whose latch lets go is pushed ajar by its compressed
// seal, then swings on with the car's motion. Its nodes (NodeDef flag 8, joined to the latch's door ends) get
// this spin about its hinge line (hingeLine), outward. Without it a frontal crash, whose pull is along the
// closed door, swung an unlatched Covet door 15 degrees and back to 4.
const float kDoorPop = 1.0f;  // rad/s
inline void doorPop(Car& c, uint16_t g) {
    const Def& d = *c.d;
    int8_t* on = (int8_t*)calloc(d.nNodes, 1);
    if (!on) return;
    for (int i = 0; i < d.nBeams; ++i) {
        const BeamDef& b = d.beams[i];
        if (b.group != g || !(b.flags & kBeamDoorLatch)) continue;
        if (d.nodes[b.a].flags & 8) on[b.a] = 1;
        if (d.nodes[b.b].flags & 8) on[b.b] = 1;
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = 0; i < d.nBeams; ++i) {
            const BeamDef& b = d.beams[i];
            if (on[b.a] == on[b.b] || !(d.nodes[b.a].flags & 8) || !(d.nodes[b.b].flags & 8)) continue;
            on[b.a] = on[b.b] = 1;
            grew = true;
        }
    }
    int ax[2];
    hingeLine(d, [&](int n) { return on[n] != 0; }, [&](int i) { return c.broken[i] != 0; }, ax);
    if (ax[0] >= 0 && ax[1] >= 0) {
        const V3 p0 = v3(c.x[ax[0]], c.y[ax[0]], c.z[ax[0]]);
        V3 k = v3(c.x[ax[1]], c.y[ax[1]], c.z[ax[1]]) - p0;
        const float kl = len(k);
        V3 cm = v3(0, 0, 0), dm = v3(0, 0, 0);
        float ms = 0, dms = 0;
        for (int i = 0; i < d.nNodes; ++i) {
            const V3 p = v3(c.x[i], c.y[i], c.z[i]) * c.mass[i];
            cm = cm + p; ms += c.mass[i];
            if (on[i]) { dm = dm + p; dms += c.mass[i]; }
        }
        if (kl > 0.05f && dms > 0 && ms > 0) {
            k = k * (1.0f / kl);
            V3 out = dm * (1.0f / dms) - cm * (1.0f / ms);
            out = out - k * dot(k, out);
            float s = 0;
            for (int i = 0; i < d.nNodes; ++i)
                if (on[i]) s += dot(cross(k, v3(c.x[i], c.y[i], c.z[i]) - p0), out);
            const float w = s >= 0 ? kDoorPop : -kDoorPop;
            for (int i = 0; i < d.nNodes; ++i) {
                if (!on[i]) continue;
                const V3 v = cross(k, v3(c.x[i], c.y[i], c.z[i]) - p0) * w;
                c.vx[i] += v.x; c.vy[i] += v.y; c.vz[i] += v.z;
            }
        }
    }
    free(on);
}

inline void breakGroup(Car& c, uint16_t g) {
    if (g == kNoGroup || g >= c.nGroups || c.groupBroken[g]) return;
    c.groupBroken[g] = 1;
    const Def& d = *c.d;
    for (int i = 0; i < d.nBeams; ++i)
        if (d.beams[i].group == g && (d.beams[i].flags & kBeamDoorLatch)) { doorPop(c, g); break; }
    for (int i = 0; i < d.nBeams; ++i)
        if (d.beams[i].group == g && !c.broken[i]) { c.broken[i] = 1; ++c.beamsBroken; }
    for (int i = 0; i < d.nHydros; ++i)
        if (d.hydros[i].group == g) c.hBroken[i] = 1;
    for (int i = 0; i < d.nTors; ++i)
        if (d.tors[i].group == g && !c.tBroken[i]) c.tBroken[i] = 1;
}

// v97: the car's door latches (each a break group of kBeamDoorLatch beams); *open: how many have given
inline int doorLatches(const Car& c, int* open = nullptr) {
    uint8_t seen[4096] = {};
    int n = 0, o = 0;
    for (int i = 0; i < c.d->nBeams; ++i) {
        const BeamDef& b = c.d->beams[i];
        if (!(b.flags & kBeamDoorLatch) || b.group >= 4096 || seen[b.group]) continue;
        seen[b.group] = 1;
        ++n;
        o += b.group < c.nGroups && c.groupBroken[b.group] ? 1 : 0;
    }
    if (open) *open = o;
    return n;
}

// v97: the car's doors as the converter marks them: comp[n] the door node n is on (NodeDef flag 8, each door the
// set its beams join; -1 none) and each door's latch group, strap ends (its door end first) and hinge line
// (hingeLine). Returns how many (at most max). For tools, not per frame.
struct DoorDesc { uint16_t latch; int strapDoor, strapBody, axis[2]; };
inline int doorsOf(const Def& d, int* comp, DoorDesc* out, int max) {
    for (int n = 0; n < d.nNodes; ++n) comp[n] = -1;
    int nd = 0;
    for (int s = 0; s < d.nNodes && nd < max; ++s) {
        if (!(d.nodes[s].flags & 8) || comp[s] >= 0) continue;
        comp[s] = nd;
        for (bool grew = true; grew;) {
            grew = false;
            for (int i = 0; i < d.nBeams; ++i) {
                const BeamDef& b = d.beams[i];
                if (!(d.nodes[b.a].flags & 8) || !(d.nodes[b.b].flags & 8) || (comp[b.a] == nd) == (comp[b.b] == nd)) continue;
                if (comp[b.a] < 0) { comp[b.a] = nd; grew = true; }
                if (comp[b.b] < 0) { comp[b.b] = nd; grew = true; }
            }
        }
        DoorDesc& o = out[nd];
        o = DoorDesc{kNoGroup, -1, -1, {-1, -1}};
        for (int i = 0; i < d.nBeams; ++i) {
            const BeamDef& b = d.beams[i];
            if ((comp[b.a] == nd) != (comp[b.b] == nd) && (b.flags & kBeamDoorStop) && comp[b.a] == nd) { o.strapDoor = b.a; o.strapBody = b.b; }
        }
        hingeLine(d, [&](int n) { return comp[n] == nd; }, [](int) { return false; }, o.axis);
        for (int i = 0; i < d.nBeams; ++i) {  // the latch beam its strap was made from
            const BeamDef& b = d.beams[i];
            if ((b.flags & kBeamDoorLatch) && ((b.a == o.strapDoor && b.b == o.strapBody) || (b.b == o.strapDoor && b.a == o.strapBody)))
                o.latch = b.group;
        }
        ++nd;
    }
    return nd;
}

// v98: each door's latch beams and the body's beams at its opening (both ends within kFrameReach of one of its nodes
// at spawn, no door's own), for substep's frame rule (kFrameBent)
inline void doorWatchInit(Car& c) {
    c.nDoorW = 0;
    const Def& d = *c.d;
    if (!d.nNodes || d.nBeams > 65535) return;
    int* comp = (int*)malloc(sizeof(int) * (size_t)d.nNodes);
    if (!comp) return;
    DoorDesc desc[kMaxDoorWatch];
    const int nd = doorsOf(d, comp, desc, kMaxDoorWatch);
    for (int k = 0; k < nd; ++k) {
        if (desc[k].latch == kNoGroup) continue;
        int dn[64], nDn = 0;
        for (int n = 0; n < d.nNodes && nDn < 64; ++n)
            if (comp[n] == k) dn[nDn++] = n;
        auto atDoor = [&](int n) {
            const float* p = d.nodes[n].pos;
            for (int m = 0; m < nDn; ++m) {
                const float* q = d.nodes[dn[m]].pos;
                const float x = p[0] - q[0], y = p[1] - q[1], z = p[2] - q[2];
                if (x * x + y * y + z * z < kFrameReach * kFrameReach) return true;
            }
            return false;
        };
        DoorWatch& w = c.doorW[c.nDoorW];
        w = DoorWatch{};
        w.group = desc[k].latch;
        for (int i = 0; i < d.nBeams; ++i) {
            const BeamDef& b = d.beams[i];
            if ((b.flags & kBeamDoorLatch) && b.group == w.group) {
                if (w.nLatch < 16) w.latch[w.nLatch++] = (uint16_t)i;
                continue;
            }
            if ((d.nodes[b.a].flags & 8) || (d.nodes[b.b].flags & 8) || w.nFrame >= 256) continue;
            if (atDoor(b.a) && atDoor(b.b)) w.frame[w.nFrame++] = (uint16_t)i;
        }
        ++c.nDoorW;
    }
    free(comp);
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

// The clutch's launch rpm at this throttle: the engine is held there while the wheels turn slower.
inline float launchRpm(const Def& d, float throttle) { return d.idleRpm + fabsf(throttle) * (0.35f * (d.maxRpm - d.idleRpm)); }

// The rpm the car's road speed turns the engine at in its gear, the tyres not slipping.
inline float roadRpm(const Def& d, const Car& c) {
    float rsum = 0, ratio = 0;
    int nd = 0;
    for (int i = 0; i < d.nWheels; ++i)
        if (d.wheels[i].powered) { rsum += d.wheels[i].radius; ratio += d.wheels[i].ratio; ++nd; }
    return nd ? fabsf(c.speed) / (rsum / nd) * (ratio / nd) * fabsf(d.gears[c.gear]) * 9.5492966f : c.rpm;
}

// The rpm the engine is heard at (native/softbody_glue.h sounds()): the physics' rpm, but at most the
// road speed's with 20 % wheel spin. From a standstill at full throttle one driven wheel spins (an open
// differential) at the rev limiter until the car reaches its shift speed (the Covet: 3.5 s, 0-50 km/h);
// heard as is, the engine sat at the limiter, never rising (v76). Pulling away in first or reverse it
// is heard as BeamNG's automatic clutch holds it (shiftLogic-manualGearbox.lua: the clutch bites as
// the revs pass a start rpm, an integral term `launchI` rising 0 -> 1 over 2 s lifting where the engine
// settles by 1.55-1.6 times for these cars' clutchLaunchStart/TargetRPM): from launchRpm / 1.55 up to
// launchRpm, the physics' clutch rpm, until the road speed takes over; in higher gears the clutch is in.
inline float heardRpm(const Def& d, const Car& c, float launchI) {
    bool launching = (c.gear == 0 || c.gear == 2) && fabsf(c.throttle) > 0.01f;
    float floor = launching ? launchRpm(d, c.throttle) * (1 + 0.55f * launchI) / 1.55f : d.idleRpm;
    return fminf(c.rpm, fmaxf(floor, roadRpm(d, c) * 1.2f));
}
// BeamNG's launch integral: up by half a second's worth a second on the throttle in first or reverse,
// back to 0 on the throttle in any other gear (and left alone off the throttle).
inline float launchStep(const Car& c, float launchI, float dt) {
    if (fabsf(c.throttle) <= 0.01f) return launchI;
    return c.gear == 0 || c.gear == 2 ? fminf(launchI + 0.5f * dt, 1.0f) : 0.0f;
}

// The car's frame from its ref nodes (or its node cloud), and its speed along it.
inline void updateFrame(Car& c) {
    const Def& d = *c.d;
    V3 o = v3(0, 0, 0), vel = v3(0, 0, 0);
    float msum = 0;
    for (int i = 0; i < c.n; ++i) {
        o = o + nodeL(c, i) * c.mass[i];
        vel = vel + nodeV(c, i) * c.mass[i];
        msum += c.mass[i];
    }
    o = o * (1.0f / msum);
    vel = vel * (1.0f / msum);
    c.origin = o + c.anchor;
    if (d.ref[0] >= 0 && d.ref[1] >= 0 && d.ref[2] >= 0 && d.ref[3] >= 0) {
        V3 r = nodeL(c, d.ref[0]);
        V3 back = unit(nodeL(c, d.ref[1]) - r), left = unit(nodeL(c, d.ref[2]) - r);
        V3 up = unit(cross(back, left));  // back x left = up (engine axes: back +Z, left -X)
        if (dot(up, nodeL(c, d.ref[3]) - r) < 0) up = up * -1.0f;
        c.fwd = back * -1.0f;
        c.up = up;
        c.right = unit(cross(c.fwd, c.up));
    }
    c.speed = dot(vel, c.fwd);
    c.vel = vel;
}

// ---- one substep ------------------------------------------------------------------------------
// ---- the skin against a BeamNG map's mesh (v93) ----------------------------------------------------
// Only nodes meet the world, and they sit 20-50 cm apart, so a pole or a thin prop of a map could slip
// between them through the car's skin. Each collision triangle (TRI1) near the map's mesh triangles (not
// its terrain: the nodes rest on it) also stops (mapTriContacts):
// - its points, kSkinStep apart, where their move crosses a mesh face, as a node does (mapNode);
// - the mesh's edges, points kEdgeStep apart, where it sweeps past them (a sharp corner or a rod).
// A triangle's points are convex mixes of its nodes, so against a flat wall the nodes already hold them:
// this acts at edges, corners and thin things. Each push and velocity change (the speed into the face,
// Coulomb friction along it) is shared by the triangle's three nodes by weight and inverse mass, so the
// point moves exactly so much; hard hits are impacts (kWhoMap) like a node's.
const float kSkinStep = 0.08f;  // m between a triangle's points (a 10 cm pole meets one); smaller triangles: nodes only
const float kEdgeStep = 0.04f;
// v94: the passes sweep from where the nodes were at the last pass (c.xo), as soon as a node of a triangle near the
// map could have moved kSkinTravel since (at 3400 Hz: every substep from 17 km/h, as v93 did always; every 4th at
// 10 km/h), at most every kSkinEveryMax-th substep (a wreck resting on a pole: v93's two passes every substep cost
// it 2-3 times the rest of the physics). A push moves a node at most kSkinMove, and never across the map (mapNode
// stops it on the face it would cross: a node pushed through a prop stayed inside it, held there, and the car went
// on without it).
const float kSkinTravel = 0.004f;
const int kSkinEveryMax = 8;
const float kSkinMove = 0.03f;
// v98: how far inside a triangle a mesh edge may have come across its side since the last pass to be put back
// (mapTriContacts, 3); deeper, it came in some other way (a triangle wrapped round a pole)
const float kSkinEntry = 0.02f;

inline bool& skinOn() { static bool on = true; return on; }        // the tests switch it off to compare
inline long& skinHits() { static long n = 0; return n; }          // points put back (tests)

// Once a frame, from where the car is (its anchor already moved, rebase): its collision triangles near the
// map's mesh, each grown by how far each axis can move in dt (c.triMap), and the mesh triangles near each
// (c.cand from c.candAt[k], their first corner relative to the anchor in c.candA).
inline void mapTrisNear(Car& c, const World& w, float dt) {
    const int was = c.nTriMap;
    c.nTriMap = 0;
    if (!w.map || !w.map->nTri || !c.triMap || !c.cand || !c.d->nTris) return;
    const Def& d = *c.d;
    const MapSurf& m = *w.map;
    const float t = fminf(dt, 0.1f);
    const float pad[3] = {0.05f + t * (fabsf(c.vel.x) + 2.0f), 0.05f + t * (fabsf(c.vel.y) + 2.0f), 0.05f + t * (fabsf(c.vel.z) + 2.0f)};
    int nc = 0;
    for (int k = 0; k < d.nTris && nc < kSkinCand; ++k) {
        const TriDef& T = d.tris[k];
        if (T.group != kNoGroup && T.group < c.nGroups && c.groupBroken[T.group]) continue;
        const V3 a = nodeP(c, T.n[0]), b = nodeP(c, T.n[1]), e = nodeP(c, T.n[2]);
        const float lo[3] = {fminf(fminf(a.x, b.x), e.x) - pad[0], fminf(fminf(a.y, b.y), e.y) - pad[1], fminf(fminf(a.z, b.z), e.z) - pad[2]};
        const float hi[3] = {fmaxf(fmaxf(a.x, b.x), e.x) + pad[0], fmaxf(fmaxf(a.y, b.y), e.y) + pad[1], fmaxf(fmaxf(a.z, b.z), e.z) + pad[2]};
        int b0[3], b1[3];
        bool in = true;
        for (int q = 0; q < 3 && in; ++q) {
            b0[q] = (int)floorf((lo[q] - m.org[q]) / m.cell);
            b1[q] = (int)floorf((hi[q] - m.org[q]) / m.cell);
            if (b1[q] < 0 || b0[q] >= m.dims[q]) in = false;
            if (b0[q] < 0) b0[q] = 0;
            if (b1[q] >= m.dims[q]) b1[q] = m.dims[q] - 1;
        }
        if (!in) continue;
        const int first = nc;
        for (int z = b0[2]; z <= b1[2]; ++z)
            for (int y = b0[1]; y <= b1[1]; ++y)
                for (int x = b0[0]; x <= b1[0]; ++x) {
                    const int bi = x + m.dims[0] * (y + m.dims[1] * z);
                    for (int j = m.start[bi]; j < m.start[bi + 1] && nc < kSkinCand; ++j) {
                        const int ti = m.list[j];
                        const MapTri& mt = m.tri[ti];
                        if (mt.terrain || mt.lo[0] > hi[0] || mt.hi[0] < lo[0] || mt.lo[1] > hi[1] || mt.hi[1] < lo[1] || mt.lo[2] > hi[2] || mt.hi[2] < lo[2])
                            continue;
                        bool dup = false;
                        for (int s = first; s < nc && !dup; ++s) dup = c.cand[s] == ti;
                        if (dup) continue;
                        c.cand[nc] = ti;
                        c.candA[nc] = offFrom(v3(0, 0, 0), c.anchor, mt.a) * -1.0f;
                        c.candB[2 * nc] = offFrom(v3(0, 0, 0), c.anchor, v3(mt.lo[0], mt.lo[1], mt.lo[2])) * -1.0f;
                        c.candB[2 * nc + 1] = offFrom(v3(0, 0, 0), c.anchor, v3(mt.hi[0], mt.hi[1], mt.hi[2])) * -1.0f;
                        ++nc;
                    }
                }
        if (nc > first) {
            c.candAt[c.nTriMap] = first;
            c.triMap[c.nTriMap++] = k;
        }
    }
    c.candAt[c.nTriMap] = nc;
    if (!was && c.nTriMap) c.skinTick = 0;
}

// The pass after a substep's nodes moved (substep; c.xo: where they began it). Triangles with no push in
// the pass are skipped by the second pass (only: set, the first's pushes).
inline void mapTriContacts(Car& c, const MapSurf& m, float fr, const uint8_t* only) {
    const Def& d = *c.d;
    float *X = c.x, *Y = c.y, *Z = c.z, *VX = c.vx, *VY = c.vy, *VZ = c.vz;
    const float* xo = c.xo;
    const int nn = c.n;
    for (int k = 0; k < c.nTriMap; ++k) {
        if (only && !only[k]) continue;
        c.skinHit[k] = 0;
        const TriDef& T = d.tris[c.triMap[k]];
        if (T.group != kNoGroup && T.group < c.nGroups && c.groupBroken[T.group]) continue;
        const int nd[3] = {T.n[0], T.n[1], T.n[2]};
        // v94: a light node shares at most 3x the heaviest's part (a push spread by inverse mass moved a 1 kg node
        // several times the depth, a jolt its stiff beams turned into speed)
        float imin = 1e30f;
        for (int q = 0; q < 3; ++q) if (c.im[nd[q]] > 0) imin = fminf(imin, c.im[nd[q]]);
        const float im[3] = {fminf(c.im[nd[0]], 3 * imin), fminf(c.im[nd[1]], 3 * imin), fminf(c.im[nd[2]], 3 * imin)};
        const float fric = (d.nodes[nd[0]].fric + d.nodes[nd[1]].fric + d.nodes[nd[2]].fric) * (1.0f / 3.0f);
        auto node = [&](int q) { return v3(X[nd[q]], Y[nd[q]], Z[nd[q]]); };
        auto old = [&](int q) { return v3(xo[nd[q]], xo[nn + nd[q]], xo[2 * nn + nd[q]]); };
        // its box over the substep, for the mesh edges
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (int q = 0; q < 3; ++q) {
            const V3 p = node(q), o = old(q);
            const float pa[3] = {p.x, p.y, p.z}, oa[3] = {o.x, o.y, o.z};
            for (int a = 0; a < 3; ++a) {
                lo[a] = fminf(lo[a], fminf(pa[a], oa[a]) - 0.02f);
                hi[a] = fmaxf(hi[a], fmaxf(pa[a], oa[a]) + 0.02f);
            }
        }
        // one contact: the point at weights wt moved by `move` along nrm, its velocity vp, speed into it vin (> 0)
        auto respond = [&](const float* wt, V3 nrm, float move, V3 vp, float vin, V3 at) {
            const float S = wt[0] * wt[0] * im[0] + wt[1] * wt[1] * im[1] + wt[2] * wt[2] * im[2];
            if (!(S > 0)) return;
            V3 dv = v3(0, 0, 0);
            if (vin > 0) {
                if (vin > 4.0f && c.nImpacts < kMaxImpacts) {
                    Impact& ip = c.impacts[c.nImpacts++];
                    ip.at = at + c.anchor; ip.normal = nrm; ip.speed = vin;
                    ip.mass = (c.mass[nd[0]] + c.mass[nd[1]] + c.mass[nd[2]]) * (1.0f / 3.0f);
                    ip.who = kWhoMap;
                    ip.carIn = -dot(c.vel, nrm);
                }
                if (vin > c.maxImpact) c.maxImpact = vin;
                dv = nrm * vin;
                const V3 vt = vp - nrm * dot(vp, nrm);
                const float tl = len(vt), lim = fric * fr * vin;
                if (tl > 1e-6f) dv = dv - vt * (tl > lim ? lim / tl : 1.0f);
            }
            for (int q = 0; q < 3; ++q) {
                const float s = wt[q] * im[q] / S;
                // v94: at most kSkinMove, and stopped on any map face the move would cross
                V3 dp = nrm * (move * s);
                const float dl = len(dp);
                if (dl > kSkinMove) dp = dp * (kSkinMove / dl);
                const V3 o = v3(X[nd[q]], Y[nd[q]], Z[nd[q]]);
                V3 p = o + dp, fn;
                float dep;
                if (dl > 0 && mapNode(m, c.anchor, o, &p, &fn, &dep) == 2) p = o + dp;
                X[nd[q]] = p.x; Y[nd[q]] = p.y; Z[nd[q]] = p.z;
                VX[nd[q]] += dv.x * s; VY[nd[q]] += dv.y * s; VZ[nd[q]] += dv.z * s;
            }
            c.skinHit[k] = 1;
            __atomic_add_fetch(&skinHits(), 1, __ATOMIC_RELAXED);
        };
        auto vel = [&](const float* wt) {
            V3 v = v3(0, 0, 0);
            for (int q = 0; q < 3; ++q) v = v + v3(VX[nd[q]], VY[nd[q]], VZ[nd[q]]) * wt[q];
            return v;
        };
        for (int ci = c.candAt[k]; ci < c.candAt[k + 1]; ++ci) {
            const MapTri& mt = m.tri[c.cand[ci]];
            const V3 bl = c.candB[2 * ci], bh = c.candB[2 * ci + 1];  // v94: only where the boxes meet this substep
            if (bl.x > hi[0] || bh.x < lo[0] || bl.y > hi[1] || bh.y < lo[1] || bl.z > hi[2] || bh.z < lo[2]) continue;
            const V3 A = c.candA[ci];  // its first corner, anchored
            // 1) its points across this face: only if a corner changed sides of the face's plane
            bool pos = false, neg = false;
            for (int q = 0; q < 3; ++q) {
                const float sn = dot(node(q) - A, mt.n), so = dot(old(q) - A, mt.n);
                pos = pos || sn > 0 || so > 0;
                neg = neg || sn < 0 || so < 0;
            }
            if (pos && neg) {
                const V3 P0 = node(0), P1 = node(1), P2 = node(2);
                const float edge = fmaxf(fmaxf(len(P1 - P0), len(P2 - P1)), len(P0 - P2));
                int ns = (int)ceilf(edge / kSkinStep);
                if (ns > 12) ns = 12;
                const float inv = 1.0f / (float)(ns < 1 ? 1 : ns);
                // v94: a point's side of the face, before and now, is its corners' by weight: only a point that
                // can have changed sides is placed and tested exactly (the corners' again after each push)
                float so3[3], sn3[3];
                for (int q = 0; q < 3; ++q) { so3[q] = dot(old(q) - A, mt.n); sn3[q] = dot(node(q) - A, mt.n); }
                const float eps = 1e-5f;
                for (int ia = 0; ns >= 2 && ia <= ns; ++ia)
                    for (int ib = 0; ia + ib <= ns; ++ib) {
                        const int ic = ns - ia - ib;
                        if (ia == ns || ib == ns || ic == ns) continue;  // the corners: the nodes themselves
                        const float wt[3] = {ia * inv, ib * inv, ic * inv};
                        const float lo3 = wt[0] * so3[0] + wt[1] * so3[1] + wt[2] * so3[2], ln3 = wt[0] * sn3[0] + wt[1] * sn3[1] + wt[2] * sn3[2];
                        if ((lo3 > eps && ln3 > eps) || (lo3 < -eps && ln3 < -eps)) continue;
                        V3 pn = v3(0, 0, 0), po = v3(0, 0, 0);
                        for (int q = 0; q < 3; ++q) { pn = pn + node(q) * wt[q]; po = po + old(q) * wt[q]; }
                        const V3 oa = po - A, pa = pn - A;
                        const float so = dot(oa, mt.n), sp = dot(pa, mt.n);
                        if ((so >= 0) == (sp >= 0)) continue;
                        if (!inMapTri(mt, oa + (pa - oa) * (so / (so - sp)))) continue;
                        const V3 nrm = mt.n * (so >= 0 ? 1.0f : -1.0f);
                        const V3 vp = vel(wt);
                        respond(wt, nrm, 1e-4f - dot(pa, nrm), vp, -dot(vp, nrm), pn);
                        for (int q = 0; q < 3; ++q) sn3[q] = dot(node(q) - A, mt.n);
                    }
            }
            // 2) its edges across this triangle: only where one changed sides of the triangle's plane
            const V3 vs[3] = {A, A + mt.e1, A + mt.e2};
            const V3 O0 = old(0), on = cross(old(1) - O0, old(2) - O0);
            const float epsO = 1e-5f * len(on);
            // v94: the triangle as it is now (its corner, sides, unit normal, barycentric terms), again after each push
            V3 P0, e1, e2, n;
            float d00 = 0, d01 = 0, d11 = 0, den = 0;
            bool flat = false;
            auto now = [&]() {
                P0 = node(0);
                e1 = node(1) - P0;
                e2 = node(2) - P0;
                const V3 cr = cross(e1, e2);
                const float cl = len(cr);
                flat = !(cl > 1e-8f);
                n = flat ? v3(0, 0, 0) : cr * (1.0f / cl);
                d00 = dot(e1, e1); d01 = dot(e1, e2); d11 = dot(e2, e2);
                den = d00 * d11 - d01 * d01;
            };
            now();
            for (int e = 0; e < 3 && !flat; ++e) {
                const V3 E = vs[e], D = vs[(e + 1) % 3] - E;
                float t0 = 0, t1 = 1;
                const float Ea[3] = {E.x, E.y, E.z}, Da[3] = {D.x, D.y, D.z};
                for (int a = 0; a < 3 && t0 <= t1; ++a) {
                    if (fabsf(Da[a]) < 1e-9f) {
                        if (Ea[a] < lo[a] || Ea[a] > hi[a]) t1 = -1;
                        continue;
                    }
                    float u0 = (lo[a] - Ea[a]) / Da[a], u1 = (hi[a] - Ea[a]) / Da[a];
                    if (u0 > u1) { const float tmp = u0; u0 = u1; u1 = tmp; }
                    t0 = fmaxf(t0, u0);
                    t1 = fminf(t1, u1);
                }
                if (t0 > t1) continue;
                const V3 E0 = E + D * t0, E1 = E + D * t1;
                float a0 = dot(E0 - P0, n), a1 = dot(E1 - P0, n);
                const float c0 = dot(E0 - O0, on), c1 = dot(E1 - O0, on);
                // v98: 3) a steep edge's point through the triangle's plane come inside it across one of its sides
                // since the last pass (a flat triangle sliding edge first onto a pole's corner, which 1 and 2 cannot see:
                // the Civetta Bolide's hood went 18 cm into a 25 cm pole at 60 km/h, now 3): the triangle is put back
                // at that point, out across that side. Deeper than kSkinEntry it came in some other way: left alone.
                if ((a0 > 0) != (a1 > 0) && (c0 > 0) != (c1 > 0) && den > 1e-12f && fabsf(a0 - a1) > 0.7f * len(E1 - E0)) {
                    const V3 qn = E0 + (E1 - E0) * (a0 / (a0 - a1)), rn = qn - P0;
                    const float n20 = dot(rn, e1), n21 = dot(rn, e2);
                    const float v1 = (d11 * n20 - d01 * n21) / den, v2 = (d00 * n21 - d01 * n20) / den;
                    const V3 f1 = old(1) - O0, f2 = old(2) - O0, ro = E0 + (E1 - E0) * (c0 / (c0 - c1)) - O0;
                    const float g00 = dot(f1, f1), g01 = dot(f1, f2), g11 = dot(f2, f2), gden = g00 * g11 - g01 * g01;
                    if (v1 > 0 && v2 > 0 && v1 + v2 < 1 && gden > 1e-12f) {
                        const float o20 = dot(ro, f1), o21 = dot(ro, f2);
                        const float u1 = (g11 * o20 - g01 * o21) / gden, u2 = (g00 * o21 - g01 * o20) / gden;
                        const float uo[3] = {1.0f - u1 - u2, u1, u2};  // where it was in the old triangle
                        int j = 0;
                        for (int q = 1; q < 3; ++q)
                            if (uo[q] < uo[j]) j = q;
                        const V3 Pa = node((j + 1) % 3);
                        V3 nin = cross(n, node((j + 2) % 3) - Pa);  // in the plane, across the side opposite corner j
                        const float nl = len(nin);
                        if (uo[j] < 0 && nl > 1e-9f) {
                            nin = nin * (1.0f / nl);
                            if (dot(node(j) - Pa, nin) < 0) nin = nin * -1.0f;  // towards corner j: the side goes back past the edge
                            const float depth = dot(qn - Pa, nin);
                            if (depth < kSkinEntry) {
                                const float wt[3] = {1.0f - v1 - v2, v1, v2};
                                const V3 vp = vel(wt);
                                respond(wt, nin, 1e-4f + depth, vp, -dot(vp, nin), qn);
                                now();
                                if (flat) break;
                                a0 = dot(E0 - P0, n);
                                a1 = dot(E1 - P0, n);
                            }
                        }
                    }
                }
                if ((a0 > 0) == (a1 > 0) && (c0 > 0) == (c1 > 0) && (a0 > 0) == (c0 > 0)) continue;  // all on one side
                const int np = 1 + (int)(len(E1 - E0) / kEdgeStep);
                for (int s = 0; s <= np; ++s) {
                    const float f = (float)s / (float)np;
                    // both sides are linear along the edge: only a sample that can have changed sides is tested
                    const float dnL = a0 + (a1 - a0) * f, doL = c0 + (c1 - c0) * f;
                    if ((dnL > 1e-5f && doL > epsO) || (dnL < -1e-5f && doL < -epsO)) continue;
                    const V3 q = E0 + (E1 - E0) * f;
                    const float dn = dot(q - P0, n), dOld = dot(q - O0, on);
                    if ((dOld >= 0) == (dn >= 0)) continue;  // still on its side
                    const V3 r = q - n * dn - P0;
                    const float d20 = dot(r, e1), d21 = dot(r, e2);
                    if (!(den > 1e-12f)) continue;
                    const float w1 = (d11 * d20 - d01 * d21) / den, w2 = (d00 * d21 - d01 * d20) / den, w0 = 1.0f - w1 - w2;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    const float side = dOld >= 0 ? 1.0f : -1.0f;  // where the point was: the triangle goes back behind it
                    const float wt[3] = {w0, w1, w2};
                    const V3 vp = vel(wt);
                    respond(wt, n * -side, 1e-4f - side * dn, vp, dot(vp, n) * side, q);
                    now();
                    if (flat) break;
                    a0 = dot(E0 - P0, n);
                    a1 = dot(E1 - P0, n);
                }
            }
        }
    }
}

// Twice: one point's push can move another (the second pass: the triangles pushed in the first).
inline void skinPass(Car& c, const MapSurf& m, float fr) {
    mapTriContacts(c, m, fr, nullptr);
    mapTriContacts(c, m, fr, c.skinHit);
    c.skinPhase = 0;
}

// v94: the substeps until the next pass: as many as the fastest node of a triangle near the map takes to move
// kSkinTravel (1 to kSkinEveryMax).
inline int skinEveryFor(const Car& c, float h) {
    float v2 = 0;
    for (int k = 0; k < c.nTriMap; ++k) {
        const TriDef& T = c.d->tris[c.triMap[k]];
        for (int q = 0; q < 3; ++q) {
            const int i = T.n[q];
            v2 = fmaxf(v2, c.vx[i] * c.vx[i] + c.vy[i] * c.vy[i] + c.vz[i] * c.vz[i]);
        }
    }
    const float step = sqrtf(v2) * h;
    if (!(step * kSkinEveryMax > kSkinTravel)) return kSkinEveryMax;
    const int e = (int)(kSkinTravel / step);
    return e < 1 ? 1 : e;
}

inline void substep(Car& c, const World& world, float dt) {
    // the voxel grid in the car's anchored frame (exact for a grid near it); the map is asked in the
    // world's, its depths worked out in double (mapNear, mapNode)
    World w = world;
    w.org[0] -= c.anchor.x; w.org[1] -= c.anchor.y; w.org[2] -= c.anchor.z;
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
        float Fs = b.k * ext;  // the spring part decides breaking; with the damper's, yielding
        if (b.type != B_BOUNDED) {
            float af = fabsf(Fs);
            if (af > b.strength) {
                c.broken[i] = 1;
                ++c.beamsBroken;
                breakGroup(c, b.group);
                continue;
            }
            // BeamNG: beamDeform rises as a beam deforms (and falls when it is pushed back the other way);
            // here by how far its rest length has moved from its length at spawn. Hardened past
            // beamStrength, the spring breaks it. deformScale, the player's damage setting: a beam first
            // gives at BeamNG's beamDeform, then holds only that share of it (a crush rail folds on at a
            // lower force than its first buckle), so spawning, parking and driving bend nothing that
            // BeamNG's values would not, and crashes crumple further.
            const float hard = b.deform * (ext < 0 ? c.rri[i] : c.rr[i]);
            const float holdF = hard * c.deformScale;
            const float yieldF = c.bent[i] ? holdF : hard;
            const float Fd = b.c * vd;
            float load = Fs + Fd;  // the damper counts too, so a fast crash yields sooner (Rigs of Rods' rule)
            if ((load < 0) != (Fs < 0)) load = Fs;
            if (fabsf(load) > yieldF) {
                // plastic flow: the rest length moves until spring and damper hold exactly the hold force
                float spring = (ext > 0 ? holdF : -holdF) - Fd;
                spring = ext > 0 ? fmaxf(spring, 0.0f) : fminf(spring, 0.0f);
                float nl = clampf(L - spring / b.k, c.Lmin[i], c.Lmax[i]);
                if (!c.bent[i]) { c.bent[i] = 1; ++c.beamsDeformed; }
                c.retainedCrush += (double)fabsf(nl - c.L0s[i]) - fabsf(c.L0[i] - c.L0s[i]);
                c.peakCrush = fmax(c.peakCrush, c.retainedCrush);
                c.deformation += fabsf(nl - c.L0[i]);
                c.L0[i] = nl;
                restRatio(c, i);
                // v97: a door's latch and hinges break as BeamNG's do, once the beam has given so far that its
                // hardened beamDeform passes beamStrength (the Covet's latch: bent to twice its length), however
                // little of it the damage setting holds. Below Low a latch also lets go once bent kLatchGive out of
                // true: this physics bends the door frames less than BeamNG's, so its latches never got that far
                // (a 50 km/h side hit bent the Covet's 1.5 times, D-Series' 1.3; knocks and 3 m drops 1.02 at most)
                const float bentBy = ext < 0 ? c.rri[i] : c.rr[i];
                if ((b.flags & (kBeamDoorLatch | kBeamDoorHinge)) &&
                    (b.deform * bentBy > b.strength || ((b.flags & kBeamDoorLatch) && c.deformScale < 1.0f && bentBy > kLatchGive))) {
                    c.broken[i] = 1;
                    ++c.beamsBroken;
                    breakGroup(c, b.group);
                    continue;
                }
                // this substep already pushes with what the beam holds now: computed from the old rest
                // length, a crushing beam passed on more than it yields at, the more the faster the crash
                ext = L - nl;
                F = b.k * ext + Fd;
                if (b.type == B_SUPPORT && F > 0) F = 0;
            }
        }
        float fxv = F * dx, fyv = F * dy, fzv = F * dz;
        c.fx[a] += fxv; c.fy[a] += fyv; c.fz[a] += fzv;
        c.fx[e] -= fxv; c.fy[e] -= fyv; c.fz[e] -= fzv;
    }
    // v98: below Low a door whose opening the crash has bent out of shape lets go once it is pulled off its striker
    // (kFrameBent, kLatchPull); the bending is added up again only after something has bent
    if (c.deformScale < 1.0f)
        for (int k = 0; k < c.nDoorW; ++k) {
            DoorWatch& w = c.doorW[k];
            if (w.group >= c.nGroups || c.groupBroken[w.group]) continue;
            if (w.lastDef != c.deformation) {
                w.lastDef = c.deformation;
                float s = 0;
                for (int q = 0; q < w.nFrame; ++q) s += fabsf(c.L0[w.frame[q]] - c.L0s[w.frame[q]]);
                w.bent = s;
            }
            if (w.bent < kFrameBent) continue;
            for (int q = 0; q < w.nLatch; ++q) {
                const int i = w.latch[q];
                const BeamDef& b = d.beams[i];
                const float dx = X[b.b] - X[b.a], dy = Y[b.b] - Y[b.a], dz = Z[b.b] - Z[b.a];
                if (!c.broken[i] && dx * dx + dy * dy + dz * dz > c.L0s[i] * c.L0s[i] * (kLatchPull * kLatchPull)) {
                    breakGroup(c, w.group);
                    break;
                }
            }
        }
    // steering hydros: length ratio 1 -/+ |factor| with the steering input, moved at their rate every
    // substep as hydros.lua does (a frame's change at once is a length step that tears the rack off)
    float smx = c.steerRate * dt;
    c.steerState += clampf(c.steer - c.steerState, -smx, smx);
    bool lightsMoved = false;
    for (int i = 0; i < d.nHydros; ++i) {
        if (c.hBroken[i]) continue;
        const HydroDef& h = d.hydros[i];
        float cmd = h.input ? 0.0f : c.steerState * h.factor;
        if (h.input == 2) {
            // v98: a hydro on the lights (the Bolide's pop-up headlights): its length ratio moved at its rate, as steering's
            if (!lightsMoved) {
                const float r = fmaxf(c.lights > c.lightsState ? h.outRate : h.inRate, 0.0f) / fmaxf(fabsf(h.outLim - 1.0f), 1e-3f) * dt;
                c.lightsState += clampf(c.lights - c.lightsState, -r, r);
                lightsMoved = true;
            }
            cmd = c.lightsState * h.factor;
        }
        float ratio = cmd >= 0 ? 1.0f + cmd * (h.outLim - 1.0f) : 1.0f + cmd * (1.0f - h.inLim);
        float L0 = c.hL0[i] * ratio;
        int a = h.a, e = h.b;
        V3 dv = nodeL(c, e) - nodeL(c, a);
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
        V3 p1 = nodeL(c, t.n[0]), p2 = nodeL(c, t.n[1]), p3 = nodeL(c, t.n[2]), p4 = nodeL(c, t.n[3]);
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
        V3 p = nodeL(c, s.node);
        int segs = s.nRail - 1 + ((s.flags & 1) ? 1 : 0);
        float bestD2 = 1e30f, bt = 0;
        int ba = -1, bb = -1;
        for (int j = 0; j < segs; ++j) {
            int a = s.rail[j], e = s.rail[(j + 1) % s.nRail];
            V3 pa = nodeL(c, a), ab = nodeL(c, e) - pa;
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
        V3 q = nodeL(c, ba) * (1 - bt) + nodeL(c, bb) * bt;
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
        float launch = launchRpm(d, c.throttle);
        c.rpm = fmaxf(rpmWheels, gr != 0 ? launch : d.idleRpm + c.throttle * (d.maxRpm - d.idleRpm));
        c.rpm = fminf(c.rpm, d.maxRpm * 1.05f);
        if (gr != 0 && c.shiftT <= 0) {
            float te = c.throttle > 0 && c.rpm < d.revLimit ? engineTorque(d, c.rpm) * c.throttle : 0.0f;
            if (c.throttle <= 0.01f && rpmWheels > d.idleRpm) te = -d.engBrake * clampf(rpmWheels / d.maxRpm, 0, 1);
            wheelTorque = te * gr * 0.9f / nDriven;
        }
    }
    // v98: limited-slip and locked differentials (DIF1): torque from the faster wheel of the pair to the slower, up to
    // BeamNG's preload + lock coefficient x the torque into the differential, never past what evens them out this
    // substep. Open ones (every car before the Civetta Bolide) are not in the file.
    float diffT[kMaxWheels] = {};
    for (int k = 0; k < d.nDiffs; ++k) {
        const DiffDef& D = d.diffs[k];
        const WheelDef &wa = d.wheels[D.a], &wb = d.wheels[D.b];
        const float Ia = fmaxf(0.5f * wa.mass * wa.radius * wa.radius, 0.05f), Ib = fmaxf(0.5f * wb.mass * wb.radius * wb.radius, 0.05f);
        const float dw = c.wSign[D.a] * c.wOmega[D.a] - c.wSign[D.b] * c.wOmega[D.b];  // a's roll ahead of b's
        const float even = fabsf(dw) * Ia * Ib / ((Ia + Ib) * dt);
        const float into = fabsf(wheelTorque) * (wa.ratio + wb.ratio);
        const float T = fminf(D.type == 2 ? 1e9f : D.preload + D.lock * into, even) * (dw > 0 ? 1.0f : -1.0f);
        diffT[D.a] -= c.wSign[D.a] * T;
        diffT[D.b] += c.wSign[D.b] * T;
    }
    // wheels: tyre against the ground, spin, brakes
    for (int i = 0; i < d.nWheels; ++i) {
        const WheelDef& wd = d.wheels[i];
        int a = wd.n1, e = wd.n2;
        V3 p1 = nodeL(c, a), p2 = nodeL(c, e);
        V3 axis = unit(p2 - p1);
        V3 ctr = (p1 + p2) * 0.5f;
        V3 vc = (nodeV(c, a) + nodeV(c, e)) * 0.5f;
        float I = fmaxf(0.5f * wd.mass * wd.radius * wd.radius, 0.05f);
        // The tyre against the world: every solid cell within its radius, in a slab as wide as the
        // tyre, at its point nearest the hub. The deepest facing up (within 66 degrees of the car's
        // up: the ground, or the edge of a kerb up to about half the tyre's radius) is what it rolls
        // on; the deepest facing another way (a wall beside or ahead of it, the kerb's face) pushes
        // the hub back. A fan of rays round "down" missed edges between its rays and anything ahead:
        // tyres sank into kerbs and walls up to the hub. Rolling on a wall it was pressed into (v74
        // WIP) left the weight on that wheel without grip and a wreck wedged at a wall. A BeamNG mesh
        // map's triangles (w.map) are candidates the same way, at each one's point nearest the hub.
        float best = 0, rim = 0;
        V3 nrm = v3(0, 1, 0), rimN = v3(0, 0, 0);
        if (w.cells || w.map) {
            const float R = wd.radius, hw = fmaxf(0.5f * wd.width, 0.05f);
            const float cv[3] = {ctr.x, ctr.y, ctr.z}, av[3] = {axis.x, axis.y, axis.z};
            float ext[3];
            for (int k = 0; k < 3; ++k) ext[k] = R * sqrtf(fmaxf(0.0f, 1.0f - av[k] * av[k])) + hw * fabsf(av[k]);
            float pen[48];
            V3 dirs[48];
            int nh = 0;
            float upBest = 0;
            V3 upN = v3(0, 1, 0);
            auto candidate = [&](V3 q) {  // q: from the hub to the contact's point nearest it
                float qa = dot(q, axis);
                if (fabsf(qa) > hw) return;
                V3 rad = q - axis * qa;
                float dist = len(rad);
                if (dist >= R || dist < 1e-4f) return;
                V3 n = rad * (-1.0f / dist);  // from the contact to the hub
                if (R - dist > best) { best = R - dist; nrm = n; }
                if (R - dist > upBest && dot(n, c.up) > 0.4f) { upBest = R - dist; upN = n; }
                if (nh < 48) { pen[nh] = R - dist; dirs[nh++] = n; }
            };
            if (w.cells) {
                int c0[3], c1[3];
                for (int k = 0; k < 3; ++k) {
                    c0[k] = (int)floorf((cv[k] - ext[k] - w.org[k]) / w.cell);
                    c1[k] = (int)floorf((cv[k] + ext[k] - w.org[k]) / w.cell);
                }
                for (int z = c0[2]; z <= c1[2]; ++z)
                    for (int y = c0[1]; y <= c1[1]; ++y)
                        for (int x = c0[0]; x <= c1[0]; ++x) {
                            if (!w.at(x, y, z)) continue;
                            float lx = w.org[0] + x * w.cell, ly = w.org[1] + y * w.cell, lz = w.org[2] + z * w.cell;
                            candidate(v3(clampf(cv[0], lx, lx + w.cell) - cv[0], clampf(cv[1], ly, ly + w.cell) - cv[1], clampf(cv[2], lz, lz + w.cell) - cv[2]));
                        }
            }
            if (w.map) mapNear(*w.map, ctr, c.anchor, ext, candidate);
            if (upBest > 0) { best = upBest; nrm = upN; }
            for (int k = 0; k < nh; ++k)
                if (dot(dirs[k], nrm) < 0.85f && pen[k] > rim) { rim = pen[k]; rimN = dirs[k]; }
        }
        if (rim > 0) {
            float rate = clampf((rim - c.wPrevRim[i]) / dt, -6.0f, 6.0f);
            V3 f = rimN * (0.5f * clampf(1.2e5f * rim + 1500.0f * rate, 0.0f, 6.0e4f));
            c.fx[a] += f.x; c.fy[a] += f.y; c.fz[a] += f.z;
            c.fx[e] += f.x; c.fy[e] += f.y; c.fz[e] += f.z;
        }
        c.wPrevRim[i] = rim;
        float torque = (wd.powered ? c.wSign[i] * wheelTorque * wd.ratio : 0.0f) + diffT[i];
        float brakeT = wd.brake * c.brake + (c.handbrake ? fmaxf(wd.park, wd.brake * 0.5f) : 0.0f);
        float Flong = 0;
        c.wContact[i] = best > 0;
        if (best > 0) {
            float kt = 1.9e5f * clampf(wd.psi / 28.0f, 0.4f, 2.0f), ct = 1600.0f;
            // The world can change under a wheel between frames (a carved hole, debris, a wall it was
            // pushed into): a 10 cm jump in one substep must not read as a 300 m/s compression. (Its
            // depth must be exact for this rate: see Car::anchor and nearestOffsetMapTri.)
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
            if (w.wet > 0) mu *= wx::grip(w.wet, w.puddles, ctr.x + c.anchor.x, ctr.z + c.anchor.z, nrm.y, fabsf(c.speed) * 3.6f);
            float Fmax = mu * Fn;
            const float s0 = 0.35f;
            float mag = s < s0 ? Fmax * s / s0 : Fmax * fmaxf(0.75f, 1.0f - 0.08f * (s - s0));
            float Fl = s > 1e-6f ? mag * sl / s : 0.0f;
            float Fa = s > 1e-6f ? mag * sa / s : 0.0f;
            c.wSlip[i] = s;
            c.wSide[i] += (fabsf(sa) - c.wSide[i]) * fminf(1.0f, 50.0f * dt);
            Flong = Fl;
            V3 F = nrm * Fn + f * Fl + l * Fa;
            c.fx[a] += F.x * 0.5f; c.fy[a] += F.y * 0.5f; c.fz[a] += F.z * 0.5f;
            c.fx[e] += F.x * 0.5f; c.fy[e] += F.y * 0.5f; c.fz[e] += F.z * 0.5f;
        } else {
            c.wLoad[i] = 0;
            c.wSlip[i] = 0;
            c.wSide[i] -= c.wSide[i] * fminf(1.0f, 50.0f * dt);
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
    const bool skin = w.map && c.nTriMap && skinOn();
    if (skin && c.skinPhase == 0) {  // where each node was when mapTriContacts last ran (v94: every skinEvery substeps)
        memcpy(c.xo, X, sizeof(float) * (size_t)n);
        memcpy(c.xo + n, Y, sizeof(float) * (size_t)n);
        memcpy(c.xo + 2 * (size_t)n, Z, sizeof(float) * (size_t)n);
        c.skinEvery = skinEveryFor(c, dt);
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
                        ip.at = v3(nx, ny, nz) + c.anchor; ip.normal = nrmv; ip.speed = -vn; ip.mass = c.mass[i]; ip.who = who;
                        ip.carIn = -dot(c.vel, nrmv);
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
            } else if (who) {
                // Inside at both ends of the substep: the world changed round the node (a carved
                // hole's debris, a body pushed into the car) or the push-back above landed it in
                // another solid cell. Led out through the nearest open face at a bounded speed (half
                // a cell in one substep would blow the car up); left alone it sank through floors.
                V3 dir;
                float dist;
                if (w.exitDir(v3(nx, ny, nz), ci, unit(c.origin - v3(nx, ny, nz)), &dir, &dist)) {
                    float want = fminf(0.5f + 15.0f * dist, kOutSpeed);
                    float vd = vxn * dir.x + vyn * dir.y + vzn * dir.z;
                    if (vd < want) { vxn += (want - vd) * dir.x; vyn += (want - vd) * dir.y; vzn += (want - vd) * dir.z; }
                }
            }
        }
        // a BeamNG mesh map: its faces and terrain (mapNode), the same response as a cell's face
        if ((d.nodes[i].flags & 1) && w.map) {
            V3 p = v3(nx, ny, nz), nrmv = v3(0, 1, 0);
            float depth = 0;
            int how = mapNode(*w.map, c.anchor, v3(ox, oy, oz), &p, &nrmv, &depth);
            if (how == 1) {
                nx = p.x; ny = p.y; nz = p.z;
                float vn = vxn * nrmv.x + vyn * nrmv.y + vzn * nrmv.z;
                if (vn < 0) {
                    if (-vn > 4.0f && c.nImpacts < kMaxImpacts) {
                        Impact& ip = c.impacts[c.nImpacts++];
                        ip.at = p + c.anchor; ip.normal = nrmv; ip.speed = -vn; ip.mass = c.mass[i]; ip.who = kWhoMap;
                        ip.carIn = -dot(c.vel, nrmv);
                    }
                    if (-vn > c.maxImpact) c.maxImpact = -vn;
                    vxn -= vn * nrmv.x; vyn -= vn * nrmv.y; vzn -= vn * nrmv.z;
                    float tl = sqrtf(vxn * vxn + vyn * vyn + vzn * vzn);
                    float dv = d.nodes[i].fric * fr * -vn;
                    if (tl > 1e-6f) {
                        float k = tl > dv ? (tl - dv) / tl : 0.0f;
                        vxn *= k; vyn *= k; vzn *= k;
                    }
                }
            } else if (how == 2) {  // under the terrain at both ends: led up at a bounded speed
                float want = fminf(0.5f + 15.0f * depth, kOutSpeed);
                float vd = vxn * nrmv.x + vyn * nrmv.y + vzn * nrmv.z;
                if (vd < want) { vxn += (want - vd) * nrmv.x; vyn += (want - vd) * nrmv.y; vzn += (want - vd) * nrmv.z; }
            }
        }
        VX[i] = vxn; VY[i] = vyn; VZ[i] = vzn;
        X[i] = nx; Y[i] = ny; Z[i] = nz;
    }
    if (skin && ++c.skinPhase >= c.skinEvery) skinPass(c, *w.map, fr);
}

// v94: the frame's last substeps' contacts (the next frame rebases the anchor c.xo is relative to)
inline void skinFlush(Car& c, const World& w) {
    if (c.skinPhase && w.map && c.nTriMap && skinOn()) skinPass(c, *w.map, w.friction);
    c.skinPhase = 0;
}

// The frame's controls before its substeps (steering rate, gearbox). False when the car sleeps
// through the frame; *input: someone is driving it.
// v95: the steering wheel as drawn turns at most kWheelTurn degrees a second, a quick driver's hands: the touch
// steering reaches full lock in 0.25 s (softbody_glue.h steerFilter), which spun a Covet's wheel its 540 degrees
// in a quarter of a second. The front wheels still follow the steering as before.
const float kWheelTurn = 720.0f;
inline bool stepBegin(Car& c, float dt, bool* input) {
    const Def& d = *c.d;
    {
        const float mx = kWheelTurn / fmaxf(d.steerLock, 90.0f) * fmaxf(dt, 0.0f);
        c.wheelShown += clampf(c.steerState - c.wheelShown, -mx, mx);
    }
    // the steering hydro's rate (substep moves the command by it). BeamNG's inRate / outRate move the
    // hydro's length ratio (hydros.lua), not the input: a Covet's 1.25/s over its 0.135 extent is full
    // lock in 0.11 s. Applied to the input (v73) it took 0.8 s; how fast the driver turns is the
    // caller's input filter.
    c.steerRate = 8.0f;
    for (int i = 0; i < d.nHydros; ++i) {
        const HydroDef& h = d.hydros[i];
        if (h.input || h.factor == 0) continue;
        float ext = fmaxf(fmaxf(h.outLim - 1.0f, 1.0f - h.inLim), 0.02f);
        float r = c.steer == 0 ? h.centerRate : ((c.steer - c.steerState) * h.factor > 0 ? h.outRate : h.inRate);
        c.steerRate = r / ext;
        break;
    }
    // automatic gearbox: reverse when asked, up and down by road speed (wheel spin is not speed)
    c.shiftT -= dt;
    int top = d.nGears - 1;
    if (c.throttle < -0.01f && c.gear != 0 && c.speed < 1.0f) { c.gear = 0; c.shiftT = 0.3f; }
    if (c.throttle > 0.01f && c.gear < 2 && c.speed > -1.0f) { c.gear = 2; c.shiftT = 0.25f; }
    if (c.gear >= 2 && c.shiftT <= 0 && !c.manual) {
        float rpmRoad = roadRpm(d, c);
        if (rpmRoad > d.maxRpm * 0.88f && c.gear < top) { ++c.gear; c.shiftT = 0.3f; }
        else if (rpmRoad < d.maxRpm * 0.38f && c.gear > 2) { --c.gear; c.shiftT = 0.3f; }
    }
    // sleeping: parked, nobody driving and everything still
    *input = c.throttle != 0 || c.brake > 0 || c.steer != 0 || !c.handbrake || c.lights != c.lightsState;  // v98: pop-ups moving
    return !c.asleep || *input;
}

// v98: the launch assist for the touch GAS (full or nothing): eases the throttle as a driver would when the engine
// would spin the driven wheels far past their grip (BeamNG's Civetta Bolide: 344 Nm on the rear tyres held them at the
// rev limiter and the car spun round at 60 km/h). The throttle the tyres can take (their peak grip, as substep's tyre
// gives it, x radius against the engine's torque through the gear), and a slow correction from their slip. Only the
// input changes; the car is BeamNG's. Called once a frame with the last step's wheels; reverse and coasting pass
// straight through.
const float kLaunchSlip = 1.5f;  // m/s of driven-wheel slip past which the correction eases off (grip peaks at 0.35)
// v98: the driven tyres' sideways slip (Car::wSide) at which the drive left to them is none: substep's tyre gives
// all its grip at 0.35 m/s of slip, sideways and lengthways on one circle, so power on a rear-driven car whose rear
// already slides swung its tail round (the Civetta Bolide in a 60 km/h bend at a third of lock, the assist above
// at 0.45 throttle: spun round; coasting: held)
const float kSideSlipFull = 0.35f;
inline float tractionThrottle(Car& c, float throttle, float dt) {
    if (throttle <= 0 || !c.d || c.gear < 2) { c.launchEase = 1; return throttle; }
    const Def& d = *c.d;
    float slip = 0, grip = 0, need = 0, side = 0;
    int nDriven = 0;
    for (int i = 0; i < d.nWheels; ++i) nDriven += d.wheels[i].powered ? 1 : 0;
    float peak = 0;  // the engine's most torque: within a frame its revs can climb to it from where they are
    for (int k = 0; k < d.nTorque; ++k) peak = fmaxf(peak, d.torque[k][1]);
    const float te = peak * d.gears[c.gear] * 0.9f / (nDriven ? nDriven : 1);
    for (int i = 0; i < d.nWheels; ++i) {
        const WheelDef& wd = d.wheels[i];
        if (!wd.powered || !c.wContact[i]) continue;
        slip = fmaxf(slip, c.wSlip[i]);
        side = fmaxf(side, c.wSide[i]);
        grip += wd.fric * (1.15f - 0.25f * clampf(c.wLoad[i] / 6000.0f, 0, 1)) * c.wLoad[i] * wd.radius;  // substep's mu x load
        need += te * wd.ratio;
    }
    const float cap = need > 0 ? clampf(grip / need, 0.2f, 1.0f) : 1.0f;
    c.launchEase = clampf(c.launchEase + (slip > kLaunchSlip ? -1.0f : 0.5f) * dt, 0.6f, 1.0f);
    const float lat = fminf(side / kSideSlipFull, 1.0f);
    const float circle = sqrtf(1.0f - lat * lat);  // the share of the grip circle the sideways slip leaves for driving
    return throttle * fminf(cap * c.launchEase, circle);
}

// The driving HUD's + / - (a sequential shifter): the gearbox stays manual from then on and goes one
// gear up or down among the forward gears (+ from reverse or neutral selects first).
inline void shiftGear(Car& c, int dir) {
    const Def& d = *c.d;
    int top = d.nGears - 1;
    c.manual = true;
    if (c.gear < 2) {
        if (dir > 0) c.gear = 2;
    } else {
        c.gear = c.gear + dir < 2 ? 2 : c.gear + dir > top ? top : c.gear + dir;
    }
    c.shiftT = 0.3f;
    c.asleep = false;
}

// Back on its wheels where it is, its damage kept (the HUD's recover): every node turned about the
// car's centre so its up is the world's and its heading stays, raised so its lowest node is `clear`
// above where the lowest one was, and stopped. face (v93, optional): the heading to turn it to instead.
inline void upright(Car& c, float clear, const V3* face = nullptr) {
    updateFrame(c);
    V3 f = v3(c.fwd.x, 0, c.fwd.z);
    if (len(f) < 0.2f) f = v3(-c.up.x, 0, -c.up.z);  // nose up or down: its roof says where it faced
    if (len(f) < 0.2f) f = v3(0, 0, -1);
    if (face && len(v3(face->x, 0, face->z)) > 0.2f) f = v3(face->x, 0, face->z);
    f = unit(f);
    V3 u = v3(0, 1, 0), r = unit(cross(f, u));
    V3 F = unit(c.fwd), R = unit(cross(F, c.up)), U = cross(R, F);  // the car's frame, made orthonormal
    V3 o = c.origin - c.anchor;
    float lo0 = 1e30f, lo1 = 1e30f;
    for (int i = 0; i < c.n; ++i) {
        V3 p = nodeL(c, i) - o;
        // in the car's frame now, then out along the upright frame
        float a = dot(p, F), b = dot(p, U), k = dot(p, R);
        V3 q = o + f * a + u * b + r * k;
        lo0 = fminf(lo0, c.y[i]);
        lo1 = fminf(lo1, q.y);
        c.x[i] = q.x; c.y[i] = q.y; c.z[i] = q.z;
        c.vx[i] = c.vy[i] = c.vz[i] = 0;
    }
    float lift = lo0 + clear - lo1;
    for (int i = 0; i < c.n; ++i) c.y[i] += lift;
    c.asleep = false;
    c.stillT = 0;
    updateFrame(c);
}

// Every node moved by d (the recover's move off a wall, v93), stopped.
inline void shift(Car& c, V3 d) {
    for (int i = 0; i < c.n; ++i) {
        c.x[i] += d.x; c.y[i] += d.y; c.z[i] += d.z;
        c.vx[i] = c.vy[i] = c.vz[i] = 0;
    }
    c.asleep = false;
    c.stillT = 0;
    updateFrame(c);
}

// v93: where the repair and recover try to put a car facing f (horizontal unit), as world x, z offsets
// from where it stands: there, up to a metre along or beside it (a kerb under its overhang must not
// refuse it), then rings 2, 3 and 4 m out every 30 degrees, those away from `towards` (what blocked it
// where it stood; zero: not known) and nearer ones first. Fills off[0..max) and returns how many.
inline int placeTries(V3 f, V3 towards, V3* off, int max) {
    const float along[7] = {0, 0.5f, -0.5f, 0, 0, 1.0f, -1.0f}, side[7] = {0, 0, 0, 0.6f, -0.6f, 0, 0};
    int n = 0;
    for (int k = 0; k < 7 && n < max; ++k) off[n++] = v3(f.x * along[k] - f.z * side[k], 0, f.z * along[k] + f.x * side[k]);
    const int ring = n;
    float score[48];
    V3 aw = unit(v3(-towards.x, 0, -towards.z));
    for (int r = 2; r <= 4; ++r)
        for (int a = 0; a < 12 && n < max && n - ring < 48; ++a) {
            float t = (float)a * (6.2831853f / 12.0f);
            V3 u = v3(sinf(t), 0, cosf(t));
            // insertion by score: away from what blocked it, then nearer
            float sc = dot(u, aw) - 0.35f * (float)(r - 2);
            int j = n;
            while (j > ring && score[j - 1 - ring] < sc) { off[j] = off[j - 1]; score[j - ring] = score[j - 1 - ring]; --j; }
            off[j] = u * (float)r;
            score[j - ring] = sc;
            ++n;
        }
    return n;
}

// Substeps of h for dt (at most maxSteps: a slower frame runs in slow motion rather than falling
// apart).
inline int substepsFor(Car& c, float dt, float h) {
    c.acc += dt;
    int steps = (int)(c.acc / h);
    c.timeScale = 1;
    if (steps > c.maxSteps) { c.timeScale = (float)c.maxSteps / (float)steps; steps = c.maxSteps; c.acc = 0; }
    else c.acc -= steps * h;
    return steps;
}

// The throttle the substeps see (a magnitude; reverse is the gear), and back.
inline float throttleIn(Car& c) {
    float throttle = c.throttle;
    c.throttle = fabsf(throttle);
    if (c.gear == 0 && throttle > 0) c.throttle = 0;
    return throttle;
}

// After the substeps: blown up, the car's frame, falling asleep.
inline void stepEnd(Car& c, float dt, bool input) {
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

// Runs the car for dt seconds of game time (substeps at the car's rate). Inputs are read from the car.
inline void step(Car& c, const World& w, float dt) {
    if (!c.d || c.dead || dt <= 0) return;
    dt = fminf(dt, 0.1f);
    bool input;
    if (!stepBegin(c, dt, &input)) return;
    c.asleep = false;
    rebase(c);
    mapTrisNear(c, w, dt);
    float h = 1.0f / c.d->rate;
    int steps = substepsFor(c, dt, h);
    float throttle = throttleIn(c);
    c.skinPhase = 0;
    for (int s = 0; s < steps; ++s) substep(c, w, h);
    skinFlush(c, w);
    c.throttle = throttle;
    stepEnd(c, dt, input);
}

// ---- car against car ----------------------------------------------------------------------------
// BeamNG's vehicle collision: each car's nodes against the other's collision triangles, both ways.
const float kTriThick = 0.05f;  // m: a node this close to a triangle is pushed off it
inline void bounds(const Car& c, V3* lo, V3* hi);
inline void bodyBounds(const Car& c, V3* lo, V3* hi, int* stray);

inline bool triActive(const Car& c, int t) {
    uint16_t g = c.d->tris[t].group;
    return g == kNoGroup || g >= c.nGroups || !c.groupBroken[g];
}

// Broadphase scratch: B's triangles bucketed in cells over the region where the cars overlap.
struct Broad {
    struct Item { int tri, next; };
    int* head = nullptr;
    Item* item = nullptr;
    V3 *tlo = nullptr, *thi = nullptr;
    int capHead = 0, capItem = 0, capTri = 0;
};
inline Broad& broad() { static Broad b; return b; }
template <class T> inline bool growTo(T** p, int* cap, int want) {
    if (want <= *cap) return true;
    int nc = want + want / 2 + 16;
    T* q = (T*)realloc(*p, (size_t)nc * sizeof(T));
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

// A's nodes that may meet B's triangles in the next substeps (within margin), appended to A.cc.
inline void contactsFor(Car& A, V3 alo, V3 ahi, Car& B, int bi, V3 blo, V3 bhi, float margin) {
    V3 m3 = v3(margin, margin, margin);
    V3 lo = v3(fmaxf(alo.x, blo.x), fmaxf(alo.y, blo.y), fmaxf(alo.z, blo.z)) - m3;
    V3 hi = v3(fminf(ahi.x, bhi.x), fminf(ahi.y, bhi.y), fminf(ahi.z, bhi.z)) + m3;
    if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z) return;
    const Def& db = *B.d;
    Broad& br = broad();
    const float l3[3] = {lo.x, lo.y, lo.z}, ext[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    float cs = fmaxf(0.3f, fmaxf(ext[0], fmaxf(ext[1], ext[2])) / 16.0f);
    int dim[3];
    for (int k = 0; k < 3; ++k) dim[k] = (int)clampf(ceilf(ext[k] / cs), 1.0f, 16.0f);
    auto cellOf = [&](float v, int k) { return (int)clampf(floorf((v - l3[k]) / cs), 0.0f, (float)(dim[k] - 1)); };
    int ncell = dim[0] * dim[1] * dim[2];
    if (!growTo(&br.head, &br.capHead, ncell)) return;
    if (db.nTris > br.capTri) {
        V3* a = (V3*)realloc(br.tlo, (size_t)db.nTris * sizeof(V3));
        if (a) br.tlo = a;
        V3* b = a ? (V3*)realloc(br.thi, (size_t)db.nTris * sizeof(V3)) : nullptr;
        if (b) br.thi = b;
        if (!a || !b) return;
        br.capTri = db.nTris;
    }
    for (int i = 0; i < ncell; ++i) br.head[i] = -1;
    int nl = 0;
    for (int t = 0; t < db.nTris; ++t) {
        if (!triActive(B, t)) continue;
        const TriDef& T = db.tris[t];
        V3 p0 = nodeP(B, T.n[0]), p1 = nodeP(B, T.n[1]), p2 = nodeP(B, T.n[2]);
        V3 tl = v3(fminf(p0.x, fminf(p1.x, p2.x)), fminf(p0.y, fminf(p1.y, p2.y)), fminf(p0.z, fminf(p1.z, p2.z))) - m3;
        V3 th = v3(fmaxf(p0.x, fmaxf(p1.x, p2.x)), fmaxf(p0.y, fmaxf(p1.y, p2.y)), fmaxf(p0.z, fmaxf(p1.z, p2.z))) + m3;
        if (th.x < lo.x || tl.x > hi.x || th.y < lo.y || tl.y > hi.y || th.z < lo.z || tl.z > hi.z) continue;
        br.tlo[t] = tl;
        br.thi[t] = th;
        int x0 = cellOf(tl.x, 0), x1 = cellOf(th.x, 0), y0 = cellOf(tl.y, 1), y1 = cellOf(th.y, 1), z0 = cellOf(tl.z, 2), z1 = cellOf(th.z, 2);
        for (int z = z0; z <= z1; ++z)
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    if (!growTo(&br.item, &br.capItem, nl + 1)) return;
                    int cell = x + dim[0] * (y + dim[1] * z);
                    br.item[nl] = Broad::Item{t, br.head[cell]};
                    br.head[cell] = nl++;
                }
    }
    if (!nl) return;
    const Def& da = *A.d;
    for (int p = 0; p < A.n; ++p) {
        if (!(da.nodes[p].flags & 1)) continue;
        V3 P = nodeP(A, p);
        if (P.x < lo.x || P.x > hi.x || P.y < lo.y || P.y > hi.y || P.z < lo.z || P.z > hi.z) continue;
        int cell = cellOf(P.x, 0) + dim[0] * (cellOf(P.y, 1) + dim[1] * cellOf(P.z, 2));
        for (int it = br.head[cell]; it >= 0; it = br.item[it].next) {
            int t = br.item[it].tri;
            V3 tl = br.tlo[t], th = br.thi[t];
            if (P.x < tl.x || P.x > th.x || P.y < tl.y || P.y > th.y || P.z < tl.z || P.z > th.z) continue;
            const TriDef& T = db.tris[t];
            V3 a = nodeP(B, T.n[0]), b = nodeP(B, T.n[1]), c = nodeP(B, T.n[2]);
            V3 nrm = unit(cross(b - a, c - a));
            float dd = dot(P - a, nrm);
            int8_t side = dd >= 0 ? 1 : -1;
            // already touching it: keep the node on B's outside (away from B's middle)
            if (fabsf(dd) < kTriThick) side = dot(nrm, (a + b + c) * (1.0f / 3.0f) - B.origin) >= 0 ? 1 : -1;
            if (A.nCc >= 65535 || !growTo(&A.cc, &A.capCc, A.nCc + 1)) return;
            A.cc[A.nCc++] = Contact{(uint16_t)p, (uint16_t)t, (uint8_t)bi, side};
        }
    }
}

// Every car's candidate contacts with the others, for the next `interval` seconds of substeps.
inline void buildContacts(Car* const* cars, int n, float interval) {
    V3 lo[8], hi[8];
    for (int i = 0; i < n && i < 8; ++i) {
        cars[i]->nCc = 0;
        if (!cars[i]->dead) bounds(*cars[i], &lo[i], &hi[i]);
    }
    for (int a = 0; a < n && a < 8; ++a)
        for (int b = 0; b < n && b < 8; ++b) {
            if (a == b || cars[a]->dead || cars[b]->dead || !cars[b]->d->nTris) continue;
            float vrel = len(cars[a]->vel - cars[b]->vel) + 5.0f;
            contactsFor(*cars[a], lo[a], hi[a], *cars[b], b, lo[b], hi[b], fminf(kTriThick + 0.05f + vrel * interval, 0.5f));
        }
}

inline void addV(Car& c, int i, V3 dv) { c.vx[i] += dv.x; c.vy[i] += dv.y; c.vz[i] += dv.z; }

// After a substep: each node closer than kTriThick to a triangle it is over, on its side, and
// closing, is stopped against it (an impulse shared by the node and the triangle's three nodes by
// their masses and where it touches), with friction along it and a slow push apart.
inline void solveContacts(Car* const* cars, int n) {
    for (int ai = 0; ai < n; ++ai) {
        Car& A = *cars[ai];
        if (A.dead) continue;
        for (int k = 0; k < A.nCc; ++k) {
            const Contact& ct = A.cc[k];
            Car& B = *cars[ct.other];
            if (B.dead || !triActive(B, ct.tri)) continue;
            const TriDef& T = B.d->tris[ct.tri];
            int p = ct.node, i0 = T.n[0], i1 = T.n[1], i2 = T.n[2];
            V3 a = nodeP(B, i0), e1 = nodeP(B, i1) - a, e2 = nodeP(B, i2) - a, q = nodeP(A, p) - a;
            V3 nrm = cross(e1, e2);
            float ln = len(nrm);
            if (ln < 1e-8f) continue;
            nrm = nrm * ((float)ct.side / ln);
            float dist = dot(q, nrm);
            if (dist > kTriThick || dist < -0.12f) continue;  // apart, or through it (left alone)
            float d00 = dot(e1, e1), d01 = dot(e1, e2), d11 = dot(e2, e2), d20 = dot(q, e1), d21 = dot(q, e2);
            float den = d00 * d11 - d01 * d01;
            if (den < 1e-12f) continue;
            float v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den, u = 1.0f - v - w;
            if (u < -0.02f || v < -0.02f || w < -0.02f) continue;
            u = fmaxf(u, 0.0f); v = fmaxf(v, 0.0f); w = fmaxf(w, 0.0f);
            float s = 1.0f / (u + v + w);
            u *= s; v *= s; w *= s;
            float imp = A.im[p], im0 = B.im[i0], im1 = B.im[i1], im2 = B.im[i2];
            float k2 = imp + u * u * im0 + v * v * im1 + w * w * im2;
            if (k2 < 1e-9f) continue;
            V3 vr = nodeV(A, p) - (nodeV(B, i0) * u + nodeV(B, i1) * v + nodeV(B, i2) * w);
            float vn = dot(vr, nrm);
            float bias = fminf((kTriThick - dist) * 20.0f, 0.8f);
            if (vn >= bias) continue;
            float J = (bias - vn) / k2;
            V3 vt = vr - nrm * vn;
            float lt = len(vt);
            V3 jv = nrm * J;
            if (lt > 1e-6f) jv = jv - vt * (fminf(lt / k2, 0.4f * J) / lt);
            addV(A, p, jv * imp);
            addV(B, i0, jv * (-u * im0));
            addV(B, i1, jv * (-v * im1));
            addV(B, i2, jv * (-w * im2));
            ++A.carHits;
        }
    }
}

// Cars that may touch, run together: the same substeps (the highest rate among them), contacts
// rebuilt every 8 and solved after each. worlds[i] is car i's grid. At most 8 cars.
inline void stepTogether(Car* const* cars, const World* const* worlds, int n, float dt) {
    if (n <= 0 || dt <= 0) return;
    if (n > 8) n = 8;
    dt = fminf(dt, 0.1f);
    bool input[8] = {}, live[8] = {}, run = false;
    float rate = 0, thr[8] = {};
    int clock = -1;
    for (int i = 0; i < n; ++i) {
        Car& c = *cars[i];
        if (!c.d || c.dead) continue;
        live[i] = true;
        if (clock < 0) clock = i;
        if (stepBegin(c, dt, &input[i])) run = true;
        rate = fmaxf(rate, c.d->rate);
    }
    if (!run || clock < 0) return;  // all asleep: nothing touches anything
    float h = 1.0f / rate;
    int steps = substepsFor(*cars[clock], dt, h);
    for (int i = 0; i < n; ++i) {
        if (!live[i]) continue;
        Car& c = *cars[i];
        c.asleep = false;  // a parked car another drives into wakes
        rebase(c);
        c.acc = cars[clock]->acc;
        c.timeScale = cars[clock]->timeScale;
        mapTrisNear(c, *worlds[i], dt);
        c.skinPhase = 0;
        thr[i] = throttleIn(c);
    }
    for (int s = 0; s < steps; ++s) {
        for (int i = 0; i < n; ++i)
            if (live[i] && !cars[i]->dead) substep(*cars[i], *worlds[i], h);
        if (s % 8 == 0) buildContacts(cars, n, 8.0f * h);
        solveContacts(cars, n);
    }
    for (int i = 0; i < n; ++i)
        if (live[i] && !cars[i]->dead) skinFlush(*cars[i], *worlds[i]);
    for (int i = 0; i < n; ++i) {
        if (!live[i]) continue;
        cars[i]->throttle = thr[i];
        stepEnd(*cars[i], dt, input[i]);
    }
}

// ---- rays against a car (the player's movement) -----------------------------------------------
// Distance along unit d from o to the car's collision triangles (either side) or its tyres, or -1.
// A ray that starts inside a tyre does not hit it.
inline float rayCar(const Car& c, V3 o, V3 d, float maxd) {
    if (!c.d || c.dead) return -1;
    const Def& df = *c.d;
    V3 e = o + d * maxd;
    V3 slo = v3(fminf(o.x, e.x), fminf(o.y, e.y), fminf(o.z, e.z)), shi = v3(fmaxf(o.x, e.x), fmaxf(o.y, e.y), fmaxf(o.z, e.z));
    float best = maxd;
    for (int t = 0; t < df.nTris; ++t) {
        if (!triActive(c, t)) continue;
        const TriDef& T = df.tris[t];
        V3 a = nodeP(c, T.n[0]), b = nodeP(c, T.n[1]), cc = nodeP(c, T.n[2]);
        if (fmaxf(a.x, fmaxf(b.x, cc.x)) < slo.x || fminf(a.x, fminf(b.x, cc.x)) > shi.x || fmaxf(a.y, fmaxf(b.y, cc.y)) < slo.y ||
            fminf(a.y, fminf(b.y, cc.y)) > shi.y || fmaxf(a.z, fmaxf(b.z, cc.z)) < slo.z || fminf(a.z, fminf(b.z, cc.z)) > shi.z)
            continue;
        V3 e1 = b - a, e2 = cc - a, pv = cross(d, e2);
        float det = dot(e1, pv);
        if (fabsf(det) < 1e-12f) continue;
        float inv = 1.0f / det;
        V3 tv = o - a;
        float u = dot(tv, pv) * inv;
        if (u < 0 || u > 1) continue;
        V3 qv = cross(tv, e1);
        float v = dot(d, qv) * inv;
        if (v < 0 || u + v > 1) continue;
        float hit = dot(e2, qv) * inv;
        if (hit > 0 && hit < best) best = hit;
    }
    for (int i = 0; i < df.nWheels; ++i) {
        const WheelDef& wd = df.wheels[i];
        V3 p1 = nodeP(c, wd.n1), p2 = nodeP(c, wd.n2);
        V3 ax = unit(p2 - p1), w0 = o - (p1 + p2) * 0.5f;
        float R = wd.radius, hw = fmaxf(0.5f * wd.width, 0.05f);
        float oa = dot(w0, ax), da = dot(d, ax);
        V3 wp = w0 - ax * oa, dp = d - ax * da;
        float qa = dot(dp, dp), qb = 2.0f * dot(wp, dp), qc = dot(wp, wp) - R * R;
        if (qc <= 0 && fabsf(oa) <= hw) continue;
        if (qa > 1e-12f) {
            float disc = qb * qb - 4.0f * qa * qc;
            if (disc >= 0) {
                float t = (-qb - sqrtf(disc)) / (2.0f * qa);
                if (t > 0 && t < best && fabsf(oa + t * da) <= hw) best = t;
            }
        }
        if (fabsf(da) > 1e-9f)
            for (int s = -1; s <= 1; s += 2) {
                float t = ((float)s * hw - oa) / da;
                if (t > 0 && t < best) {
                    V3 r = wp + dp * t;
                    if (dot(r, r) <= R * R) best = t;
                }
            }
    }
    return best < maxd ? best : -1;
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
// Once a frame (visuals): a deform group goes when one of its trigger beams has bent past its ratio
// (BeamNG: |L0 / L0 at spawn - 1| > deformationTriggerRatio) or broken. Its event is where that beam
// is, with the pane's outward normal estimated from the car's middle (for the shards).
inline void deformGroups(Car& c) {
    const Def& d = *c.d;
    for (int t = 0; t < d.nDgTrig; ++t) {
        const DgTrigger& tr = d.dgTrig[t];
        if (c.dgOn[tr.group]) continue;
        float r0 = c.dgRest[t];
        bool went = c.broken[tr.beam] == 1 || (r0 > 0 && fabsf(c.L0[tr.beam] - r0) > fmaxf(tr.ratio, 1e-4f) * r0);
        if (!went) continue;
        c.dgOn[tr.group] = 1;
        if (c.nDgEvents < 8) {
            const BeamDef& b = d.beams[tr.beam];
            V3 at = (nodeP(c, b.a) + nodeP(c, b.b)) * 0.5f;
            V3 mid = v3(0, 0, 0);
            int k = 0;
            for (int i = 0; i < c.n; i += 7, ++k) mid = mid + nodeP(c, i);
            mid = mid * (1.0f / (float)(k > 0 ? k : 1));
            c.dgEvents[c.nDgEvents++] = Car::DgEvent{tr.group, at, unit(at - mid)};
        }
    }
}

// The material submeshes of material `mat` are drawn with now (-1: nothing), as their deform group says.
inline int matNow(const Def& d, const Car& c, int mat) {
    for (int i = 0; i < d.nDgSwitch; ++i) {
        const DgSwitch& s = d.dgSwitch[i];
        if (s.mat == mat) return c.dgOn && c.dgOn[s.group] ? s.damaged : s.intact;
    }
    return mat;
}

// ---- lamps (LMP1) ----
// A lamp by BeamNG's glowMap rule from the electrics (Elec): 0 dark, else its emissive strength.
inline float lampLevel(const LampDef& L, const float* el) {
    if (L.kind == LAMP_SIGNAL && !(lampHas(L, E_SIGNAL_L) && el[E_SIGNAL_L]) &&
        !(lampHas(L, E_SIGNAL_R) && el[E_SIGNAL_R]) && !(lampHas(L, E_HAZARD) && el[E_HAZARD])) return 0;
    float s = 0;
    for (int k = 0; k < L.nE; ++k) s += el[L.e[k]] * L.w[k];
    return s <= 0.0001f ? 0.0f : s < 0.5f ? L.on : L.intense;
}
// A car's electrics as BeamNG's electrics.lua makes them. lights: 0 off, 1 low, 2 high beam; signal: 0
// off, 1 left, 2 right, 3 hazard; blink: the lit half of the indicators' period.
inline void electrics(const Car& c, int lights, int signal, bool blink, float* el) {
    for (int i = 0; i < E_COUNT; ++i) el[i] = 0;
    el[E_LOWBEAM] = lights == 1;
    el[E_HIGHBEAM] = lights == 2;
    el[E_LOWHIGHBEAM] = lights > 0;
    el[E_BRAKE] = fminf(fmaxf(c.brake, 0.0f), 1.0f);
    el[E_REVERSE] = el[E_AUTO_R] = c.gear == 0;
    el[E_SIGNAL_L] = blink && (signal == 1 || signal == 3);
    el[E_SIGNAL_R] = blink && (signal == 2 || signal == 3);
    el[E_HAZARD] = blink && signal == 3;
    el[E_PARKINGBRAKE] = c.handbrake;
    el[E_AUTO_P] = c.gear == 1 && c.handbrake;
    el[E_AUTO_N] = c.gear == 1 && !c.handbrake;
    el[E_AUTO_D] = c.gear >= 2;
}
// v94: a dashboard lamp BeamNG lights with the headlights only (the gauges' faces: their backlight) is lit while
// the engine runs as well (the player read the speed off a dark dial by day), at its own strength.
inline bool backlight(const LampDef& L) {
    if (L.kind != LAMP_DASH || !L.nE) return false;
    for (int k = 0; k < L.nE; ++k)
        if (L.e[k] != E_LOWBEAM && L.e[k] != E_HIGHBEAM && L.e[k] != E_LOWHIGHBEAM) return false;
    return true;
}

// ---- props (PRP1, v94) ----
// A prop's electric as BeamNG's electrics.lua has it: the steering wheel's angle (degrees, left positive:
// hydros.lua's -input x steeringWheelLock), the wheels' speed (m/s), the engine's rpm (0 stopped), the pedals
// (0-1), the indicator (1 right, -1 left); fuel and the temperatures as a warm car with a full tank shows them.
// signal: 0 off, 1 left, 2 right, 3 hazard (electrics()).
inline float propElectric(const Def& d, const Car& c, int func, bool engineOn, int signal) {
    switch (func) {
        case PF_STEERING: return -c.wheelShown * d.steerLock;
        case PF_WHEELSPEED: return fabsf(c.speed);
        case PF_RPM: return engineOn ? c.rpm : 0.0f;
        case PF_FUEL: return 0.8f;
        case PF_WATERTEMP: return engineOn ? 90.0f : 20.0f;
        case PF_OILTEMP: return engineOn ? 95.0f : 20.0f;
        case PF_THROTTLE: return fminf(fmaxf(c.throttle, 0.0f), 1.0f);
        case PF_BRAKE: return fminf(fmaxf(c.brake, 0.0f), 1.0f);
        case PF_TURNSIGNAL: return signal == 1 ? -1.0f : signal == 2 ? 1.0f : 0.0f;
        case PF_PARKINGBRAKE: return c.handbrake ? 1.0f : 0.0f;
        default: return 0.0f;
    }
}
inline float propValue(const PropDef& P, float electric) {
    return fminf(fmaxf(electric * P.mult, P.lo), P.hi) + P.offset;
}
// Prop k's pose for its value, in its three nodes' frame coefficients (what the vertex shader moves a vertex's
// coefficients c and normal covector m by): c' = M c + o, m' = N m, N = M^-T. M = F0^-1 R F0 with F0 the frame at
// rest (e1 e2 e3 as columns, as a vertex's) and R the turn about the axis through the pivot. Column-major (GL).
inline bool propPose(const Def& d, const PropDef& P, float value, float* M, float* o, float* N) {
    const float* a = d.nodes[P.n[0]].pos;
    const float* b = d.nodes[P.n[1]].pos;
    const float* e = d.nodes[P.n[2]].pos;
    const V3 e1 = v3(b[0] - a[0], b[1] - a[1], b[2] - a[2]), e2 = v3(e[0] - a[0], e[1] - a[1], e[2] - a[2]);
    const V3 cr = cross(e1, e2);
    const float l = len(cr);
    if (!(l > 1e-9f)) return false;
    const V3 e3 = cr * (1.0f / sqrtf(l));
    const float F[9] = {e1.x, e1.y, e1.z, e2.x, e2.y, e2.z, e3.x, e3.y, e3.z};  // columns
    // F^-1 by its adjugate: rows are the cross products of its columns over the determinant
    const V3 r0 = cross(e2, e3), r1 = cross(e3, e1), r2 = cross(e1, e2);
    const float det = dot(e1, r0);
    if (!(fabsf(det) > 1e-12f)) return false;
    const float id = 1.0f / det;
    const float Fi[9] = {r0.x * id, r1.x * id, r2.x * id, r0.y * id, r1.y * id, r2.y * id, r0.z * id, r1.z * id, r2.z * id};
    // R about the unit axis (Rodrigues), column-major
    const float th = P.deg * value * 0.017453293f, cs = cosf(th), sn = sinf(th), t = 1 - cs;
    const float x = P.axis[0], y = P.axis[1], z = P.axis[2];
    const float R[9] = {t * x * x + cs, t * x * y + sn * z, t * x * z - sn * y,
                        t * x * y - sn * z, t * y * y + cs, t * y * z + sn * x,
                        t * x * z + sn * y, t * y * z - sn * x, t * z * z + cs};
    auto mul = [](const float* A, const float* B, float* C) {  // C = A B, column-major
        for (int col = 0; col < 3; ++col)
            for (int row = 0; row < 3; ++row)
                C[3 * col + row] = A[row] * B[3 * col] + A[3 + row] * B[3 * col + 1] + A[6 + row] * B[3 * col + 2];
    };
    float RF[9];
    mul(R, F, RF);
    mul(Fi, RF, M);
    // o = pivot - M pivot + F^-1 (trans x value)
    const float* p = P.pivot;
    const float tv[3] = {P.trans[0] * value, P.trans[1] * value, P.trans[2] * value};
    for (int row = 0; row < 3; ++row)
        o[row] = p[row] - (M[row] * p[0] + M[3 + row] * p[1] + M[6 + row] * p[2]) + (Fi[row] * tv[0] + Fi[3 + row] * tv[1] + Fi[6 + row] * tv[2]);
    // N = M^-T = F^T R F^-T (R orthonormal): (Fi R^T F)^T... computed as the inverse transpose of M directly
    const V3 m0 = v3(M[0], M[1], M[2]), m1 = v3(M[3], M[4], M[5]), m2 = v3(M[6], M[7], M[8]);
    const V3 c0 = cross(m1, m2), c1 = cross(m2, m0), c2 = cross(m0, m1);
    const float dm = dot(m0, c0);
    if (!(fabsf(dm) > 1e-12f)) return false;
    const float im = 1.0f / dm;  // (M^-1)^T's columns are the cofactor columns over det
    const float Nm[9] = {c0.x * im, c0.y * im, c0.z * im, c1.x * im, c1.y * im, c1.z * im, c2.x * im, c2.y * im, c2.z * im};
    memcpy(N, Nm, sizeof Nm);
    return true;
}
// The lamp groups gone (one byte each, kept once set): a trigger beam broken, or its rest length moved
// from the one it was spawned with by more than its ratio (BeamNG's deformationTriggerRatio).
inline void lampGroups(const Car& c, uint8_t* gone) {
    const Def& d = *c.d;
    for (int t = 0; t < d.nLampTrig; ++t) {
        const LampTrig& tr = d.lampTrig[t];
        if (gone[tr.group]) continue;
        const float l0s = c.L0s[tr.beam];
        if (c.broken[tr.beam] == 1 || (l0s > 0 && fabsf(c.L0[tr.beam] - l0s) > fmaxf(tr.ratio, 1e-4f) * l0s)) {
            gone[tr.group] = 1;
            continue;
        }
        // A bulb can fail when its mount buckles, even if the beam later springs back.
        // Use only the assembly's own active trigger beams; allow ordinary suspension travel.
        if (!c.broken[tr.beam] && l0s > 0) {
            const BeamDef& b = d.beams[tr.beam];
            const float length = len(nodeL(c, b.a) - nodeL(c, b.b));
            if (fabsf(length - l0s) > fmaxf(0.03f, fmaxf(0.12f, tr.ratio) * l0s)) gone[tr.group] = 1;
        }
    }
}
// A lamp's lens where the car is now, and the way it faces (unit).
inline V3 lampAt(const Car& c, const LampDef& L, V3* dir) {
    V3 a = nodeP(c, L.n[0]), e1 = nodeP(c, L.n[1]) - a, e2 = nodeP(c, L.n[2]) - a;
    V3 cr = cross(e1, e2);
    float l = len(cr);
    V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : v3(0, 0, 0);
    if (dir) *dir = unit(e1 * L.dir[0] + e2 * L.dir[1] + e3 * L.dir[2]);
    return a + e1 * L.c[0] + e2 * L.c[1] + e3 * L.c[2];
}
// v93: the driver's eye where the car is now (CAM1's dash camera, bound like a lamp's point). False
// without one (cars converted before v93).
inline bool eyeAt(const Car& c, V3* eye) {
    const Def& d = *c.d;
    if (d.eyeCam < 0) return false;
    const CamDef& C = d.cams[d.eyeCam];
    V3 a = nodeP(c, C.n[0]), e1 = nodeP(c, C.n[1]) - a, e2 = nodeP(c, C.n[2]) - a;
    V3 cr = cross(e1, e2);
    float l = len(cr);
    V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : v3(0, 0, 0);
    *eye = a + e1 * C.c[0] + e2 * C.c[1] + e3 * C.c[2];
    return true;
}
// Lamp l's flare point (v92): the centre of its front glass as the eye sees it, its patches each weighted by
// the area it shows the eye (by area alone when none faces it); without patches the lamp's own point.
// seen: that area (m2; 0 when none faces the eye), for flares shared by lamps of a kind.
inline V3 lensAt(const Car& c, int l, V3 eye, float* seen = nullptr) {
    const Def& d = *c.d;
    const LampDef& L = d.lamps[l];
    const LensPatch* P = d.lens ? d.lens + (size_t)l * kLensPatches : nullptr;
    if (seen) *seen = 0;
    if (!P || !(P[0].area > 0)) return lampAt(c, L, nullptr);
    const V3 a = nodeP(c, L.n[0]), e1 = nodeP(c, L.n[1]) - a, e2 = nodeP(c, L.n[2]) - a, cr = cross(e1, e2);
    const float cl = len(cr);
    const V3 e3 = cl > 1e-9f ? cr * (1.0f / sqrtf(cl)) : v3(0, 0, 0);
    V3 vis = v3(0, 0, 0), all = v3(0, 0, 0);
    float ws = 0, wa = 0;
    for (int k = 0; k < kLensPatches && P[k].area > 0; ++k) {
        const V3 q = a + e1 * P[k].c[0] + e2 * P[k].c[1] + e3 * P[k].c[2];
        const V3 n = unit(e1 * P[k].dir[0] + e2 * P[k].dir[1] + e3 * P[k].dir[2]);
        const float w = P[k].area * fmaxf(0.0f, dot(n, unit(eye - q)));
        vis = vis + q * w, ws += w;
        all = all + q * P[k].area, wa += P[k].area;
    }
    if (seen) *seen = ws;
    return ws > 1e-9f ? vis * (1.0f / ws) : all * (1.0f / wa);
}

// Every frame after step(): piece poses, re-voxelized pieces (dirty), wheel poses, deform groups.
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
    deformGroups(c);
}

// The nodes the mesh is bound to (MeshVert), 4 floats each: the car's, then three per wheel - its
// hub centre, centre + axle, centre + spoke, the spoke turned by the wheel's angle (as visuals()).
inline int renderNodeCount(const Def& d) { return d.nNodes + 3 * d.nWheels; }
inline void renderNodes(const Car& c, float* out) {
    const Def& d = *c.d;
    for (int i = 0; i < c.n; ++i) {
        out[4 * i] = c.x[i] + c.anchor.x; out[4 * i + 1] = c.y[i] + c.anchor.y; out[4 * i + 2] = c.z[i] + c.anchor.z; out[4 * i + 3] = 1.0f;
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
    *lo = *lo + c.anchor;
    *hi = *hi + c.anchor;
}

// v94: the box of the nodes still with the car (within bodyR of its centre of mass), *stray the others: a piece
// torn off and left behind (an exhaust at a pole) no longer widens the boxes the map's triangles and the voxel
// grid are gathered in every frame (a 200 m box filled the gather and cost the physics thread tens of ms)
inline void bodyBounds(const Car& c, V3* lo, V3* hi, int* stray = nullptr) {
    const V3 o = c.origin - c.anchor;
    const float r2 = c.bodyR > 0 ? c.bodyR * c.bodyR : 1e30f;
    *lo = v3(1e30f, 1e30f, 1e30f);
    *hi = v3(-1e30f, -1e30f, -1e30f);
    int out = 0;
    for (int i = 0; i < c.n; ++i) {
        const float dx = c.x[i] - o.x, dy = c.y[i] - o.y, dz = c.z[i] - o.z;
        if (dx * dx + dy * dy + dz * dz > r2) { ++out; continue; }
        lo->x = fminf(lo->x, c.x[i]); lo->y = fminf(lo->y, c.y[i]); lo->z = fminf(lo->z, c.z[i]);
        hi->x = fmaxf(hi->x, c.x[i]); hi->y = fmaxf(hi->y, c.y[i]); hi->z = fmaxf(hi->z, c.z[i]);
    }
    if (stray) *stray = out;
    if (lo->x > hi->x) { bounds(c, lo, hi); if (stray) *stray = 0; return; }
    *lo = *lo + c.anchor;
    *hi = *hi + c.anchor;
}

}  // namespace sb
