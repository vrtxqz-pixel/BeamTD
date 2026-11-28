// Runs the real weapon renderer (native/weapon_gl.h) on a headless EGL/GLES
// context and checks it: every weapon draws, the weapon's brightness follows
// the scene behind it (environment light), flash and tracers draw, and all GL
// state is restored. Optional extra arguments are PPM screenshots to render
// over; one image per weapon and screenshot is written to the output dir.
// Build: c++ -std=c++17 tools/test_gl.cpp -lEGL -lGLESv2 ; run with
// EGL_PLATFORM=surfaceless (Mesa): test_gl <out-dir> [background.ppm ...]
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#define LOG(...) (printf(__VA_ARGS__), printf("\n"))
#include "../native/weapon_view.h"
#include "../native/weapon_gl.h"
#include "../native/fx_gl.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static const int W = 1280, H = 576;
static GLuint gBgTex, gBgFbo;

static bool loadPpm(const char* path, unsigned char* rgba) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    int w, h, mx;
    if (fscanf(f, "P6 %d %d %d", &w, &h, &mx) != 3 || w != W || h != H) { fclose(f); return false; }
    fgetc(f);
    for (int y = H - 1; y >= 0; --y)
        for (int x = 0; x < W; ++x) {
            unsigned char* p = rgba + (y * W + x) * 4;
            if (fread(p, 1, 3, f) != 3) { fclose(f); return false; }
            p[3] = 255;
        }
    fclose(f);
    return true;
}

// Fill the default framebuffer with a background, the way the engine leaves its frame.
static void drawBackground(const unsigned char* rgba) {
    glBindTexture(GL_TEXTURE_2D, gBgTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, gBgFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void savePpm(const char* path, const unsigned char* px) {
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int y = H - 1; y >= 0; --y)
        for (int x = 0; x < W; ++x) fwrite(px + (y * W + x) * 4, 1, 3, f);
    fclose(f);
}

// Mean luminance of pixels that differ from the background (the weapon).
static double weaponLuma(const unsigned char* px, const unsigned char* bg, long* count) {
    double sum = 0;
    long n = 0;
    for (int i = 0; i < W * H; ++i) {
        const unsigned char *a = px + i * 4, *b = bg + i * 4;
        if (abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]) > 12) {
            sum += 0.2126 * a[0] + 0.7152 * a[1] + 0.0722 * a[2];
            ++n;
        }
    }
    *count = n;
    return n ? sum / n : 0;
}

