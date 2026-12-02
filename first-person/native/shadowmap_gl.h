// Shadow maps on the GPU (native/shadowmap.h: what they are and the cascades' math). Included by
// fp_shim.cpp after bmap_glue.h and softbody_glue.h.
//
// One depth texture array (16-bit, a layer a cascade, compared in hardware), drawn at the start of
// the engine's VoxelRenderer::render, before anything of the frame's G-buffer: on a tiled phone GPU
// leaving the G-buffer half drawn for another target would store and reload all five of its
// targets. The casters are the BeamNG map's instances and terrain (bmap_gl.h drawShadow) and the
// soft-body cars (softbody_gl.h drawDepth). The near cascade is drawn every frame, the middle one
// every other frame and the far one every fourth (never both of those in one frame); a cascade not
// redrawn keeps the matrix it was drawn with, so its shadows stay where they were.
//
// The engine's sun pass reads the maps through its shader as shader_fix.h patches it: the hooked
// glShaderSource notes the patched shader, the hooked glLinkProgram finds the program holding it
// (noteLink), and each frame its uniforms (the cascades' matrices, reaches, texel sizes, depth
// bias) are set here; the array stays bound to texture unit kUnit, which the engine never uses
// (it binds 0..10, and its blue noise on 15: a second sampler type on that unit made GL refuse the
// ray-traced sun pass's draw). Off: the shader's own switch (uFpSmTexel.w) is 0 and it skips the
// lookups.
#pragma once

#include "shadowmap.h"

namespace smgl {

const int kUnit = 13;  // GL ES 3.0 guarantees 16 fragment texture units; the engine uses 0..10 and 15
const float kPolyFactor = 1.5f, kPolyUnits = 2.0f;

struct SunProg {
    GLuint p = 0;
    GLint sm = -1, tex = -1, reach = -1, texel = -1, bias = -1, lightDir = -1;
};
SunProg gSun;
GLuint gShaders[8];  // the patched sun shaders the engine compiled (newest last)
int gNShaders = 0;
// The traced ambient pass (shader_fix.h's AO fix): the screen-space AO it multiplies by, on BeamNG maps
struct AoProg { GLuint p = 0; GLint vp = -1, ao = -1; };
AoProg gAo;
GLuint gAoShaders[8];
int gNAoShaders = 0;

struct Gpu {
    GLuint tex = 0, fbo[smap::kCascades] = {0, 0, 0};
    int res = 0;
    bool failed = false;
};
Gpu gGpu;
smap::Plan gPlan;        // this frame's cascades
smap::Cascade gDrawn[smap::kCascades];  // the matrices each layer was last drawn with
bool gHave[smap::kCascades];
unsigned gFrame = 0;
bool gApplied = false;   // the sun program holds shadow-map uniforms that are on
int gLastMode = -1;
float gMs = 0, gMsWorst = 0;  // FPS overlay: this frame's shadow-map time
struct Stats { int cascades, draws, tris; } gStats;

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
inline bool holds(const GLuint* sh, int n, const GLuint* list, int nList) {
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < nList; ++k)
            if (sh[i] == list[k]) return true;
    return false;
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
    const bool sun = holds(sh, n, gShaders, gNShaders);
    if (!sun) {
        if (p == gSun.p) gSun = SunProg();  // the id came back as another program
        return;
    }
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return;
    SunProg s;
    s.p = p;
    s.sm = glGetUniformLocation(p, "uFpSm");
    s.tex = glGetUniformLocation(p, "uFpSmTex");
    s.reach = glGetUniformLocation(p, "uFpSmReach");
    s.texel = glGetUniformLocation(p, "uFpSmTexel");
    s.bias = glGetUniformLocation(p, "uFpSmBias");
    s.lightDir = glGetUniformLocation(p, "uLightDir");
    if (s.sm < 0 || s.texel < 0) return;  // the compiler dropped them: nothing to set
    // the sampler on its own unit before the engine ever draws with it: left on unit 0 it would
    // share a unit with a 2D sampler, and GL refuses to draw with two sampler types on one unit
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    glUseProgram(p);
    glUniform1i(s.sm, kUnit);
    glUniform4f(s.texel, 0, 0, 0, 0);
    glUseProgram((GLuint)prev);
    gSun = s;
    gApplied = false;
    LOG("shadow maps: the sun pass is program %u", p);
}

// ---- the depth maps ----------------------------------------------------------------------------
inline void release() {
    if (gGpu.fbo[0]) glDeleteFramebuffers(smap::kCascades, gGpu.fbo);
    if (gGpu.tex) glDeleteTextures(1, &gGpu.tex);
    gGpu = Gpu();
    for (bool& h : gHave) h = false;
}

