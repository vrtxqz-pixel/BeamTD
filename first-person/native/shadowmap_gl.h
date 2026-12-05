// Shadow maps on the GPU (native/shadowmap.h: what they are and the cascades' math). Included by
// fp_shim.cpp after bmap_glue.h and softbody_glue.h.
//
// One depth texture array (16-bit, a layer a cascade, compared in hardware), drawn at the start of
// the engine's VoxelRenderer::render, before anything of the frame's G-buffer: on a tiled phone GPU
// leaving the G-buffer half drawn for another target would store and reload all five of its
// targets. The casters are the BeamNG map's instances and terrain (bmap_gl.h drawShadow) and the
// soft-body cars (softbody_gl.h drawDepth). The near cascade is drawn every frame, the second every
// other frame, the third and the far one (v86, past 120 / 220 m) one frame in four each (never two of
// those in one frame); a cascade not redrawn keeps the matrix it was drawn with, so its shadows stay
// where they were.
//
// The engine's sun pass reads the maps through its shader as shader_fix.h patches it: the hooked
// glShaderSource notes the patched shader, the hooked glLinkProgram finds the programs holding it
// (noteLink), and each frame their uniforms (the cascades' matrices, reaches, texel sizes, depth
// bias) are set here; the array stays bound to texture unit kUnit, which the engine never uses
// (it binds 0..10, and its blue noise on 15: a second sampler type on that unit made GL refuse the
// ray-traced sun pass's draw). Off: the shader's own switch (uFpSmMisc.x) is 0 and it skips the
// lookups.
#pragma once

#include "shadowmap.h"

