// Desktop test for native/bmap.h (BeamNG mesh maps): a synthetic map written here as
// tools/beam_level.py writes one, read back and queried (terrain heights and its diagonal split,
// holes, rays from above, below and the side, triangles in a box taken once each, the road network's
// links near a point), every truncation and random damage refused or read without a fault (run under
// ASan/UBSan), and, given a converted level (.bmap, never in git), its numbers, its spawns standing on
// something and the queries' cost.
//   c++ -std=c++17 -O1 -g -fsanitize=address,undefined -o test_bmap tools/test_bmap.cpp
//   test_bmap [level.bmap]
#include "../native/bmap.h"

#include <chrono>
#include <string>
#include <vector>

static int gFail = 0, gPass = 0;
#define CHECK(c, ...) do { if (c) ++gPass; else { ++gFail; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct W {
    std::vector<uint8_t> b;
    void u32(uint32_t v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 4); }
    void i32(int32_t v) { u32((uint32_t)v); }
    void f32(float v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 4); }
    void f(std::initializer_list<float> l) { for (float v : l) f32(v); }
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void pad4() { while (b.size() & 3) b.push_back(0); }
};
static void section(W& out, const char* tag, W& s) {
    s.pad4();
    out.raw(tag, 4);
    out.u32((uint32_t)s.b.size());
    out.raw(s.b.data(), s.b.size());
}

// The synthetic terrain: 5 x 5 vertices, 2 m squares from (-4, -4); y = -1 + x/2 + z/4 (a plane)
// except vertex (2, 2), raised 1 m, so its four squares show which diagonal splits them.
const uint32_t kN = 5;
const float kSq = 2, kOrgX = -4, kOrgZ = -4, kHmin = -1, kHs = 0.001f;
static float planeY(float x, float z) { return -1 + (x - kOrgX) * 0.5f + (z - kOrgZ) * 0.25f; }
static uint16_t terH(uint32_t c, uint32_t j) {
    float y = planeY(kOrgX + c * kSq, kOrgZ + j * kSq) + (c == 2 && j == 2 ? 1.0f : 0.0f);
    return (uint16_t)lroundf((y - kHmin) / kHs);
}

