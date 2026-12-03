// GLES renderer for the first-person weapon, muzzle flash and shot tracers.
// Draws into whatever framebuffer and viewport are current, restores every
// piece of GL state it touches, and works on GLES 2 (fixed light) or GLES 3
// (lit by the frame itself).
//
// Environment lighting (GLES 3): before drawing, the finished scene is blitted
// down to a 256x128 texture and mipmapped. Each weapon face samples that
// texture in the direction its normal points (a screen-space irradiance probe),
// the smallest mip gives the room's average light, and a reflection lookup adds
// a little specular. So the weapon is dark in a dark room, picks up window light
// from the side the window is on, and takes on the scene's colour.
//
// Include after <GLES2/gl2.h>, <GLES3/gl3.h>, weapon_view.h and a LOG(...) macro.
#pragma once
#include <stddef.h>

namespace {

// A shot in flight, drawn as a streak from the muzzle on screen to `end` in the world.
struct Tracer { float end[3]; float age, life; int kind; };  // kind 0 bullet, 1 rocket

// The engine camera, for projecting world points (tracer ends).
// focus: distance in focus (m); dof: blur strength, 0 = off (follows the game's DoF option).
struct WorldView { float eye[3], right[3], up[3], fwd[3]; float hfovDeg; bool valid; float focus, dof; };

// An object drawn in the world: placed bombs (blink 0..1) and rockets in flight.
const int kMaxProps = 32;  // bombs, rockets, and other players with their weapons
// kind is a 1-based model index: a weapon, kMissileModel or kPlayerModel.
const int kMissileModel = wv::COUNT + 1;
const int kPlayerModel = wv::COUNT + 2;  // other players in multiplayer
struct Prop { float pos[3]; float yaw, pitch; int kind; float blink; bool visible, centred; };

const int kEnvW = 256, kEnvH = 128, kEnvLevels = 9;  // 256x128 down to 1x1
const int kTexUnit = 15;                            // well above what the engine uses
const int kLayerUnit = 14;

struct Gpu {
    bool tried, ok, es3, envOk;
    int envFailures;
    GLuint prog, flatProg, vbo[kModelCount], ibo, vao, flatVbo, flatVao;
    GLuint envTex, envFbo;
    GLuint blurProg, layerTex, layerFbo;
    GLint uBlurTex, uBlurTexel, uBlurRadius;
    int layerW, layerH;
    GLint uMVP, uMV, uN, uEnv, uFlash, uEnvOn;
    wv::Mesh mesh[kModelCount];
    uint16_t* order;
    float* key;
    uint16_t* idx;
    int maxFaces;
} gGpu;

// A new GL context (native/glgen.h): the names above were the old one's - forgotten, not deleted;
// gpuInit makes everything again.
inline void weaponForget() {
    Gpu& g = gGpu;
    for (wv::Mesh& m : g.mesh) {
        free(m.verts);
        free(m.centre);
        free(m.normal);
    }
    free(g.order);
    free(g.key);
    free(g.idx);
    g = Gpu();
}

const char* kVS3 =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec4 aCol;\n"
    "uniform mat4 uMVP; uniform mat4 uMV; uniform mat3 uN;\n"
    "out vec3 vCol; out vec3 vN; out vec3 vPos;\n"
    "void main() {\n"
    "  vN = uN * aNrm; vCol = aCol.rgb; vPos = (uMV * vec4(aPos, 1.0)).xyz;\n"
    "  gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "}\n";
const char* kFS3 =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D uEnv; uniform float uFlash; uniform float uEnvOn;\n"
    "in vec3 vCol; in vec3 vN; in vec3 vPos; out vec4 oColor;\n"
    "vec3 lin(vec3 c) { return c * c; }\n"
    "vec2 dirUV(vec3 d) { return clamp(vec2(0.5) + d.xy * 0.46, 0.02, 0.98); }\n"
    "void main() {\n"
    "  vec3 n = normalize(vN);\n"
    "  vec3 v = normalize(-vPos);\n"
    "  vec3 albedo = lin(vCol);\n"
    "  vec3 amb = lin(textureLod(uEnv, vec2(0.5), 8.0).rgb);\n"
    "  vec3 irr = lin(textureLod(uEnv, dirUV(n), 5.0).rgb);\n"
    "  vec3 spec = lin(textureLod(uEnv, dirUV(reflect(-v, n)), 3.0).rgb);\n"
    "  float fres = 0.04 + 0.45 * pow(1.0 - max(dot(n, v), 0.0), 5.0);\n"
    "  vec3 envLit = albedo * (amb * 1.1 + irr * 2.0) + spec * fres;\n"
    "  float d = max(dot(n, vec3(-0.38, 0.80, 0.46)), 0.0);\n"
    "  vec3 fixedLit = albedo * (0.16 + 0.05 * n.y + 0.5 * d);\n"
    "  vec3 c = mix(fixedLit, envLit, uEnvOn) + albedo * uFlash * vec3(2.2, 1.5, 0.7);\n"
    "  oColor = vec4(sqrt(c), 1.0);\n"
    "}\n";