namespace smgl {

const int kUnit = 13;  // GL ES 3.0 guarantees 16 fragment texture units; the engine uses 0..10 and 15
const float kPolyFactor = 1.5f, kPolyUnits = 2.0f;

struct SunProg {
    GLuint p = 0;
    GLint sm = -1, tex = -1, reach = -1, texel = -1, bias = -1, misc = -1, lightDir = -1;
};
// Every linked program holding the patched sun pass, not only the newest (v85): a GPU or a setting
// can give the engine more than one, and one left without the uniforms draws no shadow maps. All
// get them each frame; the one the engine last drew with gives the sun's direction.
const int kMaxSun = 4;
SunProg gSuns[kMaxSun];
int gNSun = 0;
int gUsedSun = -1;  // index into gSuns of the program the engine switched to last (onUseProgram)
// The engine's sun pass linked without the patch (h_glShaderSource fell back to the engine's own text:
// our fix did not compile on this GPU) reads no shadow maps; v88 notes such programs so the overlay
// can say so instead of "4 maps to 800 m" over a picture without them.
GLuint gPlain[kMaxSun];
int gNPlain = 0;
int gLastSun = 0;  // the engine's last sun-pass program: 1 patched, -1 not patched, 0 none seen
GLuint gShaders[8];  // the patched sun shaders the engine compiled (newest last)
int gNShaders = 0;
// The traced ambient pass (shader_fix.h's AO fix): the screen-space AO it multiplies by, on BeamNG maps
struct AoProg { GLuint p = 0; GLint vp = -1, ao = -1; };
AoProg gAo;
GLuint gAoShaders[8];
int gNAoShaders = 0;
// v94: the reflection pass's programs with screen-space rays on BeamNG maps (shader_fix.h REFL; one per variant)
struct SsrProg { GLuint p = 0; GLint ssr = -1; };
const int kMaxSsr = 4;
SsrProg gSsr[kMaxSsr];
int gNSsr = 0;
GLuint gSsrShaders[8];
int gNSsrShaders = 0;
bool gSsrWanted = true;  // the harness's "shadowmaps ssr 0|1"
bool gSsrOn = false;     // as last set (setSsr)

struct Gpu {
    GLuint tex = 0, fbo[smap::kCascades] = {0, 0, 0, 0};
    int res = 0;
};
Gpu gGpu;
int gFailedRes = 0;      // a size this GPU refused: not tried again until the setting changes
unsigned gFailedErr = 0;  // its GL error or framebuffer status
smap::Plan gPlan;        // this frame's cascades
smap::Cascade gDrawn[smap::kCascades];  // the matrices each layer was last drawn with
bool gHave[smap::kCascades];
unsigned gFrame = 0;
bool gApplied = false;   // the sun programs hold shadow-map uniforms that are on
int gLastMode = -1;
float gMs = 0, gMsWorst = 0;  // FPS overlay: this frame's shadow-map time
struct Stats { int cascades, draws, tris; } gStats;
// What the FPS overlay says (FpShadowMapInfo): on, or why not.
enum Status { ST_OFF = 0, ST_ON = 1, ST_NO_SUN_PASS = 2, ST_SUN_LOW = 3, ST_GPU = 4, ST_NO_VIEW = 5, ST_UNPATCHED = 6, ST_DIM = 7 };
// v91: under this light (the engine's sun colour, brightest channel) the maps are not drawn: moonlight (1/80
// of the sun's, native/daylight.h) and the dusk hand-over cast shadows too faint to see, and the four
// cascades cost the phone 2-2.5 ms of GPU and up to 10 ms of the game thread a frame.
const float kDimLight = 0.03f;
int gStatus = ST_OFF;
int gLive = 0;    // cascades in use (3, or 4 with the far one)
float gFar = 0;   // m: how far the shadows reach
float gSunEl = 0;  // degrees: the sun's height above the horizon as the engine last drew it (the overlay)

// A new GL context (native/glgen.h), before the new engine compiles anything: the engine's shader and
// program numbers noted so far and our maps' names were the old one's - forgotten, not deleted.
inline void forget() {
    for (SunProg& s : gSuns) s = SunProg();
    gNSun = 0;
    gUsedSun = -1;
    gNPlain = 0;
    gLastSun = 0;
    gNShaders = 0;
    gAo = AoProg();
    gNAoShaders = 0;
    gNSsr = 0;
    gNSsrShaders = 0;
    gSsrOn = false;
    gGpu = Gpu();
    for (bool& h : gHave) h = false;
    gFailedRes = 0;
    gFailedErr = 0;
    gApplied = false;
    gLastMode = -1;
}

// ---- the engine's sun program (hooked glShaderSource / glLinkProgram) ------------------------------
inline void remember(GLuint* list, int& n, GLuint s) {
    if (n == 8) {
        memmove(list, list + 1, sizeof(GLuint) * 7);
        --n;
    }
    list[n++] = s;
}
inline void noteShader(GLuint s) { remember(gShaders, gNShaders, s); }
inline void noteAoShader(GLuint s) { remember(gAoShaders, gNAoShaders, s); }
inline void noteSsrShader(GLuint s) { remember(gSsrShaders, gNSsrShaders, s); }
inline bool holds(const GLuint* sh, int n, const GLuint* list, int nList) {
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < nList; ++k)
            if (sh[i] == list[k]) return true;
    return false;
}

inline int findSun(GLuint p) {
    for (int i = 0; i < gNSun; ++i)
        if (gSuns[i].p == p) return i;
    return -1;
}
inline int findPlain(GLuint p) {
    for (int i = 0; i < gNPlain; ++i)
        if (gPlain[i] == p) return i;
    return -1;
}
inline void notePlain(GLuint p, bool plain) {
    const int i = findPlain(p);
    if (!plain) {
        if (i >= 0) gPlain[i] = gPlain[--gNPlain];
        return;
    }
    if (i >= 0) return;
    if (gNPlain == kMaxSun) {
        memmove(gPlain, gPlain + 1, sizeof(GLuint) * (kMaxSun - 1));
        --gNPlain;
    }
    gPlain[gNPlain++] = p;
    LOG("shadow maps: the engine's sun pass, program %u, is not patched: it reads no shadow maps", p);
}
inline void dropSun(int i) {
    memmove(gSuns + i, gSuns + i + 1, sizeof(SunProg) * (size_t)(gNSun - i - 1));
    --gNSun;
    gUsedSun = gUsedSun == i ? -1 : (gUsedSun > i ? gUsedSun - 1 : gUsedSun);
}
// The sun program the sun's direction is read from: the one drawn with last, else the newest.
inline const SunProg* sunProg() {
    if (gUsedSun >= 0 && gUsedSun < gNSun) return &gSuns[gUsedSun];
    return gNSun ? &gSuns[gNSun - 1] : nullptr;
}
inline GLuint sunProgram() {
    const SunProg* s = sunProg();
    return s ? s->p : 0;
}

