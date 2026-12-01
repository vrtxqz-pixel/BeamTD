// BeamNG levels as mesh maps (.bmap, written by tools/beam_level.py): the reader and the queries
// the game's collision asks (included by fp_shim.cpp through bmap_glue.h). Engine independent;
// tools/test_bmap.cpp runs it on the desktop under the sanitizers.
//
// The map is BeamNG's own models, terrain, roads and water, drawn as meshes (native/bmap_gl.h),
// never voxels, and static: nothing in it can be damaged. read() checks every count, offset, size
// and index against the file before anything is used; the Map then points into the caller's bytes
// (an mmap of the installed file), which must stay mapped while it is used.
//
// File: "BMAP", u32 version (1), then sections: a 4-byte tag, u32 length, the payload padded to 4
// bytes. Little-endian, as every Android ABI.
//   HDR1  bounds lo[3] hi[3], lowest y, u32 spawns, each pos[3] yaw name[32], u32 default spawn
//   TEX1  u32 count, each w h format levels, then per level u32 size + ETC2 data (padded to 4)
//   MAT1  u32 count, each i32 texture (-1: none), u32 flags, colour rgba, base (G-buffer material:
//         reflectivity, shininess, metallic, emissive)
//   MSH1  u32 count, each u32 vertices, indices, submeshes, centre[3], radius, then the vertices
//         (pos f32x3, normal snorm16x4, uv f32x2: 28 bytes), u32 indices, submeshes (material,
//         first index, index count)
//   SHP1  u32 count, each u32 detail levels, radius about the origin, then (size, mesh) per level,
//         largest size first: BeamNG's detail sizes in pixels (rock_a400 near, rock_a10 far; 0: any
//         size); mesh kNoMesh draws nothing (BeamNG's nulldetail)
//   INS1  u32 count, each u32 shape, u32 flags, 3x4 matrix rows [A | t] (engine = A * local + t),
//         world box lo[3] hi[3]; flags kInstCollide: collides with its shape's SCL1 triangles
//   SCL1  (optional) u32 count, each u32 shape, u32 triangles, triangles * 9 floats (the shape's
//         collision mesh, shape-local): one copy for every instance of a shape used many times (a
//         forest's rocks: Pepper Valley's 700,000 would be about 45 million world triangles)
//   TER1  (optional) u32 n, square, org[3], hmin, hscale, n*n u16 heights [row z][column x]
//         (y = hmin + h * hscale at org + (x, 0, z) * square), pad, n*n u8 materials, pad, u32
//         count, each i32 diffuse, i32 detail, diffuse size, detail size, detail strength, detail
//         distance, average colour rgba
//   COL1  u32 large, large * 9 floats (triangles tested always), u32 small, small * 9 floats,
//         grid org x z, cell, u32 dims x z, (dims x * dims z + 1) u32 list starts, u32 list
//         (triangle indices per x/z cell)
//   NAV1  (optional, v84 on, last before END1) the level's road network for the minimap, as BeamNG's
//         AI map (lua/ge/map.lua) builds it: u32 roads, each u32 nodes (at least 2), f32 drivability
//         (at least 0), nodes * (x, z, radius) f32 in the engine's x and z (radius: half the road's
//         width). BeamNG's Navigation app draws each link between neighbouring nodes
//         min(max(radius, 0), 5) * 3 wide, brown at drivability <= 0.1, olive below 0.9, else light
//         grey, comparing in double (a road of 0.9 is stored as 0.899999976: olive, not grey). Read
//         with the same checks (navSegments() and hasNav() query it); a map without it reads as before.
//   END1
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace bmap {

const uint32_t kVersion = 1;
enum : uint32_t { F_GLASS = 1, F_CUTOUT = 2, F_TWO_SIDED = 8, F_DECAL = 16, F_WATER = 32 };
enum : uint32_t { kInstCollide = 1 };  // instance flags
const uint32_t kNoMesh = 0xffffffffu;
const uint32_t kEtc2Srgb = 0x9275, kEtc2SrgbAlpha = 0x9279;  // GL_COMPRESSED_SRGB8_ETC2, ..._ALPHA8_ETC2_EAC
const uint32_t kEtc2Rgb = 0x9274;  // GL_COMPRESSED_RGB8_ETC2: terrain detail textures, offsets read as stored
const uint8_t kHole = 255;  // a terrain vertex material: no ground in the square it starts

// Limits: well above BeamNG's levels (Grid Map: 42 textures, 186 meshes, 3,461 instances,
// 270,626 collision triangles, 1024 x 1024 terrain), far below what would overflow.
const uint32_t kMaxTex = 4096, kMaxTexSize = 8192, kMaxLevels = 14, kMaxMat = 8192;
const uint32_t kMaxMesh = 65536, kMaxVert = 1u << 24, kMaxIdx = 3u << 24, kMaxSub = 4096;
const uint32_t kMaxShape = 65536, kMaxLod = 16, kMaxInst = 1u << 20, kMaxSpawn = 64;
const uint32_t kMaxTerrain = 8192, kMaxTerMat = 255, kMaxTri = 1u << 24, kMaxCells = 1u << 24;
const uint32_t kMaxNavRoad = 1u << 20, kMaxNavNode = 1u << 24;  // NAV1 (Pepper Valley: 486 roads, ~8,000 nodes)

struct Spawn { float pos[3], yaw; char name[32]; };
struct Tex { uint32_t w, h, format, levels; const uint8_t* data[kMaxLevels]; uint32_t size[kMaxLevels]; };
struct Mat { int32_t tex; uint32_t flags; float colour[4], base[4]; };
struct Vert { float p[3]; int16_t n[4]; float uv[2]; };
struct Sub { uint32_t mat, first, count; };
struct Mesh { uint32_t nVert, nIdx, nSub; float c[3], r; const Vert* v; const uint32_t* idx; const Sub* sub; };
struct Lod { float size; uint32_t mesh; };
struct Shape { uint32_t nLod; float r; const Lod* lod; };
struct Inst { uint32_t shape, flags; float m[12]; float lo[3], hi[3]; };
struct TerMat { int32_t diffuse, detail; float diffuseSize, detailSize, detailStrength, detailDistance, avg[4]; };
struct NavRoad { uint32_t nNode; float drivability; const float* node; };  // node: nNode * (x, z, radius)
static_assert(sizeof(Spawn) == 48 && sizeof(Mat) == 40 && sizeof(Vert) == 28 && sizeof(Sub) == 12, "file layout");
static_assert(sizeof(Lod) == 8 && sizeof(Inst) == 80 && sizeof(TerMat) == 40, "file layout");

struct Terrain {
    uint32_t n = 0;  // 0: no terrain
    float sq = 1, org[3] = {0, 0, 0}, hmin = 0, hscale = 0, hmax = 0;
    const uint16_t* h = nullptr;
    const uint8_t* layer = nullptr;
    uint32_t nMat = 0;
    const TerMat* mat = nullptr;
};
// Triangles (9 floats each) listed per x/z cell: list[start[c] .. start[c+1]) for cell
// c = x + dims[0] * z.
struct Grid2 {
    const float* tri = nullptr;
    float org[2] = {0, 0}, cell = 8;
    uint32_t dims[2] = {1, 1};
    const uint32_t* start = nullptr;
    const uint32_t* list = nullptr;
};
struct Col {
    uint32_t nLarge = 0, nTri = 0;
    const float* large = nullptr;
    const float* tri = nullptr;
    Grid2 small;  // the file's grid of the small triangles
    Grid2 big;    // the large ones (a 9.8 km ground plane) in coarse cells, built by read()
};
// A shape's collision triangles (SCL1, shape-local; 0: none).
struct ShapeCol { uint32_t nTri = 0; const float* tri = nullptr; };
// The kInstCollide instances listed in every x/z cell their box touches (list[start[c] ..
// start[c+1]), c = x + dims[0] * z), those wider than kWideInst in `wide` (tested always); built by
// read() in one allocation.
const float kInstCell = 16, kWideInst = 256;
struct InstGrid {
    float org[2] = {0, 0}, cell = kInstCell;
    uint32_t dims[2] = {0, 0};
    uint32_t nWide = 0;
    uint32_t* start = nullptr;
    const uint32_t* list = nullptr;
    const uint32_t* wide = nullptr;
};

struct Map {
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0}, lowest = 0;
    uint32_t nSpawn = 0, defSpawn = 0;
    const Spawn* spawn = nullptr;
    uint32_t nTex = 0, nMat = 0, nMesh = 0, nShape = 0, nInst = 0;
    Tex* tex = nullptr;      // allocated (variable-size records)
    const Mat* mat = nullptr;
    Mesh* mesh = nullptr;    // allocated
    Shape* shape = nullptr;  // allocated
    const Inst* inst = nullptr;
    Terrain ter;
    Col col;
    ShapeCol* shapeCol = nullptr;  // allocated, per shape (SCL1)
    uint32_t nInstCol = 0;         // kInstCollide instances
    InstGrid ig;
    uint32_t nNav = 0, nNavNode = 0;
    NavRoad* nav = nullptr;        // allocated (NAV1); nullptr when the map has none
};

