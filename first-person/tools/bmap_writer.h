// Writes a .bmap (native/bmap.h, the layout of tools/beam_level.py's write_bmap) for desktop tests:
// a terrain from heights in metres and collision triangles, nothing to draw. The collision grid is
// built as beam_level.py builds it (triangles wider than 64 m in the large list, the rest in 8 m cells).
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <vector>

#include "../native/bmap.h"

struct BmapSpec {
    uint32_t n = 0;                 // terrain vertices per side (0: no terrain)
    float sq = 1, org[2] = {0, 0};  // engine x, z of vertex (0, 0)
    std::vector<float> h;           // n * n heights in metres, [z][x]
    std::vector<uint8_t> layer;     // n * n materials (empty: all 0)
    std::vector<float> terColour;   // per terrain material: average colour rgb (empty: one grey material)
    std::vector<float> tris;        // collision triangles, 9 floats each
    float spawn[4] = {0, 1, 0, 0};  // pos, yaw
    // drawn: textures (ETC2 levels), materials, meshes, shapes (detail levels) and their instances
    struct Tex { uint32_t w, h, format; std::vector<std::vector<uint8_t>> levels; };
    std::vector<Tex> tex;
    std::vector<bmap::Mat> mats;
    struct Mesh { std::vector<bmap::Vert> v; std::vector<uint32_t> idx; std::vector<bmap::Sub> sub; };
    std::vector<Mesh> meshes;
    struct Shape { float r; std::vector<bmap::Lod> lods; };
    std::vector<Shape> shapes;
    std::vector<bmap::Inst> inst;
};

struct BmapW {
    std::vector<uint8_t> b;
    void u32(uint32_t v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 4); }
    void f32(float v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 4); }
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void pad4() { while (b.size() & 3) b.push_back(0); }
    void section(const char* tag, BmapW& s) {
        s.pad4();
        raw(tag, 4);
        u32((uint32_t)s.b.size());
        raw(s.b.data(), s.b.size());
    }
};