inline void noteLink(GLuint p) {
    GLuint sh[8];
    GLsizei n = 0;
    glGetAttachedShaders(p, 8, &n, sh);
    if (holds(sh, n, gAoShaders, gNAoShaders)) {
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        AoProg a;
        a.p = p;
        a.vp = glGetUniformLocation(p, "uFpVp");
        a.ao = glGetUniformLocation(p, "uFpAo");
        if (ok && a.vp >= 0 && a.ao >= 0) {
            GLint prev = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
            glUseProgram(p);
            glUniform4f(a.ao, 0, 0, 0, 0);
            glUseProgram((GLuint)prev);
            gAo = a;
            LOG("ambient occlusion: the traced ambient pass is program %u", p);
        }
    } else if (p == gAo.p) {
        gAo = AoProg();
    }
    {   // v94: a reflection program (linked again under the same id: what it holds now decides)
        int at = -1;
        for (int i = 0; i < gNSsr; ++i)
            if (gSsr[i].p == p) at = i;
        if (at >= 0) gSsr[at] = gSsr[--gNSsr];
        GLint ok = 0;
        if (holds(sh, n, gSsrShaders, gNSsrShaders)) glGetProgramiv(p, GL_LINK_STATUS, &ok);
        const GLint loc = ok ? glGetUniformLocation(p, "uFpSsr") : -1;
        if (loc >= 0) {
            GLint prev = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
            glUseProgram(p);
            glUniform4f(loc, 0, 0, 0, 0);
            glUseProgram((GLuint)prev);
            if (gNSsr == kMaxSsr) memmove(gSsr, gSsr + 1, sizeof(SsrProg) * (kMaxSsr - 1)), --gNSsr;
            gSsr[gNSsr].p = p;
            gSsr[gNSsr++].ssr = loc;
            LOG("reflections: the reflection pass is program %u (screen-space rays on BeamNG maps)", p);
        }
    }
    const int at = findSun(p);  // the id linked again: what it holds now decides
    GLint ok = 0;
    if (holds(sh, n, gShaders, gNShaders)) glGetProgramiv(p, GL_LINK_STATUS, &ok);
    SunProg s;
    if (ok) {
        s.p = p;
        s.sm = glGetUniformLocation(p, "uFpSm");
        s.tex = glGetUniformLocation(p, "uFpSmTex");
        s.reach = glGetUniformLocation(p, "uFpSmReach");
        s.texel = glGetUniformLocation(p, "uFpSmTexel");
        s.bias = glGetUniformLocation(p, "uFpSmBias");
        s.misc = glGetUniformLocation(p, "uFpSmMisc");
        s.lightDir = glGetUniformLocation(p, "uLightDir");
    }
    if (!ok || s.sm < 0 || s.misc < 0) {  // not a sun pass (or the compiler dropped the maps): nothing to set
        if (at >= 0) dropSun(at);
        // the engine's own sun pass (its uniforms: no other pass has uLightDir, uLightLength and uNormal)
        // linked without the patch
        GLint linked = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &linked);
        notePlain(p, linked && glGetUniformLocation(p, "uLightDir") >= 0 && glGetUniformLocation(p, "uLightLength") >= 0 &&
                         glGetUniformLocation(p, "uNormal") >= 0 && glGetUniformLocation(p, "uVpInvMatrix") >= 0);
        return;
    }
    notePlain(p, false);
    // the sampler on its own unit before the engine ever draws with it: left on unit 0 it would
    // share a unit with a 2D sampler, and GL refuses to draw with two sampler types on one unit
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    glUseProgram(p);
    glUniform1i(s.sm, kUnit);
    glUniform4f(s.misc, 0, 0, 0, 0);
    glUseProgram((GLuint)prev);
    if (at >= 0) {
        gSuns[at] = s;
    } else {
        if (gNSun == kMaxSun) dropSun(0);
        gSuns[gNSun++] = s;
    }
    gApplied = false;
    LOG("shadow maps: the sun pass is program %u (%d known)", p, gNSun);
}

