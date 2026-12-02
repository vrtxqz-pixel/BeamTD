// Soft-body cars drawn by the game's own renderer (included by fp_shim.cpp after softbody_glue.h):
// BeamNG's meshes (the .sbc's MSH1 section, native/softbody.h) bent on the GPU from the car's
// nodes every frame, the way BeamNG bends its flexbodies.
//
// With the engine's deferred renderer (Graphics Low and up) a car is drawn into the engine's
// G-buffer right after the voxel world (VoxelRenderer::render, hooked), with the voxel shader's
// outputs: albedo (linear), material (reflectivity, shininess, metallic, emissive), normal and
// motion. So the engine lights it like everything else: sun with the voxel shadow volume, ambient,
// reflections, lamps, fog, and its temporal passes see it move. With the mesh renderer (Graphics
// VeryLow) it is drawn forward before the particles with the light the particles get
// (ParticleRenderer::ForwardLight) and the mesh renderer's tone curve.
//
// Each car's nodes (and its wheels' pseudo-nodes, sb::renderNodes) go into an RGBA32F texture, this
// frame's above the last frame's (motion vectors); the vertex shader does sb::skinVertex.
#pragma once

#include "sb_smooth.h"

namespace sbgl {

const int kMaxDefs = 24, kMaxCarsGl = 3, kNodeW = 1024;

struct DefGl {
    bool ready, failed;
    GLuint vao, vbo, ibo;
    GLuint tex[256];
    sbs::Graph graph;  // the nodes' beam neighbours, for the softer crash creases (native/sb_smooth.h)
    bool graphTried;
};
struct CarGl {
    GLuint nodes;
    int count, rows;
    float* cur;   // kNodeW * rows * 4: this frame's
    float* prev;  // the last drawn frame's
    unsigned frame;
    bool primed;
    sbs::Scratch smooth;
};
DefGl gDef[kMaxDefs];
CarGl gCar[kMaxCarsGl];
GLuint gDead[kMaxCarsGl];  // node textures of cars removed since the last draw (deleted on the GL thread)
int gNDead;
bool gProgFailed;
int gDrawn, gTris;  // the last frame's (harness)

struct Prog {
    GLuint p;
    GLint nodes, nodeW, nodeRows, vp, stableVp, oldStableVp, tex, hasTex, flags, frame, colour, base, paint, eye;
    GLint ambient, lightColor, lightDir, exposure, invGamma, lumaScale;
};
Prog gDeferred, gForward;

const char* kVs = R"(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in uvec3 aNodes;
layout(location=1) in vec3 aCoef;
layout(location=2) in vec3 aCov;
layout(location=3) in vec2 aUv;
uniform highp sampler2D uNodes;
uniform int uNodeW, uNodeRows;
uniform mat4 uVp, uStableVp, uOldStableVp;
out vec3 vNormal;
out vec2 vUv;
out vec4 vCur, vOld;
out vec3 vWorld;
vec3 node(uint i, int prev) {
    int k = int(i);
    return texelFetch(uNodes, ivec2(k % uNodeW, k / uNodeW + prev * uNodeRows), 0).xyz;
}
vec3 bend(int prev, out vec3 nrm) {
    vec3 a = node(aNodes.x, prev);
    vec3 e1 = node(aNodes.y, prev) - a, e2 = node(aNodes.z, prev) - a;
    vec3 cr = cross(e1, e2);
    float l = length(cr);
    vec3 e3 = l > 1e-9 ? cr * inversesqrt(l) : vec3(0.0);
    nrm = aCov.x * cross(e2, e3) + aCov.y * cross(e3, e1) + aCov.z * cr;
    return a + aCoef.x * e1 + aCoef.y * e2 + aCoef.z * e3;
}
void main() {
    vec3 n, n1;
    vec3 p = bend(0, n);
    vec3 q = bend(1, n1);
    vNormal = n;
    vUv = aUv;
    vWorld = p;
    vCur = uStableVp * vec4(p, 1.0);
    vOld = uOldStableVp * vec4(q, 1.0);
    gl_Position = uVp * vec4(p, 1.0);
}
)";

