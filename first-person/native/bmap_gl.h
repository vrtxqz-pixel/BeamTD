// BeamNG mesh maps (.bmap, native/bmap.h) drawn by the game's own renderer, the way the soft-body
// cars are (native/softbody_gl.h; included by fp_shim.cpp through bmap_glue.h, after it).
//
// With the engine's deferred renderer (Graphics Low and up) the map goes into the engine's G-buffer
// right after the voxel world (VoxelRenderer::render, hooked): albedo (linear), material
// (reflectivity, shininess, metallic, emissive), normal and motion, so the engine lights and fogs it
// like everything else. With the mesh renderer (Graphics VeryLow) it is drawn forward before the
// particles with the particles' light (ParticleRenderer::ForwardLight) and the mesh renderer's tone
// curve. The map is not in the engine's voxel shadow volume: on its own it casts no shadows; with
// Options > Graphics > Shadow maps (v85, shadowmap_gl.h) drawShadow draws it into the sun's maps.
//
// What is drawn each frame:
//  - instances (BeamNG's TSStatics, forest items, roads, water): each tested against the view and
//    the draw distance, its detail level chosen as BeamNG chooses it (the shape's size on screen in
//    pixels against each level's size), then the visible ones drawn instanced, one draw per mesh
//    and material. A detail level without a mesh (BeamNG's nulldetail) draws nothing.
//  - the terrain: kChunk x kChunk squares a chunk, its vertices' heights read from a texture, the
//    farther the coarser (every 2^L-th vertex), skirts hiding the steps between levels; its
//    materials blended from the four corners' as BeamNG's, each a diffuse texture and a detail
//    texture faded out with distance (two texture arrays).
// Everything is uploaded once, at the map's first frame; nothing is ever modified.
#pragma once

namespace bmgl {

const int kChunk = 64, kLods = 7;  // 64 x 64 squares a chunk; every 1st .. 64th vertex
const int kTerMats = 32;           // terrain materials the shader blends (Pepper Valley has 20; 16 drew its
                                   // rlsasphalt, asphalt2 and rls_concrete as mud)


struct View {  // the player's choices (Pause > Map), and what the last frame drew (the harness)
    float drawDist = 1000;  // m: instances farther than this are not drawn
    float detail = 1;       // scales BeamNG's on-screen sizes (0.5 coarser, 2 finer)
    bool terrain = true, meshes = true;
};
View gView;
struct Stats { int inst, tris, draws, chunks, terTris; float uploadMs; };
Stats gStats;

struct Prog {
    GLuint p;
    GLint vp, stableVp, oldStableVp, tex, hasTex, flags, frame, colour, base;
    GLint ambient, lightColor, lightDir, exposure, invGamma, lumaScale;
    // terrain
    GLint chunk, skirt, height, layer, diff, det, arrays, ter, h, matA, matC, eye, holes;
    // v95: the rain (weather.h)
    GLint wet, coverXf, coverZ, cover;
};
struct Gpu {
    const bmap::Map* map;
    unsigned gen;       // the map's load (bmap_glue.h): another load, another upload
    bool ready, failed;
    GLuint vao, vbo, ibo, inst, shInst;  // shInst: the shadow maps' instance rows (shadowmap_gl.h)
    uint32_t* idxBase;  // per mesh: its first index in ibo
    GLuint* tex;        // per texture (0: a terrain texture, in the arrays)
    float* rows;        // per frame: the visible instances' rows, by bucket
    int* key;           // per frame: each visible instance's bucket (mesh * 2 + mirrored)
    int* order;         // per frame: the visible instances
    int* count;         // per bucket
    int* first;
    bool* mirrored;     // per instance: its matrix turns the winding over
    // the instances by the x/z cell of their box's centre, with each cell's box round them, so a
    // cell off screen or past the draw distance is skipped whole (Pepper Valley: 722,000 instances,
    // its forest's rocks and bushes); those wider than kWideCell are tested one by one
    int cellN[2];
    float cellOrg[2], cellSize;
    int* cellStart;     // per cell: its first in cellList (cells + 1)
    int* cellList;
    float* cellBox;     // per cell: lo[3], hi[3]
    int nWide;
    int* wide;
    // terrain
    GLuint tVao, tVbo, tIbo, tHeight, tLayer, tDiff, tDet;
    int tFirst[kLods], tCount[kLods];
    int chunks;          // per side
    float* chunkY;       // per chunk: lowest, highest
    bool arrays, holes;
    float matA[kTerMats * 4], matC[kTerMats * 4];
    float pixelScale;    // the last frame's on-screen size scale (the shadow maps choose detail with it)
};
Gpu gGpu;
Prog gMeshDef, gMeshFwd, gTerDef, gTerFwd;
bool gProgFailed;
GLuint gDeadBuf[8], gDeadTex[256];
int gNDeadBuf, gNDeadTex;

const char* kMeshVs = R"(#version 300 es
precision highp float;
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aNrm;
layout(location=2) in vec2 aUv;
layout(location=3) in vec4 aR0;
layout(location=4) in vec4 aR1;
layout(location=5) in vec4 aR2;
uniform mat4 uVp, uStableVp, uOldStableVp;
out vec3 vNormal;
out vec2 vUv;
out vec4 vCur, vOld;
out vec3 vWorld;  // v95: the rain's wet ground (weather.h wxWet)
void main() {
    vec4 l = vec4(aPos, 1.0);
    vec3 p = vec3(dot(aR0, l), dot(aR1, l), dot(aR2, l));
    // the normal by the cofactor matrix (scaled instances), turned back for a mirrored one
    vec3 a0 = vec3(aR0.x, aR1.x, aR2.x), a1 = vec3(aR0.y, aR1.y, aR2.y), a2 = vec3(aR0.z, aR1.z, aR2.z);
    vec3 c0 = cross(a1, a2), c1 = cross(a2, a0), c2 = cross(a0, a1);
    vNormal = (c0 * aNrm.x + c1 * aNrm.y + c2 * aNrm.z) * sign(dot(a0, c0));
    vUv = aUv;
    vWorld = p;
    vCur = uStableVp * vec4(p, 1.0);
    vOld = uOldStableVp * vec4(p, 1.0);
    gl_Position = uVp * vec4(p, 1.0);
}
)";

// As the cars' (softbody_gl.h): the texture (sRGB, read linear) or the colour, cutouts discarded;
// glass keeps its opacity's share of pixels (deferred) or blends (forward).
#define BM_MESH_GLSL R"(
in vec3 vNormal;
in vec2 vUv;
in vec4 vCur, vOld;
in vec3 vWorld;
uniform vec3 uEye;
uniform sampler2D uTex;
uniform int uHasTex, uFlags, uFrame;
uniform vec4 uColour, uBase;
void surface(out vec3 albedo, out vec4 mat, out vec3 n, out float alpha) {
    vec4 c = vec4(pow(uColour.rgb, vec3(2.2)), uColour.a);
    if (uHasTex != 0) c *= texture(uTex, vUv);
    if ((uFlags & 2) != 0 && c.a < 0.5) discard;
    albedo = c.rgb;
    mat = uBase;
    alpha = (uFlags & 1) != 0 ? clamp(c.a, 0.0, 1.0) : 1.0;
    n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
}
)"