// ---- the depth maps ----------------------------------------------------------------------------
inline void release() {
    if (gGpu.fbo[0]) glDeleteFramebuffers(smap::kCascades, gGpu.fbo);
    if (gGpu.tex) glDeleteTextures(1, &gGpu.tex);
    gGpu = Gpu();
    for (bool& h : gHave) h = false;
}

inline bool ensure(int res) {
    if (gGpu.tex) {
        if (glIsTexture(gGpu.tex) && glIsFramebuffer(gGpu.fbo[0])) {
            if (gGpu.res == res) return true;
            release();
        } else {  // a lost context (the app was paused): the names are not ours any more, nothing to delete
            gGpu = Gpu();
            for (bool& h : gHave) h = false;
            gFailedRes = 0;
            LOG("shadow maps: the GL context was lost, making them again");
        }
    }
    if (res == gFailedRes) return false;
    // An error something else left pending is not this GPU refusing the maps: v85 took one for a
    // refusal and kept the shadow maps off until the app was restarted.
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {
    }
    GLint prevFb = 0, prevTex = 0, prevActive = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFb);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glActiveTexture(GL_TEXTURE0 + kUnit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prevTex);
    glGenTextures(1, &gGpu.tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, gGpu.tex);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT16, res, res, smap::kCascades);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glGenFramebuffers(smap::kCascades, gGpu.fbo);
    const GLenum err = glGetError();
    GLenum status = GL_FRAMEBUFFER_COMPLETE;
    bool ok = err == GL_NO_ERROR;
    for (int i = 0; i < smap::kCascades && ok; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, gGpu.fbo[i]);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, gGpu.tex, 0, i);
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
        status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        ok = status == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFb);
    glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)prevTex);
    glActiveTexture((GLenum)prevActive);
    if (!ok) {
        LOG("shadow maps: no %d x %d depth array on this GPU (GL error 0x%x, framebuffer 0x%x), off", res, res, err, status);
        release();
        gFailedRes = res;
        gFailedErr = err != GL_NO_ERROR ? err : status;
        return false;
    }
    gGpu.res = res;
    LOG("shadow maps: %d layers of %d x %d", smap::kCascades, res, res);
    return true;
}

// Which cascades this frame redraws: the near one always, the middle one on even frames, the third
// and the far one each one frame in four, on odd frames (never more than two layers a frame); any
// never drawn yet as well.
inline bool due(int i, unsigned frame) {
    if (!gHave[i]) return true;
    if (i == 0) return true;
    if (i == 1) return (frame & 1) == 0;
    if (i == 2) return (frame & 3) == 1;
    return (frame & 3) == 3;
}

// ---- a frame -------------------------------------------------------------------------------------
// minRadius: casters smaller than this (m, about a texel of the cascade) cast nothing it can show
typedef void (*Casters)(const float* lightVp, const float* eye, int cascade, float minRadius);