// The material: the texture (sRGB, so read linear) or the colour, cutouts discarded, paint glossier
// than the trim around it. Glass (flag 1) is see-through by its opacity (alpha): the deferred pass
// keeps that share of its pixels, a pattern that moves every frame, written to the albedo and material
// only (drawSlot) so the engine's TAA blends them with what is behind; the forward pass blends it.
// Reflections (deferred only, glass left as it is): the paint's clear coat reflects kPaintReflect
// head-on (the engine's Fresnel adds the rest towards grazing angles), not the converter's 0.25. A car
// is not in the engine's voxel shadow volume, so its reflection rays never meet the ground: one that
// leaves below the horizon would show the sky or the fog's colour, so it is mostly turned off.
#define SB_MATERIAL_GLSL R"(
in vec3 vNormal;
in vec2 vUv;
in vec4 vCur, vOld;
in vec3 vWorld;
uniform sampler2D uTex;
uniform int uHasTex, uFlags, uFrame;
uniform vec4 uColour, uBase, uPaint;
uniform vec3 uEye;
const vec4 kGlassMat = vec4(0.6, 1.0, 0.0, 0.0);
const float kPaintReflect = 0.05;
void material(out vec3 albedo, out vec4 mat, out vec3 n, out float alpha) {
    vec4 c = uHasTex != 0 ? texture(uTex, vUv) * vec4(pow(uColour.rgb, vec3(2.2)), uColour.a)
                          : vec4(pow(uColour.rgb, vec3(2.2)), uColour.a);
    if ((uFlags & 2) != 0 && c.a < 0.5) discard;
    albedo = c.rgb;
    mat = uBase;
    alpha = 1.0;
    if ((uFlags & 1) != 0) { alpha = clamp(c.a, 0.0, 1.0); mat = kGlassMat; }
    else if ((uFlags & 4) != 0) mat = mix(uBase, vec4(min(uPaint.r, kPaintReflect), uPaint.gba), c.a);
    n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    if ((uFlags & 1) == 0) {
        vec3 r = reflect(normalize(vWorld - uEye), n);
        mat.rg *= mix(vec2(0.25, 0.35), vec2(1.0), smoothstep(-0.35, 0.0, r.y));
    }
}
// interleaved gradient noise, its pattern moved every frame
float dither() {
    vec2 p = gl_FragCoord.xy + float(uFrame % 64) * vec2(5.588238);
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}
)"

const char* kFsDeferred = "#version 300 es\nprecision highp float;\nprecision highp int;\n" SB_MATERIAL_GLSL R"(
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outLight;
layout(location=2) out vec4 outMaterial;
layout(location=3) out vec4 outNormal;
layout(location=4) out vec4 outMotion;
void main() {
    vec3 albedo, n;
    vec4 mat;
    float alpha;
    material(albedo, mat, n, alpha);
    if (alpha < 1.0 && dither() >= alpha) discard;
    outColor = vec4(albedo, 1.0);
    outLight = vec4(0.0);
    outMaterial = mat;
    outNormal = vec4(n * 0.5 + 0.5, 1.0);
    outMotion = vec4(vCur.xy / (vCur.w * 2.0) - vOld.xy / (vOld.w * 2.0), 0.0, 1.0);
}
)";

// The mesh renderer's own light and tone curve (its mesh and particle shaders). Its target's alpha
// is the luma the anti-aliasing reads: glass is blended by its own alpha, which only weights the colour.
const char* kFsForward = "#version 300 es\nprecision highp float;\nprecision highp int;\n" SB_MATERIAL_GLSL R"(
uniform vec3 uAmbient, uLightColor, uLightDir;
uniform float uExposure, uInvGamma, uLumaScale;
layout(location=0) out vec4 glFragColor;
void main() {
    vec3 albedo, n;
    vec4 mat;
    float alpha;
    material(albedo, mat, n, alpha);
    float P = floor(100.0 / (2.2 * uInvGamma) + 0.5), I = uInvGamma, S = 1.2;
    if (P > 200.0) { I = 1.0 / (0.022 * floor(P / 256.0)); S = mod(P, 256.0) * 0.01; }
    vec3 J = uAmbient + uLightColor * max(dot(n, uLightDir), 0.0);
    vec3 c = albedo * J + albedo * mat.w;
    float L = sqrt(clamp(dot(c, vec3(0.3, 0.4, 0.3)) * uLumaScale, 0.0, 1.0));
    c = vec3(1.0) - exp(-c * uExposure);
    c = pow(c, vec3(I));
    c = mix(vec3(dot(c, vec3(0.299, 0.587, 0.114))), c, S);
    glFragColor = vec4(c, (uFlags & 1) != 0 ? alpha : L);
}
)";