const char* kTerVs = R"(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in ivec4 aCell;
uniform ivec2 uChunk;
uniform float uSkirt;
uniform highp usampler2D uHeight;
uniform vec4 uTer;  // org x, org z, square, n
uniform vec2 uH;    // lowest, metres per step
uniform mat4 uVp, uStableVp, uOldStableVp;
out vec3 vNormal;
out vec3 vWorld;
out vec4 vCur, vOld;
float H(ivec2 g) {
    g = clamp(g, ivec2(0), ivec2(int(uTer.w) - 1));
    return uH.x + float(texelFetch(uHeight, g, 0).r) * uH.y;
}
void main() {
    ivec2 g = min(uChunk + aCell.xy, ivec2(int(uTer.w) - 1));
    vNormal = normalize(vec3(H(g - ivec2(1, 0)) - H(g + ivec2(1, 0)), 2.0 * uTer.z, H(g - ivec2(0, 1)) - H(g + ivec2(0, 1))));
    vec3 p = vec3(uTer.x + float(g.x) * uTer.z, H(g) - (aCell.z != 0 ? uSkirt : 0.0), uTer.y + float(g.y) * uTer.z);
    vWorld = p;
    vCur = uStableVp * vec4(p, 1.0);
    vOld = uOldStableVp * vec4(p, 1.0);
    gl_Position = uVp * vec4(p, 1.0);
}
)";

// BeamNG's terrain: each corner's material, blended over the square; a material is its diffuse
// texture (tiled every diffuseSize metres) with its detail texture's offset (every detailSize
// metres, detailStrength, faded out by detailDistance), in gamma space as BeamNG adds it.
#define BM_TER_GLSL R"(
in vec3 vNormal;
in vec3 vWorld;
in vec4 vCur, vOld;
uniform highp usampler2D uLayer;
uniform mediump sampler2DArray uDiff, uDet;
uniform int uArrays, uHoles;
uniform vec4 uTer;
uniform vec4 uMatA[32];  // 1 / diffuse size, 1 / detail size, detail strength, 1 / detail distance
uniform vec4 uMatC[32];  // average colour (sRGB), has a diffuse texture
uniform vec3 uEye;
vec3 matColour(uint m, vec2 bxy, float dist) {
    int i = int(min(m, 31u));
    vec4 a = uMatA[i];
    vec3 c = pow(uMatC[i].rgb, vec3(2.2));
    if (uArrays != 0) {
        if (uMatC[i].w > 0.0) c = texture(uDiff, vec3(bxy * a.x, float(i))).rgb;
        float fade = clamp(1.0 - dist * a.w, 0.0, 1.0);
        if (a.z > 0.0 && fade > 0.0) {
            vec3 g = sqrt(c) + (texture(uDet, vec3(bxy * a.y, float(i))).rgb * 2.0 - 1.0) * (a.z * fade);
            c = max(g, vec3(0.0)) * max(g, vec3(0.0));
        }
    }
    return c;
}
void surface(out vec3 albedo, out vec4 mat, out vec3 n, out float alpha) {
    int N = int(uTer.w);
    vec2 g = (vWorld.xz - uTer.xy) / uTer.z;
    ivec2 c = clamp(ivec2(floor(g)), ivec2(0), ivec2(N - 2));
    vec2 f = clamp(g - vec2(c), 0.0, 1.0);
    uint m00 = texelFetch(uLayer, c, 0).r, m10 = texelFetch(uLayer, c + ivec2(1, 0), 0).r;
    uint m01 = texelFetch(uLayer, c + ivec2(0, 1), 0).r, m11 = texelFetch(uLayer, c + ivec2(1, 1), 0).r;
    if (uHoles != 0 && m10 == 255u) discard;
    vec2 bxy = vec2(-vWorld.x, vWorld.z);  // BeamNG's own x and y: its textures lie that way
    float dist = distance(vWorld, uEye);
    if (m00 == m10 && m00 == m01 && m00 == m11) albedo = matColour(m00, bxy, dist);
    else albedo = matColour(m00, bxy, dist) * ((1.0 - f.x) * (1.0 - f.y)) + matColour(m10, bxy, dist) * (f.x * (1.0 - f.y)) +
                  matColour(m01, bxy, dist) * ((1.0 - f.x) * f.y) + matColour(m11, bxy, dist) * (f.x * f.y);
    mat = vec4(0.0, 0.03, 0.0, 0.0);  // matte: BeamNG's ground is rough (it was 0.02, 0.2: a sheen of sky at a glance)
    alpha = 1.0;
    n = normalize(vNormal);
}
)"

#define BM_DEFERRED_MAIN R"(
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outLight;
layout(location=2) out vec4 outMaterial;
layout(location=3) out vec4 outNormal;
layout(location=4) out vec4 outMotion;
uniform int uDither;
void main() {
    vec3 albedo, n;
    vec4 mat;
    float alpha;
    surface(albedo, mat, n, alpha);
    wxWet(vWorld, albedo, mat, n);  // v95: rain on it (weather.h)
    if (alpha < 1.0) {
        vec2 p = gl_FragCoord.xy + float(uDither % 64) * vec2(5.588238);
        if (fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))) >= alpha) discard;
    }
    outColor = vec4(albedo, 1.0);
    outLight = vec4(0.0);
    outMaterial = mat;
    outNormal = vec4(n * 0.5 + 0.5, 1.0);
    outMotion = vec4(vCur.xy / (vCur.w * 2.0) - vOld.xy / (vOld.w * 2.0), 0.0, 1.0);
}
)"

// The mesh renderer's light and tone curve, as the cars' forward pass.
#define BM_FORWARD_MAIN R"(
uniform vec3 uAmbient, uLightColor, uLightDir;
uniform float uExposure, uInvGamma, uLumaScale;
layout(location=0) out vec4 glFragColor;
void main() {
    vec3 albedo, n;
    vec4 mat;
    float alpha;
    surface(albedo, mat, n, alpha);
    float P = floor(100.0 / (2.2 * uInvGamma) + 0.5), I = uInvGamma, S = 1.2;
    if (P > 200.0) { I = 1.0 / (0.022 * floor(P / 256.0)); S = mod(P, 256.0) * 0.01; }
    vec3 J = uAmbient + uLightColor * max(dot(n, uLightDir), 0.0);
    vec3 c = albedo * J + albedo * mat.w;
    float L = sqrt(clamp(dot(c, vec3(0.3, 0.4, 0.3)) * uLumaScale, 0.0, 1.0));
    c = vec3(1.0) - exp(-c * uExposure);
    c = pow(c, vec3(I));
    c = mix(vec3(dot(c, vec3(0.299, 0.587, 0.114))), c, S);
    glFragColor = vec4(c, alpha < 1.0 ? alpha : L);
}
)"

#define BM_HEAD "#version 300 es\nprecision highp float;\nprecision highp int;\n"
const char* kMeshFsDef = BM_HEAD BM_MESH_GLSL WX_GLSL BM_DEFERRED_MAIN;
const char* kMeshFsFwd = BM_HEAD BM_MESH_GLSL BM_FORWARD_MAIN;
const char* kTerFsDef = BM_HEAD BM_TER_GLSL WX_GLSL BM_DEFERRED_MAIN;
const char* kTerFsFwd = BM_HEAD BM_TER_GLSL BM_FORWARD_MAIN;