inline std::vector<uint8_t> writeBmap(const BmapSpec& sp) {
    BmapW out, s;
    out.raw("BMAP", 4);
    out.u32(1);
    float lo[3] = {sp.org[0], -10, sp.org[1]}, hi[3] = {sp.org[0] + sp.sq * (sp.n ? sp.n - 1 : 1), 10, sp.org[1] + sp.sq * (sp.n ? sp.n - 1 : 1)};
    float hmin = 1e30f, hmax = -1e30f;
    for (float v : sp.h) { hmin = fminf(hmin, v); hmax = fmaxf(hmax, v); }
    for (size_t i = 0; i < sp.tris.size(); i += 3) hmin = fminf(hmin, sp.tris[i + 1]);
    if (hmin > 1e29f) hmin = 0;
    for (float v : lo) s.f32(v);
    for (float v : hi) s.f32(v);
    s.f32(hmin);
    s.u32(1);
    s.f32(sp.spawn[0]); s.f32(sp.spawn[1]); s.f32(sp.spawn[2]); s.f32(sp.spawn[3]);
    char name[32] = "spawn_default";
    s.raw(name, 32);
    s.u32(0);
    out.section("HDR1", s);
    s = BmapW();
    s.u32((uint32_t)sp.tex.size());
    for (const BmapSpec::Tex& t : sp.tex) {
        s.u32(t.w); s.u32(t.h); s.u32(t.format); s.u32((uint32_t)t.levels.size());
        for (const std::vector<uint8_t>& l : t.levels) { s.u32((uint32_t)l.size()); s.raw(l.data(), l.size()); s.pad4(); }
    }
    out.section("TEX1", s);
    s = BmapW();
    s.u32((uint32_t)sp.mats.size());
    for (const bmap::Mat& m : sp.mats) s.raw(&m, sizeof m);
    out.section("MAT1", s);
    s = BmapW();
    s.u32((uint32_t)sp.meshes.size());
    for (const BmapSpec::Mesh& m : sp.meshes) {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (const bmap::Vert& v : m.v)
            for (int k = 0; k < 3; ++k) { lo[k] = fminf(lo[k], v.p[k]); hi[k] = fmaxf(hi[k], v.p[k]); }
        float c[3], r = 0;
        for (int k = 0; k < 3; ++k) c[k] = m.v.empty() ? 0 : (lo[k] + hi[k]) * 0.5f;
        for (const bmap::Vert& v : m.v) r = fmaxf(r, sqrtf((v.p[0] - c[0]) * (v.p[0] - c[0]) + (v.p[1] - c[1]) * (v.p[1] - c[1]) + (v.p[2] - c[2]) * (v.p[2] - c[2])));
        s.u32((uint32_t)m.v.size()); s.u32((uint32_t)m.idx.size()); s.u32((uint32_t)m.sub.size());
        s.f32(c[0]); s.f32(c[1]); s.f32(c[2]); s.f32(r);
        s.raw(m.v.data(), m.v.size() * sizeof(bmap::Vert));
        s.raw(m.idx.data(), m.idx.size() * 4);
        s.raw(m.sub.data(), m.sub.size() * sizeof(bmap::Sub));
    }
    out.section("MSH1", s);
    s = BmapW();
    s.u32((uint32_t)sp.shapes.size());
    for (const BmapSpec::Shape& sh : sp.shapes) {
        s.u32((uint32_t)sh.lods.size());
        s.f32(sh.r);
        s.raw(sh.lods.data(), sh.lods.size() * sizeof(bmap::Lod));
    }
    out.section("SHP1", s);
    s = BmapW();
    s.u32((uint32_t)sp.inst.size());
    for (const bmap::Inst& in : sp.inst) s.raw(&in, sizeof in);
    out.section("INS1", s);
    if (sp.n) {
        s = BmapW();
        float tmin = 1e30f;
        for (float v : sp.h) tmin = fminf(tmin, v);
        float hs = fmaxf((hmax - tmin) / 65535.0f, 1e-4f);
        s.u32(sp.n); s.f32(sp.sq); s.f32(sp.org[0]); s.f32(tmin); s.f32(sp.org[1]); s.f32(tmin); s.f32(hs);
        for (float v : sp.h) { uint16_t q = (uint16_t)lroundf((v - tmin) / hs); s.raw(&q, 2); }
        s.pad4();
        std::vector<uint8_t> layer = sp.layer.empty() ? std::vector<uint8_t>((size_t)sp.n * sp.n, 0) : sp.layer;
        s.raw(layer.data(), layer.size());
        s.pad4();
        const size_t nm = sp.terColour.empty() ? 1 : sp.terColour.size() / 3;
        s.u32((uint32_t)nm);
        for (size_t i = 0; i < nm; ++i) {
            int32_t none = -1;
            s.raw(&none, 4); s.raw(&none, 4);
            float tm[8] = {1, 2, 1, 50, 0.4f, 0.4f, 0.4f, 1};
            if (!sp.terColour.empty()) { tm[4] = sp.terColour[3 * i]; tm[5] = sp.terColour[3 * i + 1]; tm[6] = sp.terColour[3 * i + 2]; }
            s.raw(tm, sizeof tm);
        }
        out.section("TER1", s);
    }
    s = BmapW();
    std::vector<uint32_t> large, small;
    const size_t nt = sp.tris.size() / 9;
    for (size_t i = 0; i < nt; ++i) {
        const float* v = &sp.tris[i * 9];
        float ex = fmaxf(fmaxf(v[0], v[3]), v[6]) - fminf(fminf(v[0], v[3]), v[6]);
        float ez = fmaxf(fmaxf(v[2], v[5]), v[8]) - fminf(fminf(v[2], v[5]), v[8]);
        (fmaxf(ex, ez) > 64 ? large : small).push_back((uint32_t)i);
    }
    s.u32((uint32_t)large.size());
    for (uint32_t i : large) s.raw(&sp.tris[i * 9], 36);
    s.u32((uint32_t)small.size());
    for (uint32_t i : small) s.raw(&sp.tris[i * 9], 36);
    const float cell = 8;
    float ox = 0, oz = 0;
    uint32_t dims[2] = {1, 1};
    std::vector<std::vector<uint32_t>> cells(1);
    if (!small.empty()) {
        float x0 = 1e30f, z0 = 1e30f, x1 = -1e30f, z1 = -1e30f;
        for (uint32_t i : small)
            for (int k = 0; k < 3; ++k) {
                x0 = fminf(x0, sp.tris[i * 9 + 3 * k]); x1 = fmaxf(x1, sp.tris[i * 9 + 3 * k]);
                z0 = fminf(z0, sp.tris[i * 9 + 3 * k + 2]); z1 = fmaxf(z1, sp.tris[i * 9 + 3 * k + 2]);
            }
        ox = floorf(x0 / cell) * cell;
        oz = floorf(z0 / cell) * cell;
        dims[0] = (uint32_t)ceilf((x1 - ox) / cell) + 1;
        dims[1] = (uint32_t)ceilf((z1 - oz) / cell) + 1;
        cells.assign((size_t)dims[0] * dims[1], {});
        for (uint32_t j = 0; j < small.size(); ++j) {
            const float* v = &sp.tris[small[j] * 9];
            int ax = (int)floorf((fminf(fminf(v[0], v[3]), v[6]) - ox) / cell), bx = (int)floorf((fmaxf(fmaxf(v[0], v[3]), v[6]) - ox) / cell);
            int az = (int)floorf((fminf(fminf(v[2], v[5]), v[8]) - oz) / cell), bz = (int)floorf((fmaxf(fmaxf(v[2], v[5]), v[8]) - oz) / cell);
            for (int z = az; z <= bz; ++z)
                for (int x = ax; x <= bx; ++x) cells[x + dims[0] * z].push_back(j);
        }
    }
    s.f32(ox); s.f32(oz); s.f32(cell); s.u32(dims[0]); s.u32(dims[1]);
    uint32_t at = 0;
    s.u32(0);
    for (auto& c : cells) { at += (uint32_t)c.size(); s.u32(at); }
    for (auto& c : cells) for (uint32_t j : c) s.u32(j);
    out.section("COL1", s);
    s = BmapW();
    out.section("END1", s);
    return out.b;
}
