// Runs the soft-body car renderer (native/softbody_gl.h) on a headless EGL/GLES 3 context, the way
// the game calls it: a synthetic car (quads bound to three nodes, as tools/beam_render.py binds
// BeamNG's meshes) drawn into a G-buffer with the engine's five outputs, and forward. Checks the
// albedo, material and normal written for paint, a texture (ETC2, sRGB), glass (darkened by its
// opacity), a cutout (discarded), a two-sided panel seen from behind (normal turned to the camera)
// and a one-sided one (culled, as BeamNG); that moving a node bends the mesh and writes motion; and
// that every GL state is put back.
// Build: c++ -std=c++17 tools/test_softbody_gl.cpp -lEGL -lGLESv2 ; run with
// EGL_PLATFORM=surfaceless (Mesa): test_softbody_gl
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#define LOG(...) (printf(__VA_ARGS__), printf("\n"))
#include "../native/softbody.h"
#include "../native/softbody_gl.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static const int W = 320, H = 240;

// The frame: n0 (-1,-1,-5), e1 = (2,0,0), e2 = (0,2,0), so e3 = (0,0,2); a world point is
// n0 + c0 e1 + c1 e2 + c2 e3, its normal covector m = (e1.n, e2.n, e3.n) (normalised: n's direction).
static std::vector<sb::MeshVert> gV;
static std::vector<uint32_t> gI;
static void quad(float x0, float y0, float x1, float y1, float z, float nz) {
    uint32_t b = (uint32_t)gV.size();
    const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
    for (int k = 0; k < 4; ++k) {
        sb::MeshVert v = {};
        v.n[0] = 0; v.n[1] = 1; v.n[2] = 2;
        v.c[0] = (xs[k] + 1) / 2; v.c[1] = (ys[k] + 1) / 2; v.c[2] = (z + 5) / 2;
        v.m[2] = (int16_t)(nz > 0 ? 32767 : -32767);
        v.uv[0] = (float)(k == 1 || k == 2); v.uv[1] = (float)(k >= 2);
        gV.push_back(v);
    }
    // counter-clockwise around its normal
    if (nz > 0) { uint32_t t[6] = {b, b + 1, b + 2, b, b + 2, b + 3}; gI.insert(gI.end(), t, t + 6); }
    else { uint32_t t[6] = {b, b + 2, b + 1, b, b + 3, b + 2}; gI.insert(gI.end(), t, t + 6); }
}

static void perspective(float* m, float fovy, float aspect, float n, float f) {
    memset(m, 0, 16 * sizeof(float));
    float t = 1.0f / tanf(fovy / 2);
    m[0] = t / aspect; m[5] = t; m[10] = (f + n) / (n - f); m[11] = -1; m[14] = 2 * f * n / (n - f);
}

static void px(GLuint fb, int att, int x, int y, unsigned char* out) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
    glReadBuffer(GL_COLOR_ATTACHMENT0 + att);
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}
static bool near3(const unsigned char* p, int r, int g, int b, int tol) { return abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - b) <= tol; }
// window position of world point (x, y, z) for vp
static void win(const float* vp, float x, float y, float z, int* wx, int* wy) {
    float c[4];
    for (int r = 0; r < 4; ++r) c[r] = vp[r] * x + vp[4 + r] * y + vp[8 + r] * z + vp[12 + r];
    *wx = (int)((c[0] / c[3] * 0.5f + 0.5f) * W);
    *wy = (int)((c[1] / c[3] * 0.5f + 0.5f) * H);
}