inline GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("BeamNG map shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}
inline bool link(Prog& pr, const char* vs, const char* fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    GLuint p = 0;
    if (v && f) {
        p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024] = "";
            glGetProgramInfoLog(p, sizeof log, nullptr, log);
            LOG("BeamNG map program: %s", log);
            glDeleteProgram(p);
            p = 0;
        }
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    if (!p) return false;
    pr.p = p;
    auto u = [&](const char* n) { return glGetUniformLocation(p, n); };
    pr.vp = u("uVp"); pr.stableVp = u("uStableVp"); pr.oldStableVp = u("uOldStableVp");
    pr.tex = u("uTex"); pr.hasTex = u("uHasTex"); pr.flags = u("uFlags"); pr.frame = u("uDither");
    pr.colour = u("uColour"); pr.base = u("uBase");
    pr.ambient = u("uAmbient"); pr.lightColor = u("uLightColor"); pr.lightDir = u("uLightDir");
    pr.exposure = u("uExposure"); pr.invGamma = u("uInvGamma"); pr.lumaScale = u("uLumaScale");
    pr.chunk = u("uChunk"); pr.skirt = u("uSkirt"); pr.height = u("uHeight"); pr.layer = u("uLayer");
    pr.diff = u("uDiff"); pr.det = u("uDet"); pr.arrays = u("uArrays"); pr.ter = u("uTer"); pr.h = u("uH");
    pr.matA = u("uMatA"); pr.matC = u("uMatC"); pr.eye = u("uEye"); pr.holes = u("uHoles");
    pr.wet = u("uWet"); pr.coverXf = u("uCoverXf"); pr.coverZ = u("uCoverZ"); pr.cover = u("uCover");
    return true;
}
inline bool programs(bool forward) {
    Prog& m = forward ? gMeshFwd : gMeshDef;
    Prog& t = forward ? gTerFwd : gTerDef;
    if (m.p && t.p) return true;
    if (gProgFailed) return false;
    if ((!m.p && !link(m, kMeshVs, forward ? kMeshFsFwd : kMeshFsDef)) || (!t.p && !link(t, kTerVs, forward ? kTerFsFwd : kTerFsDef))) {
        gProgFailed = true;
        return false;
    }
    return true;
}

// ---- upload ------------------------------------------------------------------------------------
inline void uploadTex2D(GLuint t, const bmap::Tex& x) {
    glBindTexture(GL_TEXTURE_2D, t);
    for (uint32_t l = 0; l < x.levels; ++l) {
        uint32_t lw = x.w >> l, lh = x.h >> l;
        glCompressedTexImage2D(GL_TEXTURE_2D, (GLint)l, (GLenum)x.format, lw ? lw : 1, lh ? lh : 1, 0, (GLsizei)x.size[l], x.data[l]);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)x.levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

// The terrain materials' diffuse (or detail) textures as one array, when they share a size and
// format (tools/beam_level.py writes them so); layer i is material i's (missing ones stay empty).
inline GLuint uploadArray(const bmap::Map& m, bool detail) {
    const bmap::Terrain& t = m.ter;
    int n = (int)(t.nMat < (uint32_t)kTerMats ? t.nMat : (uint32_t)kTerMats);
    const bmap::Tex* ref = nullptr;
    for (int i = 0; i < n; ++i) {
        int ti = detail ? t.mat[i].detail : t.mat[i].diffuse;
        if (ti < 0) continue;
        const bmap::Tex& x = m.tex[ti];
        if (!ref) ref = &x;
        else if (x.w != ref->w || x.h != ref->h || x.format != ref->format || x.levels != ref->levels) return 0;
    }
    if (!ref || n <= 0) return 0;
    GLuint a = 0;
    glGenTextures(1, &a);
    glBindTexture(GL_TEXTURE_2D_ARRAY, a);
    for (uint32_t l = 0; l < ref->levels; ++l) {
        uint32_t lw = ref->w >> l, lh = ref->h >> l;
        lw = lw ? lw : 1;
        lh = lh ? lh : 1;
        glCompressedTexImage3D(GL_TEXTURE_2D_ARRAY, (GLint)l, (GLenum)ref->format, lw, lh, n, 0, (GLsizei)(ref->size[l] * (uint32_t)n), nullptr);
        for (int i = 0; i < n; ++i) {
            int ti = detail ? t.mat[i].detail : t.mat[i].diffuse;
            if (ti >= 0)
                glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, (GLint)l, 0, 0, i, lw, lh, 1, (GLenum)ref->format, (GLsizei)m.tex[ti].size[l], m.tex[ti].data[l]);
        }
    }
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, (GLint)ref->levels - 1);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return a;
}

inline bool usedByTerrain(const bmap::Map& m, int ti) {
    for (uint32_t i = 0; i < m.ter.nMat && i < (uint32_t)kTerMats; ++i)
        if (m.ter.mat[i].diffuse == ti || m.ter.mat[i].detail == ti) return true;
    return false;
}