inline GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("soft-body car shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

inline bool makeProg(Prog& pr, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, kVs), f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return false;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        LOG("soft-body car program: %s", log);
        glDeleteProgram(p);
        return false;
    }
    pr.p = p;
    pr.nodes = glGetUniformLocation(p, "uNodes");
    pr.nodeW = glGetUniformLocation(p, "uNodeW");
    pr.nodeRows = glGetUniformLocation(p, "uNodeRows");
    pr.vp = glGetUniformLocation(p, "uVp");
    pr.stableVp = glGetUniformLocation(p, "uStableVp");
    pr.oldStableVp = glGetUniformLocation(p, "uOldStableVp");
    pr.tex = glGetUniformLocation(p, "uTex");
    pr.hasTex = glGetUniformLocation(p, "uHasTex");
    pr.flags = glGetUniformLocation(p, "uFlags");
    pr.frame = glGetUniformLocation(p, "uFrame");
    pr.colour = glGetUniformLocation(p, "uColour");
    pr.base = glGetUniformLocation(p, "uBase");
    pr.paint = glGetUniformLocation(p, "uPaint");
    pr.eye = glGetUniformLocation(p, "uEye");
    pr.ambient = glGetUniformLocation(p, "uAmbient");
    pr.lightColor = glGetUniformLocation(p, "uLightColor");
    pr.lightDir = glGetUniformLocation(p, "uLightDir");
    pr.exposure = glGetUniformLocation(p, "uExposure");
    pr.invGamma = glGetUniformLocation(p, "uInvGamma");
    pr.lumaScale = glGetUniformLocation(p, "uLumaScale");
    return true;
}

inline bool programs(bool forward) {
    Prog& pr = forward ? gForward : gDeferred;
    if (pr.p) return true;
    if (gProgFailed) return false;
    if (!makeProg(pr, forward ? kFsForward : kFsDeferred)) {
        gProgFailed = true;
        return false;
    }
    return true;
}

// The car's mesh and textures on the GPU (once per car model).
inline bool defReady(int di, const sb::Def& d) {
    if (di < 0 || di >= kMaxDefs) return false;
    DefGl& g = gDef[di];
    if (g.ready) return true;
    if (g.failed) return false;
    glGenVertexArrays(1, &g.vao);
    glGenBuffers(1, &g.vbo);
    glGenBuffers(1, &g.ibo);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(sb::MeshVert) * d.nVert, d.verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)sizeof(uint32_t) * d.nIdx, d.idx, GL_STATIC_DRAW);
    const GLsizei st = (GLsizei)sizeof(sb::MeshVert);
    glEnableVertexAttribArray(0);
    glVertexAttribIPointer(0, 3, GL_UNSIGNED_SHORT, st, (const void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, (const void*)8);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_SHORT, GL_TRUE, st, (const void*)20);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, st, (const void*)28);
    glBindVertexArray(0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (int t = 0; t < d.nTex && t < 256; ++t) {
        const sb::MeshTex& mt = d.tex[t];
        glGenTextures(1, &g.tex[t]);
        glBindTexture(GL_TEXTURE_2D, g.tex[t]);
        for (int l = 0; l < mt.levels; ++l) {
            int lw = mt.w >> l, lh = mt.h >> l;
            glCompressedTexImage2D(GL_TEXTURE_2D, l, (GLenum)mt.format, lw ? lw : 1, lh ? lh : 1, 0, (GLsizei)mt.size[l], mt.data[l]);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mt.levels - 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOG("soft-body car %s: GL error 0x%x uploading its mesh", d.name, err);
        g.failed = true;
        return false;
    }
    g.ready = true;
    LOG("soft-body car %s on the GPU: %d triangles, %d vertices, %d textures", d.name, d.nIdx / 3, d.nVert, d.nTex);
    return true;
}

// Car slot ci's nodes for this frame (once a frame; the last frame's kept for motion vectors).
inline bool carNodes(int ci, const sb::Car& c, unsigned frame, const sbs::Graph* graph) {
    CarGl& g = gCar[ci];
    const int count = sb::renderNodeCount(*c.d);
    const int rows = (count + kNodeW - 1) / kNodeW;
    if (!g.nodes || g.count != count) {
        if (g.nodes) glDeleteTextures(1, &g.nodes);
        free(g.cur);
        free(g.prev);
        sbs::scratchFree(g.smooth);
        g = CarGl();
        g.cur = (float*)calloc((size_t)kNodeW * rows * 4, sizeof(float));
        g.prev = (float*)calloc((size_t)kNodeW * rows * 4, sizeof(float));
        if (!g.cur || !g.prev) { free(g.cur); free(g.prev); g = CarGl(); return false; }
        g.count = count;
        g.rows = rows;
        glGenTextures(1, &g.nodes);
        glBindTexture(GL_TEXTURE_2D, g.nodes);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kNodeW, rows * 2, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    if (g.primed && g.frame == frame) return true;
    float* t = g.prev;
    g.prev = g.cur;
    g.cur = t;
    sb::renderNodes(c, g.cur);
    if (graph) sbs::smooth(*graph, c, g.cur, g.smooth);  // drawing only: the physics keeps its nodes
    if (!g.primed) memcpy(g.prev, g.cur, (size_t)kNodeW * rows * 4 * sizeof(float));
    g.primed = true;
    g.frame = frame;
    glBindTexture(GL_TEXTURE_2D, g.nodes);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kNodeW, rows, GL_RGBA, GL_FLOAT, g.cur);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, rows, kNodeW, rows, GL_RGBA, GL_FLOAT, g.prev);
    return true;
}