// The maps on their unit, with no sampler object there: a sampler's own parameters replace the
// texture's, and without its depth comparison a shadow lookup is undefined.
inline void bindMaps() {
    GLint active = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0 + kUnit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, gGpu.tex);
    glBindSampler(kUnit, 0);
    glActiveTexture((GLenum)active);
}

// The engine switching to a sun program (hooked glUseProgram): noted as the one drawn with, and the
// maps on their unit again, in case anything bound another texture there since render().
inline void onUseProgram(GLuint p) {
    if (!p || (!gNSun && !gNPlain)) return;
    const int i = findSun(p);
    if (i < 0) {
        if (findPlain(p) >= 0) gLastSun = -1;
        return;
    }
    gUsedSun = i;
    gLastSun = 1;
    if (gApplied && gGpu.tex) bindMaps();
}

// The traced ambient pass's screen-space AO: on (a BeamNG map), this frame's view-projection and its
// depth mapping (clip z = a w + b, so the view depth of a depth-buffer value d is b / (2d - 1 - a)).
bool gAoOn = false;
inline void setAo(bool on, const float* vp) {
    if (!gAo.p || (!on && !gAoOn)) return;
    const float* r2 = vp + 2;  // row 2 and row 3 of the column-major matrix: vp[2 + 4k], vp[3 + 4k]
    const float* r3 = vp + 3;
    float a = 0, l = 0;
    for (int k = 0; k < 3; ++k) a += r2[4 * k] * r3[4 * k], l += r3[4 * k] * r3[4 * k];
    if (!(l > 1e-12f)) on = false;
    a = l > 1e-12f ? a / l : 0.0f;
    const float b = r2[12] - a * r3[12];
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    glUseProgram(gAo.p);
    glUniformMatrix4fv(gAo.vp, 1, GL_FALSE, vp);
    glUniform4f(gAo.ao, on ? 1.0f : 0.0f, a, b, 0.0f);
    glUseProgram((GLuint)prev);
    gAoOn = on;
}

// v94: the reflection pass's screen-space rays: on (a BeamNG map), the same depth mapping as setAo, and the
// smoothness a pixel needs (the material target's green: the cars' paint 0.92, glass, chrome).
const float kSsrSmooth = 0.6f;
inline void setSsr(bool on, const float* vp) {
    if (!gNSsr || (!on && !gSsrOn)) return;
    const float* r2 = vp + 2;
    const float* r3 = vp + 3;
    float a = 0, l = 0;
    for (int k = 0; k < 3; ++k) a += r2[4 * k] * r3[4 * k], l += r3[4 * k] * r3[4 * k];
    if (!(l > 1e-12f)) on = false;
    a = l > 1e-12f ? a / l : 0.0f;
    const float b = r2[12] - a * r3[12];
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    for (int i = 0; i < gNSsr; ++i) {
        glUseProgram(gSsr[i].p);
        glUniform4f(gSsr[i].ssr, on ? 1.0f : 0.0f, a, b, kSsrSmooth);
    }
    glUseProgram((GLuint)prev);
    gSsrOn = on;
}


// Every sun program's uniforms: on, the layers as last drawn (a fourth not in use repeats the third,
// whose reach then ends them); off, the shader's switch (uFpSmMisc.x) at 0.
inline void setUniforms(bool on) {
    float tex[16 * smap::kCascades], reach[smap::kCascades], texel[smap::kCascades], bias[smap::kCascades];
    const int n = on ? gPlan.n : 0;
    for (int i = 0; i < smap::kCascades && n > 0; ++i) {
        const smap::Cascade& c = gDrawn[i < n ? i : n - 1];
        memcpy(tex + 16 * i, c.tex, sizeof(float) * 16);
        reach[i] = c.reach;
        texel[i] = c.texel;
        bias[i] = 0.75f * c.texel / c.depthRange;  // depth units: three quarters of a texel
    }
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    for (int k = 0; k < gNSun;) {
        const SunProg& s = gSuns[k];
        if (!glIsProgram(s.p)) {  // deleted by the engine (or a lost context)
            dropSun(k);
            continue;
        }
        glUseProgram(s.p);
        if (n > 0) {
            glUniformMatrix4fv(s.tex, smap::kCascades, GL_FALSE, tex);
            glUniform4fv(s.reach, 1, reach);
            glUniform4fv(s.texel, 1, texel);
            glUniform4fv(s.bias, 1, bias);
            // on, where the fade starts, the lookups' offset (half a texel)
            glUniform4f(s.misc, 1.0f, reach[smap::kCascades - 1] * smap::kFade, 0.5f / (float)gGpu.res, 0.0f);
        } else {
            glUniform4f(s.misc, 0, 0, 0, 0);
        }
        ++k;
    }
    glUseProgram((GLuint)prev);
    gApplied = n > 0 && gNSun > 0;
}