// The terrain's chunk: (kChunk + 1)^2 vertices, then a skirt vertex under each edge vertex; per
// level L its squares every 2^L vertices (split along the same diagonals as bmap::height at L 0)
// and its skirts.
inline bool uploadTerrain(Gpu& g, const bmap::Map& m) {
    const bmap::Terrain& t = m.ter;
    const int C = kChunk, V = C + 1;
    const int nv = V * V + 4 * V;
    int16_t* verts = (int16_t*)malloc(sizeof(int16_t) * 4 * (size_t)nv);
    int maxIdx = 0;
    for (int L = 0; L < kLods; ++L) { int q = C >> L; maxIdx += q * q * 6 + 4 * q * 6; }
    uint16_t* idx = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)maxIdx);
    if (!verts || !idx) { free(verts); free(idx); return false; }
    int k = 0;
    for (int z = 0; z < V; ++z)
        for (int x = 0; x < V; ++x) { verts[k * 4] = (int16_t)x; verts[k * 4 + 1] = (int16_t)z; verts[k * 4 + 2] = 0; verts[k * 4 + 3] = 0; ++k; }
    // skirts: edge z = 0, z = C, x = 0, x = C
    const int sk = V * V;
    for (int e = 0; e < 4; ++e)
        for (int i = 0; i < V; ++i) {
            int x = e == 0 || e == 1 ? i : (e == 2 ? 0 : C), z = e == 0 ? 0 : (e == 1 ? C : i);
            int at = sk + e * V + i;
            verts[at * 4] = (int16_t)x; verts[at * 4 + 1] = (int16_t)z; verts[at * 4 + 2] = 1; verts[at * 4 + 3] = 0;
        }
    int n = 0;
    for (int L = 0; L < kLods; ++L) {
        const int s = 1 << L;
        g.tFirst[L] = n;
        for (int z = 0; z < C; z += s)
            for (int x = 0; x < C; x += s) {
                uint16_t v00 = (uint16_t)(z * V + x), v10 = (uint16_t)(z * V + x + s), v01 = (uint16_t)((z + s) * V + x), v11 = (uint16_t)((z + s) * V + x + s);
                if ((((x + z) / s) & 1) == 0) {  // bmap::diag at level 0 (chunk origins are even)
                    idx[n++] = v00; idx[n++] = v01; idx[n++] = v11;
                    idx[n++] = v00; idx[n++] = v11; idx[n++] = v10;
                } else {
                    idx[n++] = v00; idx[n++] = v01; idx[n++] = v10;
                    idx[n++] = v10; idx[n++] = v01; idx[n++] = v11;
                }
            }
        for (int e = 0; e < 4; ++e)
            for (int i = 0; i < C; i += s) {
                int x0 = e == 0 || e == 1 ? i : (e == 2 ? 0 : C), z0 = e == 0 ? 0 : (e == 1 ? C : i);
                int x1 = e == 0 || e == 1 ? i + s : x0, z1 = e == 0 || e == 1 ? z0 : i + s;
                uint16_t a = (uint16_t)(z0 * V + x0), b = (uint16_t)(z1 * V + x1);
                uint16_t sa = (uint16_t)(sk + e * V + i), sb2 = (uint16_t)(sk + e * V + i + s);
                idx[n++] = a; idx[n++] = sa; idx[n++] = b;
                idx[n++] = b; idx[n++] = sa; idx[n++] = sb2;
            }
        g.tCount[L] = n - g.tFirst[L];
    }
    glGenVertexArrays(1, &g.tVao);
    glGenBuffers(1, &g.tVbo);
    glGenBuffers(1, &g.tIbo);
    glBindVertexArray(g.tVao);
    glBindBuffer(GL_ARRAY_BUFFER, g.tVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(int16_t) * 4 * nv), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.tIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(sizeof(uint16_t) * n), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribIPointer(0, 4, GL_SHORT, 8, (const void*)0);
    glBindVertexArray(0);
    free(verts);
    free(idx);
    // heights and materials as textures
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glGenTextures(1, &g.tHeight);
    glBindTexture(GL_TEXTURE_2D, g.tHeight);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, (GLsizei)t.n, (GLsizei)t.n, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, t.h);
    glGenTextures(1, &g.tLayer);
    glBindTexture(GL_TEXTURE_2D, g.tLayer);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, (GLsizei)t.n, (GLsizei)t.n, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, t.layer);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    const GLuint ints[2] = {g.tHeight, g.tLayer};
    for (GLuint tx : ints) {
        glBindTexture(GL_TEXTURE_2D, tx);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    g.tDiff = uploadArray(m, false);
    g.tDet = uploadArray(m, true);
    g.arrays = g.tDiff != 0;
    if (!g.tDet) g.tDet = g.tDiff;  // detail strength 0 below then: never read
    // per chunk: its lowest and highest point (culling, level choice)
    g.chunks = (int)((t.n - 1 + C - 1) / C);
    g.chunkY = (float*)malloc(sizeof(float) * 2 * (size_t)g.chunks * g.chunks);
    if (!g.chunkY) return false;
    g.holes = false;
    for (int cz = 0; cz < g.chunks; ++cz)
        for (int cx = 0; cx < g.chunks; ++cx) {
            uint16_t lo = 65535, hi = 0;
            for (uint32_t z = (uint32_t)cz * C; z <= (uint32_t)(cz + 1) * C && z < t.n; ++z)
                for (uint32_t x = (uint32_t)cx * C; x <= (uint32_t)(cx + 1) * C && x < t.n; ++x) {
                    uint16_t h = t.h[(size_t)z * t.n + x];
                    lo = h < lo ? h : lo;
                    hi = h > hi ? h : hi;
                    g.holes = g.holes || t.layer[(size_t)z * t.n + x] == bmap::kHole;
                }
            g.chunkY[2 * (cz * g.chunks + cx)] = t.hmin + lo * t.hscale;
            g.chunkY[2 * (cz * g.chunks + cx) + 1] = t.hmin + hi * t.hscale;
        }
    for (int i = 0; i < kTerMats; ++i) {
        float* a = g.matA + 4 * i;
        float* c = g.matC + 4 * i;
        a[0] = a[1] = a[2] = a[3] = 0;
        c[0] = c[1] = c[2] = 0.5f;
        c[3] = 0;
        if ((uint32_t)i >= t.nMat) continue;
        const bmap::TerMat& tm = t.mat[i];
        a[0] = 1.0f / fmaxf(tm.diffuseSize, 0.05f);
        a[1] = 1.0f / fmaxf(tm.detailSize, 0.05f);
        a[2] = tm.detail >= 0 && g.tDet != g.tDiff ? tm.detailStrength : 0.0f;
        a[3] = 1.0f / fmaxf(tm.detailDistance, 1.0f);
        c[0] = tm.avg[0]; c[1] = tm.avg[1]; c[2] = tm.avg[2];
        c[3] = tm.diffuse >= 0 ? 1.0f : 0.0f;
    }
    return true;
}

inline void release(Gpu& g);

const float kWideCell = 256;  // m: an instance wider than this is tested on its own (a backdrop, a long road)

// The instances by the x/z cell of their box's centre (cells of 64 m or more, at most 256 a side).
inline bool buildCells(Gpu& g, const bmap::Map& m) {
    const int n = (int)m.nInst;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    int nWide = 0;
    auto wide = [](const bmap::Inst& in) { return in.hi[0] - in.lo[0] > kWideCell || in.hi[2] - in.lo[2] > kWideCell; };
    for (int i = 0; i < n; ++i) {
        const bmap::Inst& in = m.inst[i];
        if (wide(in)) { ++nWide; continue; }
        float cx = 0.5f * (in.lo[0] + in.hi[0]), cz = 0.5f * (in.lo[2] + in.hi[2]);
        lo[0] = fminf(lo[0], cx); lo[1] = fminf(lo[1], cz);
        hi[0] = fmaxf(hi[0], cx); hi[1] = fmaxf(hi[1], cz);
    }
    if (lo[0] > hi[0]) lo[0] = lo[1] = hi[0] = hi[1] = 0;
    float cell = fmaxf(64.0f, fmaxf(hi[0] - lo[0], hi[1] - lo[1]) / 255.0f);
    g.cellSize = cell;
    g.cellOrg[0] = lo[0];
    g.cellOrg[1] = lo[1];
    g.cellN[0] = (int)((hi[0] - lo[0]) / cell) + 1;
    g.cellN[1] = (int)((hi[1] - lo[1]) / cell) + 1;
    const int cells = g.cellN[0] * g.cellN[1];
    g.cellStart = (int*)calloc((size_t)cells + 1, sizeof(int));
    g.cellList = (int*)malloc(sizeof(int) * ((size_t)n + 1));
    g.cellBox = (float*)malloc(sizeof(float) * 6 * (size_t)cells);
    g.wide = (int*)malloc(sizeof(int) * ((size_t)nWide + 1));
    int* at = (int*)malloc(sizeof(int) * ((size_t)cells + 1));
    if (!g.cellStart || !g.cellList || !g.cellBox || !g.wide || !at) { free(at); return false; }
    auto cellOf = [&](const bmap::Inst& in) {
        int x = (int)((0.5f * (in.lo[0] + in.hi[0]) - g.cellOrg[0]) / cell), z = (int)((0.5f * (in.lo[2] + in.hi[2]) - g.cellOrg[1]) / cell);
        x = x < 0 ? 0 : (x >= g.cellN[0] ? g.cellN[0] - 1 : x);
        z = z < 0 ? 0 : (z >= g.cellN[1] ? g.cellN[1] - 1 : z);
        return x + g.cellN[0] * z;
    };
    for (int c = 0; c < cells; ++c) {
        float* b = g.cellBox + 6 * c;
        b[0] = b[1] = b[2] = 1e30f;
        b[3] = b[4] = b[5] = -1e30f;
    }
    for (int i = 0; i < n; ++i)
        if (!wide(m.inst[i])) ++g.cellStart[cellOf(m.inst[i]) + 1];
    for (int c = 0; c < cells; ++c) g.cellStart[c + 1] += g.cellStart[c];
    memcpy(at, g.cellStart, sizeof(int) * (size_t)cells);
    g.nWide = 0;
    for (int i = 0; i < n; ++i) {
        const bmap::Inst& in = m.inst[i];
        if (wide(in)) { g.wide[g.nWide++] = i; continue; }
        int c = cellOf(in);
        g.cellList[at[c]++] = i;
        float* b = g.cellBox + 6 * c;
        for (int k = 0; k < 3; ++k) {
            b[k] = fminf(b[k], in.lo[k]);
            b[3 + k] = fmaxf(b[3 + k], in.hi[k]);
        }
    }
    free(at);
    return true;
}

