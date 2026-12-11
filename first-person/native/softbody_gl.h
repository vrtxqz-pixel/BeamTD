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
    GLuint vao, vbo, ibo, aoVbo;  // aoVbo (v93): each vertex's ambient occlusion (LOK1), attribute 4
    bool hasAo;
    GLuint tex[256];
    GLuint detail[sb::kMaxDetail];  // v93: the detail maps (LOK1 v2), texture unit 2
    sbs::Graph graph;  // the nodes' beam neighbours, for the softer crash creases (native/sb_smooth.h)
    struct Torn {      // v94: the node pairs that hold the skin together (tornBuild)
        uint16_t *a, *b;
        float* lim2;          // a pair is torn past this squared length
        int32_t *vp, *tp;     // each vertex's frame pairs (2), each triangle's corner pairs (3); -1 none
        int n;
        bool tried;
    } torn;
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
    uint8_t* torn;       // v94: each of its model's skin pairs torn (null until a beam broke)
    GLuint ibo;          // its own index buffer: the torn triangles collapsed (tornIbo: in use)
    bool tornIbo, tornDirty;
    unsigned tornAt;     // the frame it was last looked at, + 1
    int nProp;           // v94: its props' poses this frame (setProps; column-major, sb::propPose)
    float propM[sb::kMaxProps * 9], propN[sb::kMaxProps * 9], propO[sb::kMaxProps * 3];
};
DefGl gDef[kMaxDefs];
CarGl gCar[kMaxCarsGl];
GLuint gDead[kMaxCarsGl];  // node textures of cars removed since the last draw (deleted on the GL thread)
GLuint gDeadBuf[kMaxCarsGl];  // v94: and their own index buffers
int gNDeadBuf;
int gTornHidden;  // v94: triangles the last remade index buffer left out (the harness, tests)
bool gSsrSeen;    // v95: the reflection pass marches the screen this frame (a BeamNG map, Ray tracing on: fp_shim.cpp)
int gNDead;
bool gProgFailed;
int gDrawn, gTris;  // the last frame's (harness)

struct Prog {
    GLuint p;
    GLint nodes, nodeW, nodeRows, vp, stableVp, oldStableVp, tex, hasTex, flags, frame, colour, base, paint, eye, lit, glassSeen, detail, hasDetail, ssr;
    GLint ambient, lightColor, lightDir, exposure, invGamma, lumaScale;
    GLint propCount, propM, propN, propO;  // v94: the props' poses (PRP1)
};
Prog gDeferred, gForward;