// A car slot freed (any thread that runs the game): its texture goes with the next draw.
inline void release(int ci) {
    CarGl& g = gCar[ci];
    if (g.nodes && gNDead < kMaxCarsGl) gDead[gNDead++] = g.nodes;
    free(g.cur);
    free(g.prev);
    sbs::scratchFree(g.smooth);
    g = CarGl();
}

// Whether the box lo..hi can be on screen for vp (column-major).
inline bool visible(const float* vp, const float* lo, const float* hi) {
    int out[6] = {};
    for (int k = 0; k < 8; ++k) {
        float p[3] = {(k & 1) ? hi[0] : lo[0], (k & 2) ? hi[1] : lo[1], (k & 4) ? hi[2] : lo[2]};
        float c[4];
        for (int r = 0; r < 4; ++r) c[r] = vp[r] * p[0] + vp[4 + r] * p[1] + vp[8 + r] * p[2] + vp[12 + r];
        out[0] += c[0] < -c[3]; out[1] += c[0] > c[3];
        out[2] += c[1] < -c[3]; out[3] += c[1] > c[3];
        out[4] += c[2] < -c[3]; out[5] += c[2] > c[3];
    }
    for (int i = 0; i < 6; ++i)
        if (out[i] == 8) return false;
    return true;
}

// ---- contact shadow ----
// The car is not in the engine's voxel shadow volume, so it casts no shadow of its own: a soft dark
// patch on the ground plane under its tyres darkens what is below it - in the G-buffer the albedo
// only (the engine's light then falls on darker ground), with the mesh renderer the colour.
const char* kShadowVs = R"(#version 300 es
precision highp float;
uniform mat4 uVp;
uniform vec3 uCorner[4];
out vec2 vQ;
void main() {
    vQ = vec2(gl_VertexID == 1 || gl_VertexID == 3 ? 1.0 : -1.0, gl_VertexID >= 2 ? 1.0 : -1.0);
    gl_Position = uVp * vec4(uCorner[gl_VertexID], 1.0);
}
)";
const char* kShadowFs = R"(#version 300 es
precision highp float;
in vec2 vQ;
uniform vec2 uInner;
uniform float uStrength;
layout(location=0) out vec4 outColor;
void main() {
    vec2 e = max(abs(vQ) - uInner, 0.0) / max(vec2(1.0) - uInner, vec2(1e-3));
    float f = 1.0 - clamp(length(e), 0.0, 1.0);
    outColor = vec4(vec3(1.0 - uStrength * f * f), 1.0);
}
)";
struct ShadowProg { GLuint p, vao; GLint vp, corner, inner, strength; };
ShadowProg gShadow;
bool gShadowFailed;
const float kShadowStrength = 0.6f, kShadowMargin = 0.35f;
const float kShadowStrengthMapped = 0.35f;  // with shadow maps on the sun's shadow is real: the patch only darkens the contact
float gContactStrength = kShadowStrength;   // shadowmap glue (fp_shim.cpp smapg::frame)
bool gShadowOn = true;  // harness "sb shadow 0|1"