int main() {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, nullptr, nullptr)) { printf("no EGL display\n"); return 2; }
    const EGLint cfgAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n) || n < 1) { printf("no EGL config\n"); return 2; }
    const EGLint pb[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
    const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { printf("makeCurrent failed\n"); return 2; }
    printf("GL: %s / %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    // the car: paint (left), a texture (right), glass and a cutout in front, a panel facing away
    quad(-1, -1, 0, 1, -5, 1);           // submesh 0: paint
    quad(0, -1, 1, 1, -5, 1);            // submesh 1: texture
    quad(-0.9f, 0.4f, -0.4f, 0.9f, -4, 1);  // submesh 2: glass
    quad(0.4f, -0.9f, 0.9f, -0.4f, -4, 1);  // submesh 3: cutout (alpha 0.3: a hole)
    quad(-0.9f, -0.9f, -0.4f, -0.4f, -4, -1);  // submesh 4: two-sided paint, normal away from the camera
    quad(0.4f, 0.4f, 0.9f, 0.9f, -4, -1);      // submesh 5: one-sided paint, normal away from the camera
    sb::MeshMat mats[6] = {};
    const float paintBase[4] = {0.02f, 0.2f, 0.0f, 0.0f}, paintCoat[4] = {0.25f, 0.7f, 0.35f, 0.0f}, glass[4] = {0.1f, 1.0f, 0.0f, 0.0f};
    for (sb::MeshMat& m : mats) { m.tex = -1; memcpy(m.base, paintBase, 16); memcpy(m.paint, paintCoat, 16); }
    mats[0].flags = sb::MAT_PAINT; mats[0].colour[0] = 1; mats[0].colour[3] = 1;
    mats[1].tex = 0; mats[1].colour[0] = mats[1].colour[1] = mats[1].colour[2] = mats[1].colour[3] = 1;
    mats[2].flags = sb::MAT_GLASS; mats[2].colour[0] = mats[2].colour[1] = mats[2].colour[2] = 1; mats[2].colour[3] = 0.25f; memcpy(mats[2].base, glass, 16);
    mats[3].flags = sb::MAT_CUTOUT; mats[3].colour[2] = 1; mats[3].colour[3] = 0.3f;
    mats[4] = mats[0];
    mats[4].flags |= sb::MAT_TWO_SIDED;
    mats[5] = mats[0];
    sb::SubMesh subs[6];
    for (uint32_t s = 0; s < 6; ++s) subs[s] = {s * 6, 6, s, 0xFFFFFFFFu};
    // one ETC2 + EAC block of sRGB (43, 208, 59, 255), for each of the 4x4, 2x2 and 1x1 levels
    static const uint8_t block[16] = {0xff, 0, 0, 0, 0, 0, 0, 0, 0x28, 0xc8, 0x38, 0x02, 0, 0, 0, 0};
    sb::Def d;
    snprintf(d.name, sizeof d.name, "test car");
    d.nNodes = 4;
    sb::WheelDef wheel = {};
    wheel.n1 = 0; wheel.n2 = 1; wheel.radius = 0.3f;
    d.wheels = &wheel;
    d.nWheels = 1;  // on the ground (where v87 drew its contact shadow)
    d.nTex = 1; d.nMat = 6; d.nVert = (int)gV.size(); d.nIdx = (int)gI.size(); d.nSub = 6;
    sb::MeshTex tex = {};
    tex.w = tex.h = 4; tex.format = (int)sb::kEtc2Srgba; tex.levels = 3;
    for (int l = 0; l < 3; ++l) { tex.data[l] = block; tex.size[l] = 16; }
    d.tex = &tex; d.mats = mats; d.verts = gV.data(); d.idx = gI.data(); d.subs = subs;
    float X[4] = {-1, 1, -1, 0}, Y[4] = {-1, -1, 1, 0}, Z[4] = {-5, -5, -5, -6};  // node 3: unbound, gives the car depth
    sb::Car c;
    c.d = &d; c.n = 4; c.x = X; c.y = Y; c.z = Z; c.up = sb::v3(0, 1, 0);
    c.origin = sb::v3(0, -1.5f, -6); c.fwd = sb::v3(0, 0, -1); c.right = sb::v3(1, 0, 0);
    c.wContact[0] = true;

    // the engine's G-buffer: five RGBA8 targets and depth
    GLuint gb, tgt[5], depth;
    glGenFramebuffers(1, &gb);
    glBindFramebuffer(GL_FRAMEBUFFER, gb);
    glGenTextures(5, tgt);
    GLenum bufs[5];
    for (int i = 0; i < 5; ++i) {
        glBindTexture(GL_TEXTURE_2D, tgt[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, tgt[i], 0);
        bufs[i] = GL_COLOR_ATTACHMENT0 + i;
    }
    glDrawBuffers(5, bufs);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "G-buffer complete");
    glViewport(0, 0, W, H);
    glClearColor(1, 1, 1, 1);  // a white ground everywhere (what the shadow darkens)
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // pretend to be the engine: its own state, which the draw must leave as it found it
    GLuint eVao, eBuf, eTex[2], eSampler, eUnpack;
    glGenVertexArrays(1, &eVao);
    glBindVertexArray(eVao);
    glGenBuffers(1, &eBuf);
    glBindBuffer(GL_ARRAY_BUFFER, eBuf);
    glGenBuffers(1, &eUnpack);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, eUnpack);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 64, nullptr, GL_STREAM_DRAW);
    glGenTextures(2, eTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, eTex[1]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, eTex[0]);
    glGenSamplers(1, &eSampler);
    glBindSampler(0, eSampler);
    glSamplerParameteri(eSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glActiveTexture(GL_TEXTURE3);
    glEnable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_FALSE);
    glFrontFace(GL_CW);
    glCullFace(GL_FRONT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
    sbgl::Saved before, after;
    memset(&before, 0, sizeof before);
    memset(&after, 0, sizeof after);
    before.save();

    float vp[16];
    perspective(vp, 1.0f, (float)W / H, 0.1f, 100.0f);
    sbgl::Frame f;
    CHECK(sbgl::begin(f, false, vp, vp, vp, nullptr, 1), "deferred program builds");
    sbgl::drawSlot(f, 0, 0, d, c);
    sbgl::end(f);
    CHECK(glGetError() == GL_NO_ERROR, "no GL error");
    CHECK(sbgl::gDrawn == 1 && sbgl::gTris == 12, "drawn: %d cars, %d triangles", sbgl::gDrawn, sbgl::gTris);
    {
        // no contact shadow (removed in v88 at the user's request: "a fake shadow under every softbody
        // car"): the ground plane under the car (y -1.27, where v87 drew a patch at 40%) stays as cleared
        unsigned char q[4];
        int sx, sy;
        win(vp, 0.0f, -1.27f, -5.5f, &sx, &sy);
        px(gb, 0, sx, sy, q);
        CHECK(near3(q, 255, 255, 255, 0), "no fake shadow under the car (albedo untouched): %d %d %d", q[0], q[1], q[2]);
        px(gb, 3, sx, sy, q);
        CHECK(near3(q, 255, 255, 255, 0), "and nothing else there (normal target untouched): %d %d %d", q[0], q[1], q[2]);
    }
    after.save();
    if (memcmp(&before, &after, sizeof before)) {
        const GLint* a = (const GLint*)&before;
        const GLint* b = (const GLint*)&after;
        for (size_t k = 0; k < sizeof before / sizeof(GLint); ++k)
            if (a[k] != b[k]) printf("  state word %zu: %d -> %d\n", k, a[k], b[k]);
    }
    CHECK(!memcmp(&before, &after, sizeof before), "every GL state put back");
    GLint active = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    CHECK(active == GL_TEXTURE3, "active texture unit put back");

    unsigned char p[4];
    int x, y;
    win(vp, -0.6f, 0.0f, -5, &x, &y);
    px(gb, 0, x, y, p);
    CHECK(near3(p, 255, 0, 0, 3), "paint albedo (linear red): %d %d %d", p[0], p[1], p[2]);
    px(gb, 2, x, y, p);
    CHECK(near3(p, 26, 179, 89, 3) && p[3] < 3, "paint material: the clear coat's reflectivity 0.1 (v95; v94 0.05; not the converter's 0.25), the paint's shininess and metallic: %d %d %d %d", p[0], p[1], p[2], p[3]);
    {   // a reflection that leaves below the horizon (the panel's lower edge, seen from above) is mostly turned off;
        // v95: with the screen-space rays (a BeamNG map, Ray tracing on: sbgl::gSsrSeen) only a little, as it meets the road
        auto expect = [](float wx, float wy, float wz, bool ssr, float* r, float* g) {
            float l = sqrtf(wx * wx + wy * wy + wz * wz), ry = wy / l;  // the panel faces +z: reflect keeps y
            float t = fminf(fmaxf((ry + 0.35f) / 0.35f, 0.0f), 1.0f), s = t * t * (3 - 2 * t);
            const float lr = ssr ? 0.6f : 0.25f, lg = ssr ? 0.85f : 0.35f;
            *r = 0.1f * (lr + (1 - lr) * s) * 255;
            *g = 0.7f * (lg + (1 - lg) * s) * 255;
        };
        unsigned char lo[4], hi[4];
        float rLo, gLo, rHi, gHi;
        win(vp, -0.2f, -0.95f, -5, &x, &y);
        px(gb, 2, x, y, lo);
        expect(-0.2f, -0.95f, -5, false, &rLo, &gLo);
        win(vp, -0.2f, 0.95f, -5, &x, &y);
        px(gb, 2, x, y, hi);
        expect(-0.2f, 0.95f, -5, false, &rHi, &gHi);
        CHECK(fabsf(hi[0] - rHi) <= 3 && fabsf(hi[1] - gHi) <= 3, "reflecting above the horizon: kept %d %d (expected %.0f %.0f)", hi[0], hi[1], rHi, gHi);
        CHECK(fabsf(lo[0] - rLo) <= 3 && fabsf(lo[1] - gLo) <= 3 && lo[0] < hi[0] && lo[1] < hi[1] - 40,
              "reflecting below the horizon: reflectivity and shininess turned down %d %d (expected %.0f %.0f)", lo[0], lo[1], rLo, gLo);
        CHECK(lo[2] == hi[2], "metallic unchanged: %d %d", lo[2], hi[2]);
        // the same with the screen-space rays, over a cleared G-buffer; then the frame as it was for the checks below
        GLboolean cm[4];
        glGetBooleanv(GL_COLOR_WRITEMASK, cm);
        GLint fbWas = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbWas);
        auto redraw = [&](bool ssr) {
            glBindFramebuffer(GL_FRAMEBUFFER, gb);
            glDrawBuffers(5, bufs);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            sbgl::gSsrSeen = ssr;
            sbgl::Frame fs;
            CHECK(sbgl::begin(fs, false, vp, vp, vp, nullptr, 1), "deferred again (the screen-space rays %d)", ssr ? 1 : 0);
            sbgl::drawSlot(fs, 0, 0, d, c);
            sbgl::end(fs);
            sbgl::gSsrSeen = false;
        };
        redraw(true);
        win(vp, -0.2f, -0.95f, -5, &x, &y);
        px(gb, 2, x, y, lo);
        expect(-0.2f, -0.95f, -5, true, &rLo, &gLo);
        CHECK(fabsf(lo[0] - rLo) <= 3 && fabsf(lo[1] - gLo) <= 3 && lo[1] > 153,
              "with the screen-space rays below the horizon: only a little turned down %d %d (expected %.0f %.0f; shininess over the rays' 0.6)",
              lo[0], lo[1], rLo, gLo);
        redraw(false);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbWas);
        glColorMask(cm[0], cm[1], cm[2], cm[3]);
    }
    {   // the camera's position from the engine's matrices: rotated, moved and TAA-jittered
        float pr[16], view[16] = {}, m[16];
        perspective(pr, 1.2f, 2.2f, 0.05f, 2000.0f);
        pr[8] += 0.0007f; pr[9] -= 0.0011f;  // jitter
        const float yaw = 0.7f, ex = -11.2f, ey = 1.7f, ez = 116.4f;
        const float cy = cosf(yaw), sy = sinf(yaw);
        view[0] = cy; view[2] = -sy; view[5] = 1; view[8] = sy; view[10] = cy; view[15] = 1;  // rotation about y
        view[12] = -(cy * ex + sy * ez); view[13] = -ey; view[14] = -(-sy * ex + cy * ez);
        for (int c2 = 0; c2 < 4; ++c2)
            for (int r = 0; r < 4; ++r) {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += pr[k * 4 + r] * view[c2 * 4 + k];
                m[c2 * 4 + r] = s;
            }
        float e[3] = {};
        bool ok = sbgl::eyeFromVp(m, e);
        CHECK(ok && fabsf(e[0] - ex) < 0.01f && fabsf(e[1] - ey) < 0.01f && fabsf(e[2] - ez) < 0.01f,
              "the camera's position from its matrix: %.3f %.3f %.3f (it is at %.1f %.1f %.1f)", e[0], e[1], e[2], ex, ey, ez);
    }
    win(vp, -0.6f, 0.0f, -5, &x, &y);
    px(gb, 3, x, y, p);
    CHECK(near3(p, 128, 128, 255, 2), "normal towards the camera: %d %d %d", p[0], p[1], p[2]);
    px(gb, 4, x, y, p);
    CHECK(p[0] < 2 && p[1] < 2 && p[3] == 255, "no motion on the first frame: %d %d", p[0], p[1]);
    win(vp, 0.2f, 0.0f, -5, &x, &y);
    px(gb, 0, x, y, p);
    CHECK(near3(p, 6, 161, 11, 6), "texture albedo (sRGB 43 208 59 read linear): %d %d %d", p[0], p[1], p[2]);
    px(gb, 2, x, y, p);
    CHECK(near3(p, 5, 51, 0, 2), "plain material: %d %d %d", p[0], p[1], p[2]);
    // glass, opacity 0.25: a share of its pixels drawn (tinted, reflective), the paint behind through the rest
    auto glassShare = [&](int* hits, int* paint, bool* matOk, int ga, int gm) {  // ga, gm: its albedo and reflectivity bytes
        int gx0, gy0, gx1, gy1;
        win(vp, -0.8f, 0.5f, -4, &gx0, &gy0);
        win(vp, -0.5f, 0.8f, -4, &gx1, &gy1);
        *hits = *paint = 0;
        *matOk = true;
        unsigned char a[4], m[4];
        for (int yy = gy0 < gy1 ? gy0 : gy1; yy <= (gy0 < gy1 ? gy1 : gy0); ++yy)
            for (int xx = gx0; xx <= gx1; ++xx) {
                px(gb, 0, xx, yy, a);
                if (near3(a, ga, ga, ga, 4)) {
                    ++*hits;
                    px(gb, 2, xx, yy, m);
                    *matOk = *matOk && near3(m, gm, 255, 0, 2);
                } else if (near3(a, 255, 0, 0, 3)) {
                    ++*paint;
                }
            }
    };
    int gHits, gPaint;
    bool gMat;
    glassShare(&gHits, &gPaint, &gMat, 77, 107);  // a window: tinted (v95: 0.42 reflective)
    float share = gHits / (float)(gHits + gPaint > 0 ? gHits + gPaint : 1);
    // v93: tinted glass from outside: 0.3 + 0.4 of its opacity + 0.6 of its Fresnel (4 % head-on): about 42 %;
    // v95 (the user: more reflection): 0.4 + 0.4 of its opacity + 0.6 of its Fresnel: about 52 %, 0.42 reflective
    CHECK(gHits + gPaint > 200 && share > 0.4f && share < 0.65f, "glass: %.0f%% of its pixels drawn (opacity 25%%, tinted: about 52%%), the paint behind the rest: %d + %d",
          share * 100, gHits, gPaint);
    CHECK(gMat, "its pixels reflective (v95: 0.42 1 0 0; v93 0.3), dark (0.3 of its colour)");
    win(vp, 0.65f, -0.65f, -4, &x, &y);
    px(gb, 0, x, y, p);
    CHECK(near3(p, 6, 161, 11, 6), "a cutout below alpha 0.5 is a hole (the texture behind): %d %d %d", p[0], p[1], p[2]);
    win(vp, -0.65f, -0.65f, -4, &x, &y);
    px(gb, 0, x, y, p);
    CHECK(near3(p, 255, 0, 0, 3), "a two-sided panel facing away is drawn: %d %d %d", p[0], p[1], p[2]);
    px(gb, 3, x, y, p);
    CHECK(near3(p, 128, 128, 255, 2), "its normal turned to the camera: %d %d %d", p[0], p[1], p[2]);
    win(vp, 0.65f, 0.65f, -4, &x, &y);
    px(gb, 0, x, y, p);
    CHECK(near3(p, 6, 161, 11, 6), "a one-sided panel facing away is culled, as BeamNG (the texture behind): %d %d %d", p[0], p[1], p[2]);

    // bend: node 1 (the right edge) comes 1 m towards the camera, next frame
    int ex0, ey0, ex1, ey1;
    win(vp, 1.0f, 0.0f, -5, &ex0, &ey0);
    Z[1] = -4;
    win(vp, 1.0f, 0.0f, -4, &ex1, &ey1);
    glBindFramebuffer(GL_FRAMEBUFFER, gb);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    CHECK(sbgl::begin(f, false, vp, vp, vp, nullptr, 2), "second frame");
    sbgl::drawSlot(f, 0, 0, d, c);
    sbgl::end(f);
    int mx = (ex0 + ex1) / 2;
    px(gb, 0, mx, ey0, p);
    CHECK(p[1] > 100, "the bent mesh reaches past its old right edge (x %d -> %d): %d %d %d at %d", ex0, ex1, p[0], p[1], p[2], mx);
    px(gb, 3, ex0 - 4, ey0, p);
    CHECK(p[0] < 100 && p[2] > 200, "its normal turned to face left (-2, 0, 4): %d %d %d", p[0], p[1], p[2]);
    px(gb, 4, ex0 - 4, ey0, p);
    CHECK(p[0] > 0, "it moved right on screen since the last frame: motion %d", p[0]);

    // forward (the mesh renderer): sun from the camera, the engine's tone curve
    GLuint fwd, ftex, fdepth;
    glGenFramebuffers(1, &fwd);
    glBindFramebuffer(GL_FRAMEBUFFER, fwd);
    glGenTextures(1, &ftex);
    glBindTexture(GL_TEXTURE_2D, ftex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ftex, 0);
    glGenRenderbuffers(1, &fdepth);
    glBindRenderbuffer(GL_RENDERBUFFER, fdepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fdepth);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const float light[12] = {0.2f, 0.2f, 0.2f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f / 2.2f, 1.0f};
    CHECK(sbgl::begin(f, true, vp, vp, vp, light, 3), "forward program builds");
    sbgl::drawSlot(f, 0, 0, d, c);
    sbgl::end(f);
    win(vp, -0.6f, 0.0f, -5, &x, &y);
    px(fwd, 0, x, y, p);
    // red albedo 1 * (0.2 + 1): 1 - exp(-1.2) = 0.70, gamma 1/2.2 -> 0.85, saturation 1.2 around the grey
    CHECK(p[0] > 200 && p[1] < 40 && p[2] < 40, "forward: lit red with the mesh renderer's curve: %d %d %d", p[0], p[1], p[2]);
    CHECK(glGetError() == GL_NO_ERROR, "no GL error (forward)");
    {   // forward glass, the mesh unbent again: blended over the paint by its opacity; the target's alpha (luma) stays the paint's
        Z[1] = -5;
        glBindFramebuffer(GL_FRAMEBUFFER, fwd);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        CHECK(sbgl::begin(f, true, vp, vp, vp, light, 4), "forward again");
        sbgl::drawSlot(f, 0, 0, d, c);
        sbgl::end(f);
        unsigned char q[4];
        win(vp, -0.6f, 0.0f, -5, &x, &y);
        px(fwd, 0, x, y, p);
        win(vp, -0.65f, 0.65f, -4, &x, &y);
        px(fwd, 0, x, y, q);
        CHECK(q[0] > 150 && q[1] >= p[1] && q[1] < 100 && abs(q[3] - p[3]) <= 2, "forward glass (v93: tinted): grey over the red paint, luma kept: %d %d %d %d (paint %d %d %d %d)",
              q[0], q[1], q[2], q[3], p[0], p[1], p[2], p[3]);
    }
    // a window that went (its deform group): drawn with its damaged material, or not at all
    sb::DgSwitch sw = {0, 2, 2, -1};
    uint8_t on = 1;
    d.nDg = 1; d.nDgSwitch = 1; d.dgSwitch = &sw;
    c.dgOn = &on;
    for (int k = 0; k < 2; ++k) {
        sw.damaged = k == 0 ? -1 : 1;
        glBindFramebuffer(GL_FRAMEBUFFER, gb);
        glDrawBuffers(5, bufs);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        CHECK(sbgl::begin(f, false, vp, vp, vp, nullptr, 5 + k), "deferred again");
        sbgl::drawSlot(f, 0, 0, d, c);
        sbgl::end(f);
        glassShare(&gHits, &gPaint, &gMat, 77, 107);
        win(vp, -0.65f, 0.65f, -4, &x, &y);
        px(gb, 0, x, y, p);
        printf("window gone, damaged material %d: %d triangles drawn, %d glass and %d paint pixels\n", sw.damaged, sbgl::gTris, gHits, gPaint);
        if (k == 0) CHECK(gHits == 0 && gPaint > 200, "a shattered window is gone: %d glass pixels, %d paint", gHits, gPaint);
        else CHECK(near3(p, 6, 161, 11, 6), "a cracked one drawn with its damaged material (the texture): %d %d %d", p[0], p[1], p[2]);
    }
    on = 0;
    sw.damaged = -1;
    CHECK(sb::matNow(d, c, 2) == 2 && sb::matNow(d, c, 1) == 1, "a whole window keeps its material");
    c.dgOn = nullptr;

    {   // a lamp (v89, LMP1) on the glass lens: lit, drawn as its lit material, opaque, with the emissive in the
        // material target's .w at its level (the engine's compose adds albedo * .w); dark, the glass it was
        sb::MeshMat lit[7];
        memcpy(lit, mats, sizeof mats);
        lit[6] = mats[0];
        lit[6].flags = 0;
        lit[6].colour[0] = 1; lit[6].colour[1] = 0.5f; lit[6].colour[2] = 0.25f; lit[6].colour[3] = 1;
        sb::LampDef lamp = {};
        lamp.mat = 2; lamp.lit = 6; lamp.group = 0xFFFF; lamp.on = 0.7f; lamp.intense = 1.0f;
        int16_t lampOf[7] = {-1, -1, 0, -1, -1, -1, -1};
        d.mats = lit; d.nMat = 7; d.lamps = &lamp; d.nLamp = 1; d.lampOf = lampOf;
        for (int k = 0; k < 3; ++k) {
            const float level[1] = {k == 0 ? 0.8f : k == 1 ? 0.0f : -1.0f};
            glBindFramebuffer(GL_FRAMEBUFFER, gb);
            glDrawBuffers(5, bufs);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            CHECK(sbgl::begin(f, false, vp, vp, vp, nullptr, 7 + k), "deferred with a lamp");
            sbgl::drawSlot(f, 0, 0, d, c, level);
            sbgl::end(f);
            CHECK(glGetError() == GL_NO_ERROR, "no GL error (lamp)");
            glassShare(&gHits, &gPaint, &gMat, 89, 229);  // a lamp's lens: clear (0.35 of its colour, 0.9 reflective)
            unsigned char q[4];
            win(vp, -0.65f, 0.65f, -4, &x, &y);
            px(gb, 0, x, y, p);
            px(gb, 2, x, y, q);
            if (k == 0)
                CHECK(near3(p, 255, 56, 12, 4) && abs(q[3] - 204) <= 2 && gHits == 0 && gPaint == 0,
                      "a lit lamp: its lit colour (sRGB 1 0.5 0.25 read linear) on every pixel of the lens, emissive 0.8: %d %d %d, .w %d, %d glass %d paint pixels",
                      p[0], p[1], p[2], q[3], gHits, gPaint);
            else if (k == 2)
                CHECK(gHits == 0 && gPaint > 200, "broken bulb no longer draws an intact lens over the paint");
            else
                CHECK(gHits + gPaint > 200 && gHits / (float)(gHits + gPaint) > 0.05f && gHits / (float)(gHits + gPaint) < 0.2f && gMat,
                      "a dark lamp: the glass it was (%d glass, %d paint pixels)", gHits, gPaint);
        }
        d.mats = mats; d.nMat = 6; d.lamps = nullptr; d.nLamp = 0; d.lampOf = nullptr;
    }
    {   // v94: torn skin: a beam broken and node 1 torn 5 m away, the triangles that hang on it are left out (the
        // car's own index buffer) instead of stretched 5 m; back in place, they are drawn again
        sb::NodeDef nodes[4] = {};
        for (int i = 0; i < 4; ++i) { nodes[i].pos[0] = X[i]; nodes[i].pos[1] = Y[i]; nodes[i].pos[2] = Z[i]; nodes[i].mass = 1; }
        uint8_t broken[1] = {1};
        d.nodes = nodes; d.nBeams = 1; c.broken = broken;
        sbgl::gDef[0].torn.tried = false;
        auto paintAt = [&](unsigned frame, int* paint) {
            glBindFramebuffer(GL_FRAMEBUFFER, gb);
            glDrawBuffers(5, bufs);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            CHECK(sbgl::begin(f, false, vp, vp, vp, nullptr, frame), "deferred (torn)");
            sbgl::drawSlot(f, 0, 0, d, c);
            sbgl::end(f);
            *paint = 0;
            unsigned char a[4];
            int px0, py0, px1, py1;
            win(vp, -0.95f, -0.95f, -5, &px0, &py0);
            win(vp, -0.05f, 0.95f, -5, &px1, &py1);
            for (int yy = py0; yy <= py1; yy += 2)
                for (int xx = px0; xx <= px1; xx += 2) {
                    px(gb, 0, xx, yy, a);
                    if (near3(a, 255, 0, 0, 3)) ++*paint;
                }
        };
        int whole = 0, torn = 0, back = 0;
        paintAt(64, &whole);
        X[1] += 5;
        paintAt(72, &torn);
        const int hidden = sbgl::gTornHidden;
        X[1] -= 5;
        paintAt(80, &back);
        printf("torn skin: %d paint pixels whole, %d with node 1 torn 5 m away (%d triangles left out), %d back in place\n", whole, torn, hidden, back);
        CHECK(whole > 200 && torn == 0 && hidden == d.nIdx / 3 && abs(back - whole) <= 12, "a torn part's triangles are left out, not stretched, and drawn again once whole (the glass's dither moves)");
        CHECK(glGetError() == GL_NO_ERROR, "no GL error (torn)");
        d.nodes = nullptr; d.nBeams = 0; c.broken = nullptr;
    }

    if (failures) printf("%d soft-body GL checks failed\n", failures);
    else printf("soft-body GL: all checks passed\n");
    return failures ? 1 : 0;
}
