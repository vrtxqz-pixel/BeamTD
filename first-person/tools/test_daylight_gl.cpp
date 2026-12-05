// The time-of-day cubemap (native/daylight_gl.h) on a headless EGL/GLES 3 context (Mesa): rendered
// as the game does it, then sampled with a direction the way the engine's sky and reflections
// sample it. Checks that the shader is the C++ model (daylight.h's sky) texel for texel and the
// faces are oriented for GL's cube lookup; that the sun's disc is where the light comes from; the
// mips; the CPU path (a GPU that cannot render to RGBA16F) against the same model; the night; and
// that every GL state the render touches is put back.
// Build: c++ -std=c++17 tools/test_daylight_gl.cpp -lEGL -lGLESv2 ; run with
// EGL_PLATFORM=surfaceless (Mesa): test_daylight_gl
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define LOG(...) (printf(__VA_ARGS__), printf("\n"))
static double nowSec() {
    timeval t;
    gettimeofday(&t, nullptr);
    return t.tv_sec + t.tv_usec * 1e-6;
}
#include "../native/daylight_gl.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

using dl::V3;
static const int kN = 64;  // directions sampled
using dl::lum;  // v95: the model's own (daylight.h), the same weights

static GLuint gProg, gFbo, gOut;
static GLint gDirLoc, gLodLoc, gCubeLoc;