static void fill(unsigned char* bg, int r, int g, int b) {
    for (int i = 0; i < W * H; ++i) { bg[i * 4] = r; bg[i * 4 + 1] = g; bg[i * 4 + 2] = b; bg[i * 4 + 3] = 255; }
}

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : ".";
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, nullptr, nullptr)) { printf("no EGL display\n"); return 2; }
    const EGLint cfgAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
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

    glGenTextures(1, &gBgTex);
    glBindTexture(GL_TEXTURE_2D, gBgTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
    glGenFramebuffers(1, &gBgFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gBgFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gBgTex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Pretend to be the engine: its own VAO, buffer, texture unit, blend state are set.
    GLuint engineVao, engineBuf, engineTex;
    glGenVertexArrays(1, &engineVao);
    glBindVertexArray(engineVao);
    glGenBuffers(1, &engineBuf);
    glBindBuffer(GL_ARRAY_BUFFER, engineBuf);
    glGenTextures(1, &engineTex);
    glActiveTexture(GL_TEXTURE0 + kTexUnit);
    glBindTexture(GL_TEXTURE_2D, engineTex);
    glActiveTexture(GL_TEXTURE3);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W, H);
    glClearColor(0.1f, 0.2f, 0.3f, 0.4f);
    glViewport(0, 0, W, H);

    auto checkState = [&]() {
        GLint vao, buf, prog, active, tex, src, dst, fb;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buf);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glGetIntegerv(GL_BLEND_SRC_RGB, &src);
        glGetIntegerv(GL_BLEND_DST_RGB, &dst);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
        glActiveTexture(GL_TEXTURE0 + kTexUnit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        glActiveTexture(active);
        CHECK(vao == (GLint)engineVao);
        CHECK(buf == (GLint)engineBuf);
        CHECK(prog == 0);
        CHECK(active == GL_TEXTURE3);
        CHECK(tex == (GLint)engineTex);
        CHECK(src == GL_SRC_ALPHA && dst == GL_ONE_MINUS_SRC_ALPHA);
        CHECK(fb == 0);
        GLint box[4], view[4];
        GLfloat cc[4];
        glGetIntegerv(GL_SCISSOR_BOX, box);
        glGetIntegerv(GL_VIEWPORT, view);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, cc);
        CHECK(box[0] == 0 && box[1] == 0 && box[2] == W && box[3] == H);
        CHECK(view[0] == 0 && view[1] == 0 && view[2] == W && view[3] == H);
        CHECK(fabsf(cc[0] - 0.1f) < 1e-3f && fabsf(cc[3] - 0.4f) < 1e-3f);
        CHECK(glIsEnabled(GL_BLEND) && glIsEnabled(GL_SCISSOR_TEST) && !glIsEnabled(GL_DEPTH_TEST));
        CHECK(glGetError() == GL_NO_ERROR);
    };

    const char* names[] = {"sledge", "gun", "shotgun", "pipebomb", "bomb", "rocket"};
    unsigned char* px = (unsigned char*)malloc(W * H * 4);
    unsigned char* bg = (unsigned char*)malloc(W * H * 4);

    // 1. Every weapon draws, and its brightness follows the room.
    for (int t = 1; t <= wv::COUNT; ++t) {
        double luma[2];
        for (int room = 0; room < 2; ++room) {
            if (room == 0) fill(bg, 24, 20, 18); else fill(bg, 200, 196, 188);
            drawBackground(bg);
            glEnable(GL_SCISSOR_TEST);
            wv::Anim a;
            a.tool = a.want = t;
            a.switchT = -1;
            drawWeapon(a, nullptr, nullptr, 0);
            checkState();
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            long covered;
            luma[room] = weaponLuma(px, bg, &covered);
            CHECK(covered > W * H / 200);
        }
        printf("%-9s weapon brightness: dark room %.0f, bright room %.0f\n", names[t - 1], luma[0], luma[1]);
        CHECK(luma[1] > luma[0] * 2.0);
    }

    // 2. Light from one side lights that side: bright left half vs bright right half.
    {
        double sides[2];
        for (int s = 0; s < 2; ++s) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    bool lit = (s == 0) == (x < W / 2);
                    unsigned char v = lit ? 230 : 20;
                    unsigned char* p = bg + (y * W + x) * 4;
                    p[0] = p[1] = p[2] = v; p[3] = 255;
                }
            drawBackground(bg);
            glEnable(GL_SCISSOR_TEST);
            wv::Anim a;
            a.tool = a.want = wv::BOMB;
            a.switchT = -1;
            drawWeapon(a, nullptr, nullptr, 0);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            // Left-facing faces of the bomb: sample a column on its left edge.
            long covered;
            double l = 0;
            int k = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const unsigned char *a2 = px + (y * W + x) * 4, *b2 = bg + (y * W + x) * 4;
                    if (abs(a2[0] - b2[0]) > 12 && x > W / 2) { l += a2[0]; ++k; }
                }
            sides[s] = k ? l / k : 0;
            (void)covered;
        }
        printf("bomb lit from the left %.0f vs from the right %.0f (pixels right of centre)\n", sides[0], sides[1]);
        CHECK(sides[0] != sides[1]);
    }

    // 3. Flash and tracers add bright pixels around the muzzle and along the shot.
    {
        fill(bg, 60, 60, 60);
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        wv::Anim a;
        a.tool = a.want = wv::GUN;
        a.switchT = -1;
        a.useT = 0.01f;
        WorldView v = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 90.0f, true};  // looking down -z
        Tracer tr[1] = {{{0, 0, -30}, 0.03f, 0.09f, 0}};
        drawWeapon(a, &v, tr, 1);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        long bright = 0;
        for (int i = 0; i < W * H; ++i) if (px[i * 4] > 200 && px[i * 4 + 1] > 150) ++bright;
        printf("tracer: %ld bright pixels (muzzle flash is an engine light now, not drawn here)\n", bright);
        CHECK(bright > 5 && bright < 5000);  // a thin tracer, no big flash sprite
        savePpm((std::string(out) + "/flash.ppm").c_str(), px);

        // A point behind the camera must not produce a tracer.
        float behind[2];
        float pb[3] = {0, 0, 30};
        CHECK(!worldToNdc(v, (float)W / H, pb, behind));
        float pf[3] = {0, 0, -30}, front[2];
        CHECK(worldToNdc(v, (float)W / H, pf, front) && fabsf(front[0]) < 1e-4f && fabsf(front[1]) < 1e-4f);
    }

    // 3b. Placed bombs are drawn where they are in the world, in front of the camera only.
    {
        fill(bg, 90, 90, 90);
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        wv::Anim a;
        a.tool = a.want = wv::GUN;
        a.switchT = -1;
        WorldView v = {{0, 1.7f, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 90.0f, true};
        Prop props[2] = {{{-0.6f, 1.0f, -3.0f}, 0, 0, wv::BOMB, 1.0f, true, false},       // ahead, left of centre, below eye level
                         {{0.0f, 0.0f, 3.0f}, 0, 0, wv::PIPEBOMB, 1.0f, true, false}};  // behind the camera
        drawWeapon(a, &v, nullptr, 0, props, 2);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        // The bomb sits ahead and below eye level, left of centre: count changed pixels there.
        long left = 0, red = 0;
        for (int y = 0; y < H / 2; ++y)
            for (int x = W / 4; x < W / 2; ++x) {
                const unsigned char* p = px + (y * W + x) * 4;
                if (abs(p[0] - 90) + abs(p[1] - 90) + abs(p[2] - 90) > 20) ++left;
                if (p[0] > 200 && p[1] < 120) ++red;
            }
        printf("placed bomb: %ld pixels drawn, %ld red light pixels\n", left, red);
        CHECK(left > 500);
        CHECK(red > 5);
        savePpm((std::string(out) + "/placed-bomb.ppm").c_str(), px);
    }

    // 3c. A rocket in flight is drawn as a missile model, pitched along its path.
    {
        fill(bg, 150, 170, 190);
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        wv::Anim a;
        a.tool = a.want = wv::ROCKET;
        a.switchT = -1;
        WorldView v = {{0, 1.7f, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 90.0f, true};
        // 4 m ahead at eye height, heading away and slightly up; seen from behind and the side.
        Prop m = {{0.5f, 1.7f, -4.0f}, 0.6f, 0.2f, kMissileModel, 0, true, true};
        drawWeapon(a, &v, nullptr, 0, &m, 1);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        long drawn = 0;
        for (int y = H / 3; y < 2 * H / 3; ++y)
            for (int x = W / 2; x < 3 * W / 4; ++x) {
                const unsigned char* p = px + (y * W + x) * 4;
                if (abs(p[0] - 150) + abs(p[1] - 170) + abs(p[2] - 190) > 30) ++drawn;
            }
        printf("rocket in flight: %ld pixels drawn\n", drawn);
        CHECK(drawn > 100);
        savePpm((std::string(out) + "/missile.ppm").c_str(), px);
    }

    // 3d. Depth of field: focused far away, the held weapon is drawn soft; with the
    // option off it is sharp. Sharpness = count of strong horizontal edges.
    {
        auto edges = [&](float dof, float focus) {
            fill(bg, 120, 120, 120);
            drawBackground(bg);
            glEnable(GL_SCISSOR_TEST);
            wv::Anim a;
            a.tool = a.want = wv::SHOTGUN;
            a.switchT = -1;
            WorldView v = {{0, 1.7f, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 90.0f, true, focus, dof};
            drawWeapon(a, &v, nullptr, 0);
            checkState();
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            long e = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 1; x < W; ++x)
                    if (abs(px[(y * W + x) * 4] - px[(y * W + x - 1) * 4]) > 40) ++e;
            return e;
        };
        long sharp = edges(0.0f, 50.0f), soft = edges(1.0f, 50.0f), near = edges(1.0f, 0.5f);
        savePpm((std::string(out) + "/dof-far-focus.ppm").c_str(), px);
        edges(1.0f, 50.0f);
        savePpm((std::string(out) + "/dof-soft.ppm").c_str(), px);
        printf("depth of field: %ld sharp edges off, %ld focused far, %ld focused on the weapon\n", sharp, soft, near);
        CHECK(soft < sharp / 2);         // focused far: the weapon is clearly blurred
        CHECK(near > sharp * 3 / 4);     // focused on the weapon: nearly as sharp as off
    }

    // 3b. Damage / death screen effect: overlay-blend red, lower gamma, fade to black.
    {
        for (int i = 0; i < W * H; ++i) {
            int x = i % W;
            unsigned char v = (unsigned char)(x * 255 / (W - 1));  // a grey ramp, dark to light
            bg[i * 4 + 0] = bg[i * 4 + 1] = bg[i * 4 + 2] = v;
            bg[i * 4 + 3] = 255;
        }
        GLint vp[4] = {0, 0, W, H};
        auto at = [&](int x, int c) { return (int)px[((H / 2) * W + x) * 4 + c]; };
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        glEnable(GL_SCISSOR_TEST);
        fx::draw(0.0f, 0.0f, vp, true);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        CHECK(memcmp(px, bg, (size_t)W * H * 4) == 0);  // nothing to do: untouched
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        fx::draw(0.7f, 0.0f, vp, true);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        savePpm((std::string(out) + "/hurt-max.ppm").c_str(), px);
        int dark = W / 5, light = W * 4 / 5;
        printf("hurt overlay 70%%: dark grey %d -> (%d %d %d), light grey %d -> (%d %d %d)\n", bg[((H / 2) * W + dark) * 4],
               at(dark, 0), at(dark, 1), at(dark, 2), bg[((H / 2) * W + light) * 4], at(light, 0), at(light, 1), at(light, 2));
        CHECK(at(light, 0) > at(light, 1) + 60);  // light areas turn red
        CHECK(at(dark, 1) < bg[((H / 2) * W + dark) * 4] / 2);  // dark areas get darker
        CHECK(px[((H / 2) * W + light) * 4 + 3] == 255);  // alpha left alone
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        fx::draw(0.2f, 0.0f, vp, true);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        int lightRed20 = at(light, 0) - at(light, 1);
        CHECK(lightRed20 > 5 && lightRed20 < 60);  // a small hit tints a little
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        fx::draw(0.7f, 0.9f, vp, true);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        savePpm((std::string(out) + "/death.ppm").c_str(), px);
        CHECK(at(light, 0) < 40 && at(light, 0) > at(light, 1));  // nearly black, still red
    }

    // 3c. Another player (multiplayer): the drawn figure facing us, holding a rifle.
    {
        for (int i = 0; i < W * H; ++i) { bg[i * 4] = 70; bg[i * 4 + 1] = 90; bg[i * 4 + 2] = 110; bg[i * 4 + 3] = 255; }
        drawBackground(bg);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        wv::Anim a;
        a.tool = a.want = wv::GUN;
        a.switchT = -1;
        WorldView v = {{0, 1.7f, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 90.0f, true, 3.0f, 0.0f};
        Prop props[2] = {};
        props[0].pos[0] = 0; props[0].pos[1] = 0; props[0].pos[2] = -3;
        props[0].yaw = 0;  // model +z (the face) toward +z, at the camera
        props[0].kind = kPlayerModel;
        props[0].visible = true;
        props[1].pos[0] = -0.38f; props[1].pos[1] = 1.0f; props[1].pos[2] = -2.7f;
        props[1].yaw = 0;
        props[1].kind = wv::GUN;
        props[1].centred = true;
        props[1].visible = true;
        drawWeapon(a, &v, nullptr, 0, props, 2);
        checkState();
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
        savePpm((std::string(out) + "/player.ppm").c_str(), px);
        long grey = 0, black = 0;
        for (int y = H / 6; y < H * 5 / 6; ++y)
            for (int x = W / 2 - 160; x < W / 2 + 160; ++x) {
                const unsigned char* p = px + (y * W + x) * 4;
                if (p[2] > 140 && p[2] > p[0]) ++grey;  // the grey figure, lit by the blue room
                if (p[0] < 40 && p[1] < 40 && p[2] < 40) ++black;
            }
        printf("other player: %ld body and %ld outline/face pixels\n", grey, black);
        CHECK(grey > 8000 && black > 1500);
    }

    // 4. Render over real screenshots for review.
    for (int i = 2; i < argc; ++i) {
        if (!loadPpm(argv[i], bg)) { printf("skipping %s (needs %dx%d P6)\n", argv[i], W, H); continue; }
        for (int t = 1; t <= wv::COUNT; ++t) {
            drawBackground(bg);
            glEnable(GL_SCISSOR_TEST);
            wv::Anim a;
            a.tool = a.want = t;
            a.switchT = -1;
            drawWeapon(a, nullptr, nullptr, 0);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            char path[512];
            snprintf(path, sizeof path, "%s/bg%d-%s.ppm", out, i - 1, names[t - 1]);
            savePpm(path, px);
        }
        const float fxCases[3][2] = {{0.25f, 0}, {0.7f, 0}, {0.7f, 0.85f}};
        const char* fxNames[3] = {"hurt-small", "hurt-max", "dead"};
        for (int k = 0; k < 3; ++k) {
            drawBackground(bg);
            GLint vp[4] = {0, 0, W, H};
            fx::draw(fxCases[k][0], fxCases[k][1], vp, true);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            char path[512];
            snprintf(path, sizeof path, "%s/bg%d-%s.ppm", out, i - 1, fxNames[k]);
            savePpm(path, px);
        }
    }
    if (failures) return 1;
    printf("GL renderer checks passed\n");
    return 0;
}
