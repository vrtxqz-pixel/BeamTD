// DrawLine / DebugLine of mod scripts, drawn inside the engine's own line pass
// (LineRenderer::render, hooked in fp_shim.cpp). There the frame's target, its depth buffer
// and its view-projection are current, so a DrawLine hides behind the world as in Teardown
// and gets the same post-processing as the engine's tracers; a DebugLine skips the depth
// test. Thin GL lines, alpha-blended. GLES 2 and 3; restores every piece of GL state it touches.
// Included after weapon_gl.h (uses its link(): aPos = 0, aCol = 2).
#pragma once

namespace {
namespace lines {

struct Line { float a[3], b[3], c[4]; bool depthTest; };
const int kMax = 8192;
const int kFloats = 7;  // per vertex: position, colour

const char* const kVs =
    "attribute vec3 aPos; attribute vec4 aCol; uniform mat4 uVP; varying vec4 vCol;\n"
    "void main() { vCol = aCol; gl_Position = uVP * vec4(aPos, 1.0); }\n";
const char* const kFs =
    "precision mediump float; varying vec4 vCol;\n"
    "void main() { gl_FragColor = vCol; }\n";

struct State {
    bool tried = false, ok = false, es3 = false;
    GLuint prog = 0, vbo = 0;
    GLint uVP = -1;
} gL;
inline void forget() { gL = State(); }  // a new GL context (native/glgen.h): made again on the next draw
float gVerts[kMax * 2 * kFloats];

inline bool init() {
    State& s = gL;
    s.tried = true;
    const char* ver = (const char*)glGetString(GL_VERSION);
    s.es3 = ver && strstr(ver, "OpenGL ES 3");
    s.prog = link(kVs, kFs);
    if (!s.prog) { LOG("mod lines: shader failed, DrawLine not drawn"); return false; }
    s.uVP = glGetUniformLocation(s.prog, "uVP");
    glGenBuffers(1, &s.vbo);
    s.ok = true;
    return true;
}

inline void put(float*& v, const float* p, const float* c) {
    for (int k = 0; k < 3; ++k) *v++ = p[k];
    for (int k = 0; k < 4; ++k) *v++ = c[k];
}

// The attribute arrays outside a VAO belong to the engine: saved and put back.
struct Attrib { GLint on, size, type, norm, stride, buf; GLvoid* ptr; };
inline void saveAttrib(GLuint i, Attrib& a) {
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.on);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.norm);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buf);
    glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.ptr);
}
inline void restoreAttrib(GLuint i, const Attrib& a) {
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)a.buf);
    glVertexAttribPointer(i, a.size, (GLenum)a.type, (GLboolean)a.norm, a.stride, a.ptr);
    if (a.on) glEnableVertexAttribArray(i);
    else glDisableVertexAttribArray(i);
}

// viewProj: the engine's matrix for this pass (as LineRenderer::render passes it to its shader).
inline void draw(const float* viewProj, const Line* in, int n) {
    if (n <= 0 || !viewProj) return;
    State& s = gL;
    if (!s.tried) init();
    if (!s.ok) return;
    if (n > kMax) n = kMax;
    // depth-tested lines first, then the on-top ones
    float* v = gVerts;
    int nDepth = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < n; ++i)
            if (in[i].depthTest == (pass == 0)) {
                put(v, in[i].a, in[i].c);
                put(v, in[i].b, in[i].c);
                if (pass == 0) ++nDepth;
            }

    GLint prevProg, prevBuf, prevVao = 0, srcRGB, dstRGB, srcA, dstA, eqRGB, eqA;
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), depthMask, mask[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuf);
    glGetIntegerv(GL_BLEND_SRC_RGB, &srcRGB);
    glGetIntegerv(GL_BLEND_DST_RGB, &dstRGB);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcA);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &dstA);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eqRGB);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqA);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    if (s.es3) {
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glBindVertexArray(0);
    }
    Attrib a0 = {}, a2 = {};  // of the default vertex array, which may be the engine's too
    saveAttrib(0, a0);
    saveAttrib(2, a2);

    glUseProgram(s.prog);
    glUniformMatrix4fv(s.uVP, 1, GL_FALSE, viewProj);
    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(n * 2 * kFloats * sizeof(float)), gVerts, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kFloats * sizeof(float), nullptr);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, kFloats * sizeof(float), (const GLvoid*)(3 * sizeof(float)));
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);  // the target's alpha is the engine's
    if (nDepth) {
        glEnable(GL_DEPTH_TEST);
        glDrawArrays(GL_LINES, 0, nDepth * 2);
    }
    if (n > nDepth) {
        glDisable(GL_DEPTH_TEST);
        glDrawArrays(GL_LINES, nDepth * 2, (n - nDepth) * 2);
    }

    restoreAttrib(0, a0);
    restoreAttrib(2, a2);
    if (s.es3) glBindVertexArray((GLuint)prevVao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prevBuf);
    glUseProgram((GLuint)prevProg);
    glBlendEquationSeparate((GLenum)eqRGB, (GLenum)eqA);
    glBlendFuncSeparate((GLenum)srcRGB, (GLenum)dstRGB, (GLenum)srcA, (GLenum)dstA);
    if (!blend) glDisable(GL_BLEND);
    if (depth) glEnable(GL_DEPTH_TEST);
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(depthMask);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
}

}  // namespace lines
}  // namespace