// GLES 2 fallback: fixed light.
const char* kVS2 =
    "attribute vec3 aPos; attribute vec3 aNrm; attribute vec4 aCol;\n"
    "uniform mat4 uMVP; uniform mat3 uN; uniform float uFlash; varying vec3 vCol;\n"
    "void main() {\n"
    "  vec3 n = normalize(uN * aNrm);\n"
    "  float d = max(dot(n, vec3(-0.38, 0.80, 0.46)), 0.0);\n"
    "  vCol = aCol.rgb * (0.40 + 0.12 * n.y + 0.70 * d) + aCol.rgb * uFlash * vec3(1.2, 0.9, 0.5);\n"
    "  gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "}\n";
const char* kFS2 =
    "precision mediump float; varying vec3 vCol;\n"
    "void main() { gl_FragColor = vec4(vCol, 1.0); }\n";
// Screen-space additive geometry: flash and tracers.
const char* kFlatVS =
    "attribute vec2 aPos; attribute vec4 aCol; varying vec4 vCol;\n"
    "void main() { vCol = aCol; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
const char* kFlatFS =
    "precision mediump float; varying vec4 vCol;\n"
    "void main() { gl_FragColor = vCol; }\n";
// Depth of field for one item: a disc blur of its premultiplied layer.
const char* kBlurVS =
    "#version 300 es\n"
    "layout(location=0) in vec2 aPos; out vec2 vUv;\n"
    "void main() { vUv = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