inline bool ensure(int res) {
    if (gGpu.failed) return false;
    if (gGpu.tex && gGpu.res == res) return true;
    release();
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
    bool ok = glGetError() == GL_NO_ERROR;
    for (int i = 0; i < smap::kCascades && ok; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, gGpu.fbo[i]);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, gGpu.tex, 0, i);
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
        ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFb);
    glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)prevTex);
    glActiveTexture((GLenum)prevActive);
    if (!ok) {
        LOG("shadow maps: no %d x %d depth array on this GPU (GL error 0x%x), off", res, res, glGetError());
        release();
        gGpu.failed = true;
        return false;
    }
    gGpu.res = res;
    LOG("shadow maps: %d cascades of %d x %d", smap::kCascades, res, res);
    return true;
}

// Which cascades this frame redraws: the near one always, the middle one on even frames, the far
// one on odd frames one in two (never more than two layers a frame); any never drawn yet as well.
inline bool due(int i, unsigned frame) {
    if (!gHave[i]) return true;
    if (i == 0) return true;
    if (i == 1) return (frame & 1) == 0;
    return (frame & 3) == 1;
}

// ---- a frame -------------------------------------------------------------------------------------
typedef void (*Casters)(const float* lightVp, const float* eye, int cascade);

// The engine switching to the sun program (hooked glUseProgram): the maps on their unit again, in
// case anything bound another texture there since render().
inline void onUseProgram(GLuint p) {
    if (!p || p != gSun.p || !gApplied || !gGpu.tex) return;
    GLint active = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0 + kUnit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, gGpu.tex);
    glActiveTexture((GLenum)active);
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

inline void setUniforms(bool on) {
    if (!gSun.p) return;
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    glUseProgram(gSun.p);
    if (on) {
        float tex[16 * smap::kCascades], bias[4];
        for (int i = 0; i < smap::kCascades; ++i) {
            memcpy(tex + 16 * i, gDrawn[i].tex, sizeof(float) * 16);
            bias[i] = 0.75f * gDrawn[i].texel / gDrawn[i].depthRange;  // depth units: three quarters of a texel
        }
        bias[3] = 0.5f / (float)gGpu.res;  // the lookups' offset: half a texel
        glUniformMatrix4fv(gSun.tex, smap::kCascades, GL_FALSE, tex);
        glUniform4f(gSun.reach, gDrawn[0].reach, gDrawn[1].reach, gDrawn[2].reach, gPlan.fade0);
        glUniform4f(gSun.texel, gDrawn[0].texel, gDrawn[1].texel, gDrawn[2].texel, 1.0f);
        glUniform4fv(gSun.bias, 1, bias);
    } else {
        glUniform4f(gSun.texel, 0, 0, 0, 0);
    }
    glUseProgram((GLuint)prev);
    gApplied = on;
}

// At the start of VoxelRenderer::render: stable is the frame's unjittered view-projection.
inline void render(int mode, const float* stable, Casters casters, double (*now)()) {
    const double t0 = now();
    gStats = Stats{0, 0, 0};
    ++gFrame;
    if (mode != gLastMode) {
        for (bool& h : gHave) h = false;
        gLastMode = mode;
    }
    if (!gSun.p) { gMs = 0; return; }  // the sun pass was not patched: nothing would read the maps
    float sun[3] = {0, 0, 0};
    if (mode != smap::OFF && gSun.lightDir >= 0) glGetUniformfv(gSun.p, gSun.lightDir, sun);  // last frame's sun
    const bool on = mode != smap::OFF && smap::plan(gPlan, mode, stable, sun) && ensure(gPlan.res);
    if (!on) {
        if (gApplied) setUniforms(false);
        if (mode == smap::OFF && gGpu.tex) release();  // switched off: its memory back
        gMs = 0;
        return;
    }
    GLint fb = 0, readFb = 0, vp[4] = {0, 0, 1, 1}, active = 0;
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
    for (int i = 0; i < smap::kCascades; ++i) {
        if (!due(i, gFrame)) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, gGpu.fbo[i]);
        glViewport(0, 0, gGpu.res, gGpu.res);
        glClear(GL_DEPTH_BUFFER_BIT);
        casters(gPlan.c[i].lightVp, gPlan.eye, i);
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
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0 + kUnit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, gGpu.tex);
    glActiveTexture((GLenum)active);
    gMs = (float)((now() - t0) * 1000.0);
}

}  // namespace smgl