inline void release(Map& m) {
    free(m.tex);
    free(m.mesh);
    free(m.shape);
    free((void*)m.col.big.start);
    free(m.shapeCol);
    free(m.ig.start);
    free(m.nav);
    m = Map();
}

inline void triBox(const float* v, float* lo, float* hi) {
    for (int k = 0; k < 3; ++k) {
        lo[k] = fminf(fminf(v[k], v[3 + k]), v[6 + k]);
        hi[k] = fmaxf(fmaxf(v[k], v[3 + k]), v[6 + k]);
    }
}

// The large triangles' coarse grid (cells of at least 64 m, at most 256 x 256 of them), in one
// allocation: starts, then the list.
inline bool buildBig(Col& c) {
    Grid2& g = c.big;
    g.tri = c.large;
    if (!c.nLarge) {
        uint32_t* a = (uint32_t*)calloc(2, 4);
        if (!a) return false;
        g.start = a;
        g.list = a + 2;
        return true;
    }
    float lo[3], hi[3], x0 = 1e30f, z0 = 1e30f, x1 = -1e30f, z1 = -1e30f;
    for (uint32_t i = 0; i < c.nLarge; ++i) {
        triBox(c.large + (size_t)i * 9, lo, hi);
        x0 = fminf(x0, lo[0]); z0 = fminf(z0, lo[2]); x1 = fmaxf(x1, hi[0]); z1 = fmaxf(z1, hi[2]);
    }
    g.cell = fmaxf(64.0f, fmaxf(x1 - x0, z1 - z0) / 255.0f);
    g.org[0] = x0;
    g.org[1] = z0;
    g.dims[0] = (uint32_t)((x1 - x0) / g.cell) + 1;
    g.dims[1] = (uint32_t)((z1 - z0) / g.cell) + 1;
    size_t cells = (size_t)g.dims[0] * g.dims[1], entries = 0;
    auto range = [&](uint32_t i, uint32_t* r) {
        triBox(c.large + (size_t)i * 9, lo, hi);
        r[0] = (uint32_t)((lo[0] - x0) / g.cell); r[1] = (uint32_t)((hi[0] - x0) / g.cell);
        r[2] = (uint32_t)((lo[2] - z0) / g.cell); r[3] = (uint32_t)((hi[2] - z0) / g.cell);
        if (r[1] >= g.dims[0]) r[1] = g.dims[0] - 1;
        if (r[3] >= g.dims[1]) r[3] = g.dims[1] - 1;
    };
    uint32_t r[4];
    for (uint32_t i = 0; i < c.nLarge; ++i) {
        range(i, r);
        entries += (size_t)(r[1] - r[0] + 1) * (r[3] - r[2] + 1);
    }
    if (entries > (64u << 20)) return false;
    uint32_t* a = (uint32_t*)calloc(cells + 1 + entries, 4);
    if (!a) return false;
    uint32_t* start = a;
    uint32_t* list = a + cells + 1;
    for (uint32_t i = 0; i < c.nLarge; ++i) {
        range(i, r);
        for (uint32_t z = r[2]; z <= r[3]; ++z)
            for (uint32_t x = r[0]; x <= r[1]; ++x) ++start[x + g.dims[0] * z + 1];
    }
    for (size_t i = 0; i < cells; ++i) start[i + 1] += start[i];
    uint32_t* fill = (uint32_t*)malloc(cells * 4);
    if (!fill) { free(a); return false; }
    memcpy(fill, start, cells * 4);
    for (uint32_t i = 0; i < c.nLarge; ++i) {
        range(i, r);
        for (uint32_t z = r[2]; z <= r[3]; ++z)
            for (uint32_t x = r[0]; x <= r[1]; ++x) list[fill[x + g.dims[0] * z]++] = i;
    }
    free(fill);
    g.start = start;
    g.list = list;
    return true;
}