const char* kBlurFS =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D uTex; uniform vec2 uTexel; uniform float uRadius;\n"
    "in vec2 vUv; out vec4 oColor;\n"
    "const vec2 kDisc[16] = vec2[16](\n"
    "  vec2(-0.613, 0.617), vec2(0.170, -0.040), vec2(-0.299, 0.791), vec2(0.645, 0.493),\n"
    "  vec2(-0.651, 0.718), vec2(0.421, 0.027), vec2(-0.817, -0.271), vec2(-0.705, -0.668),\n"
    "  vec2(0.977, -0.108), vec2(0.063, 0.142), vec2(0.208, 0.214), vec2(-0.033, -0.666),\n"
    "  vec2(-0.395, -0.250), vec2(0.341, -0.894), vec2(0.574, -0.584), vec2(-0.087, 0.398));\n"
    "void main() {\n"
    "  vec4 s = texture(uTex, vUv);\n"
    "  for (int i = 0; i < 16; ++i) s += texture(uTex, vUv + kDisc[i] * uRadius * uTexel);\n"
    "  oColor = s / 17.0;\n"
    "}\n";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("shader compile failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint link(const char* vsSrc, const char* fsSrc) {
    GLuint vs = compile(GL_VERTEX_SHADER, vsSrc), fs = compile(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aNrm");
    glBindAttribLocation(p, 2, "aCol");
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { LOG("program link failed"); glDeleteProgram(p); return 0; }
    return p;
}

bool gpuInit() {
    Gpu& g = gGpu;
    g.tried = true;
    const char* ver = (const char*)glGetString(GL_VERSION);
    g.es3 = ver && strstr(ver, "OpenGL ES 3");
    if (g.es3) g.prog = link(kVS3, kFS3);
    if (!g.prog) { g.es3 = false; g.prog = link(kVS2, kFS2); }
    g.flatProg = link(kFlatVS, kFlatFS);
    if (g.es3) {
        g.blurProg = link(kBlurVS, kBlurFS);
        if (g.blurProg) {
            g.uBlurTex = glGetUniformLocation(g.blurProg, "uTex");
            g.uBlurTexel = glGetUniformLocation(g.blurProg, "uTexel");
            g.uBlurRadius = glGetUniformLocation(g.blurProg, "uRadius");
        }
    }
    if (!g.prog || !g.flatProg) return false;
    g.uMVP = glGetUniformLocation(g.prog, "uMVP");
    g.uMV = glGetUniformLocation(g.prog, "uMV");
    g.uN = glGetUniformLocation(g.prog, "uN");
    g.uEnv = glGetUniformLocation(g.prog, "uEnv");
    g.uFlash = glGetUniformLocation(g.prog, "uFlash");
    g.uEnvOn = glGetUniformLocation(g.prog, "uEnvOn");

    GLint prevBuf = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuf);
    glGenBuffers(kModelCount, g.vbo);
    for (int i = 0; i < kModelCount; ++i) {
        if (!wv::buildMesh(kWeapons[i], g.mesh[i]) || g.mesh[i].faces * 4 > 65535) return false;
        if (g.mesh[i].faces > g.maxFaces) g.maxFaces = g.mesh[i].faces;
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo[i]);
        glBufferData(GL_ARRAY_BUFFER, sizeof(wv::Vertex) * 4 * g.mesh[i].faces, g.mesh[i].verts, GL_STATIC_DRAW);
    }
    glGenBuffers(1, &g.flatVbo);
    glBindBuffer(GL_ARRAY_BUFFER, prevBuf);
    glGenBuffers(1, &g.ibo);
    if (g.es3) {
        glGenVertexArrays(1, &g.vao);
        glGenVertexArrays(1, &g.flatVao);
        // Environment target: mipmapped colour texture behind a framebuffer.
        GLint prevTex = 0, prevActive = 0, prevFbo = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
        glActiveTexture(GL_TEXTURE0 + kTexUnit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGenTextures(1, &g.envTex);
        glBindTexture(GL_TEXTURE_2D, g.envTex);
        glTexStorage2D(GL_TEXTURE_2D, kEnvLevels, GL_RGBA8, kEnvW, kEnvH);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, prevTex);
        glActiveTexture(prevActive);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo);
        glGenFramebuffers(1, &g.envFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.envFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.envTex, 0);
        g.envOk = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevFbo);
        if (!g.envOk) LOG("environment framebuffer incomplete; using fixed light");
    }
    g.order = (uint16_t*)malloc(sizeof(uint16_t) * g.maxFaces);
    g.key = (float*)malloc(sizeof(float) * g.maxFaces);
    g.idx = (uint16_t*)malloc(sizeof(uint16_t) * 6 * g.maxFaces);
    g.ok = g.order && g.key && g.idx;
    LOG("weapon renderer ready (%s, %s light)", g.es3 ? "ES3" : "ES2", g.envOk ? "environment" : "fixed");
    return g.ok;
}

// Copy the finished frame into the environment texture. Scissor must be off.
bool captureEnv(const GLint vp[4]) {
    Gpu& g = gGpu;
    if (!g.envOk) return false;
    GLint readFb = 0, drawFb = 0, samples = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFb);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFb);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);  // of the draw framebuffer
    if (samples > 0) return false;               // scaled blits need a single-sample source
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_READ_FRAMEBUFFER, drawFb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.envFbo);
    glBlitFramebuffer(vp[0], vp[1], vp[0] + vp[2], vp[1] + vp[3], 0, 0, kEnvW, kEnvH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readFb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFb);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        if (++g.envFailures <= 3) LOG("environment capture failed (0x%x)", err);
        if (g.envFailures >= 30) { g.envOk = false; LOG("environment light disabled"); }
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, g.envTex);  // caller has made kTexUnit active
    glGenerateMipmap(GL_TEXTURE_2D);
    return true;
}

void mulPoint(const wv::Mat4& m, const float p[3], float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = m.m[i] * p[0] + m.m[4 + i] * p[1] + m.m[8 + i] * p[2] + m.m[12 + i];
}

// World point -> NDC with the engine's projection (horizontal FOV). False if behind the camera.
bool worldToNdc(const WorldView& v, float aspect, const float p[3], float out[2]) {
    float d[3] = {p[0] - v.eye[0], p[1] - v.eye[1], p[2] - v.eye[2]};
    float x = d[0] * v.right[0] + d[1] * v.right[1] + d[2] * v.right[2];
    float y = d[0] * v.up[0] + d[1] * v.up[1] + d[2] * v.up[2];
    float z = d[0] * v.fwd[0] + d[1] * v.fwd[1] + d[2] * v.fwd[2];  // distance in front
    if (z < 0.05f) return false;
    float t = tanf(v.hfovDeg * 3.14159265f / 360.0f);
    out[0] = x / z / t;
    out[1] = y / z / t * aspect;
    return true;
}

