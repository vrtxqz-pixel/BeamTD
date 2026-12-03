// Damage and death screen effect, drawn over the finished 3D frame before the
// HUD: the frame is copied to a texture and redrawn with a red layer in
// "overlay" blend mode (as in Alight Motion: dark parts get darker, light parts
// redder) at strength uRed, with the gamma lowered as it strengthens, and then
// darkened towards black by uBlack (death). Works on GLES 2 and 3.
// Included after weapon_gl.h (uses its link() and LOG).
#pragma once

namespace {  // beside weapon_gl.h, whose link() would otherwise clash with unistd.h link()
namespace fx {

const int kUnit = 13;  // texture unit, clear of the engine's and weapon_gl's

const char* const kVs =
    "attribute vec2 aPos; varying vec2 vUv;\n"
    "void main() { vUv = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
const char* const kFs =
    "precision mediump float;\n"
    "varying vec2 vUv; uniform sampler2D uTex; uniform float uRed, uBlack;\n"
    "vec3 overlay(vec3 b, vec3 s) { return mix(2.0 * b * s, 1.0 - 2.0 * (1.0 - b) * (1.0 - s), step(0.5, b)); }\n"
    "void main() {\n"
    "  vec3 c = texture2D(uTex, vUv).rgb;\n"
    "  c = mix(c, overlay(c, vec3(1.0, 0.08, 0.06)), uRed);\n"
    "  c = pow(max(c, vec3(0.0)), vec3(1.0 + 1.2 * uRed));\n"  // lower gamma: darker mid-tones
    "  gl_FragColor = vec4(c * (1.0 - uBlack), 1.0);\n"
    "}\n";

struct State {
    bool tried = false, ok = false;
    GLuint prog = 0, tex = 0, vbo = 0;
    GLint uTex = -1, uRed = -1, uBlack = -1;
    int texW = 0, texH = 0;
} gFx;
inline void forget() { gFx = State(); }  // a new GL context (native/glgen.h): made again on the next draw

inline bool init() {
    State& s = gFx;
    s.tried = true;
    s.prog = link(kVs, kFs);
    if (!s.prog) return false;
    s.uTex = glGetUniformLocation(s.prog, "uTex");
    s.uRed = glGetUniformLocation(s.prog, "uRed");
    s.uBlack = glGetUniformLocation(s.prog, "uBlack");
    glGenBuffers(1, &s.vbo);
    GLint prevBuf = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuf);
    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prevBuf);
    s.ok = true;
    return true;
}

// red: overlay strength 0..0.7; black: 0..1. vp is the current viewport.
inline void draw(float red, float black, const GLint vp[4], bool es3) {
    if (red <= 0.002f && black <= 0.002f) return;
    State& s = gFx;
    if (!s.tried) init();
    if (!s.ok || vp[2] <= 0 || vp[3] <= 0) return;

    GLint prevProg, prevActive, prevTex, prevBuf, prevVao = 0;
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
              scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean mask[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuf);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    if (es3) glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    GLint attribOn = 0, attribSize = 0, attribType = 0, attribNorm = 0, attribStride = 0, attribBuf = 0;
    GLvoid* attribPtr = nullptr;
    if (!es3) {  // without a VAO, attribute 0's setup belongs to the engine: put it back
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribOn);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &attribSize);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &attribType);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &attribNorm);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &attribStride);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &attribBuf);
        glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &attribPtr);
    }

    glActiveTexture(GL_TEXTURE0 + kUnit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    if (!s.tex) glGenTextures(1, &s.tex);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    if (s.texW != vp[2] || s.texH != vp[3]) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, vp[2], vp[3], 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        s.texW = vp[2];
        s.texH = vp[3];
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    if (es3) glBindVertexArray(0);
    glUseProgram(s.prog);
    glUniform1i(s.uTex, kUnit);
    glUniform1f(s.uRed, red > 0.7f ? 0.7f : red);
    glUniform1f(s.uBlack, black > 1.0f ? 1.0f : black);
    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (!es3) {
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)attribBuf);
        glVertexAttribPointer(0, attribSize, (GLenum)attribType, (GLboolean)attribNorm, attribStride, attribPtr);
        if (!attribOn) glDisableVertexAttribArray(0);
    } else {
        glDisableVertexAttribArray(0);
        glBindVertexArray((GLuint)prevVao);
    }
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prevBuf);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
    glActiveTexture((GLenum)prevActive);
    glUseProgram((GLuint)prevProg);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    if (blend) glEnable(GL_BLEND);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (stencil) glEnable(GL_STENCIL_TEST);
}

}  // namespace fx
}  // namespace