// The kInstCollide instances' grid (InstGrid), in one allocation: starts, the list, then the wide
// ones. Cells of kInstCell metres, coarser when a level would need more than 4096 a side.
inline bool buildInstGrid(Map& m) {
    InstGrid& g = m.ig;
    g = InstGrid();
    if (!m.nInstCol) return true;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    uint32_t nWide = 0;
    auto wide = [](const Inst& in) { return in.hi[0] - in.lo[0] > kWideInst || in.hi[2] - in.lo[2] > kWideInst; };
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const Inst& in = m.inst[i];
        if (!(in.flags & kInstCollide)) continue;
        if (wide(in)) { ++nWide; continue; }
        lo[0] = fminf(lo[0], in.lo[0]);
        lo[1] = fminf(lo[1], in.lo[2]);
        hi[0] = fmaxf(hi[0], in.hi[0]);
        hi[1] = fmaxf(hi[1], in.hi[2]);
    }
    float cell = kInstCell;
    uint32_t nx = 1, nz = 1;
    if (lo[0] <= hi[0]) {
        for (;;) {
            double fx = ceil((double)(hi[0] - lo[0]) / cell) + 1, fz = ceil((double)(hi[1] - lo[1]) / cell) + 1;
            if (fx <= 4096 && fz <= 4096) { nx = (uint32_t)fx; nz = (uint32_t)fz; break; }
            cell *= 2;
        }
    } else {
        lo[0] = lo[1] = 0;
    }
    g.org[0] = lo[0];
    g.org[1] = lo[1];
    g.cell = cell;
    auto range = [&](const Inst& in, int* r) {
        r[0] = (int)floorf((in.lo[0] - g.org[0]) / cell);
        r[1] = (int)floorf((in.hi[0] - g.org[0]) / cell);
        r[2] = (int)floorf((in.lo[2] - g.org[1]) / cell);
        r[3] = (int)floorf((in.hi[2] - g.org[1]) / cell);
        r[0] = r[0] < 0 ? 0 : (r[0] > (int)nx - 1 ? (int)nx - 1 : r[0]);
        r[1] = r[1] < r[0] ? r[0] : (r[1] > (int)nx - 1 ? (int)nx - 1 : r[1]);
        r[2] = r[2] < 0 ? 0 : (r[2] > (int)nz - 1 ? (int)nz - 1 : r[2]);
        r[3] = r[3] < r[2] ? r[2] : (r[3] > (int)nz - 1 ? (int)nz - 1 : r[3]);
    };
    const size_t cells = (size_t)nx * nz;
    uint64_t pairs = 0;
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const Inst& in = m.inst[i];
        if (!(in.flags & kInstCollide) || wide(in)) continue;
        int r[4];
        range(in, r);
        pairs += (uint64_t)(r[1] - r[0] + 1) * (uint64_t)(r[3] - r[2] + 1);
    }
    if (pairs > (1u << 28)) return false;
    uint32_t* base = (uint32_t*)calloc(cells + 1 + (size_t)pairs + nWide + 1, 4);
    uint32_t* at = (uint32_t*)malloc(cells * 4 + 4);
    if (!base || !at) { free(base); free(at); return false; }
    uint32_t* start = base;
    uint32_t* list = base + cells + 1;
    uint32_t* wl = list + pairs;
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const Inst& in = m.inst[i];
        if (!(in.flags & kInstCollide) || wide(in)) continue;
        int r[4];
        range(in, r);
        for (int z = r[2]; z <= r[3]; ++z)
            for (int x = r[0]; x <= r[1]; ++x) ++start[(size_t)x + (size_t)nx * z + 1];
    }
    for (size_t c = 0; c < cells; ++c) start[c + 1] += start[c];
    memcpy(at, start, cells * 4);
    uint32_t w = 0;
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const Inst& in = m.inst[i];
        if (!(in.flags & kInstCollide)) continue;
        if (wide(in)) { wl[w++] = i; continue; }
        int r[4];
        range(in, r);
        for (int z = r[2]; z <= r[3]; ++z)
            for (int x = r[0]; x <= r[1]; ++x) list[at[(size_t)x + (size_t)nx * z]++] = i;
    }
    free(at);
    g.dims[0] = nx;
    g.dims[1] = nz;
    g.start = start;
    g.list = list;
    g.wide = wl;
    g.nWide = w;
    return true;
}

// An instance's matrix (rows [A | t]) applied to the three corners of a shape-local triangle.
inline void xform(const float* a, const float* v, float* out) {
    for (int k = 0; k < 3; ++k) {
        const float* p = v + 3 * k;
        out[3 * k + 0] = a[0] * p[0] + a[1] * p[1] + a[2] * p[2] + a[3];
        out[3 * k + 1] = a[4] * p[0] + a[5] * p[1] + a[6] * p[2] + a[7];
        out[3 * k + 2] = a[8] * p[0] + a[9] * p[1] + a[10] * p[2] + a[11];
    }
}

// ---- reading -----------------------------------------------------------------------------------
struct Cur {
    const uint8_t* p;
    size_t n, at;
    bool ok;
    bool need(size_t k) { if (!ok || k > n - at) ok = false; return ok; }
    uint32_t u32() { uint32_t v = 0; if (need(4)) { memcpy(&v, p + at, 4); at += 4; } return v; }
    int32_t i32() { return (int32_t)u32(); }
    float f32() { float v = 0; if (need(4)) { memcpy(&v, p + at, 4); at += 4; } return v; }
    const uint8_t* take(size_t k) { if (!need(k)) return nullptr; const uint8_t* q = p + at; at += k; return q; }
    void pad4() { size_t k = (4 - (at & 3)) & 3; if (need(k)) at += k; }
};

inline bool fail(char* err, size_t len, const char* msg, long a = -1) {
    if (err && len) {
        if (a >= 0) snprintf(err, len, "%s (%ld)", msg, a);
        else snprintf(err, len, "%s", msg);
    }
    return false;
}
inline bool finite3(const float* v, size_t k) {
    for (size_t i = 0; i < k; ++i)
        if (!isfinite(v[i]) || fabsf(v[i]) > 1e7f) return false;
    return true;
}
inline uint32_t etc2Size(uint32_t w, uint32_t h, uint32_t format) {
    return ((w + 3) / 4) * ((h + 3) / 4) * (format == kEtc2SrgbAlpha ? 16u : 8u);
}

