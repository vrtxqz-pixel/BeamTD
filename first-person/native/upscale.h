// Ours: sharp upscaling of the 3D picture with Snapdragon Game Super Resolution 1 (SGSR 1,
// github.com/SnapdragonStudios/snapdragon-gsr, sgsr/v1/include/glsl/sgsr1_shader_mobile.frag,
// BSD-3-Clause: notice below; shipped as assets/licenses/snapdragon-gsr.txt).
//
// The engine's last 3D pass - tonemap, gamma and saturation, the program sampling uHdr, uBloom
// and uExposure - draws straight to the screen, so the render-scale picture is stretched by the
// GPU's bilinear filter (soft at 50%). With "Sharp upscaling" on, that pass draws at the
// render-scale size into our texture instead, and SGSR (one pass, 12 taps, edge-adaptive
// sharpening) stretches it to the screen. The UI and the HUD are drawn after it, at full size.
// The engine's GL state is put back exactly as it was after our pass.
//
// SGSR 1 shader: Copyright (c) 2023-2025, Qualcomm Innovation Center, Inc. All rights reserved.
// Changes here: #version 310 es (textureGather), a full-screen triangle for its texture
// coordinate, the operation mode as a constant (RGBA, mode 1), no precision qualifier on vec2
// constructors (Mesa, like other strict compilers, rejects "highp vec2(...)").
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors
//    may be used to endorse or promote products derived from this software
//    without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <string.h>

namespace us {

// The engine's draw is the final 3D pass to stretch: option on, the tonemap program, drawing to
// the screen, and a picture smaller than the screen in either direction.
inline bool shouldUpscale(bool enabled, bool composite, int drawFb, int inW, int inH, int outW, int outH) {
    return enabled && composite && drawFb == 0 && inW > 0 && inH > 0 && outW > 0 && outH > 0 &&
           (inW < outW || inH < outH);
}

// SGSR's ViewportInfo[0]: one texel, then the size of the input picture.
inline void viewportInfo(int w, int h, float out[4]) {
    out[0] = 1.0f / (float)w;
    out[1] = 1.0f / (float)h;
    out[2] = (float)w;
    out[3] = (float)h;
}

// GL_VERSION ("OpenGL ES 3.2 ...") is 3.1 or newer: textureGather and the texture size query.
inline bool gles31(const char* version) {
    const char* p = version ? strstr(version, "OpenGL ES ") : nullptr;
    if (!p) return false;
    p += 10;
    int major = 0, minor = 0;
    while (*p >= '0' && *p <= '9') major = major * 10 + (*p++ - '0');
    if (*p++ != '.') return false;
    while (*p >= '0' && *p <= '9') minor = minor * 10 + (*p++ - '0');
    return major > 3 || (major == 3 && minor >= 1);
}

// What each GL program name is, forgotten when the name is linked again.
enum Kind : unsigned char { UNKNOWN, COMPOSITE, OTHER };
struct Kinds {
    static const unsigned kMax = 8192;
    unsigned char k[kMax] = {};
    Kind get(unsigned p) const { return p < kMax ? (Kind)k[p] : UNKNOWN; }
    void set(unsigned p, Kind v) { if (p < kMax) k[p] = (unsigned char)v; }
};

}  // namespace us

#ifndef US_NO_GL
#include <GLES3/gl31.h>