// The patch for car c: corners (strip order) and the footprint's share of it. False when the car
// is airborne or on its side or roof.
inline bool shadowQuad(const sb::Car& c, float corners[12], float inner[2]) {
    if (c.up.y < 0.5f) return false;
    const sb::Def& d = *c.d;
    bool ground = false;
    float h0 = 1e30f;
    for (int i = 0; i < d.nWheels; ++i) {
        ground = ground || c.wContact[i];
        sb::V3 hub = (sb::nodeP(c, d.wheels[i].n1) + sb::nodeP(c, d.wheels[i].n2)) * 0.5f;
        h0 = fminf(h0, sb::dot(hub - c.origin, c.up) - d.wheels[i].radius);
    }
    if (!ground || h0 > 1e29f) return false;
    float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    for (int i = 0; i < c.n; ++i) {
        sb::V3 q = sb::nodeP(c, i) - c.origin;
        float x = sb::dot(q, c.right), z = sb::dot(q, c.fwd);
        x0 = fminf(x0, x); x1 = fmaxf(x1, x); z0 = fminf(z0, z); z1 = fmaxf(z1, z);
    }
    float cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f;
    float hx = (x1 - x0) * 0.5f + kShadowMargin, hz = (z1 - z0) * 0.5f + kShadowMargin;
    inner[0] = 1.0f - kShadowMargin / hx;
    inner[1] = 1.0f - kShadowMargin / hz;
    for (int k = 0; k < 4; ++k) {
        float sx = (k == 1 || k == 3) ? 1.0f : -1.0f, sz = k >= 2 ? 1.0f : -1.0f;
        sb::V3 p = c.origin + c.right * (cx + sx * hx) + c.fwd * (cz + sz * hz) + c.up * (h0 + 0.03f);
        corners[3 * k] = p.x; corners[3 * k + 1] = p.y; corners[3 * k + 2] = p.z;
    }
    return true;
}

inline bool shadowProgram() {
    if (gShadow.p) return true;
    if (gShadowFailed) return false;
    GLuint v = compileShader(GL_VERTEX_SHADER, kShadowVs), f = compileShader(GL_FRAGMENT_SHADER, kShadowFs);
    GLuint p = 0;
    if (v && f) {
        p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(p); p = 0; }
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    if (!p) { gShadowFailed = true; LOG("soft-body car shadow: no program"); return false; }
    gShadow.p = p;
    gShadow.vp = glGetUniformLocation(p, "uVp");
    gShadow.corner = glGetUniformLocation(p, "uCorner");
    gShadow.inner = glGetUniformLocation(p, "uInner");
    gShadow.strength = glGetUniformLocation(p, "uStrength");
    glGenVertexArrays(1, &gShadow.vao);
    return true;
}

// Every GL state the draw touches, put back afterwards.
struct Saved {
    GLint prog, vao, abuf, unpackBuf, active, tex[2], sampler[2], align, rowLen, skipRows, skipPix, depthFunc, frontFace, cullMode;
    GLint fbo, nDraw, draw[8], blend4[4], blendEq[2];
    GLfloat offset[2];
    GLboolean depthTest, cull, blend, polyOffset, alphaCov, depthMask, colorMask[4];
    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &abuf);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuf);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        for (int u = 0; u < 2; ++u) {
            glActiveTexture(GL_TEXTURE0 + u);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex[u]);
            glGetIntegerv(GL_SAMPLER_BINDING, &sampler[u]);
        }
        glActiveTexture((GLenum)active);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLen);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPix);
        glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
        glGetIntegerv(GL_FRONT_FACE, &frontFace);
        glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        GLint maxDraw = 1;
        glGetIntegerv(GL_MAX_DRAW_BUFFERS, &maxDraw);
        nDraw = maxDraw < 8 ? maxDraw : 8;
        for (int i = 0; i < nDraw; ++i) glGetIntegerv(GL_DRAW_BUFFER0 + i, &draw[i]);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blend4[0]);
        glGetIntegerv(GL_BLEND_DST_RGB, &blend4[1]);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend4[2]);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blend4[3]);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEq[0]);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEq[1]);
        glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &offset[0]);
        glGetFloatv(GL_POLYGON_OFFSET_UNITS, &offset[1]);
        depthTest = glIsEnabled(GL_DEPTH_TEST);
        cull = glIsEnabled(GL_CULL_FACE);
        blend = glIsEnabled(GL_BLEND);
        polyOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
        alphaCov = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    }
    static void set(GLenum cap, GLboolean on) { if (on) glEnable(cap); else glDisable(cap); }
    void restore() const {
        glUseProgram((GLuint)prog);
        glBindVertexArray((GLuint)vao);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)abuf);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)unpackBuf);
        for (int u = 0; u < 2; ++u) {
            glActiveTexture(GL_TEXTURE0 + u);
            glBindTexture(GL_TEXTURE_2D, (GLuint)tex[u]);
            glBindSampler(u, (GLuint)sampler[u]);
        }
        glActiveTexture((GLenum)active);
        glPixelStorei(GL_UNPACK_ALIGNMENT, align);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLen);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPix);
        glDepthFunc((GLenum)depthFunc);
        glFrontFace((GLenum)frontFace);
        glCullFace((GLenum)cullMode);
        GLenum bufs[8];
        for (int i = 0; i < nDraw; ++i) bufs[i] = (GLenum)draw[i];
        if (fbo) glDrawBuffers(nDraw, bufs);  // only a framebuffer object's (the default's is GL_BACK)
        glBlendFuncSeparate((GLenum)blend4[0], (GLenum)blend4[1], (GLenum)blend4[2], (GLenum)blend4[3]);
        glBlendEquationSeparate((GLenum)blendEq[0], (GLenum)blendEq[1]);
        glPolygonOffset(offset[0], offset[1]);
        set(GL_DEPTH_TEST, depthTest);
        set(GL_CULL_FACE, cull);
        set(GL_BLEND, blend);
        set(GL_POLYGON_OFFSET_FILL, polyOffset);
        set(GL_SAMPLE_ALPHA_TO_COVERAGE, alphaCov);
        glDepthMask(depthMask);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    }
};

