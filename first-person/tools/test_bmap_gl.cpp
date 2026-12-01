// Runs the BeamNG map renderer (native/bmap_gl.h) on a headless EGL/GLES 3 context, the way the game
// calls it: a synthetic map drawn into a G-buffer with the engine's five outputs, and forward.
// Checks the detail level BeamNG would draw at each distance (and nothing below a nulldetail),
// the draw distance, a mirrored instance (drawn, its normal to the camera), glass (its opacity's
// share of pixels), the terrain (its materials' colours blended, its normal), and that every GL state
// is put back. Given a converted level (.bmap, never in git) it draws views of it into images
// (albedo lit by a sun, for a look) and reports what each frame drew.
//   c++ -std=c++17 tools/test_bmap_gl.cpp -lEGL -lGLESv2 ; EGL_PLATFORM=surfaceless test_bmap_gl [level.bmap out-prefix]
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

#define LOG(...) (printf(__VA_ARGS__), printf("\n"))
#include "../native/softbody.h"
#include "../native/softbody_gl.h"
#include "../native/bmap.h"
#include "../native/bmap_gl.h"
#include "bmap_writer.h"

static int failures, passes;
#define CHECK(c, ...) do { if (c) ++passes; else { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static int W = 320, H = 240;

// column-major 4x4
struct M4 { float m[16]; };
static M4 mul(const M4& a, const M4& b) {
    M4 r;
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
static M4 perspective(float fovY, float aspect, float n, float f) {
    M4 p = {};
    float t = 1.0f / tanf(fovY * 0.5f);
    p.m[0] = t / aspect; p.m[5] = t; p.m[10] = (f + n) / (n - f); p.m[11] = -1; p.m[14] = 2 * f * n / (n - f);
    return p;
}
static M4 lookAt(const float* e, const float* c) {
    float f[3] = {c[0] - e[0], c[1] - e[1], c[2] - e[2]};
    float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float& v : f) v /= l;
    float up[3] = {0, 1, 0};
    float s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float& v : s) v /= l;
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    M4 v = {};
    v.m[0] = s[0]; v.m[4] = s[1]; v.m[8] = s[2];
    v.m[1] = u[0]; v.m[5] = u[1]; v.m[9] = u[2];
    v.m[2] = -f[0]; v.m[6] = -f[1]; v.m[10] = -f[2];
    v.m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]);
    v.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    v.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    v.m[15] = 1;
    return v;
}
static M4 viewProj(const float* eye, const float* at, float far = 2000) { return mul(perspective(1.0471976f, (float)W / H, 0.1f, far), lookAt(eye, at)); }

struct GBuf {
    GLuint fb = 0, tgt[5] = {}, depth = 0;
    void make() {
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glGenTextures(5, tgt);
        GLenum bufs[5];
        for (int i = 0; i < 5; ++i) {
            glBindTexture(GL_TEXTURE_2D, tgt[i]);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, tgt[i], 0);
            bufs[i] = GL_COLOR_ATTACHMENT0 + i;
        }
        glGenRenderbuffers(1, &depth);
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        glDrawBuffers(5, bufs);
        glViewport(0, 0, W, H);
    }
    void clear() {
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glClearColor(0, 0, 0, 0);
        glClearDepthf(1);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
    }
    void read(int target, std::vector<uint8_t>& px) {
        px.resize((size_t)W * H * 4);
        glReadBuffer(GL_COLOR_ATTACHMENT0 + target);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    }
    void free_() {
        glDeleteTextures(5, tgt);
        glDeleteRenderbuffers(1, &depth);
        glDeleteFramebuffers(1, &fb);
    }
};