// Reads the .bmap in d[0..n) (4-byte aligned). On failure m is empty and err says why.
inline bool read(const uint8_t* d, size_t n, Map& m, char* err, size_t errLen) {
    release(m);
    auto bad = [&](const char* msg, long a = -1) { release(m); return fail(err, errLen, msg, a); };
    if (!d || ((uintptr_t)d & 3)) return bad("not aligned");
    if (n < 16 || memcmp(d, "BMAP", 4)) return bad("not a BeamNG mesh map (.bmap)");
    uint32_t ver;
    memcpy(&ver, d + 4, 4);
    if (ver != kVersion) return bad("unknown .bmap version", (long)ver);
    struct Sec { const uint8_t* p = nullptr; size_t n = 0; bool seen = false; };
    Sec hdr, tex, mat, msh, shp, ins, ter, col, scl, nav;
    bool end = false;
    size_t at = 8;
    while (!end) {
        if (n - at < 8) return bad("the file ends without END1");
        char tag[5] = {};
        memcpy(tag, d + at, 4);
        uint32_t len;
        memcpy(&len, d + at + 4, 4);
        at += 8;
        if ((len & 3) || len > n - at) return bad("a section runs past the end of the file");
        Sec* s = !strcmp(tag, "HDR1") ? &hdr : !strcmp(tag, "TEX1") ? &tex : !strcmp(tag, "MAT1") ? &mat
               : !strcmp(tag, "MSH1") ? &msh : !strcmp(tag, "SHP1") ? &shp : !strcmp(tag, "INS1") ? &ins
               : !strcmp(tag, "TER1") ? &ter : !strcmp(tag, "COL1") ? &col : !strcmp(tag, "SCL1") ? &scl
               : !strcmp(tag, "NAV1") ? &nav : nullptr;
        if (!strcmp(tag, "END1")) end = true;
        else if (s) {
            if (s->seen) return bad("a section is there twice");
            s->p = d + at;
            s->n = len;
            s->seen = true;
        }  // other tags: newer data this reader skips
        at += len;
    }
    if (!hdr.seen || !tex.seen || !mat.seen || !msh.seen || !shp.seen || !ins.seen || !col.seen)
        return bad("a section is missing");

    {   // HDR1
        Cur c{hdr.p, hdr.n, 0, true};
        float b[7];
        for (float& v : b) v = c.f32();
        uint32_t ns = c.u32();
        if (!c.ok || !finite3(b, 7) || ns > kMaxSpawn) return bad("HDR1 is damaged");
        memcpy(m.lo, b, 12);
        memcpy(m.hi, b + 3, 12);
        m.lowest = b[6];
        m.spawn = (const Spawn*)c.take((size_t)ns * sizeof(Spawn));
        m.nSpawn = ns;
        m.defSpawn = c.u32();
        if (!c.ok) return bad("HDR1 is damaged");
        for (uint32_t i = 0; i < ns; ++i)
            if (!finite3(m.spawn[i].pos, 4)) return bad("a spawn point is not a number", (long)i);
        if (m.defSpawn >= ns) m.defSpawn = 0;
    }
    {   // TEX1
        Cur c{tex.p, tex.n, 0, true};
        uint32_t nt = c.u32();
        if (!c.ok || nt > kMaxTex) return bad("TEX1 is damaged");
        m.tex = (Tex*)calloc(nt ? nt : 1, sizeof(Tex));
        if (!m.tex) return bad("not enough memory");
        m.nTex = nt;
        for (uint32_t i = 0; i < nt; ++i) {
            Tex& t = m.tex[i];
            t.w = c.u32(); t.h = c.u32(); t.format = c.u32(); t.levels = c.u32();
            if (!c.ok || !t.w || !t.h || t.w > kMaxTexSize || t.h > kMaxTexSize || (t.format != kEtc2Srgb && t.format != kEtc2SrgbAlpha && t.format != kEtc2Rgb) ||
                !t.levels || t.levels > kMaxLevels)
                return bad("a texture is damaged", (long)i);
            for (uint32_t l = 0; l < t.levels; ++l) {
                uint32_t lw = t.w >> l, lh = t.h >> l;
                if (!lw && !lh) return bad("a texture has too many levels", (long)i);
                uint32_t sz = c.u32();
                if (sz != etc2Size(lw ? lw : 1, lh ? lh : 1, t.format)) return bad("a texture level has the wrong size", (long)i);
                t.size[l] = sz;
                t.data[l] = c.take(sz);
                c.pad4();
                if (!c.ok) return bad("a texture runs past its section", (long)i);
            }
        }
    }
    {   // MAT1
        Cur c{mat.p, mat.n, 0, true};
        uint32_t nm = c.u32();
        if (!c.ok || nm > kMaxMat) return bad("MAT1 is damaged");
        m.mat = (const Mat*)c.take((size_t)nm * sizeof(Mat));
        if (!c.ok) return bad("MAT1 is damaged");
        m.nMat = nm;
        for (uint32_t i = 0; i < nm; ++i) {
            const Mat& a = m.mat[i];
            if (a.tex < -1 || a.tex >= (int32_t)m.nTex || !finite3(a.colour, 8)) return bad("a material is damaged", (long)i);
        }
    }
    {   // MSH1
        Cur c{msh.p, msh.n, 0, true};
        uint32_t nm = c.u32();
        if (!c.ok || nm > kMaxMesh) return bad("MSH1 is damaged");
        m.mesh = (Mesh*)calloc(nm ? nm : 1, sizeof(Mesh));
        if (!m.mesh) return bad("not enough memory");
        m.nMesh = nm;
        for (uint32_t i = 0; i < nm; ++i) {
            Mesh& e = m.mesh[i];
            e.nVert = c.u32(); e.nIdx = c.u32(); e.nSub = c.u32();
            for (float& v : e.c) v = c.f32();
            e.r = c.f32();
            if (!c.ok || e.nVert > kMaxVert || e.nIdx > kMaxIdx || e.nIdx % 3 || e.nSub > kMaxSub || !finite3(e.c, 4) || e.r < 0)
                return bad("a mesh is damaged", (long)i);
            e.v = (const Vert*)c.take((size_t)e.nVert * sizeof(Vert));
            e.idx = (const uint32_t*)c.take((size_t)e.nIdx * 4);
            e.sub = (const Sub*)c.take((size_t)e.nSub * sizeof(Sub));
            if (!c.ok) return bad("a mesh runs past its section", (long)i);
            for (uint32_t k = 0; k < e.nVert; ++k)
                if (!finite3(e.v[k].p, 3) || !finite3(e.v[k].uv, 2)) return bad("a mesh vertex is not a number", (long)i);
            for (uint32_t k = 0; k < e.nIdx; ++k)
                if (e.idx[k] >= e.nVert) return bad("a mesh index is out of range", (long)i);
            for (uint32_t k = 0; k < e.nSub; ++k) {
                const Sub& s = e.sub[k];
                if (s.mat >= m.nMat || s.first % 3 || s.count % 3 || s.first > e.nIdx || s.count > e.nIdx - s.first)
                    return bad("a submesh is out of range", (long)i);
            }
        }
    }
    {   // SHP1
        Cur c{shp.p, shp.n, 0, true};
        uint32_t ns = c.u32();
        if (!c.ok || ns > kMaxShape) return bad("SHP1 is damaged");
        m.shape = (Shape*)calloc(ns ? ns : 1, sizeof(Shape));
        if (!m.shape) return bad("not enough memory");
        m.nShape = ns;
        for (uint32_t i = 0; i < ns; ++i) {
            Shape& s = m.shape[i];
            s.nLod = c.u32();
            s.r = c.f32();
            if (!c.ok || !s.nLod || s.nLod > kMaxLod || !finite3(&s.r, 1) || s.r < 0) return bad("a shape is damaged", (long)i);
            s.lod = (const Lod*)c.take((size_t)s.nLod * sizeof(Lod));
            if (!c.ok) return bad("a shape runs past its section", (long)i);
            for (uint32_t k = 0; k < s.nLod; ++k)
                if ((s.lod[k].mesh != kNoMesh && s.lod[k].mesh >= m.nMesh) || !finite3(&s.lod[k].size, 1) || s.lod[k].size < 0 ||
                    (k && s.lod[k].size > s.lod[k - 1].size))
                    return bad("a shape's detail level is damaged", (long)i);
        }
    }
    {   // INS1
        Cur c{ins.p, ins.n, 0, true};
        uint32_t ni = c.u32();
        if (!c.ok || ni > kMaxInst) return bad("INS1 is damaged");
        m.inst = (const Inst*)c.take((size_t)ni * sizeof(Inst));
        if (!c.ok) return bad("INS1 is damaged");
        m.nInst = ni;
        for (uint32_t i = 0; i < ni; ++i)
            if (m.inst[i].shape >= m.nShape || !finite3(m.inst[i].m, 18)) return bad("an instance is damaged", (long)i);
    }
    {   // instance flags and SCL1: the shapes' collision meshes the kInstCollide instances use
        uint32_t nCol = 0;
        for (uint32_t i = 0; i < m.nInst; ++i) {
            if (m.inst[i].flags & ~(uint32_t)kInstCollide) return bad("an instance's flags are not understood", (long)i);
            nCol += (m.inst[i].flags & kInstCollide) ? 1 : 0;
        }
        m.nInstCol = nCol;
        m.shapeCol = (ShapeCol*)calloc((size_t)m.nShape + 1, sizeof(ShapeCol));
        if (!m.shapeCol) return bad("not enough memory");
        if (scl.seen) {
            Cur c{scl.p, scl.n, 0, true};
            uint32_t ns = c.u32();
            if (!c.ok || ns > m.nShape) return bad("SCL1 is damaged");
            uint64_t total = 0;
            for (uint32_t i = 0; i < ns; ++i) {
                uint32_t si = c.u32(), nt = c.u32();
                if (!c.ok || si >= m.nShape || m.shapeCol[si].tri || !nt || nt > kMaxTri) return bad("SCL1 is damaged", (long)i);
                total += nt;
                if (total > kMaxTri) return bad("SCL1 is damaged");
                const float* t = (const float*)c.take((size_t)nt * 36);
                if (!c.ok) return bad("SCL1 runs past its section");
                if (!finite3(t, (size_t)nt * 9)) return bad("a collision triangle is not a number");
                m.shapeCol[si].nTri = nt;
                m.shapeCol[si].tri = t;
            }
        }
        for (uint32_t i = 0; i < m.nInst; ++i)
            if ((m.inst[i].flags & kInstCollide) && !m.shapeCol[m.inst[i].shape].nTri)
                return bad("an instance collides with a shape without SCL1 triangles", (long)i);
        if (!buildInstGrid(m)) return bad("not enough memory");
    }
    if (ter.seen) {  // TER1
        Cur c{ter.p, ter.n, 0, true};
        Terrain& t = m.ter;
        uint32_t tn = c.u32();
        t.sq = c.f32();
        for (float& v : t.org) v = c.f32();
        t.hmin = c.f32();
        t.hscale = c.f32();
        if (!c.ok || tn < 2 || tn > kMaxTerrain || !finite3(&t.sq, 6) || !(t.sq > 0.01f) || !(t.hscale >= 0))
            return bad("TER1 is damaged");
        t.h = (const uint16_t*)c.take((size_t)tn * tn * 2);
        c.pad4();
        t.layer = c.take((size_t)tn * tn);
        c.pad4();
        t.nMat = c.u32();
        if (!c.ok || t.nMat > kMaxTerMat) return bad("TER1 is damaged");
        t.mat = (const TerMat*)c.take((size_t)t.nMat * sizeof(TerMat));
        if (!c.ok) return bad("TER1 runs past its section");
        for (uint32_t i = 0; i < t.nMat; ++i) {
            const TerMat& a = t.mat[i];
            if (a.diffuse < -1 || a.diffuse >= (int32_t)m.nTex || a.detail < -1 || a.detail >= (int32_t)m.nTex || !finite3(&a.diffuseSize, 8))
                return bad("a terrain material is damaged", (long)i);
        }
        uint16_t top = 0;
        for (size_t i = 0; i < (size_t)tn * tn; ++i) top = t.h[i] > top ? t.h[i] : top;
        t.hmax = t.hmin + top * t.hscale;
        t.n = tn;  // last: n != 0 marks a terrain that read back
    }
    {   // COL1
        Cur c{col.p, col.n, 0, true};
        Col& k = m.col;
        k.nLarge = c.u32();
        if (!c.ok || k.nLarge > kMaxTri) return bad("COL1 is damaged");
        k.large = (const float*)c.take((size_t)k.nLarge * 36);
        k.nTri = c.u32();
        if (!c.ok || k.nTri > kMaxTri) return bad("COL1 is damaged");
        k.tri = (const float*)c.take((size_t)k.nTri * 36);
        Grid2& g = k.small;
        g.tri = k.tri;
        g.org[0] = c.f32(); g.org[1] = c.f32(); g.cell = c.f32();
        g.dims[0] = c.u32(); g.dims[1] = c.u32();
        if (!c.ok || !finite3(g.org, 3) || !(g.cell >= 0.5f) || !g.dims[0] || !g.dims[1] || g.dims[0] > 65536 || g.dims[1] > 65536 ||
            (uint64_t)g.dims[0] * g.dims[1] > kMaxCells)
            return bad("COL1's grid is damaged");
        size_t cells = (size_t)g.dims[0] * g.dims[1];
        g.start = (const uint32_t*)c.take((cells + 1) * 4);
        if (!c.ok || g.start[0] != 0) return bad("COL1's grid is damaged");
        for (size_t i = 0; i < cells; ++i)
            if (g.start[i + 1] < g.start[i]) return bad("COL1's grid is damaged");
        g.list = (const uint32_t*)c.take((size_t)g.start[cells] * 4);
        if (!c.ok) return bad("COL1 runs past its section");
        for (size_t i = 0; i < g.start[cells]; ++i)
            if (g.list[i] >= k.nTri) return bad("COL1's grid names a triangle that is not there");
        if (!finite3(k.large, (size_t)k.nLarge * 9) || !finite3(k.tri, (size_t)k.nTri * 9)) return bad("a collision triangle is not a number");
        if (!buildBig(k)) return bad("not enough memory");
    }
    if (nav.seen) {  // NAV1: the roads, exactly filling the section
        Cur c{nav.p, nav.n, 0, true};
        uint32_t nr = c.u32();
        if (!c.ok || nr > kMaxNavRoad || (uint64_t)nr * 32 > nav.n - 4) return bad("NAV1 is damaged");  // a road: 32 bytes at least
        m.nav = (NavRoad*)calloc(nr ? nr : 1, sizeof(NavRoad));
        if (!m.nav) return bad("not enough memory");
        uint64_t total = 0;
        for (uint32_t i = 0; i < nr; ++i) {
            NavRoad& r = m.nav[i];
            r.nNode = c.u32();
            r.drivability = c.f32();
            if (!c.ok || r.nNode < 2 || r.nNode > kMaxNavNode || !finite3(&r.drivability, 1) || r.drivability < 0)
                return bad("a NAV1 road is damaged", (long)i);
            total += r.nNode;
            if (total > kMaxNavNode) return bad("NAV1 is damaged");
            r.node = (const float*)c.take((size_t)r.nNode * 12);
            if (!c.ok) return bad("NAV1 runs past its section", (long)i);
            if (!finite3(r.node, (size_t)r.nNode * 3)) return bad("a NAV1 node is not a number", (long)i);
            for (uint32_t k = 0; k < r.nNode; ++k)
                if (r.node[3 * k + 2] < 0) return bad("a NAV1 road is damaged", (long)i);
        }
        if (c.at != c.n) return bad("NAV1 is damaged");
        m.nNav = nr;
        m.nNavNode = (uint32_t)total;
    }
    return true;
}