namespace us {

const char kVS[] = R"(#version 310 es
out highp vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char kFS[] = R"(#version 310 es
precision mediump float;
precision highp int;
#define OperationMode 1
#define EdgeThreshold 8.0/255.0
#define EdgeSharpness 2.0
uniform highp vec4 ViewportInfo[1];
uniform mediump sampler2D ps0;
in highp vec2 vUv;
layout(location=0) out vec4 out_Target0;
float fastLanczos2(float x)
{
	float wA = x-4.0;
	float wB = x*wA-wA;
	wA *= wA;
	return wB*wA;
}
vec2 weightY(float dx, float dy,float c, float std)
{
	float x = ((dx*dx)+(dy* dy))* 0.55 + clamp(abs(c)*std, 0.0, 1.0);
	float w = fastLanczos2(x);
	return vec2(w, w * c);
}
void main()
{
	const int mode = OperationMode;
	float edgeThreshold = EdgeThreshold;
	float edgeSharpness = EdgeSharpness;
	vec4 color;
	color.xyz = textureLod(ps0,vUv,0.0).xyz;
	highp vec2 imgCoord = ((vUv*ViewportInfo[0].zw)+vec2(-0.5,0.5));
	highp vec2 imgCoordPixel = floor(imgCoord);
	highp vec2 coord = (imgCoordPixel*ViewportInfo[0].xy);
	vec2 pl = (imgCoord+(-imgCoordPixel));
	vec4  left = textureGather(ps0,coord, mode);
	float edgeVote = abs(left.z - left.y) + abs(color[mode] - left.y)  + abs(color[mode] - left.z) ;
	if(edgeVote > edgeThreshold)
	{
		coord.x += ViewportInfo[0].x;
		vec4 right = textureGather(ps0,coord + vec2(ViewportInfo[0].x, 0.0), mode);
		vec4 upDown;
		upDown.xy = textureGather(ps0,coord + vec2(0.0, -ViewportInfo[0].y),mode).wz;
		upDown.zw  = textureGather(ps0,coord+ vec2(0.0, ViewportInfo[0].y), mode).yx;
		float mean = (left.y+left.z+right.x+right.w)*0.25;
		left = left - vec4(mean);
		right = right - vec4(mean);
		upDown = upDown - vec4(mean);
		color.w =color[mode] - mean;
		float sum = (((((abs(left.x)+abs(left.y))+abs(left.z))+abs(left.w))+(((abs(right.x)+abs(right.y))+abs(right.z))+abs(right.w)))+(((abs(upDown.x)+abs(upDown.y))+abs(upDown.z))+abs(upDown.w)));
		float std = 2.181818/sum;
		vec2 aWY = weightY(pl.x, pl.y+1.0, upDown.x,std);
		aWY += weightY(pl.x-1.0, pl.y+1.0, upDown.y,std);
		aWY += weightY(pl.x-1.0, pl.y-2.0, upDown.z,std);
		aWY += weightY(pl.x, pl.y-2.0, upDown.w,std);
		aWY += weightY(pl.x+1.0, pl.y-1.0, left.x,std);
		aWY += weightY(pl.x, pl.y-1.0, left.y,std);
		aWY += weightY(pl.x, pl.y, left.z,std);
		aWY += weightY(pl.x+1.0, pl.y, left.w,std);
		aWY += weightY(pl.x-1.0, pl.y-1.0, right.x,std);
		aWY += weightY(pl.x-2.0, pl.y-1.0, right.y,std);
		aWY += weightY(pl.x-2.0, pl.y, right.z,std);
		aWY += weightY(pl.x-1.0, pl.y, right.w,std);
		float finalY = aWY.y/aWY.x;
		float maxY = max(max(left.y,left.z),max(right.x,right.w));
		float minY = min(min(left.y,left.z),min(right.x,right.w));
		finalY = clamp(edgeSharpness*finalY, minY, maxY);
		float deltaY = finalY -color.w;
		deltaY = clamp(deltaY, -23.0 / 255.0, 23.0 / 255.0);
		color.x = clamp((color.x+deltaY),0.0,1.0);
		color.y = clamp((color.y+deltaY),0.0,1.0);
		color.z = clamp((color.z+deltaY),0.0,1.0);
	}
	color.w = 1.0;
	out_Target0.xyzw = color;
}
)";

struct State {
    bool enabled = false;  // the option, sent by Lua (FpSetUpscale)
    bool broken = false;   // our program or target failed: stay on the engine's bilinear stretch
    bool checked = false;  // GL_VERSION looked at
    Kinds kinds;
    GLuint cur = 0;        // the engine's current program
    GLuint compProg = 0;   // the tonemap program last seen, and its uHdr uniform
    GLint compHdr = -1;
    GLuint prog = 0, vao = 0, fbo = 0, tex = 0;
    GLint uInfo = -1, uTex = -1;
    int w = 0, h = 0, outW = 0, outH = 0;
};
inline State gS;
// A new GL context (native/glgen.h): our names and the engine's program numbers (kinds, the tonemap
// program) were the old one's - forgotten before the new engine links its programs; the option stays.
inline void forget() {
    const bool on = gS.enabled, checked = gS.checked;
    gS = State();
    gS.enabled = on;
    gS.checked = checked;
}

inline GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("sharp upscaling: shader failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

inline bool ensureProgram() {
    if (gS.prog) return true;
    GLuint vs = compile(GL_VERTEX_SHADER, kVS), fs = vs ? compile(GL_FRAGMENT_SHADER, kFS) : 0;
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        return false;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { LOG("sharp upscaling: program link failed"); glDeleteProgram(p); return false; }
    gS.prog = p;
    gS.uInfo = glGetUniformLocation(p, "ViewportInfo");
    gS.uTex = glGetUniformLocation(p, "ps0");
    glGenVertexArrays(1, &gS.vao);  // no attributes: the triangle comes from gl_VertexID
    return true;
}

// Our render-scale target (RGBA8: the tonemapped picture, as SGSR expects).
inline bool ensureTarget(int w, int h) {
    if (gS.fbo && gS.w == w && gS.h == h) return true;
    GLint prevTex = 0, prevActive = 0, prevFbo = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo);
    if (gS.tex) glDeleteTextures(1, &gS.tex);
    if (!gS.fbo) glGenFramebuffers(1, &gS.fbo);
    glGenTextures(1, &gS.tex);
    glBindTexture(GL_TEXTURE_2D, gS.tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gS.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gS.tex, 0);
    bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevFbo);
    glBindTexture(GL_TEXTURE_2D, prevTex);
    glActiveTexture(prevActive);
    if (!ok) { LOG("sharp upscaling: target %dx%d incomplete", w, h); return false; }
    gS.w = w;
    gS.h = h;
    return true;
}