static void project(const M4& vp, float x, float y, float z, int* px, int* py) {
    float c[4];
    for (int r = 0; r < 4; ++r) c[r] = vp.m[r] * x + vp.m[4 + r] * y + vp.m[8 + r] * z + vp.m[12 + r];
    *px = (int)((c[0] / c[3] * 0.5f + 0.5f) * W);
    *py = (int)((c[1] / c[3] * 0.5f + 0.5f) * H);
}
static const uint8_t* at(const std::vector<uint8_t>& px, int x, int y) { return &px[((size_t)y * W + x) * 4]; }

// ---- the synthetic map ---------------------------------------------------------------------------
static bmap::Vert vert(float x, float y, float z, float nx, float ny, float nz) {
    bmap::Vert v = {};
    v.p[0] = x; v.p[1] = y; v.p[2] = z;
    v.n[0] = (int16_t)lroundf(nx * 32767); v.n[1] = (int16_t)lroundf(ny * 32767); v.n[2] = (int16_t)lroundf(nz * 32767);
    return v;
}
// a 2 x 2 quad in the x/y plane facing +z (towards a camera on +z)
static BmapSpec::Mesh quadMesh(uint32_t mat) {
    BmapSpec::Mesh m;
    m.v = {vert(-1, -1, 0, 0, 0, 1), vert(1, -1, 0, 0, 0, 1), vert(-1, 1, 0, 0, 0, 1), vert(1, 1, 0, 0, 0, 1)};
    m.idx = {0, 1, 2, 2, 1, 3};
    m.sub = {{mat, 0, 6}};
    return m;
}
static bmap::Inst inst(uint32_t shape, float x, float y, float z, float sx = 1) {
    bmap::Inst in = {};
    in.shape = shape;
    const float m[12] = {sx, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z};
    memcpy(in.m, m, sizeof m);
    in.lo[0] = x - 1; in.lo[1] = y - 1; in.lo[2] = z - 0.01f;
    in.hi[0] = x + 1; in.hi[1] = y + 1; in.hi[2] = z + 0.01f;
    return in;
}
static bmap::Mat colourMat(float r, float g, float b, float a, uint32_t flags) {
    bmap::Mat m = {};
    m.tex = -1;
    m.flags = flags;
    m.colour[0] = r; m.colour[1] = g; m.colour[2] = b; m.colour[3] = a;
    m.base[0] = 0.02f; m.base[1] = 0.2f;
    return m;
}

static std::vector<uint8_t> syntheticMap() {
    BmapSpec sp;
    sp.n = 129;
    sp.sq = 1;
    sp.org[0] = -64;
    sp.org[1] = -64;
    sp.h.assign((size_t)sp.n * sp.n, 0.0f);
    sp.layer.assign((size_t)sp.n * sp.n, 0);
    for (uint32_t j = 0; j < sp.n; ++j)
        for (uint32_t i = 64; i < sp.n; ++i) sp.layer[(size_t)j * sp.n + i] = 1;  // x >= 0: material 1
    sp.terColour = {0.2f, 0.6f, 0.2f, 0.7f, 0.7f, 0.7f};  // green, grey (sRGB)
    // one ETC2 + EAC block of sRGB (43, 208, 59, 255) for the 4x4, 2x2 and 1x1 levels (test_softbody_gl's)
    static const uint8_t block[16] = {0xff, 0, 0, 0, 0, 0, 0, 0, 0x28, 0xc8, 0x38, 0x02, 0, 0, 0, 0};
    BmapSpec::Tex tx;
    tx.w = tx.h = 4;
    tx.format = bmap::kEtc2SrgbAlpha;
    for (int l = 0; l < 3; ++l) tx.levels.push_back(std::vector<uint8_t>(block, block + 16));
    sp.tex.push_back(tx);
    sp.mats = {colourMat(1, 0, 0, 1, 0), colourMat(0, 1, 0, 1, 0), colourMat(1, 1, 1, 0.25f, bmap::F_GLASS), colourMat(0, 0, 1, 1, 0), colourMat(1, 1, 1, 1, 0)};
    sp.mats[4].tex = 0;
    sp.meshes = {quadMesh(0), quadMesh(1), quadMesh(2), quadMesh(3), quadMesh(4)};
    // shape 0: red from 30 px, green from 10 px, nothing below 3 px (a nulldetail); 1: glass; 2: blue
    // always; 3: textured always
    sp.shapes = {{1.4142f, {{30, 0}, {10, 1}, {3, bmap::kNoMesh}}}, {1.4142f, {{0, 2}}}, {1.4142f, {{0, 3}}}, {1.4142f, {{0, 4}}}};
    sp.inst = {inst(0, -3, 1.5f, -5),    // near: red
               inst(0, 0, 1.5f, -10),    // middle: green
               inst(0, 12, 1.5f, -60),   // far: below 10 px, the nulldetail: nothing
               inst(2, 6, 1.5f, -10, -1),  // mirrored (x scale -1): still drawn, facing the camera
               inst(1, -4, 5, -8),       // glass (clear of the others on screen)
               inst(2, 0, 20, -300),     // beyond the draw distance (200 m) in the first frames
               inst(2, 0, 1.5f, 30),     // behind the camera
               inst(3, 3, 3.5f, -9)};    // textured
    return writeBmap(sp);
}