// At the start of VoxelRenderer::render: stable is the frame's unjittered view-projection; farCap the
// farthest anything casts (a BeamNG map's draw distance, 0 without one: the three near cascades).
inline void render(int mode, const float* stable, Casters casters, double (*now)(), float farCap, float lightMax = 1.0f) {
    const double t0 = now();
    gStats = Stats{0, 0, 0};
    ++gFrame;
    if (mode != gLastMode) {
        for (bool& h : gHave) h = false;
        gLastMode = mode;
        gFailedRes = 0;  // chosen again: the GPU gets another try
    }
    gMs = 0;
    gLive = 0;
    if (mode == smap::OFF) {
        if (gApplied) setUniforms(false);
        if (gGpu.tex) release();  // switched off: its memory back
        gStatus = ST_OFF;
        return;
    }
    const SunProg* sp = sunProg();
    float sun[3] = {0, 0, 0};
    if (sp && sp->lightDir >= 0) glGetUniformfv(sp->p, sp->lightDir, sun);  // last frame's sun
    const float sl = sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    gSunEl = sl > 1e-6f ? asinf(fmaxf(-1.0f, fminf(1.0f, sun[1] / sl))) * 57.29578f : 0.0f;
    int why = ST_ON;
    if (gLastSun < 0) {
        why = ST_UNPATCHED;  // last frame's sun pass drew with the engine's own program: nothing reads the maps
    } else if (!sp) {
        why = ST_NO_SUN_PASS;  // the sun pass was not patched: nothing would read the maps
    } else if (lightMax < kDimLight) {
        why = ST_DIM;  // v91: the light too dim for its shadows to show (night)
    } else if (!smap::plan(gPlan, mode, stable, sun, farCap)) {
        why = sl > 1e-6f && sun[1] < 0.02f * sl ? ST_SUN_LOW : ST_NO_VIEW;
    } else if (!ensure(gPlan.res)) {
        why = ST_GPU;
    }
    if (why != ST_ON) {
        if (gApplied) setUniforms(false);
        gStatus = why;
        return;
    }
    GLint fb = 0, readFb = 0, vp[4] = {0, 0, 1, 1};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFb);
    glGetIntegerv(GL_VIEWPORT, vp);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    sbgl::Saved saved;
    saved.save();
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(kPolyFactor, kPolyUnits);
    for (int i = 0; i < gPlan.n; ++i) {
        if (!due(i, gFrame)) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, gGpu.fbo[i]);
        glViewport(0, 0, gGpu.res, gGpu.res);
        glClear(GL_DEPTH_BUFFER_BIT);
        casters(gPlan.c[i].lightVp, gPlan.eye, i, gPlan.c[i].texel);
        gDrawn[i] = gPlan.c[i];
        gHave[i] = true;
        ++gStats.cascades;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)readFb);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    saved.restore();
    setUniforms(true);
    bindMaps();
    gLive = gPlan.n;
    gFar = gPlan.fade1;
    gStatus = ST_ON;
    gMs = (float)((now() - t0) * 1000.0);
}

}  // namespace smgl