inline bool upload(Gpu& g, const bmap::Map& m) {
    double t0 = clock() / (double)CLOCKS_PER_SEC;
    g.map = &m;
    size_t verts = 0, idx = 0;
    for (uint32_t i = 0; i < m.nMesh; ++i) { verts += m.mesh[i].nVert; idx += m.mesh[i].nIdx; }
    g.idxBase = (uint32_t*)calloc(m.nMesh + 1, 4);
    g.tex = (GLuint*)calloc(m.nTex + 1, sizeof(GLuint));
    g.rows = (float*)malloc(sizeof(float) * 12 * (m.nInst + 1));
    g.key = (int*)malloc(sizeof(int) * (m.nInst + 1));
    g.order = (int*)malloc(sizeof(int) * (m.nInst + 1));
    g.count = (int*)calloc(2 * (size_t)m.nMesh + 1, sizeof(int));
    g.first = (int*)calloc(2 * (size_t)m.nMesh + 1, sizeof(int));
    g.mirrored = (bool*)calloc(m.nInst + 1, 1);
    if (!g.idxBase || !g.tex || !g.rows || !g.key || !g.order || !g.count || !g.first || !g.mirrored) return false;
    if (!buildCells(g, m)) return false;
    for (uint32_t i = 0; i < m.nInst; ++i) {
        const float* a = m.inst[i].m;  // rows [A | t]
        float det = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]);
        g.mirrored[i] = det < 0;
    }
    glGenVertexArrays(1, &g.vao);
    glGenBuffers(1, &g.vbo);
    glGenBuffers(1, &g.ibo);
    glGenBuffers(1, &g.inst);
    glGenBuffers(1, &g.shInst);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(verts * sizeof(bmap::Vert) + 4), nullptr, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(idx * 4 + 4), nullptr, GL_STATIC_DRAW);
    uint32_t* tmp = nullptr;
    size_t tmpCap = 0, vAt = 0, iAt = 0;
    for (uint32_t i = 0; i < m.nMesh; ++i) {
        const bmap::Mesh& e = m.mesh[i];
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(vAt * sizeof(bmap::Vert)), (GLsizeiptr)(e.nVert * sizeof(bmap::Vert)), e.v);
        if (e.nIdx > tmpCap) {
            free(tmp);
            tmpCap = e.nIdx;
            tmp = (uint32_t*)malloc(tmpCap * 4);
            if (!tmp) { glBindVertexArray(0); return false; }
        }
        for (uint32_t k = 0; k < e.nIdx; ++k) tmp[k] = e.idx[k] + (uint32_t)vAt;
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr)(iAt * 4), (GLsizeiptr)(e.nIdx * 4), tmp);
        g.idxBase[i] = (uint32_t)iAt;
        vAt += e.nVert;
        iAt += e.nIdx;
    }
    free(tmp);
    const GLsizei st = (GLsizei)sizeof(bmap::Vert);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (const void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_SHORT, GL_TRUE, st, (const void*)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, st, (const void*)20);
    glBindBuffer(GL_ARRAY_BUFFER, g.inst);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 12 * (m.nInst + 1)), nullptr, GL_STREAM_DRAW);
    for (int r = 0; r < 3; ++r) {
        glEnableVertexAttribArray(3 + r);
        glVertexAttribPointer(3 + r, 4, GL_FLOAT, GL_FALSE, 48, (const void*)(uintptr_t)(16 * r));
        glVertexAttribDivisor(3 + r, 1);
    }
    glBindVertexArray(0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (uint32_t i = 0; i < m.nTex; ++i) {
        if (m.ter.n && usedByTerrain(m, (int)i)) continue;
        glGenTextures(1, &g.tex[i]);
        uploadTex2D(g.tex[i], m.tex[i]);
    }
    if (m.ter.n && !uploadTerrain(g, m)) return false;
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOG("BeamNG map: GL error 0x%x uploading it", err);
        return false;
    }
    gStats.uploadMs = (float)((clock() / (double)CLOCKS_PER_SEC - t0) * 1000.0);
    LOG("BeamNG map on the GPU: %zu vertices, %zu triangles, %u textures, terrain %u x %u (%s) in %.0f ms CPU", verts, idx / 3, m.nTex, m.ter.n, m.ter.n,
        g.arrays ? "textured" : "average colours", gStats.uploadMs);
    return true;
}

// Every GL object, deleted on the GL thread (the next frame after the map went).
inline void release(Gpu& g) {
    if (g.vao) glDeleteVertexArrays(1, &g.vao);
    if (g.tVao) glDeleteVertexArrays(1, &g.tVao);
    GLuint bufs[6] = {g.vbo, g.ibo, g.inst, g.tVbo, g.tIbo, g.shInst};
    glDeleteBuffers(6, bufs);
    if (g.tex && g.map) glDeleteTextures((GLsizei)g.map->nTex, g.tex);
    GLuint tx[4] = {g.tHeight, g.tLayer, g.tDiff, g.tDet != g.tDiff ? g.tDet : 0};
    glDeleteTextures(4, tx);
    free(g.idxBase); free(g.tex); free(g.rows); free(g.key); free(g.order); free(g.count); free(g.first); free(g.mirrored); free(g.chunkY);
    free(g.cellStart); free(g.cellList); free(g.cellBox); free(g.wide);
    g = Gpu();
}

// ---- a frame -----------------------------------------------------------------------------------
// The eye: the point the clip planes x = 0, y = 0 and w = 0 of vp (column-major) all pass through.
inline bool eyeOf(const float* vp, float* e) {
    const int rows[3] = {0, 1, 3};
    float a[3][4];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) a[i][j] = vp[j * 4 + rows[i]];
    float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (fabsf(det) < 1e-12f) return false;
    float b[3] = {-a[0][3], -a[1][3], -a[2][3]};
    for (int k = 0; k < 3; ++k) {
        float c[3][3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) c[i][j] = j == k ? b[i] : a[i][j];
        e[k] = (c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0])) / det;
    }
    return true;
}
struct Frustum { float p[6][4]; };
inline void frustumOf(const float* vp, Frustum& f) {
    for (int i = 0; i < 6; ++i) {
        int r = i / 2;
        float s = (i & 1) ? -1.0f : 1.0f;
        for (int j = 0; j < 4; ++j) f.p[i][j] = vp[j * 4 + 3] + s * vp[j * 4 + r];
    }
}
inline bool boxIn(const Frustum& f, const float* lo, const float* hi) {
    for (int i = 0; i < 6; ++i) {
        const float* p = f.p[i];
        float x = p[0] > 0 ? hi[0] : lo[0], y = p[1] > 0 ? hi[1] : lo[1], z = p[2] > 0 ? hi[2] : lo[2];
        if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0) return false;
    }
    return true;
}
inline float boxDist(const float* e, const float* lo, const float* hi) {
    float d2 = 0;
    for (int k = 0; k < 3; ++k) {
        float v = e[k] < lo[k] ? lo[k] - e[k] : (e[k] > hi[k] ? e[k] - hi[k] : 0.0f);
        d2 += v * v;
    }
    return sqrtf(d2);
}

// The detail level BeamNG draws for shape s at `pixels` (its radius on screen, Torque's
// TSShapeInstance::setDetailFromDistance): the largest size not above it; below them all the
// smallest, unless that one is a nulldetail. kNoMesh: nothing.
inline uint32_t lodFor(const bmap::Shape& s, float pixels) {
    for (uint32_t k = 0; k < s.nLod; ++k)
        if (s.lod[k].size <= pixels) return s.lod[k].mesh;
    return s.lod[s.nLod - 1].mesh;
}