struct FlatVert { float x, y, r, g, b, a; };

// A soft line from a to b (NDC): bright core, transparent edges.
int streak(FlatVert* v, const float a[2], const float b[2], float halfW[2], const float col[4], float alphaA,
           float alphaB) {
    float dx = (b[0] - a[0]) / halfW[0], dy = (b[1] - a[1]) / halfW[1];
    float l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-4f) return 0;
    float nx = -dy / l * halfW[0], ny = dx / l * halfW[1];
    FlatVert e0a = {a[0] + nx, a[1] + ny, col[0], col[1], col[2], 0}, c0 = {a[0], a[1], col[0], col[1], col[2], col[3] * alphaA},
             e1a = {a[0] - nx, a[1] - ny, col[0], col[1], col[2], 0};
    FlatVert e0b = {b[0] + nx, b[1] + ny, col[0], col[1], col[2], 0}, c1 = {b[0], b[1], col[0], col[1], col[2], col[3] * alphaB},
             e1b = {b[0] - nx, b[1] - ny, col[0], col[1], col[2], 0};
    FlatVert tri[12] = {e0a, c0, e0b, e0b, c0, c1, c0, e1a, c1, c1, e1a, e1b};
    memcpy(v, tri, sizeof tri);
    return 12;
}

// Star-shaped flash centred on c (NDC).
int star(FlatVert* v, const float c[2], float r[2], const float col[4]) {
    int n = 0;
    const int spikes = 6;
    for (int i = 0; i < spikes; ++i) {
        float a0 = i * 6.2831853f / spikes, a1 = (i + 1) * 6.2831853f / spikes, am = (a0 + a1) * 0.5f;
        float len = (i % 2) ? 1.0f : 0.55f;
        FlatVert ctr = {c[0], c[1], col[0], col[1], col[2], col[3]};
        FlatVert p0 = {c[0] + cosf(a0) * r[0] * 0.45f, c[1] + sinf(a0) * r[1] * 0.45f, col[0], col[1], col[2], col[3] * 0.85f};
        FlatVert pm = {c[0] + cosf(am) * r[0] * len, c[1] + sinf(am) * r[1] * len, col[0], col[1], col[2], 0};
        FlatVert p1 = {c[0] + cosf(a1) * r[0] * 0.45f, c[1] + sinf(a1) * r[1] * 0.45f, col[0], col[1], col[2], col[3] * 0.85f};
        v[n++] = ctr; v[n++] = p0; v[n++] = pm;
        v[n++] = ctr; v[n++] = pm; v[n++] = p1;
    }
    return n;
}

// Draw one voxel mesh. mv: model -> camera space, proj: camera -> clip.
// Expects the weapon program, VAO (ES3) and environment texture to be bound.
void drawMesh(int meshIdx, const wv::Mat4& mv, const wv::Mat4& proj, float flash) {
    Gpu& g = gGpu;
    const wv::Mesh& mesh = g.mesh[meshIdx];
    int n = wv::sortFaces(mesh, mv, g.order, g.key);
    if (n <= 0) return;
    for (int i = 0; i < n; ++i) {
        uint16_t b = (uint16_t)(g.order[i] * 4);
        uint16_t* q = g.idx + i * 6;
        q[0] = b; q[1] = (uint16_t)(b + 1); q[2] = (uint16_t)(b + 2);
        q[3] = b; q[4] = (uint16_t)(b + 2); q[5] = (uint16_t)(b + 3);
    }
    // Normal matrix: mv is rotation * uniform scale (possibly a z-flip) + translation.
    float nm[9];
    for (int c = 0; c < 3; ++c) {
        float l = sqrtf(mv.m[c * 4] * mv.m[c * 4] + mv.m[c * 4 + 1] * mv.m[c * 4 + 1] + mv.m[c * 4 + 2] * mv.m[c * 4 + 2]);
        for (int r = 0; r < 3; ++r) nm[c * 3 + r] = mv.m[c * 4 + r] / l;
    }
    wv::Mat4 mvp = wv::mul(proj, mv);
    if (g.es3) glUniformMatrix4fv(g.uMV, 1, GL_FALSE, mv.m);
    glUniform1f(g.uFlash, flash);
    glUniformMatrix4fv(g.uMVP, 1, GL_FALSE, mvp.m);
    glUniformMatrix3fv(g.uN, 1, GL_FALSE, nm);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo[meshIdx]);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(uint16_t) * 6 * n, g.idx, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(wv::Vertex), (void*)offsetof(wv::Vertex, pos));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(wv::Vertex), (void*)offsetof(wv::Vertex, nrm));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(wv::Vertex), (void*)offsetof(wv::Vertex, col));
    glDrawElements(GL_TRIANGLES, 6 * n, GL_UNSIGNED_SHORT, nullptr);
}