// Engine glUseProgram: remember it, and on first sight whether it is the tonemap pass (v92: with the option
// off too: the flares take the viewport the tonemap pass draws the picture to the screen with).
inline void onUseProgram(GLuint p) {
    gS.cur = p;
    if (!p || gS.kinds.get(p) != UNKNOWN) return;
    GLint hdr = glGetUniformLocation(p, "uHdr");
    bool comp = hdr >= 0 && glGetUniformLocation(p, "uBloom") >= 0 && glGetUniformLocation(p, "uExposure") >= 0;
    gS.kinds.set(p, comp ? COMPOSITE : OTHER);
    if (comp) { gS.compProg = p; gS.compHdr = hdr; }
}
// The engine's tonemap pass is the program in use (its draw puts the 3D picture on the screen).
inline bool isTonemap() { return gS.cur && gS.cur == gS.compProg; }

// Engine glLinkProgram: the name may now be another program.
inline void onLink(GLuint p) {
    gS.kinds.set(p, UNKNOWN);
    if (p == gS.compProg) { gS.compProg = 0; gS.compHdr = -1; }
}

// Engine glDrawArrays. True: drawn here (the tonemap pass into our target, then SGSR to the screen).
typedef void (*DrawArraysFn)(GLenum, GLint, GLsizei);
inline bool draw(DrawArraysFn engineDraw, GLenum mode, GLint first, GLsizei count) {
    if (!gS.enabled || gS.broken || !gS.cur || gS.cur != gS.compProg || gS.compHdr < 0) return false;
    if (!gS.checked) {
        gS.checked = true;
        if (!gles31((const char*)glGetString(GL_VERSION))) {
            gS.broken = true;
            LOG("sharp upscaling needs OpenGL ES 3.1: the normal stretch stays");
            return false;
        }
    }
    GLint drawFb = -1, vp[4] = {0, 0, 0, 0}, unit = 0, active = 0, hdrTex = 0, w = 0, h = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFb);
    if (drawFb != 0) return false;
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetUniformiv(gS.cur, gS.compHdr, &unit);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0 + unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &hdrTex);
    if (hdrTex) {
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    }
    glActiveTexture(active);
    if (!shouldUpscale(true, true, drawFb, w, h, vp[2], vp[3])) return false;
    if (!ensureProgram() || !ensureTarget(w, h)) {
        gS.broken = true;
        return false;
    }
    if (gS.outW != vp[2] || gS.outH != vp[3]) {
        gS.outW = vp[2];
        gS.outH = vp[3];
        LOG("sharp upscaling: %dx%d -> %dx%d (Snapdragon GSR)", w, h, vp[2], vp[3]);
    }

    // 1. The engine's tonemap pass, at the render-scale size, into our texture.
    const GLenum colour = GL_COLOR_ATTACHMENT0;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gS.fbo);
    glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &colour);  // all of it is drawn: no tile load
    glViewport(0, 0, w, h);
    engineDraw(mode, first, count);

    // 2. SGSR to the screen; then the engine's state as it was.
    GLint vao = 0, tex0 = 0;
    GLboolean mask[4];
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST};
    GLboolean was[5];
    for (int i = 0; i < 5; ++i) { was[i] = glIsEnabled(caps[i]); if (was[i]) glDisable(caps[i]); }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glUseProgram(gS.prog);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0);
    glBindTexture(GL_TEXTURE_2D, gS.tex);
    float info[4];
    viewportInfo(w, h, info);
    glUniform4fv(gS.uInfo, 1, info);
    glUniform1i(gS.uTex, 0);
    glBindVertexArray(gS.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(vao);
    glBindTexture(GL_TEXTURE_2D, tex0);
    glActiveTexture(active);
    glUseProgram(gS.cur);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    for (int i = 0; i < 5; ++i) if (was[i]) glEnable(caps[i]);
    return true;
}

}  // namespace us
#endif  // US_NO_GL