inline void setLight(const Prog& pr, const float* light) {
    glUniform3fv(pr.ambient, 1, light);
    glUniform3fv(pr.lightColor, 1, light + 3);
    glUniform3fv(pr.lightDir, 1, light + 6);
    glUniform1f(pr.exposure, light[9]);
    glUniform1f(pr.invGamma, light[10]);
    glUniform1f(pr.lumaScale, light[11]);
}
inline void setMatrices(const Prog& pr, const float* vp, const float* stable, const float* old, unsigned frame) {
    glUniformMatrix4fv(pr.vp, 1, GL_FALSE, vp);
    glUniformMatrix4fv(pr.stableVp, 1, GL_FALSE, stable);
    glUniformMatrix4fv(pr.oldStableVp, 1, GL_FALSE, old);
    glUniform1i(pr.frame, (GLint)(frame & 0x7fffffff));
}
// v95: the rain on the map (weather.h): wet ground and puddles, the cover map on unit 6 (rain_gl.h)
inline void setWet(const Prog& pr, const float* eye) {
    if (pr.wet < 0) return;
    const wx::State& s = wx::g;
    const bool cover = s.coverOn && s.coverTex && glIsTexture(s.coverTex);
    glUniform4f(pr.wet, s.wet, s.puddles, (float)s.time, s.rain);
    glUniform4f(pr.coverXf, s.cover[0], s.cover[1], s.cover[2], s.cover[3]);
    glUniform2f(pr.coverZ, s.coverRange, cover ? 1.0f : 0.0f);
    glUniform1i(pr.cover, 6);
    glUniform3fv(pr.eye, 1, eye);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, cover ? s.coverTex : 0);
    glActiveTexture(GL_TEXTURE0);
}

// The detail level a terrain chunk d metres from the eye is drawn at: every 2^L-th height, halving its
// detail at lod0 x 2, x 4, ... metres. The view and the shadow maps both draw this one: a coarser
// level in the shadow maps (v85, v86) lay above the ground in every dip and rut, and the ground there
// shadowed itself (v87: dark streaks and blobs on open ground with nothing above them).
inline int terLevel(float d, float lod0) {
    int L = 0;
    while (L < kLods - 1 && d > lod0 * (float)(2 << L)) ++L;
    return L;
}

inline void drawTerrain(Gpu& g, const bmap::Map& m, const Prog& pr, const Frustum& fr, const float* eye) {
    const bmap::Terrain& t = m.ter;
    glUseProgram(pr.p);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, g.tHeight);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, g.tLayer);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D_ARRAY, g.tDiff);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D_ARRAY, g.tDet);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(pr.height, 2);
    glUniform1i(pr.layer, 3);
    glUniform1i(pr.diff, 4);
    glUniform1i(pr.det, 5);
    glUniform1i(pr.arrays, g.arrays ? 1 : 0);
    glUniform1i(pr.holes, g.holes ? 1 : 0);
    glUniform4f(pr.ter, t.org[0], t.org[2], t.sq, (float)t.n);
    glUniform2f(pr.h, t.hmin, t.hscale);
    glUniform4fv(pr.matA, kTerMats, g.matA);
    glUniform4fv(pr.matC, kTerMats, g.matC);
    glUniform3fv(pr.eye, 1, eye);
    glDisable(GL_CULL_FACE);  // skirts face either way
    glBindVertexArray(g.tVao);
    const float span = kChunk * t.sq;
    const float lod0 = 48.0f * gView.detail;
    for (int cz = 0; cz < g.chunks; ++cz)
        for (int cx = 0; cx < g.chunks; ++cx) {
            const float* y = g.chunkY + 2 * (cz * g.chunks + cx);
            float lo[3] = {t.org[0] + cx * span, y[0] - 50.0f, t.org[2] + cz * span}, hi[3] = {lo[0] + span, y[1], lo[2] + span};
            if (!boxIn(fr, lo, hi)) continue;
            if (wx::g.drawCap > 0 && boxDist(eye, lo, hi) > wx::g.drawCap) continue;  // v95: hidden in the fog
            const int L = terLevel(boxDist(eye, lo, hi), lod0);
            glUniform2i(pr.chunk, cx * kChunk, cz * kChunk);
            glUniform1f(pr.skirt, (float)(1 << L) * t.sq + 0.5f);
            glDrawElements(GL_TRIANGLES, g.tCount[L], GL_UNSIGNED_SHORT, (const void*)(uintptr_t)(g.tFirst[L] * 2));
            ++gStats.chunks;
            ++gStats.draws;
            gStats.terTris += g.tCount[L] / 3;
        }
}

// Visible instances into buckets by (mesh, mirrored); their rows uploaded in bucket order. Whole
// cells off screen or past the draw distance are skipped before their instances are looked at.
// minRadius (shadow maps): instances smaller than this cast nothing the cascade can show.
inline int gather(Gpu& g, const bmap::Map& m, const Frustum& fr, const float* eye, float pixelScale, float minRadius = 0.0f) {
    const int nb = 2 * (int)m.nMesh;
    memset(g.count, 0, sizeof(int) * (size_t)nb);
    int n = 0;
    const float far2 = wx::g.drawCap > 0 ? fminf(gView.drawDist, wx::g.drawCap) : gView.drawDist;  // v95: nothing past the fog that hides it
    auto one = [&](uint32_t i) {
        const bmap::Inst& in = m.inst[i];
        if (!boxIn(fr, in.lo, in.hi)) return;
        if (boxDist(eye, in.lo, in.hi) > far2) return;
        const bmap::Shape& s = m.shape[in.shape];
        const float* a = in.m;
        float sc = fmaxf(fmaxf(a[0] * a[0] + a[4] * a[4] + a[8] * a[8], a[1] * a[1] + a[5] * a[5] + a[9] * a[9]), a[2] * a[2] + a[6] * a[6] + a[10] * a[10]);
        if (s.r * s.r * sc < minRadius * minRadius) return;
        float dx = a[3] - eye[0], dy = a[7] - eye[1], dz = a[11] - eye[2];
        float dist = fmaxf(sqrtf(dx * dx + dy * dy + dz * dz), 0.01f);
        uint32_t mi = lodFor(s, s.r * sqrtf(sc) / dist * pixelScale);
        if (mi == bmap::kNoMesh) return;
        g.key[i] = (int)mi * 2 + (g.mirrored[i] ? 1 : 0);
        ++g.count[g.key[i]];
        g.order[n++] = (int)i;
    };
    for (int k = 0; k < g.nWide; ++k) one((uint32_t)g.wide[k]);
    const int cells = g.cellN[0] * g.cellN[1];
    for (int c = 0; c < cells; ++c) {
        if (g.cellStart[c] == g.cellStart[c + 1]) continue;
        const float* b = g.cellBox + 6 * c;
        if (!boxIn(fr, b, b + 3) || boxDist(eye, b, b + 3) > far2) continue;
        for (int k = g.cellStart[c]; k < g.cellStart[c + 1]; ++k) one((uint32_t)g.cellList[k]);
    }
    int at = 0;
    for (int b = 0; b < nb; ++b) { g.first[b] = at; at += g.count[b]; }
    for (int b = 0; b < nb; ++b) g.count[b] = 0;
    for (int v = 0; v < n; ++v) {
        int i = g.order[v], b = g.key[i];
        int slot = g.first[b] + g.count[b]++;
        memcpy(g.rows + 12 * (size_t)slot, m.inst[i].m, 48);
    }
    return n;
}