// World -> camera matrix from the engine camera.
wv::Mat4 viewMatrix(const WorldView& v) {
    wv::Mat4 m = wv::ident();
    const float* r = v.right; const float* u = v.up; const float* f = v.fwd; const float* e = v.eye;
    m.m[0] = r[0]; m.m[4] = r[1]; m.m[8] = r[2];
    m.m[1] = u[0]; m.m[5] = u[1]; m.m[9] = u[2];
    m.m[2] = -f[0]; m.m[6] = -f[1]; m.m[10] = -f[2];
    m.m[12] = -(r[0] * e[0] + r[1] * e[1] + r[2] * e[2]);
    m.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    m.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    return m;
}

// Model matrix for a placed bomb: bottom-centre of the voxel grid on pos, turned by yaw.
// Offscreen layer the size of the viewport, for blurring one item at a time.
bool ensureLayer(int w, int h) {
    Gpu& g = gGpu;
    if (!g.blurProg) return false;
    if (g.layerTex && g.layerW == w && g.layerH == h) return true;
    if (g.layerTex) { glDeleteTextures(1, &g.layerTex); g.layerTex = 0; }
    if (!g.layerFbo) glGenFramebuffers(1, &g.layerFbo);
    GLint prevTex = 0, prevFb = 0;
    glActiveTexture(GL_TEXTURE0 + kLayerUnit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGenTextures(1, &g.layerTex);
    glBindTexture(GL_TEXTURE_2D, g.layerTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, prevTex);
    glActiveTexture(GL_TEXTURE0 + kTexUnit);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.layerFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.layerTex, 0);
    bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevFb);
    if (!ok) { LOG("depth-of-field layer incomplete; items drawn sharp"); g.blurProg = 0; return false; }
    g.layerW = w;
    g.layerH = h;
    return true;
}

// Blur radius in pixels for something at distance d (m) with the eye focused at
// `focus`: a thin-lens circle of confusion, |1/d - 1/focus|, scaled to the screen.
float cocPixels(const WorldView* v, float d, int vpH) {
    if (!v || v->dof <= 0 || d <= 0.01f) return 0;
    float f = fmaxf(v->focus, 0.3f);
    float r = v->dof * 4.0f * fabsf(1.0f / d - 1.0f / f) * (vpH / 1080.0f);
    return fminf(r, 12.0f * (vpH / 1080.0f));
}

// Camera-space distance to the centre of a model.
float itemDistance(int meshIdx, const wv::Mat4& mv) {
    const WeaponModel& w = kWeapons[meshIdx];
    float c[3] = {w.sx * 0.5f, w.sy * 0.5f, w.sz * 0.5f}, out[4];
    mulPoint(mv, c, out);
    return sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
}