// The GL state every draw starts from; the deferred pass keeps the engine's depth function.
inline void prepare(Saved& s) {
    s.save();
    if (gNDead) {
        glDeleteTextures(gNDead, gDead);
        gNDead = 0;
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    for (int u = 0; u < 2; ++u) glBindSampler(u, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);  // per material in drawCar; the winding faces the normals (beam_render)
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_BLEND);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

// One car: its nodes texture on unit 1, each submesh with its material on unit 0: the opaque ones, or
// (glass) its windows and lenses. A window or lens that has gone (sb::matNow, its deform group) draws
// its damaged material instead, or nothing.
inline void drawCar(const Prog& pr, const sb::Def& d, const DefGl& g, const CarGl& cg, const sb::Car& car, bool glass) {
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, cg.nodes);
    glUniform1i(pr.nodes, 1);
    glUniform1i(pr.nodeW, kNodeW);
    glUniform1i(pr.nodeRows, cg.rows);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(pr.tex, 0);
    glBindVertexArray(g.vao);
    for (int s = 0; s < d.nSub; ++s) {
        const sb::SubMesh& sm = d.subs[s];
        int mi = sb::matNow(d, car, (int)sm.mat);
        if (mi < 0) continue;
        const sb::MeshMat& m = d.mats[mi];
        if (((m.flags & sb::MAT_GLASS) != 0) != glass) continue;
        // as BeamNG: back faces culled unless the material is doubleSided (then the normal turns to
        // the viewer in the shader); a window's inner glass layer is not seen from outside
        if (m.flags & sb::MAT_TWO_SIDED) glDisable(GL_CULL_FACE);
        else glEnable(GL_CULL_FACE);
        glBindTexture(GL_TEXTURE_2D, m.tex >= 0 ? g.tex[m.tex] : 0);
        glUniform1i(pr.hasTex, m.tex >= 0 ? 1 : 0);
        glUniform1i(pr.flags, (GLint)m.flags);
        glUniform4fv(pr.colour, 1, m.colour);
        glUniform4fv(pr.base, 1, m.base);
        glUniform4fv(pr.paint, 1, m.paint);
        glDrawElements(GL_TRIANGLES, (GLsizei)sm.count, GL_UNSIGNED_INT, (const void*)(uintptr_t)(sm.first * sizeof(uint32_t)));
        gTris += (int)sm.count / 3;
    }
    glDisable(GL_CULL_FACE);  // the contact shadow's quad has either winding
}