// The G-buffer material a map material is drawn with. Maps converted before v85 gave every material
// but glass and water one constant, PLAIN (0.02, 0.2): with the engine's Fresnel (its reflection
// pass) the sky's reflection replaced up to 28% of a surface's colour at a glance, the grey, mirror-
// like ground. Those draw matte; maps converted since carry each BeamNG material's own roughness.
const float kPlain[4] = {0.02f, 0.2f, 0.0f, 0.0f}, kMatte[4] = {0.0f, 0.04f, 0.0f, 0.0f};
inline const float* surfaceOf(const float* base) { return memcmp(base, kPlain, sizeof kPlain) == 0 ? kMatte : base; }

// The buckets' submeshes: glass or not (pass), each with its material.
inline void drawMeshes(Gpu& g, const bmap::Map& m, const Prog& pr, bool glassPass) {
    glUseProgram(pr.p);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.inst);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(pr.tex, 0);
    const int nb = 2 * (int)m.nMesh;
    for (int b = 0; b < nb; ++b) {
        if (!g.count[b]) continue;
        const bmap::Mesh& e = m.mesh[b / 2];
        for (int r = 0; r < 3; ++r) glVertexAttribPointer(3 + r, 4, GL_FLOAT, GL_FALSE, 48, (const void*)(uintptr_t)(48 * (size_t)g.first[b] + 16 * r));
        glFrontFace((b & 1) ? GL_CW : GL_CCW);
        for (uint32_t k = 0; k < e.nSub; ++k) {
            const bmap::Sub& su = e.sub[k];
            const bmap::Mat& mt = m.mat[su.mat];
            if (((mt.flags & bmap::F_GLASS) != 0) != glassPass) continue;
            if (mt.flags & bmap::F_TWO_SIDED) glDisable(GL_CULL_FACE);
            else glEnable(GL_CULL_FACE);
            if (mt.flags & bmap::F_DECAL) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-1.0f, -4.0f); }
            else glDisable(GL_POLYGON_OFFSET_FILL);
            glBindTexture(GL_TEXTURE_2D, mt.tex >= 0 ? g.tex[mt.tex] : 0);
            glUniform1i(pr.hasTex, mt.tex >= 0 && g.tex[mt.tex] ? 1 : 0);
            glUniform1i(pr.flags, (GLint)mt.flags);
            glUniform4fv(pr.colour, 1, mt.colour);
            glUniform4fv(pr.base, 1, surfaceOf(mt.base));
            glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)su.count, GL_UNSIGNED_INT, (const void*)(uintptr_t)((g.idxBase[b / 2] + su.first) * 4), g.count[b]);
            ++gStats.draws;
            gStats.tris += (int)(su.count / 3) * g.count[b];
        }
    }
    glFrontFace(GL_CCW);
    glDisable(GL_POLYGON_OFFSET_FILL);
}

// One frame of the map: vp the matrix drawn with (jittered in the deferred pass), stable and old
// its unjittered one now and last frame (culling, detail and motion), light the mesh renderer's
// (forward). The GL state is put back as it was.
inline void draw(const bmap::Map& m, unsigned gen, bool forward, const float* vp, const float* stable, const float* old, const float* light, unsigned frame) {
    Gpu& g = gGpu;
    gStats = Stats{0, 0, 0, 0, 0, gStats.uploadMs};
    if (g.gen != gen && (g.ready || g.vao || g.failed)) release(g);  // another map: the old one's objects go first
    if (g.failed || !programs(forward)) return;
    sbgl::Saved saved;
    saved.save();
    GLint extraTex[5][2];  // units 2-6 (6: the rain's cover map, v95)
    for (int u = 2; u < 7; ++u) {
        glActiveTexture(GL_TEXTURE0 + u);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &extraTex[u - 2][0]);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &extraTex[u - 2][1]);
    }
    GLint unpackAlign = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    for (int u = 0; u < 7; ++u) glBindSampler(u, 0);
    if (!g.ready) {
        if (g.ready || g.vao) release(g);
        glBindVertexArray(0);
        g.ready = upload(g, m);
        g.gen = gen;
        if (!g.ready) {
            release(g);
            g.failed = true;
            g.gen = gen;
            LOG("BeamNG map: not drawn (upload failed)");
        }
    }
    if (g.ready) {
        float eye[3];
        if (!eyeOf(stable, eye)) eye[0] = eye[1] = eye[2] = 0;
        Frustum fr;
        frustumOf(stable, fr);
        GLint viewport[4] = {0, 0, 1, 1};
        glGetIntegerv(GL_VIEWPORT, viewport);
        float H = (float)(viewport[3] > 0 ? viewport[3] : 1);
        float f = sqrtf(stable[1] * stable[1] + stable[5] * stable[5] + stable[9] * stable[9]);  // 1 / tan(fov y / 2)
        float pixelScale = f * H * 0.5f * (H / 300.0f) * gView.detail;
        g.pixelScale = pixelScale;
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CCW);
        const Prog& tp = forward ? gTerFwd : gTerDef;
        const Prog& mp = forward ? gMeshFwd : gMeshDef;
        if (m.ter.n && gView.terrain) {
            glUseProgram(tp.p);
            setMatrices(tp, vp, stable, old, frame);
            if (!forward) setWet(tp, eye);
            if (forward && light) setLight(tp, light);
            drawTerrain(g, m, tp, fr, eye);
        }
        if (gView.meshes && m.nInst) {
            int n = gather(g, m, fr, eye, pixelScale);
            gStats.inst = n;
            if (n) {
                glBindBuffer(GL_ARRAY_BUFFER, g.inst);
                // v91: a buffer of the n rows drawn, as the shadow pass makes its own (v90 orphaned one for every
                // instance of the map each frame: 34.8 MB on Pepper Valley to send about 7,400 rows)
                glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 12 * (size_t)n), g.rows, GL_STREAM_DRAW);
                glUseProgram(mp.p);
                setMatrices(mp, vp, stable, old, frame);
                if (!forward) setWet(mp, eye);
                if (forward && light) setLight(mp, light);
                drawMeshes(g, m, mp, false);
                // glass: blended over the forward target, or dithered into the G-buffer's albedo and
                // material only (the cars' way: the engine's TAA blends it with what is behind)
                const int nGb = saved.nDraw < 5 ? saved.nDraw : 5;
                if (forward) {
                    glEnable(GL_BLEND);
                    glBlendEquation(GL_FUNC_ADD);
                    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                } else {
                    const GLenum surface[5] = {(GLenum)saved.draw[0], GL_NONE, nGb > 2 ? (GLenum)saved.draw[2] : GL_NONE, GL_NONE, GL_NONE};
                    glDrawBuffers(nGb, surface);
                }
                glDepthMask(GL_FALSE);
                drawMeshes(g, m, mp, true);
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
                if (!forward) {
                    GLenum bufs[8];
                    for (int i = 0; i < saved.nDraw; ++i) bufs[i] = (GLenum)saved.draw[i];
                    glDrawBuffers(saved.nDraw, bufs);
                }
            }
        }
        glBindVertexArray(0);
    }
    for (int u = 2; u < 7; ++u) {
        glActiveTexture(GL_TEXTURE0 + u);
        glBindTexture(GL_TEXTURE_2D, (GLuint)extraTex[u - 2][0]);
        glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)extraTex[u - 2][1]);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
    saved.restore();
}