const char* kVs = R"(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in uvec3 aNodes;
layout(location=1) in vec3 aCoef;
layout(location=2) in vec3 aCov;
layout(location=3) in vec2 aUv;
layout(location=4) in float aAo;  // v93: ambient occlusion (LOK1; 1 without)
layout(location=5) in uint aProp;  // v94: a prop's slot + 1 (PRP1), 0 for the rest of the car
uniform highp sampler2D uNodes;
uniform int uNodeW, uNodeRows;
uniform mat4 uVp, uStableVp, uOldStableVp;
uniform int uPropCount;
uniform mat3 uPropM[16], uPropN[16];  // sb::kMaxProps: each prop's turn in its nodes' frame (sb::propPose)
uniform vec3 uPropO[16];
out vec3 vNormal;
out vec2 vUv;
out vec4 vCur, vOld;
out vec3 vWorld;
out float vAo;
vec3 node(uint i, int prev) {
    int k = int(i);
    return texelFetch(uNodes, ivec2(k % uNodeW, k / uNodeW + prev * uNodeRows), 0).xyz;
}
vec3 bend(int prev, vec3 coef, vec3 cov, out vec3 nrm) {
    vec3 a = node(aNodes.x, prev);
    vec3 e1 = node(aNodes.y, prev) - a, e2 = node(aNodes.z, prev) - a;
    vec3 cr = cross(e1, e2);
    float l = length(cr);
    vec3 e3 = l > 1e-9 ? cr * inversesqrt(l) : vec3(0.0);
    nrm = cov.x * cross(e2, e3) + cov.y * cross(e3, e1) + cov.z * cr;
    return a + coef.x * e1 + coef.y * e2 + coef.z * e3;
}
void main() {
    vec3 coef = aCoef, cov = aCov;
    int k = int(aProp) - 1;
    if (k >= 0 && k < uPropCount) {
        coef = uPropM[k] * aCoef + uPropO[k];
        cov = uPropN[k] * aCov;
    }
    vec3 n, n1;
    vec3 p = bend(0, coef, cov, n);
    vec3 q = bend(1, coef, cov, n1);
    vNormal = n;
    vUv = aUv;
    vWorld = p;
    vAo = aAo;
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
in float vAo;
uniform sampler2D uTex;
uniform int uHasTex, uFlags, uFrame;
uniform vec4 uColour, uBase, uPaint;
uniform vec4 uLit;  // a lit lamp (a = 1): no darker than its light's colour (v91); a = 2: in its colour (v93)
uniform vec3 uEye;
uniform float uGlassSeen;  // v93: how much of intact glass shows: 1, less from inside the car (the inside view)
uniform sampler2D uDetail;  // v93: the material's detail map (LOK1 v2): RG its normal (OpenGL Y+), B its spec map
uniform int uHasDetail;
uniform float uSsr;  // v95: 1 when the reflection pass marches the screen (a BeamNG map): rays below the horizon meet the ground
const vec4 kGlassMat = vec4(0.6, 1.0, 0.0, 0.0);
const float kPaintReflect = 0.1;  // v95: 0.05 before (the user: "make the car body and glass reflect more")
void material(out vec3 albedo, out vec4 mat, out vec3 n, out float alpha) {
    // the surface's slopes for the detail map, before anything is discarded (derivatives)
    vec3 dp1 = dFdx(vWorld), dp2 = dFdy(vWorld);
    vec2 du1 = dFdx(vUv), du2 = dFdy(vUv);
    vec4 c = uHasTex != 0 ? texture(uTex, vUv) * vec4(pow(uColour.rgb, vec3(2.2)), uColour.a)
                          : vec4(pow(uColour.rgb, vec3(2.2)), uColour.a);
    vec4 dt = uHasDetail != 0 ? texture(uDetail, vUv) : vec4(0.5, 0.5, 0.5, 1.0);
    if ((uFlags & 2) != 0 && c.a < 0.5) discard;
    albedo = c.rgb;
    // v93: a red stop / turn lens blinking as an amber indicator (sb::lampRoles): amber, with the lens's pattern
    if (uLit.a > 1.5) albedo = uLit.rgb * (0.8 + 0.4 * clamp(max(albedo.r, max(albedo.g, albedo.b)), 0.0, 1.0));
    else if (uLit.a > 0.0) albedo = max(albedo, uLit.rgb);
    mat = uBase;
    alpha = 1.0;
    n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    if ((uFlags & 1) != 0) {
        if ((uFlags & 16) != 0) {  // a broken window or lens (its damaged material): its cracks as before
            alpha = clamp(c.a, 0.0, 1.0);
            mat = kGlassMat;
        } else {
            // v93: clear glass: its reflection by Fresnel (Schlick, glass's 4 % head-on) and its tint, the
            // car's inside and what is behind it through the rest
            float cv = clamp(abs(dot(normalize(uEye - vWorld), n)), 0.0, 1.0);
            float F = 0.04 + 0.96 * pow(1.0 - cv, 5.0);
            if ((uFlags & 32) != 0) {
                // a lamp's glass: a coloured one (red, amber) keeps its colour and opacity; a clear one shows
                // its reflector and bulb through it
                float sat = max(albedo.r, max(albedo.g, albedo.b)) - min(albedo.r, min(albedo.g, albedo.b));
                float tinted = smoothstep(0.15, 0.4, sat);
                alpha = clamp(mix(0.25 * c.a + 0.9 * F, max(c.a, F), tinted), 0.0, 1.0);
                albedo *= mix(0.35, 1.0, tinted);
                mat = mix(vec4(0.9, 1.0, 0.0, 0.0), kGlassMat, tinted);
            } else if (uGlassSeen < 1.0) {  // from the driver's seat: the outside, the glass only at grazing angles
                alpha = clamp(0.5 * F, 0.0, 1.0);
                albedo *= 0.35;
                mat = vec4(0.3, 1.0, 0.0, 0.0);
            } else {
                // from outside, tinted as car glass looks by day. The G-buffer holds one surface a pixel, so
                // glass is a dither over the cabin: more glass pixels, each reflecting less, keep it from
                // showing as bright dots. v95: more of them and each a little more (0.3 + 0.4 a + 0.6 F, 0.3)
                alpha = clamp(0.4 + 0.4 * c.a + 0.6 * F, 0.0, 1.0);
                albedo *= 0.3;
                mat = vec4(0.42, 1.0, 0.0, 0.0);
            }
        }
    } else if ((uFlags & 4) != 0) mat = mix(uBase, vec4(min(uPaint.r, kPaintReflect), uPaint.gba), c.a);
    if (uHasDetail != 0 && (uFlags & 1) == 0) {
        // v93: BeamNG's normal map through the cotangent frame of the surface's slopes (no tangents stored),
        // and its spec map: the tread's grooves, panel seams and grilles shade and reflect as in BeamNG
        vec2 xy = dt.rg * 2.0 - 1.0;
        vec3 tn = vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy))));
        vec3 p2 = cross(dp2, n), p1 = cross(n, dp1);
        vec3 T = p2 * du1.x + p1 * du2.x, B = p2 * du1.y + p1 * du2.y;
        float m2 = max(dot(T, T), dot(B, B));
        if (m2 > 1e-24) {
            float im = inversesqrt(m2);
            n = normalize(T * (im * tn.x) + B * (im * tn.y) + n * tn.z);
        }
        mat.r *= 0.4 + 1.2 * dt.b;
        mat.g = mix(mat.g * 0.75, min(1.0, mat.g * 1.1), dt.b);
    }
    if ((uFlags & 1) == 0 && uLit.a == 0.0) {
        // v93: ambient occlusion (LOK1): the cabin, wheel wells and the gaps between parts darker and
        // reflecting less (no sky inside the car)
        float ao = 0.18 + 0.82 * vAo;
        albedo *= ao;
        mat.r *= ao * ao;
    }
    if ((uFlags & 1) == 0) {
        // a ray below the horizon: the voxel volume has no ground on a BeamNG map, so it would show the sky; v95:
        // with the screen-space rays it meets the road, so only a little less (and smooth enough to march)
        vec3 r = reflect(normalize(vWorld - uEye), n);
        mat.rg *= mix(uSsr > 0.5 ? vec2(0.6, 0.85) : vec2(0.25, 0.35), vec2(1.0), smoothstep(-0.35, 0.0, r.y));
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
    pr.propCount = glGetUniformLocation(p, "uPropCount");  // v94
    pr.propM = glGetUniformLocation(p, "uPropM");
    pr.propN = glGetUniformLocation(p, "uPropN");
    pr.propO = glGetUniformLocation(p, "uPropO");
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
    pr.lit = glGetUniformLocation(p, "uLit");
    pr.eye = glGetUniformLocation(p, "uEye");
    pr.glassSeen = glGetUniformLocation(p, "uGlassSeen");
    pr.ssr = glGetUniformLocation(p, "uSsr");
    pr.detail = glGetUniformLocation(p, "uDetail");
    pr.hasDetail = glGetUniformLocation(p, "uHasDetail");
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
    glEnableVertexAttribArray(5);  // v94: the prop slot (MeshVert::prop)
    glVertexAttribIPointer(5, 1, GL_UNSIGNED_SHORT, st, (const void*)6);
    // v93: each vertex's ambient occlusion (LOK1) as attribute 4; without it a constant 1 (drawCar)
    g.hasAo = d.ao != nullptr;
    if (g.hasAo) {
        glGenBuffers(1, &g.aoVbo);
        glBindBuffer(GL_ARRAY_BUFFER, g.aoVbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)d.nVert, d.ao, GL_STATIC_DRAW);
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 1, GL_UNSIGNED_BYTE, GL_TRUE, 1, (const void*)0);
    } else {
        glDisableVertexAttribArray(4);
    }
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
    // v93: the detail maps (LOK1 v2: BeamNG's normal and spec maps, linear)
    for (int t = 0; t < d.nDetail && t < sb::kMaxDetail; ++t) {
        const sb::MeshTex& mt = d.detail[t];
        glGenTextures(1, &g.detail[t]);
        glBindTexture(GL_TEXTURE_2D, g.detail[t]);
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
    if (g.ibo && gNDeadBuf < kMaxCarsGl) gDeadBuf[gNDeadBuf++] = g.ibo;
    free(g.torn);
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

// Every GL state the draw touches, put back afterwards.
struct Saved {
    GLint prog, vao, abuf, unpackBuf, active, tex[3], sampler[3], align, rowLen, skipRows, skipPix, depthFunc, frontFace, cullMode;
    GLint fbo, nDraw, draw[8], blend4[4], blendEq[2];
    GLfloat offset[2];
    GLboolean depthTest, cull, blend, polyOffset, alphaCov, depthMask, colorMask[4];
    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &abuf);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuf);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        for (int u = 0; u < 3; ++u) {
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
        for (int u = 0; u < 3; ++u) {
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
    if (gNDeadBuf) {
        glDeleteBuffers(gNDeadBuf, gDeadBuf);
        gNDeadBuf = 0;
    }
    if (gNDead) {
        glDeleteTextures(gNDead, gDead);
        gNDead = 0;
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    for (int u = 0; u < 3; ++u) glBindSampler(u, 0);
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
// its damaged material instead, or nothing. A lamp that is on (lamps: each lamp's level, sb::lampLevel)
// draws its lit material, opaque, with the engine's emissive (the material target's .w) at its level, and
// (v91) no darker than its light's colour: a lit look the converter baked dark (the pickup's front headlight
// layer, a dark green-grey 1.6 cm ahead of its bright one) glows like the lamp.
// ---- v94: torn skin ---------------------------------------------------------------------------------
// A vertex hangs on three nodes of its own part (BeamNG's flexbody groups), but a part can tear in two (an
// exhaust caught on a pole), and its triangles then stretched from the car to the piece left behind, tens of
// metres. The pairs that hold the skin together are each vertex's frame (n0-n1, n0-n2) and each triangle's
// corners' first nodes; a pair over 2.5 times its rest length and 0.4 m more is torn, and a triangle on a torn
// pair is not drawn (the car's own index buffer, those triangles collapsed): a gap where it tore.
inline void tornBuild(DefGl::Torn& t, const sb::Def& d) {
    t.tried = true;
    const int nn = d.nNodes, nt = d.nIdx / 3;
    if (!d.verts || !d.idx || !d.nodes || nt <= 0 || nn <= 1 || nn > 65535) return;
    size_t cap = 1;
    while (cap < ((size_t)d.nVert * 2 + (size_t)d.nIdx) * 2) cap <<= 1;
    uint32_t* key = (uint32_t*)malloc(cap * sizeof(uint32_t));
    int32_t* at = (int32_t*)malloc(cap * sizeof(int32_t));
    t.vp = (int32_t*)malloc(sizeof(int32_t) * 2 * (size_t)d.nVert);
    t.tp = (int32_t*)malloc(sizeof(int32_t) * 3 * (size_t)nt);
    if (!key || !at || !t.vp || !t.tp) {
        free(key); free(at); free(t.vp); free(t.tp);
        t.vp = t.tp = nullptr;
        return;
    }
    memset(key, 0xFF, cap * sizeof(uint32_t));
    int n = 0;
    auto pair = [&](int a, int b) -> int32_t {  // the pair's index, -1 for none (a wheel's frame, one node)
        if (a == b || a >= nn || b >= nn) return -1;
        if (a > b) { const int s = a; a = b; b = s; }
        const uint32_t k = (uint32_t)a << 16 | (uint32_t)b;
        size_t i = (k * 2654435761u) & (cap - 1);
        while (key[i] != 0xFFFFFFFFu) {
            if (key[i] == k) return at[i];
            i = (i + 1) & (cap - 1);
        }
        key[i] = k;
        at[i] = n;
        return n++;
    };
    for (int v = 0; v < d.nVert; ++v) {
        t.vp[2 * v] = pair(d.verts[v].n[0], d.verts[v].n[1]);
        t.vp[2 * v + 1] = pair(d.verts[v].n[0], d.verts[v].n[2]);
    }
    for (int k = 0; k < nt; ++k)
        for (int e = 0; e < 3; ++e)
            t.tp[3 * k + e] = pair(d.verts[d.idx[3 * k + e]].n[0], d.verts[d.idx[3 * k + (e + 1) % 3]].n[0]);
    t.a = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)(n + 1));
    t.b = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)(n + 1));
    t.lim2 = (float*)malloc(sizeof(float) * (size_t)(n + 1));
    if (t.a && t.b && t.lim2) {
        for (size_t i = 0; i < cap; ++i) {
            if (key[i] == 0xFFFFFFFFu) continue;
            const int j = at[i], a = (int)(key[i] >> 16), b = (int)(key[i] & 0xFFFF);
            t.a[j] = (uint16_t)a;
            t.b[j] = (uint16_t)b;
            const float* pa = d.nodes[a].pos;
            const float* pb = d.nodes[b].pos;
            const float r = sqrtf((pa[0] - pb[0]) * (pa[0] - pb[0]) + (pa[1] - pb[1]) * (pa[1] - pb[1]) + (pa[2] - pb[2]) * (pa[2] - pb[2]));
            const float lim = fmaxf(2.5f * r, r + 0.4f);
            t.lim2[j] = lim * lim;
        }
        t.n = n;
    }
    free(key);
    free(at);
}