// textureLod(cube, dirs[i], lod) for each direction, as floats.
static void sample(GLuint cube, const V3* dirs, float lod, V3* out) {
    glBindFramebuffer(GL_FRAMEBUFFER, gFbo);
    glViewport(0, 0, kN, 1);
    glUseProgram(gProg);
    glUniform3fv(gDirLoc, kN, &dirs[0].x);
    glUniform1f(gLodLoc, lod);
    glUniform1i(gCubeLoc, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    static float px[kN * 4];
    glReadPixels(0, 0, kN, 1, GL_RGBA, GL_FLOAT, px);
    for (int i = 0; i < kN; ++i) out[i] = dl::v3(px[4 * i], px[4 * i + 1], px[4 * i + 2]);
}

// The model against the cubemap over a spread of directions (away from the discs, whose edges a
// texel blurs): the worst relative difference.
static float compare(const dl::State& st, GLuint cube, const char* what) {
    V3 dirs[kN], got[kN];
    for (int i = 0; i < kN; ++i) {  // a spiral over the sphere
        float z = 1 - (i + 0.5f) * 2 / kN, r = sqrtf(1 - z * z), a = 2.39996323f * i;
        dirs[i] = dl::v3(r * cosf(a), z, r * sinf(a));
    }
    sample(cube, dirs, 0, got);
    float worst = 0;
    int used = 0;
    for (int i = 0; i < kN; ++i) {
        if (dl::dot(dirs[i], st.sun) > 0.97f || dl::dot(dirs[i], st.moon) > 0.97f || fabsf(dirs[i].y) < 0.1f) continue;
        V3 want = dl::sky(st, dirs[i]);
        if (st.stars > 0) want = dl::skyAir(st, dirs[i]) + (dirs[i].y < 0 ? want - dl::skyAir(st, dirs[i]) : dl::v3(0, 0, 0));  // stars: one texel
        float d = fmaxf(fabsf(got[i].x - want.x), fmaxf(fabsf(got[i].y - want.y), fabsf(got[i].z - want.z))) / (dl::maxc(want) + 1e-3f);
        if (st.stars > 0 && lum(got[i]) > lum(want) * 1.5f) continue;  // a star's texel
        worst = fmaxf(worst, d);
        ++used;
    }
    printf("%s: %d directions, worst difference %.1f%%\n", what, used, worst * 100);
    return worst;
}

// The brightest of many directions near the light: where the cubemap's sun or moon disc is.
static V3 brightestNear(GLuint cube, V3 l) {
    V3 best = l, dirs[kN], got[kN];
    float bl = -1;
    V3 a = dl::unit(dl::cross(l, fabsf(l.y) < 0.9f ? dl::v3(0, 1, 0) : dl::v3(1, 0, 0))), b = dl::cross(l, a);
    for (int ring = 0; ring < 8; ++ring) {
        for (int i = 0; i < kN; ++i) {
            float r = 0.012f * ring, t = 6.2831853f * i / kN;
            dirs[i] = dl::unit(l + a * (r * cosf(t)) + b * (r * sinf(t)));
        }
        sample(cube, dirs, 0, got);
        for (int i = 0; i < kN; ++i)
            if (lum(got[i]) > bl) bl = lum(got[i]), best = dirs[i];
    }
    return best;
}

int main() {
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

    // the sampler: one fragment per direction, into floats
    const char* fs = "#version 300 es\nprecision highp float;\nuniform samplerCube uCube;\nuniform vec3 uDir[64];\nuniform float uLod;\n"
                     "out vec4 o;\nvoid main() { o = textureLod(uCube, uDir[int(gl_FragCoord.x)], uLod); }\n";
    GLuint v = dlgl::shader(GL_VERTEX_SHADER, dlgl::kVs), f = dlgl::shader(GL_FRAGMENT_SHADER, fs);
    gProg = glCreateProgram();
    glAttachShader(gProg, v);
    glAttachShader(gProg, f);
    glLinkProgram(gProg);
    gDirLoc = glGetUniformLocation(gProg, "uDir");
    gLodLoc = glGetUniformLocation(gProg, "uLod");
    gCubeLoc = glGetUniformLocation(gProg, "uCube");
    glGenTextures(1, &gOut);
    glBindTexture(GL_TEXTURE_2D, gOut);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, kN, 1);
    glGenFramebuffers(1, &gFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gOut, 0);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && gDirLoc >= 0, "the sampler");
    GLuint vao;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);

    // state the game might have left: all of it must come back
    GLuint gameTex, gameFbo, gameVao;
    glGenTextures(1, &gameTex);
    glGenVertexArrays(1, &gameVao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gameTex);
    glGenFramebuffers(1, &gameFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gameFbo);
    glBindVertexArray(gameVao);
    glUseProgram(gProg);
    glActiveTexture(GL_TEXTURE3);
    glViewport(3, 4, 50, 60);
    glEnable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glEnable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);

    dl::Settings s;
    s.on = true, s.hours = 9.5f, s.heading = 120, s.height = 55, s.bright = 1;
    dl::State st;
    dl::compute(s, &st);
    CHECK(dlgl::render(st, 128) && !dlgl::gGl.cpu && dlgl::gGl.size == 128 && dlgl::gGl.levels == 8, "rendered on the GPU: 128 px, 8 mips");
    GLint i4[4], i1;
    GLboolean b4[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &i1);
    CHECK((GLuint)i1 == gProg, "program put back");
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &i1);
    CHECK((GLuint)i1 == gameVao, "vertex array put back");
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &i1);
    CHECK((GLuint)i1 == gameFbo, "framebuffer put back");
    glGetIntegerv(GL_ACTIVE_TEXTURE, &i1);
    CHECK(i1 == GL_TEXTURE3, "active texture unit put back");
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &i1);
    CHECK((GLuint)i1 == gameTex, "unit 0's cubemap put back");
    glGetIntegerv(GL_VIEWPORT, i4);
    CHECK(i4[0] == 3 && i4[1] == 4 && i4[2] == 50 && i4[3] == 60, "viewport put back");
    CHECK(glIsEnabled(GL_BLEND) && glIsEnabled(GL_DEPTH_TEST) && glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_SCISSOR_TEST), "enables put back");
    glGetBooleanv(GL_COLOR_WRITEMASK, b4);
    CHECK(b4[0] && !b4[1] && b4[2] && !b4[3], "colour mask put back");
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &i1);
    CHECK(i1 == 2, "unpack alignment put back");
    CHECK(glGetError() == GL_NO_ERROR, "no GL error (GPU render)");
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(vao);

    // the shader is the model, the faces as GL's cube lookup reads them
    CHECK(compare(st, dlgl::gGl.tex, "GPU, morning") < 0.04f, "the GPU sky is the model's");
    V3 sunAt = brightestNear(dlgl::gGl.tex, st.light);
    float off = acosf(dl::clampf(dl::dot(sunAt, st.light), -1, 1)) * 57.2958f;
    CHECK(off < 1.5f, "the sun's disc %.2f degrees from where the light comes from", off);
    // the last mip: the whole sky's average, blue by day
    V3 dirs[kN], got[kN];
    for (int i = 0; i < kN; ++i) dirs[i] = dl::unit(dl::v3(cosf(i * 0.7f), 0.5f, sinf(i * 0.7f)));
    sample(dlgl::gGl.tex, dirs, (float)(dlgl::gGl.levels - 1), got);
    CHECK(got[0].z > got[0].x && got[0].x > 0 && isfinite(got[0].x), "the 1 px mip: %.3f %.3f %.3f", got[0].x, got[0].y, got[0].z);
    // a second render with the same names (only the setting moves)
    GLuint tex = dlgl::gGl.tex;
    s.hours = 17.7f;
    dl::compute(s, &st);
    double t0 = nowSec();
    dlgl::render(st, 128);
    printf("sunset render: %.1f ms (llvmpipe)\n", (nowSec() - t0) * 1000);
    CHECK(dlgl::gGl.tex == tex && dlgl::gGl.renders == 2, "the same texture, rendered again");
    CHECK(compare(st, dlgl::gGl.tex, "GPU, sunset") < 0.04f, "the sunset sky is the model's");
    // night (v92: moonless): the sky the model's, black, the light still from above where the moon would be
    s.hours = 23;
    dl::compute(s, &st);
    dlgl::render(st, 128);
    CHECK(compare(st, dlgl::gGl.tex, "GPU, night") < 0.06f, "the night sky is the model's");
    V3 nightAt = brightestNear(dlgl::gGl.tex, st.light);
    V3 nightDirs[kN], nightSky[kN];
    for (int i = 0; i < kN; ++i) nightDirs[i] = nightAt;
    sample(dlgl::gGl.tex, nightDirs, 0, nightSky);
    CHECK(dl::dot(st.light, st.moon) > 0.999f && st.light.y > 0.3f && dl::maxc(nightSky[0]) < 0.01f,
          "no moon in the night sky (%.1e at its brightest near the light), the light from above", dl::maxc(nightSky[0]));
    // v95: the weather's grey sky (overcast 0.8) on the GPU: the model's cloud deck, the sun's disc hidden in it
    s.hours = 9.5f, s.overcast = 0.8f;
    dl::compute(s, &st);
    dlgl::render(st, 128);
    CHECK(compare(st, dlgl::gGl.tex, "GPU, overcast") < 0.04f, "the overcast sky is the model's (GPU)");
    s.overcast = 1;  // full rain: the whole sky grey
    dl::compute(s, &st);
    dlgl::render(st, 128);
    CHECK(compare(st, dlgl::gGl.tex, "GPU, full overcast") < 0.04f, "the full overcast sky is the model's (GPU)");
    sample(dlgl::gGl.tex, dirs, (float)(dlgl::gGl.levels - 1), got);
    CHECK(fabsf(got[0].z - got[0].x) < 0.1f * got[0].z && got[0].x > 0, "full overcast: the 1 px mip grey, not blue: %.3f %.3f %.3f", got[0].x, got[0].y, got[0].z);
    s.overcast = 0;

    // the CPU path: smaller faces, the same sky, its own mips
    dlgl::gForceCpu = true;
    s.hours = 9.5f;
    dl::compute(s, &st);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
    t0 = nowSec();
    CHECK(dlgl::render(st, 128) && dlgl::gGl.cpu && dlgl::gGl.size == dlgl::kCpuSize && dlgl::gGl.levels == 6, "rendered on the CPU: 32 px, 6 mips");
    printf("CPU render: %.1f ms\n", (nowSec() - t0) * 1000);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &i1);
    CHECK(i1 == 8, "unpack alignment put back (CPU)");
    CHECK(glGetError() == GL_NO_ERROR, "no GL error (CPU render)");
    CHECK(compare(st, dlgl::gGl.tex, "CPU, morning") < 0.08f, "the CPU sky is the model's");
    sunAt = brightestNear(dlgl::gGl.tex, st.light);
    off = acosf(dl::clampf(dl::dot(sunAt, st.light), -1, 1)) * 57.2958f;
    CHECK(off < 4, "CPU: the sun's disc %.2f degrees from the light", off);
    sample(dlgl::gGl.tex, dirs, 5, got);
    CHECK(got[0].z > got[0].x && got[0].x > 0, "CPU: the 1 px mip, blue");
    // v95: the CPU's overcast sky is the model's too (the GPU's above): both draw the same weather
    s.overcast = 0.8f;
    dl::compute(s, &st);
    CHECK(dlgl::render(st, 128) && dlgl::gGl.cpu, "the overcast sky rendered on the CPU");
    CHECK(compare(st, dlgl::gGl.tex, "CPU, overcast") < 0.08f, "the overcast sky is the model's (CPU)");
    s.overcast = 0;
    dl::compute(s, &st);
    CHECK(dl::faceDir(0, 0, 0).x == 1, "faceDir");
    // and back to the GPU
    dlgl::gForceCpu = false;
    CHECK(dlgl::render(st, 128) && !dlgl::gGl.cpu && dlgl::gGl.size == 128, "back on the GPU");
    CHECK(glGetError() == GL_NO_ERROR, "no GL error");

    if (failures) printf("%d daylight GL checks failed\n", failures);
    else printf("daylight GL: all checks passed\n");
    return failures ? 1 : 0;
}