// ---- terrain -----------------------------------------------------------------------------------
// Each square (x, z .. x+1, z+1) is two triangles split along the diagonal from (x, z) to (x+1, z+1)
// when x + z is even, else from (x+1, z) to (x, z+1): alternating as BeamNG's terrain does. The
// renderer (bmap_gl.h) uses the same split, so what is seen is what is stood on.
inline float terY(const Terrain& t, uint32_t x, uint32_t z) { return t.hmin + t.h[(size_t)z * t.n + x] * t.hscale; }
inline bool terHole(const Terrain& t, uint32_t x, uint32_t z) {
    // the material of the square's corner where BeamNG's own x (engine -x) is lowest
    return t.layer[(size_t)z * t.n + x + 1] == kHole;
}
inline bool diag(uint32_t x, uint32_t z) { return ((x + z) & 1) == 0; }

// The terrain's height and (unit, upward) normal at x, z; false outside it or in a hole.
inline bool height(const Map& m, float x, float z, float* y, float* nrm = nullptr) {
    const Terrain& t = m.ter;
    if (!t.n) return false;
    float fx = (x - t.org[0]) / t.sq, fz = (z - t.org[2]) / t.sq;
    float lim = (float)(t.n - 1);
    if (!(fx >= 0 && fz >= 0 && fx <= lim && fz <= lim)) return false;
    uint32_t cx = (uint32_t)fx, cz = (uint32_t)fz;
    if (cx > t.n - 2) cx = t.n - 2;
    if (cz > t.n - 2) cz = t.n - 2;
    if (terHole(t, cx, cz)) return false;
    float tx = fx - (float)cx, tz = fz - (float)cz;
    float h00 = terY(t, cx, cz), h10 = terY(t, cx + 1, cz), h01 = terY(t, cx, cz + 1), h11 = terY(t, cx + 1, cz + 1);
    float bx, bz, h;
    if (diag(cx, cz)) {
        if (tz >= tx) { bx = h11 - h01; bz = h01 - h00; h = h00 + bx * tx + bz * tz; }
        else { bx = h10 - h00; bz = h11 - h10; h = h00 + bx * tx + bz * tz; }
    } else {
        if (tx + tz <= 1) { bx = h10 - h00; bz = h01 - h00; h = h00 + bx * tx + bz * tz; }
        else { bx = h11 - h01; bz = h11 - h10; h = h11 - bx * (1 - tx) - bz * (1 - tz); }
    }
    *y = h;
    if (nrm) {
        float gx = bx / t.sq, gz = bz / t.sq, l = 1.0f / sqrtf(gx * gx + 1 + gz * gz);
        nrm[0] = -gx * l; nrm[1] = l; nrm[2] = -gz * l;
    }
    return true;
}

