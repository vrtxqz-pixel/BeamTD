// The time-of-day sky rendered into a cubemap of our own (native/daylight.h's skyGlsl), which
// native/daylight_glue.h hands to the engine's SkyRenderer in place of the level's sky texture: the
// engine then draws it as the sky, fogs its horizon and reflects it (textureLod by roughness, so the
// mips are made too). Included by fp_shim.cpp before daylight_glue.h.
//
// RGBA16F like the engine's own sky (Cubemap::loadDds on GL ES 3), linear radiance, in world
// directions (the glue sets the sky's rotation to none). Rendered at the end of a frame, only when
// the setting changes; every GL state it touches is put back. A GPU that cannot render to RGBA16F
// (no EXT_color_buffer_half_float) or compile the shader gets the same sky from the CPU: smaller
// faces, uploaded with their mips.
#pragma once
#include "daylight.h"

namespace dlgl {

const int kCpuSize = 32;

struct Gl {
    GLuint prog, vao, fbo, tex;
    int size, levels;
    GLint uFace, uSize, uStars, uMoonI, uSun, uMoon, uSunDisc, uMoonDisc, uNightSky, uLight, uLightColor, uAmbient, uCloud;
    bool cpu;        // the CPU fills tex
    bool gpuFailed;  // the shader or the framebuffer failed once: the CPU from then on
    int renders;
    double ms;  // the last render, CPU side (submission)
};
Gl gGl;
bool gForceCpu;  // the harness ("sky cpu 1"): the CPU path, as on a GPU without half-float rendering

const char* kVs = "#version 300 es\nvoid main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));"
                  " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";

inline GLuint shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("sky shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// Every state the render touches.
struct Saved {
    GLint prog, vao, drawFbo, readFbo, active, cube, view[4], unpack[5];
    GLboolean depth, blend, cull, scissor, stencil, discard, depthMask, colorMask[4];
    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &cube);
        glGetIntegerv(GL_VIEWPORT, view);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack[0]);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpack[1]);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack[2]);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpack[3]);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpack[4]);
        depth = glIsEnabled(GL_DEPTH_TEST);
        blend = glIsEnabled(GL_BLEND);
        cull = glIsEnabled(GL_CULL_FACE);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        discard = glIsEnabled(GL_RASTERIZER_DISCARD);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    }
    static void set(GLenum cap, GLboolean on) { if (on) glEnable(cap); else glDisable(cap); }
    void restore() {
        glUseProgram((GLuint)prog);
        glBindVertexArray((GLuint)vao);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)readFbo);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, (GLuint)cube);
        glActiveTexture((GLenum)active);
        glViewport(view[0], view[1], view[2], view[3]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)unpack[0]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpack[1]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpack[2]);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpack[3]);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpack[4]);
        set(GL_DEPTH_TEST, depth);
        set(GL_BLEND, blend);
        set(GL_CULL_FACE, cull);
        set(GL_SCISSOR_TEST, scissor);
        set(GL_STENCIL_TEST, stencil);
        set(GL_RASTERIZER_DISCARD, discard);
        glDepthMask(depthMask);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    }
};

inline void destroy() {
    if (gGl.prog) glDeleteProgram(gGl.prog);
    if (gGl.vao) glDeleteVertexArrays(1, &gGl.vao);
    if (gGl.fbo) glDeleteFramebuffers(1, &gGl.fbo);
    if (gGl.tex) glDeleteTextures(1, &gGl.tex);
    Gl keep = gGl;
    gGl = Gl();
    gGl.renders = keep.renders;
    gGl.gpuFailed = keep.gpuFailed;
}
// A new GL context (native/glgen.h): the names were the old one's - forgotten, not deleted.
inline void forget() {
    Gl keep = gGl;
    gGl = Gl();
    gGl.renders = keep.renders;
    gGl.gpuFailed = keep.gpuFailed;
}

// The cubemap: size x size per face, every mip (GL state saved by the caller).
inline void makeTexture(int size) {
    gGl.size = size;
    gGl.levels = 1;
    while ((size >> gGl.levels) > 0) ++gGl.levels;
    glGenTextures(1, &gGl.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gGl.tex);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, gGl.levels, GL_RGBA16F, size, size);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}

// The shader, the texture and a framebuffer on it; false (and everything deleted) where the GPU
// cannot.
inline bool initGpu(int size) {
    GLuint v = shader(GL_VERTEX_SHADER, kVs), f = shader(GL_FRAGMENT_SHADER, dl::skyGlsl());
    GLuint p = v && f ? glCreateProgram() : 0;
    if (p) {
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024] = "";
            glGetProgramInfoLog(p, sizeof log, nullptr, log);
            LOG("sky program: %s", log);
            glDeleteProgram(p);
            p = 0;
        }
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    if (!p) return false;
    gGl.prog = p;
    const char* names[] = {"uFace", "uSize", "uStars", "uMoonI", "uSun", "uMoon", "uSunDisc", "uMoonDisc", "uNightSky", "uLight", "uLightColor", "uAmbient", "uCloud"};
    GLint* locs[] = {&gGl.uFace, &gGl.uSize, &gGl.uStars, &gGl.uMoonI, &gGl.uSun, &gGl.uMoon, &gGl.uSunDisc, &gGl.uMoonDisc, &gGl.uNightSky, &gGl.uLight, &gGl.uLightColor, &gGl.uAmbient, &gGl.uCloud};
    for (int i = 0; i < 13; ++i) *locs[i] = glGetUniformLocation(p, names[i]);
    Saved s;
    s.save();
    glGenVertexArrays(1, &gGl.vao);
    glGenFramebuffers(1, &gGl.fbo);
    makeTexture(size);
    glBindFramebuffer(GL_FRAMEBUFFER, gGl.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, gGl.tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0, 0);
    s.restore();
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        LOG("sky cubemap: framebuffer incomplete (0x%x)", st);
        destroy();
        return false;
    }
    return true;
}