// Draw one item, sharp or (with depth of field) through the blur layer. Expects the
// weapon program and VAO bound, the environment texture on kTexUnit as the active
// unit, colour mask without alpha, blend and scissor off; leaves the same state.
void drawItem(int meshIdx, const wv::Mat4& mv, const wv::Mat4& proj, float flash, float coc, const GLint vp[4],
              GLint targetFb) {
    Gpu& g = gGpu;
    if (coc < 1.0f || !g.es3 || !ensureLayer(vp[2], vp[3])) { drawMesh(meshIdx, mv, proj, flash); return; }

    // Screen rectangle of the model's box, grown by the blur radius.
    const WeaponModel& w = kWeapons[meshIdx];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    bool full = false;
    for (int i = 0; i < 8 && !full; ++i) {
        float p[3] = {(i & 1) ? (float)w.sx : 0.0f, (i & 2) ? (float)w.sy : 0.0f, (i & 4) ? (float)w.sz : 0.0f};
        float c[4], cl[4];
        mulPoint(mv, p, c);
        mulPoint(proj, c, cl);
        if (cl[3] <= 0.01f) { full = true; break; }
        float sx = (cl[0] / cl[3] * 0.5f + 0.5f) * vp[2], sy = (cl[1] / cl[3] * 0.5f + 0.5f) * vp[3];
        x0 = fminf(x0, sx); x1 = fmaxf(x1, sx); y0 = fminf(y0, sy); y1 = fmaxf(y1, sy);
    }
    int pad = (int)ceilf(coc) + 2;
    int bx0 = full ? 0 : (int)floorf(x0) - pad, by0 = full ? 0 : (int)floorf(y0) - pad;
    int bx1 = full ? vp[2] : (int)ceilf(x1) + pad, by1 = full ? vp[3] : (int)ceilf(y1) + pad;
    bx0 = bx0 < 0 ? 0 : bx0; by0 = by0 < 0 ? 0 : by0;
    bx1 = bx1 > vp[2] ? vp[2] : bx1; by1 = by1 > vp[3] ? vp[3] : by1;
    if (bx1 <= bx0 || by1 <= by0) return;

    // 1. The item alone, premultiplied (cleared to transparent, drawn opaque).
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.layerFbo);
    glViewport(0, 0, vp[2], vp[3]);
    glEnable(GL_SCISSOR_TEST);
    glScissor(bx0, by0, bx1 - bx0, by1 - by0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    drawMesh(meshIdx, mv, proj, flash);

    // 2. Blur it onto the frame.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetFb);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glUseProgram(g.blurProg);
    glBindVertexArray(g.flatVao);
    glActiveTexture(GL_TEXTURE0 + kLayerUnit);
    glBindTexture(GL_TEXTURE_2D, g.layerTex);
    glBindSampler(kLayerUnit, 0);
    glUniform1i(g.uBlurTex, kLayerUnit);
    glUniform2f(g.uBlurTexel, 1.0f / vp[2], 1.0f / vp[3]);
    glUniform1f(g.uBlurRadius, coc);
    float nx0 = bx0 * 2.0f / vp[2] - 1, ny0 = by0 * 2.0f / vp[3] - 1;
    float nx1 = bx1 * 2.0f / vp[2] - 1, ny1 = by1 * 2.0f / vp[3] - 1;
    float quad[12] = {nx0, ny0, nx1, ny0, nx1, ny1, nx0, ny0, nx1, ny1, nx0, ny1};
    glBindBuffer(GL_ARRAY_BUFFER, g.flatVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, 0);

    glActiveTexture(GL_TEXTURE0 + kTexUnit);
    glUseProgram(g.prog);
    glBindVertexArray(g.vao);
}

wv::Mat4 propModel(const Prop& p) {
    const WeaponModel& w = kWeapons[p.kind - 1];
    wv::Mat4 m = wv::translate(p.pos[0], p.pos[1], p.pos[2]);
    m = wv::mul(m, wv::rotY(p.yaw));
    m = wv::mul(m, wv::rotX(-p.pitch));  // +pitch tilts the model's +z (front) upward
    m = wv::mul(m, wv::scale(w.vsize, w.vsize, w.vsize));
    return wv::mul(m, wv::translate(-w.sx * 0.5f, p.centred ? -w.sy * 0.5f : 0.0f, -w.sz * 0.5f));
}