// ---- shadow maps (shadowmap_gl.h): the map's casters, depth only --------------------------------
const char* kMeshDepthVs = R"(#version 300 es
precision highp float;
layout(location=0) in vec3 aPos;
layout(location=2) in vec2 aUv;
layout(location=3) in vec4 aR0;
layout(location=4) in vec4 aR1;
layout(location=5) in vec4 aR2;
uniform mat4 uVp;
out vec2 vUv;
void main() {
    vec4 l = vec4(aPos, 1.0);
    vUv = aUv;
    gl_Position = uVp * vec4(dot(aR0, l), dot(aR1, l), dot(aR2, l), 1.0);
}
)";
const char* kMeshDepthFs = BM_HEAD R"(in vec2 vUv;
uniform sampler2D uTex;
uniform int uFlags;
void main() {
    if ((uFlags & 2) != 0 && texture(uTex, vUv).a < 0.5) discard;
}
)";
const char* kTerDepthVs = R"(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in ivec4 aCell;
uniform ivec2 uChunk;
uniform float uSkirt;
uniform highp usampler2D uHeight;
uniform vec4 uTer;
uniform vec2 uH;
uniform mat4 uVp;
void main() {
    ivec2 g = min(uChunk + aCell.xy, ivec2(int(uTer.w) - 1));
    float h = uH.x + float(texelFetch(uHeight, g, 0).r) * uH.y - (aCell.z != 0 ? uSkirt : 0.0);
    gl_Position = uVp * vec4(uTer.x + float(g.x) * uTer.z, h, uTer.y + float(g.y) * uTer.z, 1.0);
}
)";
const char* kTerDepthFs = BM_HEAD "void main() {}\n";
Prog gMeshDepth, gTerDepth;
bool gDepthFailed;
struct ShadowStats { int inst, draws, chunks; };
ShadowStats gShadowStats;

inline bool depthPrograms() {
    if (gMeshDepth.p && gTerDepth.p) return true;
    if (gDepthFailed) return false;
    if (!link(gMeshDepth, kMeshDepthVs, kMeshDepthFs) || !link(gTerDepth, kTerDepthVs, kTerDepthFs)) {
        if (gMeshDepth.p) glDeleteProgram(gMeshDepth.p);
        if (gTerDepth.p) glDeleteProgram(gTerDepth.p);
        gMeshDepth = Prog();
        gTerDepth = Prog();
        gDepthFailed = true;
        LOG("BeamNG map: no shadow-map programs, the map casts no shadow maps");
        return false;
    }
    return true;
}

// The map's casters into one shadow-map cascade (its depth target bound and cleared, the state set
// by shadowmap_gl.h): the terrain chunks and the instances in the cascade's box, the terrain at the
// detail the camera sees it at (terLevel), the instances a level coarser; decals, glass and water cast
// nothing, cutouts (leaves, fences) by their texture's alpha. eye and pixelScale are the camera's
// (draw()); minRadius: instances smaller than about a texel of the cascade are left out (v86: the far
// cascade's rocks). what: 1 the terrain, 2 the instances (the harness's "shadowmaps casters").
inline void drawShadow(const bmap::Map& m, const float* lightVp, const float* eye, float minRadius = 0.0f, int what = 3) {
    Gpu& g = gGpu;
    if (!g.ready || !depthPrograms()) return;
    Frustum fr;
    frustumOf(lightVp, fr);
    glDisable(GL_CULL_FACE);  // open meshes (cards, roofs seen from below) block the sun from either side
    if (m.ter.n && gView.terrain && (what & 1)) {
        const bmap::Terrain& t = m.ter;
        glUseProgram(gTerDepth.p);
        glUniformMatrix4fv(gTerDepth.vp, 1, GL_FALSE, lightVp);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, g.tHeight);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(gTerDepth.height, 2);
        glUniform4f(gTerDepth.ter, t.org[0], t.org[2], t.sq, (float)t.n);
        glUniform2f(gTerDepth.h, t.hmin, t.hscale);
        glBindVertexArray(g.tVao);
        const float span = kChunk * t.sq;
        const float lod0 = 48.0f * gView.detail;
        for (int cz = 0; cz < g.chunks; ++cz)
            for (int cx = 0; cx < g.chunks; ++cx) {
                const float* y = g.chunkY + 2 * (cz * g.chunks + cx);
                float lo[3] = {t.org[0] + cx * span, y[0] - 50.0f, t.org[2] + cz * span}, hi[3] = {lo[0] + span, y[1], lo[2] + span};
                if (!boxIn(fr, lo, hi)) continue;
                const int L = terLevel(boxDist(eye, lo, hi), lod0);
                glUniform2i(gTerDepth.chunk, cx * kChunk, cz * kChunk);
                glUniform1f(gTerDepth.skirt, (float)(1 << L) * t.sq + 0.5f);
                glDrawElements(GL_TRIANGLES, g.tCount[L], GL_UNSIGNED_SHORT, (const void*)(uintptr_t)(g.tFirst[L] * 2));
                ++gShadowStats.chunks;
                ++gShadowStats.draws;
            }
    }
    if (!gView.meshes || !m.nInst || g.pixelScale <= 0 || !(what & 2)) return;
    const int n = gather(g, m, fr, eye, g.pixelScale * 0.5f, minRadius);
    gShadowStats.inst += n;
    if (!n) return;
    glBindBuffer(GL_ARRAY_BUFFER, g.shInst);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 12 * (size_t)n), g.rows, GL_STREAM_DRAW);
    glUseProgram(gMeshDepth.p);
    glUniformMatrix4fv(gMeshDepth.vp, 1, GL_FALSE, lightVp);
    glUniform1i(gMeshDepth.tex, 0);
    glBindVertexArray(g.vao);
    glActiveTexture(GL_TEXTURE0);
    const int nb = 2 * (int)m.nMesh;
    for (int b = 0; b < nb; ++b) {
        if (!g.count[b]) continue;
        const bmap::Mesh& e = m.mesh[b / 2];
        bool set = false;
        for (uint32_t k = 0; k < e.nSub; ++k) {
            const bmap::Sub& su = e.sub[k];
            const bmap::Mat& mt = m.mat[su.mat];
            if (mt.flags & (bmap::F_GLASS | bmap::F_DECAL | bmap::F_WATER)) continue;
            if (!set) {
                for (int r = 0; r < 3; ++r) glVertexAttribPointer(3 + r, 4, GL_FLOAT, GL_FALSE, 48, (const void*)(uintptr_t)(48 * (size_t)g.first[b] + 16 * r));
                set = true;
            }
            const bool cut = (mt.flags & bmap::F_CUTOUT) && mt.tex >= 0 && g.tex[mt.tex];
            if (cut) glBindTexture(GL_TEXTURE_2D, g.tex[mt.tex]);
            glUniform1i(gMeshDepth.flags, cut ? 2 : 0);
            glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)su.count, GL_UNSIGNED_INT, (const void*)(uintptr_t)((g.idxBase[b / 2] + su.first) * 4), g.count[b]);
            ++gShadowStats.draws;
        }
    }
    glBindVertexArray(0);
}

// The map went (or another came): its GL objects go with the next frame on the GL thread.
inline void forget() {
    if (gGpu.ready || gGpu.vao || gGpu.failed) {
        release(gGpu);
    }
}
// A new GL context (native/glgen.h): the map's upload and the programs were the old one's - forgotten, not
// deleted (the CPU side freed); the next frame of a map uploads it again.
inline void forgetGl() {
    Gpu& g = gGpu;
    free(g.idxBase); free(g.tex); free(g.rows); free(g.key); free(g.order); free(g.count); free(g.first); free(g.mirrored); free(g.chunkY);
    free(g.cellStart); free(g.cellList); free(g.cellBox); free(g.wide);
    g = Gpu();
    gMeshDef = gMeshFwd = gTerDef = gTerFwd = gMeshDepth = gTerDepth = Prog();
    gProgFailed = gDepthFailed = false;
    gNDeadBuf = gNDeadTex = 0;
}

}  // namespace bmgl