// The program, the texture and the framebuffer, or (the GPU cannot, or gForceCpu) a smaller
// texture the CPU fills.
inline bool init(int size) {
    bool cpu = gForceCpu || gGl.gpuFailed;
    if (gGl.tex && glIsTexture(gGl.tex) && gGl.cpu == cpu) return true;
    destroy();  // a lost context (the app was paused) leaves names that are no longer ours
    if (!cpu) {
        if (initGpu(size)) {
            LOG("sky cubemap: %d px faces, %d mips, GPU", size, gGl.levels);
            return true;
        }
        gGl.gpuFailed = true;
    }
    Saved s;
    s.save();
    makeTexture(kCpuSize);
    s.restore();
    gGl.cpu = true;
    LOG("sky cubemap: %d px faces, %d mips, CPU", kCpuSize, gGl.levels);
    return true;
}

inline void vec(GLint loc, dl::V3 v) { glUniform3f(loc, v.x, v.y, v.z); }

inline void renderGpu(const dl::State& st) {
    Saved s;
    s.save();
    glBindFramebuffer(GL_FRAMEBUFFER, gGl.fbo);
    glViewport(0, 0, gGl.size, gGl.size);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_RASTERIZER_DISCARD);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(gGl.prog);
    glBindVertexArray(gGl.vao);
    glUniform1f(gGl.uSize, (float)gGl.size);
    glUniform1f(gGl.uStars, st.stars);
    glUniform1f(gGl.uMoonI, st.moonI);
    vec(gGl.uSun, st.sun);
    vec(gGl.uMoon, st.moon);
    vec(gGl.uSunDisc, st.sunDisc);
    vec(gGl.uMoonDisc, st.moonDisc);
    vec(gGl.uNightSky, st.nightSky);
    vec(gGl.uLight, st.light);
    vec(gGl.uLightColor, st.lightColor);
    vec(gGl.uAmbient, st.ambient);
    glUniform4f(gGl.uCloud, st.cloud.x, st.cloud.y, st.cloud.z, st.overcast);  // v95
    for (int f = 0; f < 6; ++f) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, gGl.tex, 0);
        glUniform1i(gGl.uFace, f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gGl.tex);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    s.restore();
}

// IEEE half, rounded down; tiny values (under 6e-5) are 0, huge ones the largest half.
inline uint16_t toHalf(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int e = (int)((x >> 23) & 0xff) - 127 + 15;
    if (e <= 0) return (uint16_t)sign;
    if (e >= 31) return (uint16_t)(sign | 0x7bffu);
    return (uint16_t)(sign | ((uint32_t)e << 10) | ((x & 0x7fffffu) >> 13));
}

// The sky from dl::sky for every texel, each mip the average of the one above.
inline void renderCpu(const dl::State& st) {
    static float px[kCpuSize * kCpuSize * 3];
    static uint16_t half[kCpuSize * kCpuSize * 4];
    const int n = gGl.size;
    Saved s;
    s.save();
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gGl.tex);
    for (int f = 0; f < 6; ++f) {
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                dl::V3 c = dl::sky(st, dl::faceDir(f, (x + 0.5f) / n * 2 - 1, (y + 0.5f) / n * 2 - 1));
                float* o = px + 3 * (y * n + x);
                o[0] = c.x, o[1] = c.y, o[2] = c.z;
            }
        for (int l = 0, m = n; l < gGl.levels; ++l, m = m > 1 ? m / 2 : 1) {
            if (l > 0) {  // halve in place: texel (x, y) of this level from 2x2 of the one before
                for (int y = 0; y < m; ++y)
                    for (int x = 0; x < m; ++x)
                        for (int k = 0; k < 3; ++k) {
                            const int w = 2 * m;
                            float a = px[3 * (2 * y * w + 2 * x) + k] + px[3 * (2 * y * w + 2 * x + 1) + k] + px[3 * ((2 * y + 1) * w + 2 * x) + k] +
                                      px[3 * ((2 * y + 1) * w + 2 * x + 1) + k];
                            px[3 * (y * m + x) + k] = a * 0.25f;
                        }
            }
            for (int i = 0; i < m * m; ++i) {
                half[4 * i] = toHalf(px[3 * i]);
                half[4 * i + 1] = toHalf(px[3 * i + 1]);
                half[4 * i + 2] = toHalf(px[3 * i + 2]);
                half[4 * i + 3] = 0x3c00;  // 1
            }
            glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, 0, 0, m, m, GL_RGBA, GL_HALF_FLOAT, half);
        }
    }
    s.restore();
}

// The sky for st into the cubemap and its mips.
inline bool render(const dl::State& st, int size) {
    if (!init(size)) return false;
    double t0 = nowSec();
    if (gGl.cpu) renderCpu(st);
    else renderGpu(st);
    ++gGl.renders;
    gGl.ms = (nowSec() - t0) * 1000;
    return true;
}

// A face of a cubemap (ours or the level's) at a mip level as RGBA floats (the harness's "sky dump").
inline bool readFace(GLuint tex, int face, int level, int size, float* out) {
    if (!tex) return false;
    if (!gGl.fbo) glGenFramebuffers(1, &gGl.fbo);  // the CPU path has none of its own
    Saved s;
    s.save();
    GLint pack = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, gGl.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, tex, level);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) glReadPixels(0, 0, size, size, GL_RGBA, GL_FLOAT, out);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0, 0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack);
    s.restore();
    return ok && glGetError() == GL_NO_ERROR;
}

}  // namespace dlgl