// Once a frame for car slot ci: its torn pairs (every 4th frame, once a beam of it broke), and its index buffer
// remade when they changed (at most every 8th frame). Between prepare() and the state's restore.
inline void tornUpdate(int ci, DefGl& dg, const sb::Def& d, const sb::Car& c, unsigned frame) {
    CarGl& cg = gCar[ci];
    if (cg.tornAt == frame + 1) return;
    const bool look = (frame & 3) == 0, remake = cg.tornDirty && (frame & 7) == 0;
    if (!look && !remake) return;
    cg.tornAt = frame + 1;
    if (!dg.torn.tried) tornBuild(dg.torn, d);
    const DefGl::Torn& t = dg.torn;
    if (!t.n || !c.x || !c.broken || c.n != d.nNodes) return;
    if (!cg.torn) {
        bool any = false;
        for (int i = 0; i < d.nBeams && !any; ++i) any = c.broken[i] != 0;
        if (!any) return;
        cg.torn = (uint8_t*)calloc((size_t)t.n, 1);
        if (!cg.torn) return;
    }
    if (look) {
        for (int i = 0; i < t.n; ++i) {
            const int a = t.a[i], b = t.b[i];
            const float dx = c.x[a] - c.x[b], dy = c.y[a] - c.y[b], dz = c.z[a] - c.z[b];
            const uint8_t on = dx * dx + dy * dy + dz * dz > t.lim2[i] ? 1 : 0;
            if (on != cg.torn[i]) { cg.torn[i] = on; cg.tornDirty = true; }
        }
    }
    if (!cg.tornDirty || (frame & 7) != 0) return;
    cg.tornDirty = false;
    const int nt = d.nIdx / 3;
    uint32_t* idx = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)d.nIdx);
    if (!idx) return;
    memcpy(idx, d.idx, sizeof(uint32_t) * (size_t)d.nIdx);
    auto on = [&](int32_t p) { return p >= 0 && cg.torn[p]; };
    int hidden = 0;
    for (int k = 0; k < nt; ++k) {
        const uint32_t* v = d.idx + 3 * k;
        if (on(t.tp[3 * k]) || on(t.tp[3 * k + 1]) || on(t.tp[3 * k + 2]) || on(t.vp[2 * v[0]]) || on(t.vp[2 * v[0] + 1]) ||
            on(t.vp[2 * v[1]]) || on(t.vp[2 * v[1] + 1]) || on(t.vp[2 * v[2]]) || on(t.vp[2 * v[2] + 1])) {
            idx[3 * k + 1] = idx[3 * k + 2] = idx[3 * k];
            ++hidden;
        }
    }
    if (hidden) {
        if (!cg.ibo) glGenBuffers(1, &cg.ibo);
        glBindVertexArray(0);  // the element buffer binding is the bound VAO's
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cg.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)sizeof(uint32_t) * d.nIdx, idx, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    cg.tornIbo = hidden > 0;
    gTornHidden = hidden;
    free(idx);
}
// The index buffer car slot ci draws from (its VAO is bound): its own while part of its skin is torn.
inline void bindIndices(const DefGl& g, const CarGl& cg) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cg.tornIbo && cg.ibo ? cg.ibo : g.ibo); }