// The two triangles of square (x, z), each facing up: out[k] = 9 floats.
inline void terTris(const Terrain& t, uint32_t x, uint32_t z, float out[2][9]) {
    float x0 = t.org[0] + x * t.sq, x1 = x0 + t.sq, z0 = t.org[2] + z * t.sq, z1 = z0 + t.sq;
    float v00[3] = {x0, terY(t, x, z), z0}, v10[3] = {x1, terY(t, x + 1, z), z0};
    float v01[3] = {x0, terY(t, x, z + 1), z1}, v11[3] = {x1, terY(t, x + 1, z + 1), z1};
    const float* q[6];
    if (diag(x, z)) { q[0] = v00; q[1] = v01; q[2] = v11; q[3] = v00; q[4] = v11; q[5] = v10; }
    else { q[0] = v00; q[1] = v01; q[2] = v10; q[3] = v10; q[4] = v01; q[5] = v11; }
    for (int k = 0; k < 6; ++k) memcpy(&out[k / 3][(k % 3) * 3], q[k], 12);
}

// ---- rays --------------------------------------------------------------------------------------
// Distance along d from o to triangle v (9 floats), either face; -1 when missed or beyond maxd.
inline float rayTri(const float* o, const float* d, const float* v, float maxd, float* nrm) {
    float e1[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, e2[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
    float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (fabsf(det) < 1e-12f) return -1;
    float inv = 1.0f / det;
    float s[3] = {o[0] - v[0], o[1] - v[1], o[2] - v[2]};
    float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (u < 0 || u > 1) return -1;
    float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
    float w = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (w < 0 || u + w > 1) return -1;
    float t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    if (t < 0 || t > maxd) return -1;
    if (nrm) {
        float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        float sg = (n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) > 0 ? -1.0f : 1.0f;  // towards the ray's origin
        for (int k = 0; k < 3; ++k) nrm[k] = l > 0 ? n[k] * sg / l : (k == 1 ? 1.0f : 0.0f);
    }
    return t;
}

// Visits the x/z cells (of size cell from org) the ray o + d * [0, maxd] passes over, nearest first,
// until f(cx, cz, tEnter) returns false or the cells run out (at most maxCells).
template <class F>
inline void walkCells(float ox, float oz, float dx, float dz, float maxd, float orgX, float orgZ, float cell, int nx, int nz, int maxCells, F f) {
    float px = (ox - orgX) / cell, pz = (oz - orgZ) / cell;
    int cx = (int)floorf(px), cz = (int)floorf(pz);
    int sx = dx > 0 ? 1 : (dx < 0 ? -1 : 0), sz = dz > 0 ? 1 : (dz < 0 ? -1 : 0);
    float tdx = sx ? cell / fabsf(dx) : 1e30f, tdz = sz ? cell / fabsf(dz) : 1e30f;
    float tx = sx > 0 ? ((float)(cx + 1) - px) * tdx : (sx < 0 ? (px - (float)cx) * tdx : 1e30f);
    float tz = sz > 0 ? ((float)(cz + 1) - pz) * tdz : (sz < 0 ? (pz - (float)cz) * tdz : 1e30f);
    float t = 0;
    for (int k = 0; k < maxCells && t <= maxd; ++k) {
        bool inside = cx >= 0 && cz >= 0 && cx < nx && cz < nz;
        if (inside && !f(cx, cz, t)) return;
        // left the grid on the side it is heading: nothing more
        if ((cx < 0 && sx <= 0) || (cx >= nx && sx >= 0) || (cz < 0 && sz <= 0) || (cz >= nz && sz >= 0)) return;
        if (tx < tz) { t = tx; tx += tdx; cx += sx; }
        else { t = tz; tz += tdz; cz += sz; }
    }
}

inline bool boxHit(const float* v, const float* lo, const float* hi) {
    for (int k = 0; k < 3; ++k) {
        float a = fminf(fminf(v[k], v[3 + k]), v[6 + k]), b = fmaxf(fmaxf(v[k], v[3 + k]), v[6 + k]);
        if (b < lo[k] || a > hi[k]) return false;
    }
    return true;
}

// The nearest hit along unit d from o within maxd: mesh triangles (either face) and the terrain
// (from above or below); maxd when nothing is hit. nrm (optional): the face's normal towards o.
inline float ray(const Map& m, const float o[3], const float d[3], float maxd, float* nrm = nullptr) {
    float best = maxd;
    float nb[3] = {0, 1, 0};
    float slo[3], shi[3];  // the segment's box, shrunk with best
    auto box = [&]() {
        for (int k = 0; k < 3; ++k) {
            float e = o[k] + d[k] * best;
            slo[k] = fminf(o[k], e) - 1e-3f;
            shi[k] = fmaxf(o[k], e) + 1e-3f;
        }
    };
    box();
    auto tri = [&](const float* v) {
        if (!boxHit(v, slo, shi)) return;
        float n[3];
        float t = rayTri(o, d, v, best, nrm ? n : nullptr);
        if (t >= 0 && t < best) { best = t; box(); if (nrm) memcpy(nb, n, 12); }
    };
    auto grid = [&](const Grid2& g) {
        if (!g.start || g.start[(size_t)g.dims[0] * g.dims[1]] == 0) return;
        walkCells(o[0], o[2], d[0], d[2], maxd, g.org[0], g.org[1], g.cell, (int)g.dims[0], (int)g.dims[1], 8192, [&](int cx, int cz, float tin) {
            if (tin > best) return false;
            size_t ci = (size_t)cx + (size_t)g.dims[0] * cz;
            for (uint32_t k = g.start[ci]; k < g.start[ci + 1]; ++k) tri(g.tri + (size_t)g.list[k] * 9);
            return true;
        });
    };
    grid(m.col.big);
    grid(m.col.small);
    if (m.ig.start) {  // the kInstCollide instances: their shape's triangles through their matrix
        const InstGrid& g = m.ig;
        auto inst = [&](uint32_t ii) {
            const Inst& in = m.inst[ii];
            for (int k = 0; k < 3; ++k)
                if (in.hi[k] < slo[k] || in.lo[k] > shi[k]) return;
            const ShapeCol& sc = m.shapeCol[in.shape];
            float w[9];
            for (uint32_t j = 0; j < sc.nTri; ++j) {
                xform(in.m, sc.tri + (size_t)j * 9, w);
                tri(w);
            }
        };
        for (uint32_t k = 0; k < g.nWide; ++k) inst(g.wide[k]);
        walkCells(o[0], o[2], d[0], d[2], maxd, g.org[0], g.org[1], g.cell, (int)g.dims[0], (int)g.dims[1], 8192, [&](int cx, int cz, float tin) {
            if (tin > best) return false;
            size_t ci = (size_t)cx + (size_t)g.dims[0] * cz;
            for (uint32_t k = g.start[ci]; k < g.start[ci + 1]; ++k) inst(g.list[k]);
            return true;
        });
    }
    const Terrain& t = m.ter;
    if (t.n) {
        walkCells(o[0], o[2], d[0], d[2], maxd, t.org[0], t.org[2], t.sq, (int)t.n - 1, (int)t.n - 1, 16384, [&](int cx, int cz, float tin) {
            if (tin > best) return false;
            if (terHole(t, (uint32_t)cx, (uint32_t)cz)) return true;
            // skip squares the ray passes wholly above or below
            float tout = fminf(best, tin + t.sq * 1.5f / fmaxf(sqrtf(d[0] * d[0] + d[2] * d[2]), 1e-6f));
            float y0 = o[1] + d[1] * tin, y1 = o[1] + d[1] * tout;
            float h00 = terY(t, cx, cz), h10 = terY(t, cx + 1, cz), h01 = terY(t, cx, cz + 1), h11 = terY(t, cx + 1, cz + 1);
            float lo = fminf(fminf(h00, h10), fminf(h01, h11)), hi = fmaxf(fmaxf(h00, h10), fmaxf(h01, h11));
            if (fminf(y0, y1) > hi + 0.01f || fmaxf(y0, y1) < lo - 0.01f) return true;
            float tr[2][9];
            terTris(t, (uint32_t)cx, (uint32_t)cz, tr);
            tri(tr[0]);
            tri(tr[1]);
            return true;
        });
    }
    if (nrm) memcpy(nrm, nb, 12);
    return best;
}

// ---- triangles in a box ------------------------------------------------------------------------
struct Tri { float v[9]; bool terrain; };

// The collision triangles touching the box lo..hi (mesh triangles from COL1, terrain squares' two
// triangles) into out[0..max). Returns how many; *full when more did not fit.
inline int trisInBox(const Map& m, const float lo[3], const float hi[3], Tri* out, int max, bool* full = nullptr) {
    int n = 0;
    bool over = false;
    auto put = [&](const float* v, bool terrain) {
        if (n >= max) { over = true; return; }
        memcpy(out[n].v, v, 36);
        out[n++].terrain = terrain;
    };
    auto grid = [&](const Grid2& g) {
        if (!g.start || g.start[(size_t)g.dims[0] * g.dims[1]] == 0) return;
        int x0 = (int)floorf((lo[0] - g.org[0]) / g.cell), x1 = (int)floorf((hi[0] - g.org[0]) / g.cell);
        int z0 = (int)floorf((lo[2] - g.org[1]) / g.cell), z1 = (int)floorf((hi[2] - g.org[1]) / g.cell);
        int nx = (int)g.dims[0], nz = (int)g.dims[1];
        if (x0 < 0) x0 = 0;
        if (z0 < 0) z0 = 0;
        if (x1 > nx - 1) x1 = nx - 1;
        if (z1 > nz - 1) z1 = nz - 1;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                size_t ci = (size_t)x + (size_t)nx * z;
                for (uint32_t k = g.start[ci]; k < g.start[ci + 1]; ++k) {
                    const float* v = g.tri + (size_t)g.list[k] * 9;
                    if (!boxHit(v, lo, hi)) continue;
                    // a triangle listed in several cells is taken from the first of them in the box
                    int tx0 = (int)floorf((fminf(fminf(v[0], v[3]), v[6]) - g.org[0]) / g.cell);
                    int tz0 = (int)floorf((fminf(fminf(v[2], v[5]), v[8]) - g.org[1]) / g.cell);
                    if (x != (tx0 > x0 ? tx0 : x0) || z != (tz0 > z0 ? tz0 : z0)) continue;
                    put(v, false);
                }
            }
    };
    grid(m.col.big);
    grid(m.col.small);
    if (m.ig.start) {  // the kInstCollide instances: their shape's triangles through their matrix
        const InstGrid& g = m.ig;
        auto inst = [&](uint32_t ii) {
            const Inst& in = m.inst[ii];
            for (int k = 0; k < 3; ++k)
                if (in.hi[k] < lo[k] || in.lo[k] > hi[k]) return;
            const ShapeCol& sc = m.shapeCol[in.shape];
            float w[9];
            for (uint32_t j = 0; j < sc.nTri; ++j) {
                xform(in.m, sc.tri + (size_t)j * 9, w);
                if (boxHit(w, lo, hi)) put(w, false);
            }
        };
        for (uint32_t k = 0; k < g.nWide; ++k) inst(g.wide[k]);
        int nx = (int)g.dims[0], nz = (int)g.dims[1];
        int x0 = (int)floorf((lo[0] - g.org[0]) / g.cell), x1 = (int)floorf((hi[0] - g.org[0]) / g.cell);
        int z0 = (int)floorf((lo[2] - g.org[1]) / g.cell), z1 = (int)floorf((hi[2] - g.org[1]) / g.cell);
        if (x0 < 0) x0 = 0;
        if (z0 < 0) z0 = 0;
        if (x1 > nx - 1) x1 = nx - 1;
        if (z1 > nz - 1) z1 = nz - 1;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                size_t ci = (size_t)x + (size_t)nx * z;
                for (uint32_t k = g.start[ci]; k < g.start[ci + 1]; ++k) {
                    const Inst& in = m.inst[g.list[k]];
                    // an instance listed in several cells is taken from the first of them in the box
                    int ix = (int)floorf((in.lo[0] - g.org[0]) / g.cell), iz = (int)floorf((in.lo[2] - g.org[1]) / g.cell);
                    if (x != (ix > x0 ? ix : x0) || z != (iz > z0 ? iz : z0)) continue;
                    inst(g.list[k]);
                }
            }
    }
    const Terrain& t = m.ter;
    if (t.n) {
        int x0 = (int)floorf((lo[0] - t.org[0]) / t.sq), x1 = (int)floorf((hi[0] - t.org[0]) / t.sq);
        int z0 = (int)floorf((lo[2] - t.org[2]) / t.sq), z1 = (int)floorf((hi[2] - t.org[2]) / t.sq);
        int lim = (int)t.n - 2;
        if (x0 < 0) x0 = 0;
        if (z0 < 0) z0 = 0;
        if (x1 > lim) x1 = lim;
        if (z1 > lim) z1 = lim;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                if (terHole(t, (uint32_t)x, (uint32_t)z)) continue;
                float h00 = terY(t, x, z), h10 = terY(t, x + 1, z), h01 = terY(t, x, z + 1), h11 = terY(t, x + 1, z + 1);
                if (fmaxf(fmaxf(h00, h10), fmaxf(h01, h11)) < lo[1] || fminf(fminf(h00, h10), fminf(h01, h11)) > hi[1]) continue;
                float tr[2][9];
                terTris(t, (uint32_t)x, (uint32_t)z, tr);
                put(tr[0], true);
                put(tr[1], true);
            }
    }
    if (full) *full = over;
    return n;
}