static std::vector<uint8_t> synthetic(bool scl = false, bool nav = false) {
    W out;
    out.raw("BMAP", 4);
    out.u32(1);
    W s;
    s.f({-10, -5, -10, 10, 10, 10, -5});
    s.u32(2);
    char name[32] = "spawn_a";
    s.f({1, 2, 1, 0.5f}); s.raw(name, 32);
    snprintf(name, sizeof name, "spawn_b");
    s.f({-1, 3, -1, 1.0f}); s.raw(name, 32);
    s.u32(1);
    section(out, "HDR1", s);
    s = W();  // one 8 x 4 texture, levels down to 1 x 1
    s.u32(1);
    s.u32(8); s.u32(4); s.u32(bmap::kEtc2Srgb); s.u32(4);
    const uint32_t sizes[4] = {16, 8, 8, 8};
    for (uint32_t z : sizes) { s.u32(z); std::vector<uint8_t> d(z, 0x55); s.raw(d.data(), z); s.pad4(); }
    section(out, "TEX1", s);
    s = W();
    s.u32(2);
    s.i32(0); s.u32(0); s.f({1, 1, 1, 1, 0.02f, 0.2f, 0, 0});
    s.i32(-1); s.u32(bmap::F_TWO_SIDED); s.f({0.5f, 0.5f, 0.5f, 1, 0.02f, 0.2f, 0, 0});
    section(out, "MAT1", s);
    s = W();  // mesh 0: a 2 x 2 quad (y up); mesh 1: one triangle
    s.u32(2);
    s.u32(4); s.u32(6); s.u32(1); s.f({0, 0, 0, 1.5f});
    const float q[4][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
    for (auto& p : q) { s.f({p[0], 0, p[1]}); int16_t n[4] = {0, 32767, 0, 0}; s.raw(n, 8); s.f({p[0], p[1]}); }
    const uint32_t qi[6] = {0, 1, 2, 2, 1, 3};
    s.raw(qi, sizeof qi);
    s.u32(0); s.u32(0); s.u32(6);
    s.u32(3); s.u32(3); s.u32(1); s.f({0, 0.3f, 0, 1});
    for (int k = 0; k < 3; ++k) { s.f({(float)k, (float)(k == 1), 0}); int16_t n[4] = {0, 0, 32767, 0}; s.raw(n, 8); s.f({0, 0}); }
    const uint32_t ti[3] = {0, 2, 1};
    s.raw(ti, sizeof ti);
    s.u32(1); s.u32(0); s.u32(3);
    section(out, "MSH1", s);
    s = W();  // shape 0: 100 px quad, 10 px triangle, nothing below 2 px; shape 1: the triangle always
    s.u32(2);
    s.u32(3); s.f32(1.5f); s.f32(100); s.u32(0); s.f32(10); s.u32(1); s.f32(2); s.u32(bmap::kNoMesh);
    s.u32(1); s.f32(1.0f); s.f32(0); s.u32(1);
    section(out, "SHP1", s);
    s = W();
    s.u32(2);
    s.u32(0); s.u32(0); s.f({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}); s.f({-1, 0, -1, 1, 0, 1});
    s.u32(1); s.u32(scl ? (uint32_t)bmap::kInstCollide : 0u); s.f({0, 0, 1, 3, 0, 1, 0, 0, -1, 0, 0, 0}); s.f({2, 0, -1, 4, 1, 1});
    section(out, "INS1", s);
    if (scl) {  // shape 1's collision mesh: a quad in its x = 0 plane, the wall z = 0, x 2..4, y 0..1 through instance 1
        s = W();
        s.u32(1);
        s.u32(1); s.u32(2);
        s.f({0, 0, -1, 0, 0, 1, 0, 1, 1});
        s.f({0, 0, -1, 0, 1, 1, 0, 1, -1});
        section(out, "SCL1", s);
    }
    s = W();
    s.u32(kN); s.f32(kSq); s.f({kOrgX, kHmin, kOrgZ}); s.f32(kHmin); s.f32(kHs);
    for (uint32_t j = 0; j < kN; ++j)
        for (uint32_t c = 0; c < kN; ++c) { uint16_t h = terH(c, j); s.raw(&h, 2); }
    s.pad4();
    std::vector<uint8_t> layer(kN * kN, 0);
    layer[3 * kN + 3 + 1] = bmap::kHole;  // square (3, 3) is a hole
    s.raw(layer.data(), layer.size());
    s.pad4();
    s.u32(1); s.i32(0); s.i32(-1); s.f({1, 2, 1, 50, 0.4f, 0.4f, 0.4f, 1});
    section(out, "TER1", s);
    s = W();  // a ground plane far below (large), a wall at x = 5 (z -6..6, two grid cells), a ramp
    s.u32(2);
    s.f({-1000, -3, -1000, -1000, -3, 1000, 1000, -3, -1000});
    s.f({1000, -3, -1000, -1000, -3, 1000, 1000, -3, 1000});
    const float small[3][9] = {{5, -3, -6, 5, 3, -6, 5, -3, 6}, {5, 3, -6, 5, 3, 6, 5, -3, 6}, {-8, -2, 6, -8, 0, 9, -5, -2, 6}};
    s.u32(3);
    for (auto& t : small) s.raw(t, 36);
    // grid: 8 m cells from (-8, -8), 3 x 3: the wall in cells (1, 0..1) (z -8..8), the ramp in (0, 1..2)
    s.f({-8, -8, 8}); s.u32(3); s.u32(3);
    std::vector<std::vector<uint32_t>> cells(9);
    for (uint32_t t = 0; t < 3; ++t) {
        float lx = 1e9f, hx = -1e9f, lz = 1e9f, hz = -1e9f;
        for (int k = 0; k < 3; ++k) { lx = fminf(lx, small[t][3 * k]); hx = fmaxf(hx, small[t][3 * k]); lz = fminf(lz, small[t][3 * k + 2]); hz = fmaxf(hz, small[t][3 * k + 2]); }
        for (int z = (int)floorf((lz + 8) / 8); z <= (int)floorf((hz + 8) / 8); ++z)
            for (int x = (int)floorf((lx + 8) / 8); x <= (int)floorf((hx + 8) / 8); ++x)
                if (x >= 0 && x < 3 && z >= 0 && z < 3) cells[x + 3 * z].push_back(t);
    }
    uint32_t at = 0;
    s.u32(0);
    for (auto& c : cells) { at += (uint32_t)c.size(); s.u32(at); }
    for (auto& c : cells) for (uint32_t t : c) s.u32(t);
    section(out, "COL1", s);
    if (nav) {  // the road network: a bend (0, 0) (10, 0) (10, 10), and a track at drivability 0.001 far off
        s = W();
        s.u32(2);
        s.u32(3); s.f32(1.0f); s.f({0, 0, 2, 10, 0, 3, 10, 10, 4});
        s.u32(2); s.f32(0.001f); s.f({-20, -20, 1, -30, -20, 1.5f});
        section(out, "NAV1", s);
    }
    s = W();
    section(out, "END1", s);
    return out.b;
}

// An aligned copy (read() wants 4-byte alignment, as an mmap gives).
struct Buf {
    uint8_t* p = nullptr;
    size_t n = 0;
    explicit Buf(const std::vector<uint8_t>& v, size_t len) : n(len) { p = (uint8_t*)aligned_alloc(16, (len + 15) & ~(size_t)15); if (len) memcpy(p, v.data(), len); }
    ~Buf() { free(p); }
};

static float refHeight(float x, float z) {
    // the terrain's own triangles, straight down: independent of height()'s interpolation
    bmap::Terrain t;
    std::vector<uint16_t> h(kN * kN);
    for (uint32_t j = 0; j < kN; ++j) for (uint32_t c = 0; c < kN; ++c) h[j * kN + c] = terH(c, j);
    t.n = kN; t.sq = kSq; t.org[0] = kOrgX; t.org[2] = kOrgZ; t.hmin = kHmin; t.hscale = kHs; t.h = h.data();
    uint32_t c = (uint32_t)floorf((x - kOrgX) / kSq), j = (uint32_t)floorf((z - kOrgZ) / kSq);
    float tr[2][9];
    bmap::terTris(t, c, j, tr);
    const float o[3] = {x, 100, z}, d[3] = {0, -1, 0};
    for (auto& v : tr) { float r = bmap::rayTri(o, d, v, 1000, nullptr); if (r >= 0) return 100 - r; }
    return NAN;
}

static void testSynthetic() {
    std::vector<uint8_t> f = synthetic();
    Buf b(f, f.size());
    bmap::Map m;
    char err[160] = "";
    bool ok = bmap::read(b.p, b.n, m, err, sizeof err);
    CHECK(ok, "synthetic map: %s", err);
    if (!ok) return;
    CHECK(m.nSpawn == 2 && m.defSpawn == 1 && !strcmp(m.spawn[1].name, "spawn_b"), "spawns");
    CHECK(m.nTex == 1 && m.tex[0].levels == 4 && m.tex[0].size[0] == 16 && m.tex[0].size[3] == 8, "texture levels");
    CHECK(m.nMat == 2 && m.mat[1].tex == -1 && m.mat[1].flags == bmap::F_TWO_SIDED, "materials");
    CHECK(m.nMesh == 2 && m.mesh[0].nIdx == 6 && m.mesh[1].v[1].p[1] == 1.0f, "meshes");
    CHECK(m.nShape == 2 && m.shape[0].nLod == 3 && m.shape[0].lod[2].mesh == bmap::kNoMesh, "shapes");
    CHECK(m.nInst == 2 && m.inst[1].m[3] == 3.0f, "instances");
    CHECK(m.ter.n == kN && fabsf(m.ter.hmax - (planeY(4, 4) + 0.0f)) < 0.01f, "terrain hmax %f", m.ter.hmax);
    CHECK(m.col.nLarge == 2 && m.col.nTri == 3, "collision");
    CHECK(bmap::trianglesAtFullDetail(m) == 2 + 1, "triangles at full detail");

    // heights: the plane, and the raised vertex's squares by their own triangles (both diagonals)
    float y, n[3];
    CHECK(bmap::height(m, -3.0f, -3.5f, &y, n) && fabsf(y - planeY(-3.0f, -3.5f)) < 0.002f, "plane height %f", y);
    CHECK(fabsf(n[0] + 0.5f / sqrtf(1.3125f)) < 1e-3f && fabsf(n[1] - 1 / sqrtf(1.3125f)) < 1e-3f, "plane normal");
    int split = 0;
    for (float x = -0.1f; x < 3.9f; x += 0.37f)
        for (float z = -0.2f; z < 3.9f; z += 0.41f) {
            if (x >= 2 && z >= 2) continue;  // the hole
            float r = refHeight(x, z);
            bool got = bmap::height(m, x, z, &y);
            CHECK(got && fabsf(y - r) < 0.002f, "height at %.2f %.2f: %f, its triangles %f", x, z, y, r);
            split += fabsf(r - planeY(x, z)) > 0.01f;
        }
    CHECK(split > 10, "the raised vertex shows");
    // the square (1, 1) is even: split (1,1)-(2,2), so its point near (2, 1) is on the low side
    CHECK(bmap::height(m, -1.9f + 4 - 4, -1.0f, &y) && fabsf(y - refHeight(-1.9f, -1.0f)) < 0.002f, "even square");
    CHECK(!bmap::height(m, 2.5f, 2.5f, &y), "the hole has no ground");
    CHECK(!bmap::height(m, -4.5f, 0, &y) && !bmap::height(m, 0, 4.5f, &y), "outside the terrain");

    // rays
    const float down[3] = {0, -1, 0}, up[3] = {0, 1, 0}, east[3] = {1, 0, 0};
    float o1[3] = {0.5f, 10, 0.5f}, nr[3];
    float t = bmap::ray(m, o1, down, 100, nr);
    CHECK(bmap::height(m, 0.5f, 0.5f, &y) && fabsf(10 - t - y) < 0.002f && nr[1] > 0.7f, "ray down onto the terrain: %f", t);
    float o2[3] = {0.5f, -2.5f, 0.5f};
    t = bmap::ray(m, o2, up, 100, nr);
    CHECK(fabsf(-2.5f + t - y) < 0.002f && nr[1] < -0.7f, "ray up into the terrain from below: %f", t);
    float o3[3] = {2.5f, 10, 2.5f};
    t = bmap::ray(m, o3, down, 100);
    CHECK(fabsf(t - 13) < 1e-3f, "ray down through the hole to the ground plane: %f", t);
    float o4[3] = {-2, 0.5f, 5}, nr4[3];
    t = bmap::ray(m, o4, east, 100, nr4);
    CHECK(fabsf(t - 7) < 1e-3f && nr4[0] < -0.99f, "ray east into the wall: %f n %f", t, nr4[0]);
    float o5[3] = {9, 0.5f, -5};
    const float west[3] = {-1, 0, 0};
    t = bmap::ray(m, o5, west, 100, nr4);
    CHECK(fabsf(t - 4) < 1e-3f && nr4[0] > 0.99f, "ray west into the wall's back: %f", t);
    t = bmap::ray(m, o5, west, 3.5f);
    CHECK(t == 3.5f, "short of the wall: maxd");
    float o6[3] = {-7, 5, 7.5f};
    t = bmap::ray(m, o6, down, 100);
    CHECK(t > 5.5f && t < 7.0f, "ray down onto the ramp: %f", t);
    const float diagD[3] = {0.6f, -0.64f, 0.48f};
    float o7[3] = {-3.9f, 4, -3.9f};
    float hitT = bmap::ray(m, o7, diagD, 100);
    float hp[3] = {o7[0] + diagD[0] * hitT, o7[1] + diagD[1] * hitT, o7[2] + diagD[2] * hitT};
    CHECK(bmap::height(m, hp[0], hp[2], &y) && fabsf(hp[1] - y) < 0.01f, "a slanted ray lands on the terrain (%f vs %f)", hp[1], y);

    // triangles in a box: the wall once each though it is in two cells; terrain squares two each
    bmap::Tri tris[64];
    bool full = false;
    const float lo1[3] = {4, -1, -7}, hi1[3] = {6, 1, 7};
    int k = bmap::trisInBox(m, lo1, hi1, tris, 64, &full);
    int wall = 0, ter = 0;
    for (int i = 0; i < k; ++i) { wall += !tris[i].terrain && tris[i].v[0] == 5; ter += tris[i].terrain; }
    CHECK(wall == 2 && !full, "the wall's two triangles once each (%d of %d)", wall, k);
    const float lo2[3] = {-3.5f, -10, -3.5f}, hi2[3] = {-0.5f, 10, -0.5f};
    k = bmap::trisInBox(m, lo2, hi2, tris, 64, &full);
    ter = 0;
    for (int i = 0; i < k; ++i) ter += tris[i].terrain;
    CHECK(ter == 2 * 4, "terrain: 2 x 2 squares, 8 triangles (%d)", ter);
    const float lo3[3] = {0.5f, -10, 0.5f}, hi3[3] = {3.5f, 10, 3.5f};
    k = bmap::trisInBox(m, lo3, hi3, tris, 64, &full);
    ter = 0;
    for (int i = 0; i < k; ++i) ter += tris[i].terrain;
    CHECK(ter == 2 * 3, "terrain with the hole: 3 squares (%d)", ter);
    for (int i = 0; i < k; ++i)
        if (tris[i].terrain) {
            const float* v = tris[i].v;
            float e1[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, e2[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
            CHECK(e1[2] * e2[0] - e1[0] * e2[2] > 0, "terrain triangles face up");
        }
    k = bmap::trisInBox(m, lo2, hi2, tris, 3, &full);
    CHECK(k == 3 && full, "stops at max");

    // damage: every truncation refused, random bytes refused or read safely
    int refused = 0;
    for (size_t len = 0; len < f.size(); ++len) {
        Buf c(f, len);
        bmap::Map x;
        if (!bmap::read(c.p ? c.p : b.p, len, x, err, sizeof err)) ++refused;
        bmap::release(x);
    }
    CHECK(refused == (int)f.size(), "every truncation refused (%d of %zu)", refused, f.size());
    uint32_t seed = 12345;
    int readOk = 0;
    for (int it = 0; it < 20000; ++it) {
        Buf c(f, f.size());
        int flips = 1 + it % 4;
        for (int j = 0; j < flips; ++j) {
            seed = seed * 1664525u + 1013904223u;
            size_t at = (seed >> 8) % f.size();
            seed = seed * 1664525u + 1013904223u;
            c.p[at] ^= (uint8_t)(1u << ((seed >> 16) & 7));
        }
        bmap::Map x;
        if (bmap::read(c.p, c.n, x, err, sizeof err)) {
            ++readOk;
            float yy;
            bmap::height(x, 0.3f, 0.7f, &yy);
            bmap::ray(x, o1, down, 100);
            bmap::ray(x, o4, east, 100);
            bmap::trisInBox(x, lo2, hi2, tris, 64);
            for (uint32_t i = 0; i < x.nInst; ++i) {
                const bmap::Shape& sh = x.shape[x.inst[i].shape];
                for (uint32_t l = 0; l < sh.nLod; ++l)
                    if (sh.lod[l].mesh != bmap::kNoMesh) {
                        const bmap::Mesh& me = x.mesh[sh.lod[l].mesh];
                        for (uint32_t s2 = 0; s2 < me.nSub; ++s2) {
                            const bmap::Sub& su = me.sub[s2];
                            volatile float sink = x.mat[su.mat].colour[0];
                            for (uint32_t q2 = su.first; q2 < su.first + su.count; ++q2) sink = me.v[me.idx[q2]].p[0];
                            (void)sink;
                        }
                    }
            }
        }
        bmap::release(x);
    }
    printf("random damage: %d of 20000 damaged copies still read (each queried)\n", readOk);
    bmap::release(m);
}

// Shape collision (SCL1, kInstCollide): instance 1 collides with its shape's mesh through its own
// matrix (Pepper Valley's 630,000 rocks and bushes), in rays and box queries; damage refused.
static void testShapeCollision() {
    char err[160];
    std::vector<uint8_t> plain = synthetic(), f = synthetic(true);
    Buf a(plain, plain.size()), b(f, f.size());
    bmap::Map m0, m;
    CHECK(bmap::read(a.p, a.n, m0, err, sizeof err) && bmap::read(b.p, b.n, m, err, sizeof err), "both maps read: %s", err);
    CHECK(m.nInstCol == 1 && m.shapeCol && m.shapeCol[1].nTri == 2 && m.shapeCol[0].nTri == 0 && m.ig.start && m.ig.dims[0] >= 1,
          "one instance collides through shape 1's 2 triangles, gridded");
    const float o[3] = {3, 0.9f, -5}, dz[3] = {0, 0, 1};
    float n[3];
    float t0 = bmap::ray(m0, o, dz, 100), t = bmap::ray(m, o, dz, 100, n);
    CHECK(fabsf(t - 5) < 1e-3f && n[2] < -0.99f, "a ray north meets the turned wall at z = 0: %f (normal %f %f %f)", t, n[0], n[1], n[2]);
    CHECK(t0 > 6, "without SCL1 it goes on to the terrain: %f", t0);
    const float o2[3] = {5, 0.5f, -5};
    CHECK(fabsf(bmap::ray(m, o2, dz, 100) - bmap::ray(m0, o2, dz, 100)) < 1e-4f, "beside the wall (x = 5): as without it");
    bmap::Tri tris[64];
    const float lo[3] = {2.5f, 0.2f, -0.2f}, hi[3] = {3.5f, 0.8f, 0.2f};
    int k = bmap::trisInBox(m, lo, hi, tris, 64), k0 = bmap::trisInBox(m0, lo, hi, tris, 64);
    int wall = 0;
    for (int i = 0; i < bmap::trisInBox(m, lo, hi, tris, 64); ++i)
        if (!tris[i].terrain && fabsf(tris[i].v[2]) < 1e-5f && fabsf(tris[i].v[5]) < 1e-5f && fabsf(tris[i].v[8]) < 1e-5f) ++wall;
    CHECK(wall == 2 && k == k0 + 2, "the box round the wall gets its 2 triangles, in the world, once each (%d, %d vs %d)", wall, k, k0);
    const float lo3[3] = {-3.5f, 0.2f, -0.2f}, hi3[3] = {-2.5f, 0.8f, 0.2f};
    CHECK(bmap::trisInBox(m, lo3, hi3, tris, 64) == bmap::trisInBox(m0, lo3, hi3, tris, 64), "a box away from it: as without it");
    bmap::release(m0);
    bmap::release(m);

    // refused: an unknown instance flag, a colliding instance whose shape has no SCL1 triangles, an
    // SCL1 naming a shape that is not there, every truncation of the file
    auto refusedWith = [&](std::vector<uint8_t> v, const char* what) {
        Buf c(v, v.size());
        bmap::Map x;
        bool ok = bmap::read(c.p, c.n, x, err, sizeof err);
        bmap::release(x);
        CHECK(!ok, "refused: %s (%s)", what, ok ? "read" : err);
    };
    auto find = [](const std::vector<uint8_t>& v, const char* tag) {
        for (size_t i = 8; i + 4 <= v.size(); ++i) if (!memcmp(v.data() + i, tag, 4)) return i;
        return (size_t)0;
    };
    size_t ins = find(f, "INS1"), scl = find(f, "SCL1");
    std::vector<uint8_t> v = f;
    v[ins + 8 + 4 + 80 + 4] = 2;  // instance 1's flags: 2, not known
    refusedWith(v, "an instance's flags are not understood");
    v = plain;
    v[find(plain, "INS1") + 8 + 4 + 80 + 4] = 1;  // collides, but no SCL1
    refusedWith(v, "a colliding instance without SCL1 triangles");
    v = f;
    v[scl + 8 + 4] = 7;  // SCL1 names shape 7 (of 2)
    refusedWith(v, "SCL1 names a shape that is not there");
    int refused = 0;
    for (size_t len = 0; len < f.size(); ++len) {
        Buf c(f, len);
        bmap::Map x;
        if (!bmap::read(c.p ? c.p : b.p, len, x, err, sizeof err)) ++refused;
        bmap::release(x);
    }
    CHECK(refused == (int)f.size(), "every truncation of the SCL1 map refused (%d of %zu)", refused, f.size());
}

// The road network (NAV1, the minimap's roads): read back and queried, the rest of the map as without
// it, a map without it as before, damage refused or read safely.
static void testNav() {
    char err[160] = "";
    std::vector<uint8_t> plain = synthetic(), f = synthetic(false, true);
    Buf a(plain, plain.size()), b(f, f.size());
    bmap::Map m0, m;
    bool ok0 = bmap::read(a.p, a.n, m0, err, sizeof err), ok = bmap::read(b.p, b.n, m, err, sizeof err);
    CHECK(ok0 && ok, "both maps read: %s", err);
    if (!ok0 || !ok) { bmap::release(m0); bmap::release(m); return; }
    float seg[6 * 8];
    CHECK(!bmap::hasNav(m0) && m0.nNav == 0 && bmap::navSegments(m0, 5, 0, 100, seg, 8) == 0, "without NAV1: no road network, no links");
    CHECK(m.nTex == m0.nTex && m.nMat == m0.nMat && m.nMesh == m0.nMesh && m.nShape == m0.nShape && m.nInst == m0.nInst &&
          m.ter.n == m0.ter.n && m.col.nLarge == m0.col.nLarge && m.col.nTri == m0.col.nTri && m.nSpawn == m0.nSpawn,
          "with NAV1 the rest of the map reads as without it");
    CHECK(bmap::hasNav(m) && m.nNav == 2 && m.nNavNode == 5, "NAV1: 2 roads, 5 nodes (%u, %u)", m.nNav, m.nNavNode);
    CHECK(m.nav[0].nNode == 3 && m.nav[0].drivability == 1.0f && m.nav[0].node[3] == 10 && m.nav[0].node[8] == 4 &&
          m.nav[1].nNode == 2 && m.nav[1].drivability == 0.001f && m.nav[1].node[3] == -30 && m.nav[1].node[5] == 1.5f,
          "NAV1 read back as written");
    bool full = true;
    int k = bmap::navSegments(m, 5, 1, 2, seg, 8, &full);
    CHECK(k == 1 && !full && seg[0] == 0 && seg[1] == 0 && seg[2] == 10 && seg[3] == 0 && seg[4] == 3 && seg[5] == 1.0f,
          "1 m from the bend's first link: (0, 0)-(10, 0), radius 3 (its larger node's), drivability 1 (%d)", k);
    k = bmap::navSegments(m, 11, 5, 1.5f, seg, 8);
    CHECK(k == 1 && seg[0] == 10 && seg[1] == 0 && seg[2] == 10 && seg[3] == 10 && seg[4] == 4, "1 m from its second link (%d)", k);
    CHECK(bmap::navSegments(m, 10.5f, -0.5f, 1, seg, 8) == 2, "beside the bend's corner: both its links");
    CHECK(bmap::navSegments(m, 5, 5, 4.9f, seg, 8) == 0 && bmap::navSegments(m, 5, 5, 5.1f, seg, 8) == 2,
          "inside the bend, 5 m from both links: none within 4.9 m, both within 5.1 m");
    k = bmap::navSegments(m, -25, -21, 1.5f, seg, 8);
    CHECK(k == 1 && seg[4] == 1.5f && seg[5] == 0.001f, "the track: its own drivability (%d)", k);
    k = bmap::navSegments(m, 0, 0, 1000, seg, 8, &full);
    CHECK(k == 3 && !full, "all three links within 1 km (%d)", k);
    k = bmap::navSegments(m, 0, 0, 1000, seg, 2, &full);
    CHECK(k == 2 && full, "stops at max (%d)", k);
    CHECK(bmap::navSegments(m, 500, 500, 10, seg, 8) == 0, "far from every road: none");
    CHECK(bmap::navSegments(m, 5, 1, -1, seg, 8) == 0 && bmap::navSegments(m, 5, 1, NAN, seg, 8) == 0 &&
          bmap::navSegments(m, NAN, 1, 5, seg, 8) == 0 && bmap::navSegments(m, 5, 1, INFINITY, seg, 8) == 0,
          "a negative, NaN or infinite radius, a NaN position: none");
    bmap::release(m0);
    bmap::release(m);

    // refused: a road of one node, a negative radius, a node or drivability not a number, a drivability
    // below 0, more roads than the section holds, bytes left over, a road past its section, NAV1 twice
    size_t at = 0;
    for (size_t i = 8; i + 4 <= f.size(); ++i) if (!memcmp(f.data() + i, "NAV1", 4)) { at = i; break; }
    const size_t p = at + 8;  // payload: roads, road 0 (nodes, drivability, 3 nodes), road 1 at p + 48
    auto refusedWith = [&](std::vector<uint8_t> v, const char* what) {
        Buf c(v, v.size());
        bmap::Map x;
        bool got = bmap::read(c.p, c.n, x, err, sizeof err);
        bmap::release(x);
        CHECK(!got, "NAV1 refused: %s (%s)", what, got ? "read" : err);
    };
    auto putU = [](std::vector<uint8_t>& v, size_t o, uint32_t u) { memcpy(v.data() + o, &u, 4); };
    auto putF = [](std::vector<uint8_t>& v, size_t o, float x) { memcpy(v.data() + o, &x, 4); };
    CHECK(at && !memcmp(f.data() + p + 80, "END1", 4), "NAV1 is the last section before END1");
    std::vector<uint8_t> v = f;
    putU(v, p + 4, 1);
    refusedWith(v, "a road of one node");
    v = f; putF(v, p + 20, -1.0f);
    refusedWith(v, "a negative radius");
    v = f; putF(v, p + 36, NAN);
    refusedWith(v, "a node's x not a number");
    v = f; putF(v, p + 8, NAN);
    refusedWith(v, "a drivability not a number");
    v = f; putF(v, p + 52, -0.5f);
    refusedWith(v, "a drivability below 0");
    v = f; putU(v, p, 3);
    refusedWith(v, "3 roads in a section of 2");
    v = f; putU(v, p, 1);
    refusedWith(v, "1 road and bytes left over");
    v = f; putU(v, p + 48, 3);
    refusedWith(v, "a road past its section");
    v = f; putU(v, p, 0xffffffffu);
    refusedWith(v, "a road count of 4 billion");
    v = f;
    v.insert(v.begin() + (long)at, f.begin() + (long)at, f.begin() + (long)p + 80);
    refusedWith(v, "NAV1 twice");
    v = f;
    memcpy(v.data() + at, "NAVX", 4);  // an unknown tag: a newer section this reader skips
    {
        Buf c(v, v.size());
        bmap::Map x;
        CHECK(bmap::read(c.p, c.n, x, err, sizeof err) && !bmap::hasNav(x), "an unknown tag in its place is skipped: no road network");
        bmap::release(x);
    }
    int refused = 0;
    for (size_t len = 0; len < f.size(); ++len) {
        Buf c(f, len);
        bmap::Map x;
        if (!bmap::read(c.p ? c.p : b.p, len, x, err, sizeof err)) ++refused;
        bmap::release(x);
    }
    CHECK(refused == (int)f.size(), "every truncation of the NAV1 map refused (%d of %zu)", refused, f.size());
    uint32_t seed = 99;
    int readOk = 0;
    for (int it = 0; it < 5000; ++it) {  // bytes of NAV1 (its tag, length and roads) changed at random
        Buf c(f, f.size());
        for (int j = 0; j < 1 + it % 3; ++j) {
            seed = seed * 1664525u + 1013904223u;
            size_t o = at + (seed >> 8) % (8 + 80);
            seed = seed * 1664525u + 1013904223u;
            c.p[o] ^= (uint8_t)(1u << ((seed >> 16) & 7));
        }
        bmap::Map x;
        if (bmap::read(c.p, c.n, x, err, sizeof err)) {
            ++readOk;
            float big[6 * 16];
            bmap::navSegments(x, 0, 0, 1e6f, big, 16);
            volatile float sink = 0;
            for (uint32_t i = 0; i < x.nNav; ++i)
                for (uint32_t q = 0; q < x.nav[i].nNode * 3; ++q) sink = x.nav[i].node[q];
            (void)sink;
        }
        bmap::release(x);
    }
    printf("NAV1 damage: %d of 5000 damaged copies still read (each queried)\n", readOk);
}

static void testFile(const char* path) {
    FILE* fp = fopen(path, "rb");
    CHECK(fp != nullptr, "cannot open %s", path);
    if (!fp) return;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    std::vector<uint8_t> v((size_t)size);
    CHECK(fread(v.data(), 1, v.size(), fp) == v.size(), "read %s", path);
    fclose(fp);
    Buf b(v, v.size());
    bmap::Map m;
    char err[160] = "";
    auto t0 = std::chrono::steady_clock::now();
    bool ok = bmap::read(b.p, b.n, m, err, sizeof err);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ok, "%s: %s", path, err);
    if (!ok) return;
    printf("%s: %.1f MB read and checked in %.1f ms: %u textures, %u materials, %u meshes, %u shapes, %u instances, "
           "%llu triangles at full detail, terrain %u x %u at %.1f m (%.1f..%.1f), %u + %u collision triangles, %u spawns\n",
           path, size / 1e6, ms, m.nTex, m.nMat, m.nMesh, m.nShape, m.nInst, (unsigned long long)bmap::trianglesAtFullDetail(m),
           m.ter.n, m.ter.n, m.ter.sq, m.ter.hmin, m.ter.hmax, m.col.nLarge, m.col.nTri, m.nSpawn);
    const float down[3] = {0, -1, 0};
    for (uint32_t i = 0; i < m.nSpawn; ++i) {
        const bmap::Spawn& s = m.spawn[i];
        float o[3] = {s.pos[0], s.pos[1] + 1.0f, s.pos[2]};
        float t = bmap::ray(m, o, down, 50);
        CHECK(t < 4.0f, "spawn %s stands on something (ground %.2f m below)", s.name, t - 1.0f);
        printf("  spawn %-16s %8.2f %7.2f %8.2f: ground %.2f m below\n", s.name, s.pos[0], s.pos[1], s.pos[2], t - 1.0f);
    }
    // cost: the player's rays (short, round the default spawn) and a car's box
    const bmap::Spawn& s0 = m.spawn[m.defSpawn];
    uint32_t seed = 7;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
    int hits = 0;
    t0 = std::chrono::steady_clock::now();
    const int kRays = 200000;
    for (int i = 0; i < kRays; ++i) {
        float o[3] = {s0.pos[0] + (rnd() - 0.5f) * 200, s0.pos[1] + 1 + rnd() * 2, s0.pos[2] + (rnd() - 0.5f) * 200};
        float a = rnd() * 6.2831853f, e = (rnd() - 0.7f) * 3.0f;
        float d[3] = {cosf(a) * cosf(e), sinf(e), sinf(a) * cosf(e)};
        hits += bmap::ray(m, o, d, 2.0f) < 2.0f;
    }
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kRays;
    printf("  2 m rays round the default spawn: %.2f us each, %d%% hit\n", us, hits * 100 / kRays);
    std::vector<bmap::Tri> tris(4096);
    t0 = std::chrono::steady_clock::now();
    long total = 0;
    int maxN = 0;
    const int kBoxes = 5000;
    for (int i = 0; i < kBoxes; ++i) {
        float cx = s0.pos[0] + (rnd() - 0.5f) * 400, cz = s0.pos[2] + (rnd() - 0.5f) * 400, cy;
        if (!bmap::height(m, cx, cz, &cy)) cy = s0.pos[1];
        const float lo[3] = {cx - 3.5f, cy - 1.5f, cz - 3.5f}, hi[3] = {cx + 3.5f, cy + 2.5f, cz + 3.5f};
        int k = bmap::trisInBox(m, lo, hi, tris.data(), (int)tris.size());
        total += k;
        maxN = k > maxN ? k : maxN;
    }
    us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kBoxes;
    printf("  car-sized boxes: %.1f us each, %ld triangles on average, %d at most\n", us, total / kBoxes, maxN);
    if (bmap::hasNav(m)) {  // the minimap's roads round the default spawn, and what a query costs
        std::vector<float> seg(6 * 8192);
        bool full = false;
        int k = 0;
        const int kQueries = 200;
        t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kQueries; ++i) k = bmap::navSegments(m, s0.pos[0], s0.pos[2], 300, seg.data(), 8192, &full);
        us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kQueries;
        CHECK(m.nNav > 0 && !full, "NAV1: %u roads, %u nodes; %d links within 300 m of the default spawn", m.nNav, m.nNavNode, k);
        int cls[3] = {0, 0, 0};
        for (uint32_t i = 0; i < m.nNav; ++i) {
            double d = m.nav[i].drivability;  // in double, as the app's JavaScript compares
            ++cls[d <= 0.1 ? 0 : (d < 0.9 ? 1 : 2)];
        }
        printf("  NAV1: %u roads (drivability <= 0.1: %d, 0.1-0.9: %d, >= 0.9: %d), %u nodes; %d links within 300 m of %s, %.1f us a query\n",
               m.nNav, cls[0], cls[1], cls[2], m.nNavNode, k, s0.name, us);
    } else {
        printf("  no NAV1 (converted before v84): no road network\n");
    }
    bmap::release(m);
}

int main(int argc, char** argv) {
    testSynthetic();
    testShapeCollision();
    testNav();
    if (argc > 1) testFile(argv[1]);
    printf("test_bmap: %d passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}