// v94: car slot ci's props for this frame's draw, from their values (sb::propValue); a pose that cannot be made
// (a degenerate frame) leaves its prop as it rests.
inline void setProps(int ci, const sb::Def& d, const float* values) {
    CarGl& cg = gCar[ci];
    cg.nProp = values ? d.nProps : 0;
    for (int k = 0; k < cg.nProp; ++k)
        if (!sb::propPose(d, d.props[k], values[k], cg.propM + 9 * k, cg.propO + 3 * k, cg.propN + 9 * k)) {
            static const float kI[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            memcpy(cg.propM + 9 * k, kI, sizeof kI);
            memcpy(cg.propN + 9 * k, kI, sizeof kI);
            cg.propO[3 * k] = cg.propO[3 * k + 1] = cg.propO[3 * k + 2] = 0;
        }
}

inline void drawCar(const Prog& pr, const sb::Def& d, const DefGl& g, const CarGl& cg, const sb::Car& car, bool glass, float glassSeen,
                    const float* lamps = nullptr) {
    if (pr.propCount >= 0) glUniform1i(pr.propCount, cg.nProp);
    if (cg.nProp > 0 && pr.propM >= 0) {
        glUniformMatrix3fv(pr.propM, cg.nProp, GL_FALSE, cg.propM);
        glUniformMatrix3fv(pr.propN, cg.nProp, GL_FALSE, cg.propN);
        glUniform3fv(pr.propO, cg.nProp, cg.propO);
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, cg.nodes);
    glUniform1i(pr.nodes, 1);
    glUniform1i(pr.nodeW, kNodeW);
    glUniform1i(pr.nodeRows, cg.rows);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(pr.tex, 0);
    if (pr.detail >= 0) glUniform1i(pr.detail, 2);
    glBindVertexArray(g.vao);
    bindIndices(g, cg);
    if (!g.hasAo) glVertexAttrib4f(4, 1, 1, 1, 1);
    if (pr.glassSeen >= 0) glUniform1f(pr.glassSeen, glassSeen);
    if (pr.ssr >= 0) glUniform1f(pr.ssr, gSsrSeen ? 1.0f : 0.0f);
    for (int s = 0; s < d.nSub; ++s) {
        const sb::SubMesh& sm = d.subs[s];
        int mi = sb::matNow(d, car, (int)sm.mat);
        const bool broken = mi != (int)sm.mat;  // v93: a window or lens showing its damaged material
        if (mi < 0) continue;
        float emissive = -1;
        float lit[4] = {0, 0, 0, 0};
        if (lamps && d.lampOf && mi == (int)sm.mat) {
            const int li = d.lampOf[mi];
            // A broken bulb no longer shows its intact face. A separate damaged lens from matNow still draws.
            if (li >= 0 && lamps[li] < 0) continue;
            if (li >= 0 && lamps[li] > 0 && d.lamps[li].lit >= 0) {
                mi = d.lamps[li].lit;
                emissive = lamps[li];
                const float* lc = d.lamps[li].colour;  // 0 for dashboard and other lamps: their own look
                lit[0] = lc[0] * 0.85f, lit[1] = lc[1] * 0.85f, lit[2] = lc[2] * 0.85f, lit[3] = 1;
                if (d.lampRole && d.lampRole[li] == sb::ROLE_AMBER_TURN) lit[3] = 2;  // v93: amber, not the red lens
            }
        }
        const sb::MeshMat& m = d.mats[mi];
        if (((m.flags & sb::MAT_GLASS) != 0) != glass) continue;
        if (glass) lit[3] = 0;  // windows and lenses' glass drawn exactly as before
        // as BeamNG: back faces culled unless the material is doubleSided (then the normal turns to
        // the viewer in the shader); a window's inner glass layer is not seen from outside
        if (m.flags & sb::MAT_TWO_SIDED) glDisable(GL_CULL_FACE);
        else glEnable(GL_CULL_FACE);
        glBindTexture(GL_TEXTURE_2D, m.tex >= 0 ? g.tex[m.tex] : 0);
        glUniform1i(pr.hasTex, m.tex >= 0 ? 1 : 0);
        // v93: its detail map (LOK1 v2) on unit 2
        const int dti = d.matDetail && !glass ? d.matDetail[mi] : -1;
        if (pr.hasDetail >= 0) {
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, dti >= 0 && dti < sb::kMaxDetail ? g.detail[dti] : 0);
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(pr.hasDetail, dti >= 0 ? 1 : 0);
        }
        // v93: a lamp's glass (its own material, or glass whose break group shatters as a lens) is not a window
        bool lens = glass && d.lampOf && d.lampOf[sm.mat] >= 0;
        for (int k = 0; glass && !lens && d.dg && k < d.nDgSwitch; ++k)
            lens = d.dgSwitch[k].mat == sm.mat && d.dgSwitch[k].group < d.nDg && d.dg[d.dgSwitch[k].group].shatter == 1;
        glUniform1i(pr.flags, (GLint)(m.flags | (glass && broken ? 16u : 0u) | (lens ? 32u : 0u)));
        glUniform4fv(pr.colour, 1, m.colour);
        if (emissive >= 0) {
            const float b[4] = {m.base[0], m.base[1], m.base[2], emissive};
            glUniform4fv(pr.base, 1, b);
        } else {
            glUniform4fv(pr.base, 1, m.base);
        }
        glUniform4fv(pr.paint, 1, m.paint);
        glUniform4fv(pr.lit, 1, lit);
        glDrawElements(GL_TRIANGLES, (GLsizei)sm.count, GL_UNSIGNED_INT, (const void*)(uintptr_t)(sm.first * sizeof(uint32_t)));
        gTris += (int)sm.count / 3;
    }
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

// What the car lamps' light pass (native/carlight_gl.h, after the engine's lamp pass) reads, v89: this
// frame's G-buffer depth and normals (textures attached to the framebuffer the cars are drawn into; the
// normals where location 3 goes) and the matrix it is drawn with. 0: not textures, the pass is skipped.
GLuint gGbDepth, gGbNormal;
float gGbVp[16];
float gGbStable[16];  // v91: the engine's unjittered view-projection for the frame (VoxelRenderer::render's m0)
int gInsideSlot = -1;  // v93: the car slot the view is inside (the inside view), -1: none (drawSlot: its windows show less)
// v92: Camera::viewProjStable for the very camera, size and field of view the cars were drawn with (gGbVp
// without its jitter), set after them (sbg::drawDeferred). The flares use it: in the driving camera on the
// phone the engine's m0 put them about 9 % nearer the screen's middle than the lamps.
float gGbView[16];
unsigned gGbFrame = ~0u;
inline void captureGbuffer(const Saved& s, const float* vp, const float* stable, unsigned frame) {
    GLint type = GL_NONE, depth = 0, ntype = GL_NONE, normal = 0;
    if (s.fbo && s.nDraw > 3) {
        glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
        if (type == GL_TEXTURE) glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &depth);
        const GLenum at = (GLenum)s.draw[3];
        if (at >= GL_COLOR_ATTACHMENT0 && at < GL_COLOR_ATTACHMENT0 + 8) {
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, at, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &ntype);
            if (ntype == GL_TEXTURE) glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, at, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &normal);
        }
    }
    static bool told;
    if (!told) {
        told = true;
        LOG("car lamps: G-buffer %d: depth %s %d, normals %s %d", s.fbo, type == GL_TEXTURE ? "texture" : type == GL_RENDERBUFFER ? "renderbuffer" : "none",
            depth, ntype == GL_TEXTURE ? "texture" : "not a texture", normal);
    }
    gGbDepth = (GLuint)depth;
    gGbNormal = (GLuint)normal;
    memcpy(gGbVp, vp, sizeof gGbVp);
    memcpy(gGbStable, stable ? stable : vp, sizeof gGbStable);
    gGbFrame = frame;
}