// ---- the road network (NAV1) -------------------------------------------------------------------
// True when the map carries NAV1 (its road count may be 0: a level without AI roads); maps converted
// before v84 do not.
inline bool hasNav(const Map& m) { return m.nav != nullptr; }

// The road links (neighbouring nodes of a NAV1 road) passing within r of (x, z), engine x and z:
// out[6 * i ...] = x0, z0, x1, z1, radius (the larger of the two nodes', as BeamNG's Navigation app
// strokes a link), drivability; at most maxSeg of them, in file order. Returns how many; *full when
// more did not fit. Every link is tested (Pepper Valley: ~7,500): meant for a minimap a few times a
// second, not for every frame.
inline int navSegments(const Map& m, float x, float z, float r, float* out, int maxSeg, bool* full = nullptr) {
    int n = 0;
    if (full) *full = false;
    if (!isfinite(x) || !isfinite(z) || !(r >= 0) || !(r < 1e30f)) return 0;
    const float r2 = r * r;
    for (uint32_t i = 0; i < m.nNav; ++i) {
        const NavRoad& rd = m.nav[i];
        for (uint32_t k = 0; k + 1 < rd.nNode; ++k) {
            const float* a = rd.node + 3 * k;
            const float* b = a + 3;
            if (fminf(a[0], b[0]) > x + r || fmaxf(a[0], b[0]) < x - r || fminf(a[1], b[1]) > z + r || fmaxf(a[1], b[1]) < z - r) continue;
            float dx = b[0] - a[0], dz = b[1] - a[1], px = x - a[0], pz = z - a[1];
            float l2 = dx * dx + dz * dz, t = l2 > 0 ? (px * dx + pz * dz) / l2 : 0;
            t = t < 0 ? 0 : (t > 1 ? 1 : t);
            float ex = px - dx * t, ez = pz - dz * t;
            if (ex * ex + ez * ez > r2) continue;
            if (!out || n >= maxSeg) {
                if (full) *full = true;
                return n;
            }
            float* o = out + 6 * (size_t)n++;
            o[0] = a[0]; o[1] = a[1]; o[2] = b[0]; o[3] = b[1];
            o[4] = fmaxf(a[2], b[2]);
            o[5] = rd.drivability;
        }
    }
    return n;
}

// Statistics for logs and the harness.
inline uint64_t trianglesAtFullDetail(const Map& m) {
    uint64_t n = 0;
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const Shape& s = m.shape[m.inst[i].shape];
        if (s.lod[0].mesh != kNoMesh) n += m.mesh[s.lod[0].mesh].nIdx / 3;
    }
    return n;
}

}  // namespace bmap