static float srgbToLinear(float c) { return powf(c, 2.2f); }

static void testSynthetic() {
    std::vector<uint8_t> bytes = syntheticMap();
    uint8_t* al = (uint8_t*)aligned_alloc(16, (bytes.size() + 15) & ~(size_t)15);
    memcpy(al, bytes.data(), bytes.size());
    bmap::Map m;
    char err[160] = "";
    bool ok = bmap::read(al, bytes.size(), m, err, sizeof err);
    CHECK(ok, "synthetic map reads: %s", err);
    if (!ok) return;
    GBuf gb;
    gb.make();
    const float eye[3] = {0, 1.5f, 0}, look[3] = {0, 1.5f, -10};
    M4 vp = viewProj(eye, look);
    bmgl::gView = bmgl::View();
    bmgl::gView.drawDist = 200;
    // GL state to be put back
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    glFrontFace(GL_CW);
    GLuint someTex;
    glGenTextures(1, &someTex);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, someTex);
    glActiveTexture(GL_TEXTURE1);
    gb.clear();
    bmgl::draw(m, 1, false, vp.m, vp.m, vp.m, nullptr, 7);
    CHECK(glGetError() == GL_NO_ERROR, "no GL error drawing");
    GLint cull = 0, cullMode = 0, front = 0, active = 0, tex3 = 0;
    cull = glIsEnabled(GL_CULL_FACE);
    glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
    glGetIntegerv(GL_FRONT_FACE, &front);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE3);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex3);
    glActiveTexture(GL_TEXTURE1);
    CHECK(cull && cullMode == GL_FRONT && front == GL_CW && active == GL_TEXTURE1 && (GLuint)tex3 == someTex, "GL state put back");
    printf("synthetic: %d instances, %d triangles, %d draws, %d terrain chunks (%d triangles)\n", bmgl::gStats.inst, bmgl::gStats.tris,
           bmgl::gStats.draws, bmgl::gStats.chunks, bmgl::gStats.terTris);
    CHECK(bmgl::gStats.inst == 5, "5 instances drawn (near, middle, mirrored, glass, textured): %d", bmgl::gStats.inst);
    if (getenv("BMGL_DEBUG"))
        for (int b = 0; b < 2 * (int)m.nMesh; ++b)
            if (bmgl::gGpu.count[b])
                printf("  bucket %d (mesh %d%s): %d at slot %d, first at %.1f %.1f %.1f\n", b, b / 2, (b & 1) ? " mirrored" : "", bmgl::gGpu.count[b],
                       bmgl::gGpu.first[b], bmgl::gGpu.rows[12 * bmgl::gGpu.first[b] + 3], bmgl::gGpu.rows[12 * bmgl::gGpu.first[b] + 7],
                       bmgl::gGpu.rows[12 * bmgl::gGpu.first[b] + 11]);
    std::vector<uint8_t> alb, nrm;
    gb.read(0, alb);
    gb.read(3, nrm);
    if (getenv("BMGL_DEBUG")) {
        FILE* df = fopen("/tmp/maps/synthetic-albedo.ppm", "wb");
        fprintf(df, "P6\n%d %d\n255\n", W, H);
        for (int yy = H - 1; yy >= 0; --yy)
            for (int xx = 0; xx < W; ++xx) fwrite(at(alb, xx, yy), 1, 3, df);
        fclose(df);
    }
    int x, y;
    project(vp, -3, 1.5f, -5, &x, &y);
    const uint8_t* p = at(alb, x, y);
    CHECK(p[0] > 240 && p[1] < 10 && p[2] < 10, "near: the 30 px level (red): %d %d %d", p[0], p[1], p[2]);
    const uint8_t* q = at(nrm, x, y);
    CHECK(abs(q[2] - 255) < 3 && abs(q[0] - 128) < 3 && abs(q[1] - 128) < 3, "near: its normal faces the camera: %d %d %d", q[0], q[1], q[2]);
    project(vp, 0, 1.5f, -10, &x, &y);
    p = at(alb, x, y);
    CHECK(p[1] > 240 && p[0] < 10, "middle: the 10 px level (green): %d %d %d", p[0], p[1], p[2]);
    project(vp, 12, 1.5f, -60, &x, &y);
    p = at(alb, x, y);
    CHECK(!(p[0] > 200 && p[1] < 50) && !(p[1] > 200 && p[0] < 50), "far: below every level, the nulldetail: nothing (%d %d %d)", p[0], p[1], p[2]);
    project(vp, 6, 1.5f, -10, &x, &y);
    p = at(alb, x, y);
    q = at(nrm, x, y);
    CHECK(p[2] > 240 && p[0] < 10 && q[2] > 250, "mirrored: drawn, normal to the camera: %d %d %d / %d", p[0], p[1], p[2], q[2]);
    // glass: about a quarter of its pixels kept (white), the rest show what is behind
    int gx0, gy0, gx1, gy1, kept = 0, all = 0;
    project(vp, -4.8f, 4.2f, -8, &gx0, &gy0);
    project(vp, -3.2f, 5.8f, -8, &gx1, &gy1);
    for (int yy = gy0; yy < gy1; ++yy)
        for (int xx = gx0; xx < gx1; ++xx) { ++all; kept += at(alb, xx, yy)[0] > 240 && at(alb, xx, yy)[1] > 240 && at(alb, xx, yy)[2] > 240; }
    CHECK(all > 50 && kept > all / 8 && kept < all * 3 / 8, "glass keeps its opacity's share: %d of %d", kept, all);
    if (!(kept > all / 8)) {
        project(vp, -4, 5, -8, &x, &y);
        p = at(alb, x, y);
        q = at(nrm, x, y);
        printf("  glass centre: albedo %d %d %d %d normal %d %d %d\n", p[0], p[1], p[2], p[3], q[0], q[1], q[2]);
    }
    // the textured quad: the block's sRGB (43, 208, 59) read linear
    project(vp, 3, 3.5f, -9, &x, &y);
    p = at(alb, x, y);
    CHECK(abs(p[0] - 6) < 4 && abs(p[1] - 160) < 8 && abs(p[2] - 11) < 4, "textured: the texture's colour, linear: %d %d %d", p[0], p[1], p[2]);
    // terrain: green left (x < 0), grey right; normal up
    project(vp, -4, 0, -12, &x, &y);
    p = at(alb, x, y);
    float g = srgbToLinear(0.6f) * 255;
    CHECK(fabsf(p[1] - g) < 6 && p[1] > p[0] + 20, "terrain material 0 (green): %d %d %d, expected g %.0f", p[0], p[1], p[2], g);
    project(vp, 4, 0, -12, &x, &y);
    p = at(alb, x, y);
    float gr = srgbToLinear(0.7f) * 255;
    CHECK(fabsf(p[0] - gr) < 6 && abs(p[0] - p[1]) < 4, "terrain material 1 (grey): %d %d %d, expected %.0f", p[0], p[1], p[2], gr);
    q = at(nrm, x, y);
    CHECK(abs(q[1] - 255) < 3, "terrain normal up: %d %d %d", q[0], q[1], q[2]);
    // the draw distance: the blue quad 300 m away appears at 400 m
    bmgl::gView.drawDist = 400;
    gb.clear();
    bmgl::draw(m, 1, false, vp.m, vp.m, vp.m, nullptr, 8);
    CHECK(bmgl::gStats.inst == 6, "with 400 m the far quad is drawn too: %d", bmgl::gStats.inst);
    // detail: halved, the middle quad drops to nothing drawn (5 px -> the nulldetail), near goes green
    bmgl::gView.drawDist = 200;
    bmgl::gView.detail = 0.5f;
    gb.clear();
    bmgl::draw(m, 1, false, vp.m, vp.m, vp.m, nullptr, 9);
    gb.read(0, alb);
    project(vp, -3, 1.5f, -5, &x, &y);
    p = at(alb, x, y);
    CHECK(p[1] > 240 && p[0] < 10, "detail 0.5: near drops to the 10 px level: %d %d %d", p[0], p[1], p[2]);
    bmgl::gView = bmgl::View();
    // forward (the mesh renderer): drawn lit into one target
    GLuint fwd, ftex, fdep;
    glGenFramebuffers(1, &fwd);
    glBindFramebuffer(GL_FRAMEBUFFER, fwd);
    glGenTextures(1, &ftex);
    glBindTexture(GL_TEXTURE_2D, ftex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ftex, 0);
    glGenRenderbuffers(1, &fdep);
    glBindRenderbuffer(GL_RENDERBUFFER, fdep);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fdep);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const float light[12] = {0.3f, 0.3f, 0.3f, 1, 1, 1, 0, 0, 1, 1.0f, 1 / 2.2f, 1.0f};
    bmgl::draw(m, 1, true, vp.m, vp.m, vp.m, light, 10);
    CHECK(glGetError() == GL_NO_ERROR, "no GL error forward");
    std::vector<uint8_t> fpx((size_t)W * H * 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, fpx.data());
    project(vp, -3, 1.5f, -5, &x, &y);
    p = at(fpx, x, y);
    CHECK(p[0] > 120 && p[1] < 40, "forward: the near quad lit red: %d %d %d", p[0], p[1], p[2]);
    // another load (generation) uploads again
    bmgl::draw(m, 2, true, vp.m, vp.m, vp.m, light, 11);
    CHECK(bmgl::gGpu.gen == 2 && bmgl::gGpu.ready, "another load: uploaded again");
    bmgl::forget();
    CHECK(!bmgl::gGpu.ready && glGetError() == GL_NO_ERROR, "forgotten cleanly");
    glDeleteFramebuffers(1, &fwd);
    glDeleteTextures(1, &ftex);
    glDeleteRenderbuffers(1, &fdep);
    glDeleteTextures(1, &someTex);
    gb.free_();
    bmap::release(m);
    free(al);
}