inline bool begin(Frame& f, bool forward, const float* vp, const float* stable, const float* old, const float* light, unsigned frame) {
    gDrawn = 0;
    gTris = 0;
    if (!programs(forward)) return false;
    prepare(f.saved);
    if (!forward) captureGbuffer(f.saved, vp, stable, frame);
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
inline void drawSlot(Frame& f, int ci, int di, const sb::Def& d, const sb::Car& c, const float* lamps = nullptr) {
    if (ci < 0 || ci >= kMaxCarsGl || !defReady(di, d)) return;
    DefGl& dg = gDef[di];
    if (!dg.graphTried) {
        dg.graphTried = true;
        if (!sbs::graphBuild(dg.graph, d)) LOG("soft-body car %s: no softer crash creases (no reference nodes or out of memory)", d.name);
    }
    if (!carNodes(ci, c, f.frame, dg.graph.ok ? &dg.graph : nullptr)) return;
    tornUpdate(ci, dg, d, c, f.frame);
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    const float l[3] = {lo.x - 0.6f, lo.y - 0.6f, lo.z - 0.6f}, h[3] = {hi.x + 0.6f, hi.y + 0.6f, hi.z + 0.6f};
    if (!visible(f.vp, l, h)) return;
    ++gDrawn;
    const float glassSeen = ci == gInsideSlot ? 0.4f : 1.0f;  // v93: from the driver's seat the windows show less
    drawCar(*f.pr, d, gDef[di], gCar[ci], c, false, glassSeen, lamps);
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
        // v93: and the glass's normal, so its pixels reflect as the glass does, not as the seat behind it
        const GLenum surface[5] = {(GLenum)f.saved.draw[0], GL_NONE, nGb > 2 ? (GLenum)f.saved.draw[2] : GL_NONE,
                                   nGb > 3 ? (GLenum)f.saved.draw[3] : GL_NONE, GL_NONE};
        glDrawBuffers(nGb, surface);
        glDepthMask(GL_FALSE);
    }
    drawCar(*f.pr, d, gDef[di], gCar[ci], c, true, glassSeen, lamps);
    if (f.forward) {
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    } else {
        GLenum bufs[8];
        for (int i = 0; i < f.saved.nDraw; ++i) bufs[i] = (GLenum)f.saved.draw[i];
        glDrawBuffers(f.saved.nDraw, bufs);
        glDepthMask(GL_TRUE);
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
    tornUpdate(ci, dg, d, c, frame);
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
    bindIndices(dg, cg);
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

// A new GL context (native/glgen.h): every name above was the old one's - forgotten, not deleted. The
// models (their meshes and textures stay in memory), node textures and programs are made again as they
// are next drawn.
inline void forget() {
    for (DefGl& g : gDef) {
        g.ready = g.failed = false;
        g.vao = g.vbo = g.ibo = g.aoVbo = 0;
        g.hasAo = false;
        memset(g.tex, 0, sizeof g.tex);
        memset(g.detail, 0, sizeof g.detail);
    }
    for (CarGl& g : gCar) {
        g.nodes = 0;
        g.primed = false;
        g.ibo = 0;
        g.tornIbo = false;
        g.tornDirty = g.torn != nullptr;  // remade on the new context
    }
    gNDead = 0;
    gNDeadBuf = 0;
    gProgFailed = gDepthFailed = false;
    gDeferred = gForward = gDepth = Prog();
    gGbDepth = gGbNormal = 0;
    gGbFrame = ~0u;
}

}  // namespace sbgl