inline bool gHideHeld = false;  // driving or grabbing: no weapon in hand
// Holding something (grab.h): a thin line from the hand (NDC) to the grab point (world),
// brighter the further the object lags behind, as PC draws its drag line.
inline bool gGrabLine = false;
inline float gGrabFrom[2] = {0, 0}, gGrabTo[3] = {0, 0, 0}, gGrabAlpha = 0;
void drawWeapon(const wv::Anim& anim, const WorldView* view, const Tracer* tracers, int nTracers,
                const Prop* props = nullptr, int nProps = 0) {
    Gpu& g = gGpu;
    if (!g.tried) gpuInit();
    if (!g.ok) return;
    while (glGetError() != GL_NO_ERROR) {}

    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0) return;
    float aspect = (float)vp[2] / vp[3];
    int tool = anim.tool;
    const wv::Mesh& mesh = g.mesh[tool - 1];
    wv::Mat4 model = wv::pose(anim);
    wv::Mat4 proj = wv::perspective(60.0f * 3.14159265f / 180.0f, aspect, 0.02f, 10.0f);
    float flash = wv::flash(anim);
    bool world = view && view->valid;
    wv::Mat4 worldView = world ? viewMatrix(*view) : wv::ident();
    // The engine's FOV is horizontal.
    float vfov = 2.0f * atanf(tanf((world ? view->hfovDeg : 60.0f) * 3.14159265f / 360.0f) / aspect);
    wv::Mat4 worldProj = wv::perspective(vfov, aspect, 0.05f, 400.0f);

    // Save every piece of state touched so the engine's state cache stays valid.
    GLint prog, abuf, ebuf = 0, vao = 0, activeTex, tex2d = 0, sampler = 0;
    GLint blendSrcRGB, blendDstRGB, blendSrcA, blendDstA, blendEqRGB, blendEqA;
    GLboolean depth = glIsEnabled(GL_DEPTH_TEST), blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE),
              scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean cmask[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &abuf);
    glGetBooleanv(GL_COLOR_WRITEMASK, cmask);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRGB);
    glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRGB);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRGB);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
    GLint attribOn[3] = {};
    // Also touched by the depth-of-field layer.
    GLint drawFb = 0, scissorBox[4] = {}, layerTex = 0, layerSampler = 0;
    GLfloat clearColor[4] = {};
    glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
    if (g.es3) {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFb);
        glActiveTexture(GL_TEXTURE0 + kLayerUnit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &layerTex);
        glGetIntegerv(GL_SAMPLER_BINDING, &layerSampler);
    }
    if (g.es3) {
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glActiveTexture(GL_TEXTURE0 + kTexUnit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
        glBindSampler(kTexUnit, 0);
    } else {
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ebuf);
        for (int i = 0; i < 3; ++i) glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribOn[i]);
    }

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    // v91: the frame's copy is only for the reflections of the held weapon and of placed items in view;
    // driving with none in view it is skipped (a full-screen copy and mipmaps that split the GPU's pass)
    bool needEnv = !gHideHeld;
    for (int i = 0; world && !needEnv && i < nProps; ++i) needEnv = props[i].visible;
    bool envNow = g.es3 && needEnv && captureEnv(vp);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);

    glUseProgram(g.prog);
    if (g.es3) {
        glBindVertexArray(g.vao);
        glBindTexture(GL_TEXTURE_2D, g.envTex);
        glUniform1i(g.uEnv, kTexUnit);
        glUniform1f(g.uEnvOn, envNow ? 1.0f : 0.0f);
    }
    // Placed bombs and rockets first (the caller has already hidden ones behind
    // walls), then the weapon on top, each blurred by its distance from focus.
    if (world)
        for (int i = 0; i < nProps; ++i) {
            if (!props[i].visible) continue;
            wv::Mat4 mv = wv::mul(worldView, propModel(props[i]));
            int idx = props[i].kind - 1;
            drawItem(idx, mv, worldProj, 0, cocPixels(view, itemDistance(idx, mv), vp[3]), vp, drawFb);
        }
    // The real muzzle light already brightens the scene the weapon samples;
    // this only adds the glow on the barrel close to it.
    if (!gHideHeld) drawItem(tool - 1, model, proj, flash * 0.35f, cocPixels(view, itemDistance(tool - 1, model), vp[3]), vp, drawFb);

    // Additive pass: tracers from the muzzle on screen to their world end point, and the flash.
    static FlatVert verts[32 * (12 + 36) + 36 + kMaxProps * 36 + 12];
    int nv = 0;
    float muzzleCam[4], muzzleClip[4], muzzle[2] = {0, 0};
    mulPoint(model, mesh.muzzle, muzzleCam);
    mulPoint(proj, muzzleCam, muzzleClip);
    bool haveMuzzle = muzzleClip[3] > 0.01f;
    if (haveMuzzle) { muzzle[0] = muzzleClip[0] / muzzleClip[3]; muzzle[1] = muzzleClip[1] / muzzleClip[3]; }
    float px[2] = {2.0f / vp[2], 2.0f / vp[3]};  // one pixel in NDC
    if (view && view->valid && haveMuzzle) {
        // Bullet tracers only. Rockets are drawn as models with the engine's own
        // smoke; muzzle flashes are real engine lights, not sprites.
        for (int i = 0; i < nTracers && i < 32; ++i) {
            const Tracer& t = tracers[i];
            float end[2];
            if (t.kind != 0 || t.age < 0 || t.age > t.life || !worldToNdc(*view, aspect, t.end, end)) continue;
            float u = t.age / t.life;
            float head = fminf(1.0f, u * 1.6f + 0.25f);
            float tail = fmaxf(0.0f, head - 0.45f);
            float a[2] = {muzzle[0] + (end[0] - muzzle[0]) * tail, muzzle[1] + (end[1] - muzzle[1]) * tail};
            float b[2] = {muzzle[0] + (end[0] - muzzle[0]) * head, muzzle[1] + (end[1] - muzzle[1]) * head};
            float w = 3.0f * (vp[3] / 720.0f);
            float hw[2] = {px[0] * w, px[1] * w};
            const float bullet[4] = {1.0f, 0.85f, 0.55f, 0.8f};
            nv += streak(verts + nv, a, b, hw, bullet, 0.0f, 1.0f);
        }
    }
    // The grab's drag line, from the hand to where the object is held.
    if (gGrabLine && view && view->valid) {
        float end[2];
        if (worldToNdc(*view, aspect, gGrabTo, end)) {
            float w = 1.5f * (vp[3] / 720.0f);
            float hw[2] = {px[0] * w, px[1] * w};
            const float col[4] = {1.0f, 1.0f, 1.0f, gGrabAlpha};
            nv += streak(verts + nv, gGrabFrom, end, hw, col, 1.0f, 1.0f);
        }
    }
    // Blinking light on each visible placed bomb, on top of the model.
    for (int i = 0; world && i < nProps && i < kMaxProps; ++i) {
        const Prop& p = props[i];
        if (!p.visible || p.blink <= 0) continue;
        const WeaponModel& w = kWeapons[p.kind - 1];
        float top[3] = {w.sx * 0.5f, (float)w.sy, w.sz * 0.5f}, cam[4], clip[4];
        mulPoint(wv::mul(worldView, propModel(p)), top, cam);
        mulPoint(worldProj, cam, clip);
        if (clip[3] <= 0.05f) continue;
        float c[2] = {clip[0] / clip[3], clip[1] / clip[3]};
        float s = fmaxf(5.0f, 40.0f / clip[3]) * (vp[3] / 720.0f);
        float r[2] = {px[0] * s, px[1] * s};
        const float col[4] = {1.0f, 0.15f, 0.1f, p.blink};
        nv += star(verts + nv, c, r, col);
    }
    if (nv > 0) {
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
        glUseProgram(g.flatProg);
        if (g.es3) glBindVertexArray(g.flatVao);
        glBindBuffer(GL_ARRAY_BUFFER, g.flatVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(FlatVert) * nv, verts, GL_STREAM_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(FlatVert), (void*)offsetof(FlatVert, x));
        // link() binds aCol to location 2 in every program.
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(FlatVert), (void*)offsetof(FlatVert, r));
        if (!g.es3) glDisableVertexAttribArray(1);
        glDrawArrays(GL_TRIANGLES, 0, nv);
    }

    if (g.es3) {
        glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE0 + kTexUnit);
        glBindTexture(GL_TEXTURE_2D, tex2d);
        glBindSampler(kTexUnit, sampler);
        glActiveTexture(GL_TEXTURE0 + kLayerUnit);
        glBindTexture(GL_TEXTURE_2D, layerTex);
        glBindSampler(kLayerUnit, layerSampler);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFb);
    } else {
        for (int i = 0; i < 3; ++i) {
            if (attribOn[i]) glEnableVertexAttribArray(i);
            else glDisableVertexAttribArray(i);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebuf);
    }
    glActiveTexture(activeTex);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
    glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    glBindBuffer(GL_ARRAY_BUFFER, abuf);
    glUseProgram(prog);
    glColorMask(cmask[0], cmask[1], cmask[2], cmask[3]);
    glBlendEquationSeparate(blendEqRGB, blendEqA);
    glBlendFuncSeparate(blendSrcRGB, blendDstRGB, blendSrcA, blendDstA);
    if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (stencil) glEnable(GL_STENCIL_TEST);

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        static int reported;
        if (reported++ < 5) LOG("weapon draw GL error 0x%x", err);
    }
}

}  // namespace