// ---- a real level: views into images -----------------------------------------------------------
static void writeImage(const char* path, GBuf& gb) {
    std::vector<uint8_t> alb, nrm;
    gb.read(0, alb);
    gb.read(3, nrm);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    const float L[3] = {0.45f, 0.8f, 0.4f};
    const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    std::vector<uint8_t> row((size_t)W * 3);
    for (int y = H - 1; y >= 0; --y) {
        for (int x = 0; x < W; ++x) {
            const uint8_t* a = at(alb, x, y);
            const uint8_t* n = at(nrm, x, y);
            float c[3];
            if (a[3] == 0) { c[0] = 0.62f; c[1] = 0.74f; c[2] = 0.9f; }
            else {
                float nv[3] = {n[0] / 127.5f - 1, n[1] / 127.5f - 1, n[2] / 127.5f - 1};
                float d = fmaxf(0.0f, (nv[0] * L[0] + nv[1] * L[1] + nv[2] * L[2]) / ll);
                for (int k = 0; k < 3; ++k) c[k] = powf(fminf(1.0f, a[k] / 255.0f * (0.35f + 0.9f * d)), 1 / 2.2f);
            }
            for (int k = 0; k < 3; ++k) row[(size_t)x * 3 + k] = (uint8_t)(c[k] * 255 + 0.5f);
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
}

static void testLevel(const char* path, const char* prefix) {
    FILE* f = fopen(path, "rb");
    if (!f) { CHECK(false, "cannot open %s", path); return; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* al = (uint8_t*)aligned_alloc(16, ((size_t)size + 15) & ~(size_t)15);
    bool rd = fread(al, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    bmap::Map m;
    char err[160] = "";
    if (!rd || !bmap::read(al, (size_t)size, m, err, sizeof err)) { CHECK(false, "%s: %s", path, err); free(al); return; }
    if (getenv("BMGL_NOTEX"))
        for (uint32_t i = 0; i < m.nMat; ++i) ((bmap::Mat*)m.mat)[i].tex = -1;
    if (getenv("BMGL_TEXDEBUG")) {
        // one texture drawn over a 256 x 256 target with a minimal shader
        int ti = atoi(getenv("BMGL_TEXDEBUG"));
        GLuint t;
        glGenTextures(1, &t);
        bmgl::uploadTex2D(t, m.tex[ti]);
        printf("texture %d uploaded: GL error 0x%x\n", ti, glGetError());
        const char* vs = "#version 300 es\nout vec2 uv; void main() { vec2 p = vec2((gl_VertexID & 1) * 4 - 1, (gl_VertexID >> 1) * 4 - 1); uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0, 1); }";
        const char* fs = "#version 300 es\nprecision highp float; in vec2 uv; uniform sampler2D t; out vec4 o; void main() { o = vec4(texture(t, uv * 3.0).rgb, 1.0); }";
        bmgl::Prog pr = {};
        bool ok = bmgl::link(pr, vs, fs);
        GLuint fb, ct;
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glGenTextures(1, &ct);
        glBindTexture(GL_TEXTURE_2D, ct);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 256, 256);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ct, 0);
        glViewport(0, 0, 256, 256);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(pr.p);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t);
        glUniform1i(glGetUniformLocation(pr.p, "t"), 0);
        GLuint vao;
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::vector<uint8_t> px(256 * 256 * 4);
        glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        double s[3] = {0, 0, 0};
        for (int i = 0; i < 256 * 256; ++i) for (int k = 0; k < 3; ++k) s[k] += px[i * 4 + k];
        printf("texture %d (%ux%u fmt %x, %u levels) drawn: program %d, mean %.1f %.1f %.1f, GL error 0x%x\n", ti, m.tex[ti].w, m.tex[ti].h, m.tex[ti].format,
               m.tex[ti].levels, ok, s[0] / 65536, s[1] / 65536, s[2] / 65536, glGetError());
        return;
    }
    W = 960;
    H = 540;
    GBuf gb;
    gb.make();
    const bmap::Spawn& s = m.spawn[m.defSpawn];
    float fx = -sinf(s.yaw), fz = -cosf(s.yaw);
    struct ViewDef { const char* name; float eye[3], at[3]; float dist, detail; };
    ViewDef views[] = {
        {"spawn", {s.pos[0], s.pos[1] + 1.7f, s.pos[2]}, {s.pos[0] + fx * 50, s.pos[1] + 0.5f, s.pos[2] + fz * 50}, 1000, 1},
        {"above", {s.pos[0] - fx * 60, s.pos[1] + 45, s.pos[2] - fz * 60}, {s.pos[0] + fx * 60, s.pos[1], s.pos[2] + fz * 60}, 1000, 1},
        {"far-1000m", {s.pos[0], s.pos[1] + 30, s.pos[2]}, {s.pos[0] - fx * 400, s.pos[1] + 5, s.pos[2] - fz * 400}, 1000, 1},
        {"far-250m", {s.pos[0], s.pos[1] + 30, s.pos[2]}, {s.pos[0] - fx * 400, s.pos[1] + 5, s.pos[2] - fz * 400}, 250, 1},
        {"above-detail-0.25", {s.pos[0] - fx * 60, s.pos[1] + 45, s.pos[2] - fz * 60}, {s.pos[0] + fx * 60, s.pos[1], s.pos[2] + fz * 60}, 1000, 0.25f},
        {"above-detail-4", {s.pos[0] - fx * 60, s.pos[1] + 45, s.pos[2] - fz * 60}, {s.pos[0] + fx * 60, s.pos[1], s.pos[2] + fz * 60}, 1000, 4},
    };
    // BMGL_EYE / BMGL_AT ("x y z"): the first view from there instead, to look at any part of a level
    if (getenv("BMGL_EYE") && getenv("BMGL_AT")) {
        sscanf(getenv("BMGL_EYE"), "%f %f %f", &views[0].eye[0], &views[0].eye[1], &views[0].eye[2]);
        sscanf(getenv("BMGL_AT"), "%f %f %f", &views[0].at[0], &views[0].at[1], &views[0].at[2]);
    }
    int instAt[6] = {}, trisAt[6] = {};
    for (int i = 0; i < 6; ++i) {
        const ViewDef& v = views[i];
        M4 vp = viewProj(v.eye, v.at, 2000);
        bmgl::gView.drawDist = v.dist;
        bmgl::gView.detail = v.detail;
        bmgl::gView.terrain = !getenv("BMGL_NOTER");
        gb.clear();
        clock_t t0 = clock();
        bmgl::draw(m, 1, false, vp.m, vp.m, vp.m, nullptr, (unsigned)i);
        glFinish();
        double ms = (clock() - t0) * 1000.0 / CLOCKS_PER_SEC;
        CHECK(glGetError() == GL_NO_ERROR && bmgl::gGpu.ready, "%s: drawn without a GL error", v.name);
        instAt[i] = bmgl::gStats.inst;
        trisAt[i] = bmgl::gStats.tris;
        printf("%s view %s: %d instances, %d triangles, %d draws, %d terrain chunks (%d triangles), %.0f ms on %s%s\n", path, v.name, bmgl::gStats.inst,
               bmgl::gStats.tris, bmgl::gStats.draws, bmgl::gStats.chunks, bmgl::gStats.terTris, ms, (const char*)glGetString(GL_RENDERER),
               i == 0 ? " (with the upload)" : "");
        char out[512];
        snprintf(out, sizeof out, "%s-%s.ppm", prefix, v.name);
        writeImage(out, gb);
    }
    CHECK(instAt[0] > 0 && trisAt[0] > 0, "the spawn view draws the map");
    CHECK(instAt[3] < instAt[2], "a 250 m draw distance draws fewer instances than 1000 m (%d < %d)", instAt[3], instAt[2]);
    CHECK(trisAt[4] < trisAt[1] && trisAt[1] < trisAt[5], "detail 0.25 draws fewer triangles and 4 more (%d < %d < %d)", trisAt[4], trisAt[1], trisAt[5]);
    bmgl::forget();
    gb.free_();
    bmap::release(m);
    free(al);
    W = 320;
    H = 240;
}

// The cell grid (bmap_gl.h buildCells): whole cells off screen or past the draw distance skipped,
// the same instances drawn as testing every one (20,000 over 3 km, as a forest; a few wider than a
// cell, as a backdrop or a long road), from several views and draw distances.
static void testCells() {
    BmapSpec sp;
    sp.n = 0;
    sp.mats = {colourMat(0, 0, 1, 1, 0)};
    sp.meshes = {quadMesh(0)};
    sp.shapes = {{1.4142f, {{0, 0}}}};  // drawn at any size: what is drawn is what is seen
    uint32_t seed = 7;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
    for (int i = 0; i < 20000; ++i) sp.inst.push_back(inst(0, -1500 + 3000 * rnd(), 1 + 20 * rnd(), -1500 + 3000 * rnd(), 0.5f + 2 * rnd()));
    for (int i = 0; i < 4; ++i) {  // 800 m wide, tested on their own
        bmap::Inst w = inst(0, -1000 + 600 * i, 2, -800 + 500 * i, 400);
        w.lo[0] -= 399;
        w.hi[0] += 399;
        sp.inst.push_back(w);
    }
    std::vector<uint8_t> bytes = writeBmap(sp);
    uint8_t* al = (uint8_t*)aligned_alloc(16, (bytes.size() + 15) & ~(size_t)15);
    memcpy(al, bytes.data(), bytes.size());
    bmap::Map m;
    char err[160] = "";
    bool ok = bmap::read(al, bytes.size(), m, err, sizeof err);
    CHECK(ok, "the 20,004-instance map reads: %s", err);
    if (!ok) { free(al); return; }
    GBuf gb;
    gb.make();
    const float views[4][6] = {{0, 2, 0, 0, 2, -10}, {900, 30, 900, 0, 0, 0}, {-1400, 5, 1200, -1300, 4, 1100}, {0, 400, 0, 10, 0, 10}};
    const float dists[3] = {250, 1000, 2000};
    int same = 0, cases = 0, drawn = 0;
    for (const auto& v : views)
        for (float dd : dists) {
            M4 vp = viewProj(v, v + 3, 5000);
            bmgl::gView = bmgl::View();
            bmgl::gView.drawDist = dd;
            gb.clear();
            bmgl::draw(m, 3, false, vp.m, vp.m, vp.m, nullptr, 20);
            bmgl::Frustum fr;
            bmgl::frustumOf(vp.m, fr);
            float e[3];
            bmgl::eyeOf(vp.m, e);
            int want = 0;
            for (uint32_t i = 0; i < m.nInst; ++i)
                want += bmgl::boxIn(fr, m.inst[i].lo, m.inst[i].hi) && bmgl::boxDist(e, m.inst[i].lo, m.inst[i].hi) <= dd;
            ++cases;
            same += bmgl::gStats.inst == want;
            drawn += want;
            if (bmgl::gStats.inst != want) printf("  view (%g %g %g) %g m: drawn %d, every instance tested %d\n", v[0], v[1], v[2], dd, bmgl::gStats.inst, want);
        }
    CHECK(same == cases && drawn > 0, "cells: the same instances as testing every one in %d of %d views (%d drawn)", same, cases, drawn);
    CHECK(glGetError() == GL_NO_ERROR, "no GL error drawing 20,004 instances");
    bmgl::release(bmgl::gGpu);
    bmap::release(m);
    free(al);
}

int main(int argc, char** argv) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, nullptr, nullptr)) { printf("no EGL display\n"); return 2; }
    const EGLint cfgAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n) || n < 1) { printf("no EGL config\n"); return 2; }
    const EGLint pb[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
    const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { printf("makeCurrent failed\n"); return 2; }
    printf("GL: %s / %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    testSynthetic();
    testCells();
    if (argc > 2) testLevel(argv[1], argv[2]);
    printf("test_bmap_gl: %d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