// A frame's drawing: begin (state saved, program and matrices set), drawSlot per car, end. vp: the
// matrix the frame is drawn with (the engine's jittered one in the deferred pass); stable and old:
// its unjittered one now and last frame (motion vectors); light: ParticleRenderer::ForwardLight
// (ambient, light colour, light dir, exposure, inverse gamma, luma scale) for the mesh renderer.
struct Frame {
    const Prog* pr;
    const float* vp;
    unsigned frame;
    bool forward;
    Saved saved;
};
// The camera's position from a view-projection matrix (column-major): the point it sends to
// x = y = w = 0. The engine's TAA jitter only shears x and y by w, so the jittered matrix gives the same.
inline double det3(const double a[3][3]) {
    return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
}
inline bool eyeFromVp(const float* m, float* eye) {
    const int row[3] = {0, 1, 3};
    double a[3][3], b[3];
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 3; ++c) a[i][c] = m[c * 4 + row[i]];
        b[i] = -(double)m[12 + row[i]];
    }
    const double det = det3(a);
    if (!(det > 1e-12 || det < -1e-12)) return false;
    for (int k = 0; k < 3; ++k) {
        double t[3][3];
        for (int i = 0; i < 3; ++i)
            for (int c = 0; c < 3; ++c) t[i][c] = c == k ? b[i] : a[i][c];
        eye[k] = (float)(det3(t) / det);
    }
    return true;
}

inline bool begin(Frame& f, bool forward, const float* vp, const float* stable, const float* old, const float* light, unsigned frame) {
    gDrawn = 0;
    gTris = 0;
    if (!programs(forward)) return false;
    prepare(f.saved);
    f.pr = forward ? &gForward : &gDeferred;
    f.vp = vp;
    f.frame = frame;
    f.forward = forward;
    glUseProgram(f.pr->p);
    glUniformMatrix4fv(f.pr->vp, 1, GL_FALSE, vp);
    glUniformMatrix4fv(f.pr->stableVp, 1, GL_FALSE, stable);
    glUniformMatrix4fv(f.pr->oldStableVp, 1, GL_FALSE, old);
    float eye[3];
    if (eyeFromVp(stable, eye)) glUniform3fv(f.pr->eye, 1, eye);
    glUniform1i(f.pr->frame, (GLint)(frame & 0x7fffffff));
    if (forward && light) {
        glUniform3fv(f.pr->ambient, 1, light);
        glUniform3fv(f.pr->lightColor, 1, light + 3);
        glUniform3fv(f.pr->lightDir, 1, light + 6);
        glUniform1f(f.pr->exposure, light[9]);
        glUniform1f(f.pr->invGamma, light[10]);
        glUniform1f(f.pr->lumaScale, light[11]);
    }
    return true;
}
// Car slot ci (model di): its nodes uploaded once a frame, drawn when its node box may be on screen.
inline void drawSlot(Frame& f, int ci, int di, const sb::Def& d, const sb::Car& c) {
    if (ci < 0 || ci >= kMaxCarsGl || !defReady(di, d)) return;
    DefGl& dg = gDef[di];
    if (!dg.graphTried) {
        dg.graphTried = true;
        if (!sbs::graphBuild(dg.graph, d)) LOG("soft-body car %s: no softer crash creases (no reference nodes or out of memory)", d.name);
    }
    if (!carNodes(ci, c, f.frame, dg.graph.ok ? &dg.graph : nullptr)) return;
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    const float l[3] = {lo.x - 0.6f, lo.y - 0.6f, lo.z - 0.6f}, h[3] = {hi.x + 0.6f, hi.y + 0.6f, hi.z + 0.6f};
    if (!visible(f.vp, l, h)) return;
    ++gDrawn;
    drawCar(*f.pr, d, gDef[di], gCar[ci], c, false);
    // the windows: blended over the forward target (luma kept), or dithered into the G-buffer's albedo
    // and material only: a kept pixel keeps the depth, normal and motion of what is behind it, because
    // the engine's TAA averages only taps on one surface plane (and clamps its history to them), so a
    // pixel that brought the glass's own depth and normal stayed a visible dot next to the cabin's
    const int nGb = f.saved.nDraw < 5 ? f.saved.nDraw : 5;
    if (f.forward) {
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glDepthMask(GL_FALSE);
    } else {
        const GLenum surface[5] = {(GLenum)f.saved.draw[0], GL_NONE, nGb > 2 ? (GLenum)f.saved.draw[2] : GL_NONE, GL_NONE, GL_NONE};
        glDrawBuffers(nGb, surface);
        glDepthMask(GL_FALSE);
    }
    drawCar(*f.pr, d, gDef[di], gCar[ci], c, true);
    if (f.forward) {
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    } else {
        GLenum bufs[8];
        for (int i = 0; i < f.saved.nDraw; ++i) bufs[i] = (GLenum)f.saved.draw[i];
        glDrawBuffers(f.saved.nDraw, bufs);
        glDepthMask(GL_TRUE);
    }
    float corners[12], inner[2];
    if (gShadowOn && shadowQuad(c, corners, inner) && shadowProgram()) {
        // over what is drawn: multiplied into the albedo (the G-buffer's first target) or the colour
        if (!f.forward) {
            const GLenum first[5] = {GL_COLOR_ATTACHMENT0, GL_NONE, GL_NONE, GL_NONE, GL_NONE};
            glDrawBuffers(f.saved.nDraw < 5 ? f.saved.nDraw : 5, first);
        }
        glUseProgram(gShadow.p);
        glUniformMatrix4fv(gShadow.vp, 1, GL_FALSE, f.vp);
        glUniform3fv(gShadow.corner, 4, corners);
        glUniform2fv(gShadow.inner, 1, inner);
        glUniform1f(gShadow.strength, gContactStrength);
        glBindVertexArray(gShadow.vao);
        glDepthMask(GL_FALSE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0f, -2.0f);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_DST_COLOR, GL_ZERO);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_BLEND);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDepthMask(GL_TRUE);
        if (!f.forward) {
            GLenum bufs[8];
            for (int i = 0; i < f.saved.nDraw; ++i) bufs[i] = (GLenum)f.saved.draw[i];
            glDrawBuffers(f.saved.nDraw, bufs);
        }
        glUseProgram(f.pr->p);
    }
}
inline void end(Frame& f) { f.saved.restore(); }

// ---- shadow maps (shadowmap_gl.h): a car as a caster, depth only -----------------------------------
const char* kDepthFs = "#version 300 es\nprecision highp float;\nvoid main() {}\n";
Prog gDepth;
bool gDepthFailed;
int gDepthDrawn;  // cars drawn into shadow-map cascades this frame (harness "shadowmaps stat")

// Car c (slot ci, definition di) into a shadow-map cascade, its depth target bound and the state set:
// its nodes as this frame draws them (carNodes is once a frame, so the G-buffer pass finds them
// done), its opaque submeshes; glass lets the sun through.
inline void drawDepth(const float* lightVp, int ci, int di, const sb::Def& d, const sb::Car& c, unsigned frame) {
    if (ci < 0 || ci >= kMaxCarsGl || !defReady(di, d)) return;
    if (!gDepth.p) {
        if (gDepthFailed) return;
        if (!makeProg(gDepth, kDepthFs)) {
            gDepthFailed = true;
            LOG("soft-body cars: no shadow-map program, they cast no shadow maps");
            return;
        }
    }
    DefGl& dg = gDef[di];
    if (!dg.graphTried) {
        dg.graphTried = true;
        if (!sbs::graphBuild(dg.graph, d)) LOG("soft-body car %s: no softer crash creases (no reference nodes or out of memory)", d.name);
    }
    if (!carNodes(ci, c, frame, dg.graph.ok ? &dg.graph : nullptr)) return;
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    const float l[3] = {lo.x - 0.6f, lo.y - 0.6f, lo.z - 0.6f}, h[3] = {hi.x + 0.6f, hi.y + 0.6f, hi.z + 0.6f};
    if (!visible(lightVp, l, h)) return;
    const CarGl& cg = gCar[ci];
    glUseProgram(gDepth.p);
    glUniformMatrix4fv(gDepth.vp, 1, GL_FALSE, lightVp);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, cg.nodes);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(gDepth.nodes, 1);
    glUniform1i(gDepth.nodeW, kNodeW);
    glUniform1i(gDepth.nodeRows, cg.rows);
    glBindVertexArray(dg.vao);
    glDisable(GL_CULL_FACE);
    ++gDepthDrawn;
    for (int s = 0; s < d.nSub; ++s) {
        const sb::SubMesh& sm = d.subs[s];
        const int mi = sb::matNow(d, c, (int)sm.mat);
        if (mi < 0 || (d.mats[mi].flags & sb::MAT_GLASS)) continue;
        glDrawElements(GL_TRIANGLES, (GLsizei)sm.count, GL_UNSIGNED_INT, (const void*)(uintptr_t)(sm.first * sizeof(uint32_t)));
    }
    glBindVertexArray(0);
}

}  // namespace sbgl
