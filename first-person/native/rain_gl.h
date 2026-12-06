// Rain (v95; v96: streaks that only add light, the drops on the lens after raindrop-fx), over a BeamNG map or a
// Teardown level, as cheap as it can be: no particle of the falling rain is moved on the CPU.
// - The cover map: once the eye moves 6 m or every second, the highest thing over each point within 32 m of
//   the eye (the map's terrain and meshes, the cars), drawn from straight above into a 256 x 256 depth texture
//   (the shadow maps' own casters, fp_shim.cpp). The map's G-buffer pass reads it (weather.h wxOpen: dry under
//   a roof, a canopy, a car), the rain stops on it and splashes there.
// - The streaks: one draw of up to kMaxStreaks thin quads round the eye, each drop's place worked out in the
//   vertex shader from its number and the time (a grid 2 x kR wide anchored in the world, falling and wrapping
//   kH high), hidden where the frame shows something nearer (its depth) or under the cover map's surface. A drop
//   that went under it is a splash there for 0.12 s. Each streak is its drop's path past the camera in 1/30 s.
//   Drawn over the finished frame (after the anti-aliasing, like the flares: flare_gl.h), under the HUD. v96: they
//   only ever add light ("screen" blending), as much as the frame has round them and overall (its picture, below):
//   v95's grey by the hour came out darker than an overcast sky the camera's exposure had brightened (late in the
//   day, a dim custom sky), black streaks most of all when driving (longer streaks).
// - Drops on the lens (v96, lensdrops.h: after raindrop-fx): a few hundred, simulated on the CPU. Each frame their
//   heights are summed into a map (half the picture's size from 720 lines up); where the sum passes kDropT a drop
//   is drawn, crisp, the frame seen through it (upside down and small, as a drop on a lens shows it, through the
//   picture's mips), darker at its rim, a glint at its top. The rest of the picture is left as it is (no blur).
//   None under a roof; none inside the car.
// - Their picture: the frame a quarter of its size with its mips, made from the barrel pass's input before it
//   draws (no copy of the screen: on a tiled phone GPU a mid-frame copy is a flush), the drop map drawn there too;
//   else a copy of the finished frame every other frame.
// - Teardown levels: the engine's own wet voxels (VoxelRenderer's wetness and puddles, read by its G-buffer
//   shader: the level's environment 30-32, copied at load), written each frame while it rains (64-bit builds).
// Every GL state it touches is put back. A new GL context (h_createCtx) calls forget().
#pragma once
#include "weather.h"
#include "lensdrops.h"

namespace rngl {

const int kCoverRes = 256;
const float kCoverHalf = 32.0f, kCoverUp = 40.0f, kCoverRange = 100.0f;
const int kMaxStreaks = 4000;
const float kFall = 9.0f;                   // m/s, a heavy rain's drops
const float kWindX = 0.9f, kWindZ = 0.4f;   // m/s: a light slant
const size_t kVrWet = 0x13c;                // VoxelRenderer (64-bit): wetness, puddle amount, puddle frequency
const float kDropT = 0.03f;                 // a drop shows where the summed heights pass this (lensdrops.h kPeak)
const float kRefract = 0.08f, kRefractThick = 0.2f;  // the frame's shift through a drop at its rim (heights), more thick

// ---- GL objects and stats ----
GLuint gCoverTex, gCoverFbo, gProg, gVao, gPicTex, gPicFbo;
int gPicW, gPicH;
bool gTried, gOk, gCoverFailed, gPicFailed;
GLint gLoc[16];
double gCoverAt = -1;
float gCoverCx, gCoverCz, gCoverEyeY;
int gCoverRenders, gStreaks, gDropsDrawn, gWhy;  // gWhy: the last frame's rain not drawn: 1 no program, 2 no depth, 3 off
float gCoverMs;
bool gVoxWrote;
// the frame (rainAfterWorld): its depth, the camera without its jitter, when
GLuint gDepth;
float gVp[16];
unsigned gFrame = ~0u;
double gLast = -1;
float gEye[3], gCamV[3];
bool gHaveEye;
// the harness (fp_shim.cpp "rain pin / show"): the ground's wetness and puddles pinned (< 0: as the rain makes
// them), and the streaks and the drops on the lens drawn or not
float gPinWet = -1, gPinPuddles = -1;
bool gShowStreaks = true, gShowDrops = true;
int gCovered;  // the last frame's eye: 0 open to the rain, 1 under a roof, 2 inside the car (no lens to wet)
// the picture: where this frame's came from (1 the barrel pass's input before it drew, 2 a copy of the finished
// frame, 0 none) and the frame it was made in
int gPicSrc;
unsigned gPicFrame = ~0u;
GLuint gCopyProg, gSampler;
GLint gCopyLoc = -1;
GLuint gBarrelTexProg;
GLint gBarrelTexLoc = -1;
// v96: the drops on the lens: their simulation, map (1 RGBA16F, 2 RGBA8), programs and per-drop buffer
ldrop::Sim gSim;
unsigned gSimFrame = ~0u;
double gSimAt = -1;
float gAspect = 2400.0f / 1080.0f;
float gRight[3] = {1, 0, 0}, gUp[3] = {0, 1, 0}, gFwd[3] = {0, 0, -1};
float gAirV[3], gAirHead, gAirLat[2];
float gAirOverride = -1;  // the harness ("rain air <m/s>"): the air head-on; < 0: the camera's own
GLuint gMapProg, gComposeProg, gMapTex, gMapFbo, gInstBuf, gDropVao;
GLint gMapLoc = -1, gComposeLoc[4];
int gMapW, gMapH, gMapFmt, gMapN;
bool gMapFailed;
unsigned gMapFrame = ~0u;
float gMapBox[4];  // the drops' extent this frame, lens units: x0 y0 x1 y1
float gInst[8 * ldrop::kMax];
// The clock (fp_shim.cpp: the engine's, Platform::nowSeconds, as the harness steps it; else the wall clock)
double (*gClock)();
inline double rnow() { return gClock ? gClock() : nowSec(); }

inline void forget() {
    gCoverTex = gCoverFbo = gProg = gVao = gPicTex = gPicFbo = 0;
    gCopyProg = gSampler = 0;
    gCopyLoc = -1;
    gBarrelTexProg = 0;
    gBarrelTexLoc = -1;
    gPicW = gPicH = 0;
    gTried = gOk = gCoverFailed = gPicFailed = false;
    gDepth = 0;
    gFrame = gPicFrame = ~0u;
    gMapProg = gComposeProg = gMapTex = gMapFbo = gInstBuf = gDropVao = 0;
    gMapLoc = -1;
    gMapW = gMapH = gMapFmt = gMapN = 0;
    gMapFailed = false;
    gMapFrame = ~0u;
    wx::g.coverOn = false;
    wx::g.coverTex = 0;
}

// The GL state the rain's passes touch, saved and put back
struct Gl {
    GLint prog, vao, buf, fb, rfb, view[4], box[4], active, tex[3], smp[3], src[2], dst[2], eq[2];
    GLboolean blend, depth, cull, scissor, stencil, mask[4], dmask;
    GLfloat clear[4];
    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buf);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
        glGetIntegerv(GL_VIEWPORT, view);
        glGetIntegerv(GL_SCISSOR_BOX, box);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        for (int i = 0; i < 3; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex[i]);
            glGetIntegerv(GL_SAMPLER_BINDING, &smp[i]);
        }
        glGetIntegerv(GL_BLEND_SRC_RGB, &src[0]);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &src[1]);
        glGetIntegerv(GL_BLEND_DST_RGB, &dst[0]);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dst[1]);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq[0]);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq[1]);
        blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
        scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
        glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &dmask);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    }
    static void set(GLenum cap, GLboolean on) {
        if (on) glEnable(cap);
        else glDisable(cap);
    }
    void restore() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
        glViewport(view[0], view[1], view[2], view[3]);
        glScissor(box[0], box[1], box[2], box[3]);
        set(GL_BLEND, blend), set(GL_DEPTH_TEST, depth), set(GL_CULL_FACE, cull);
        set(GL_SCISSOR_TEST, scissor), set(GL_STENCIL_TEST, stencil);
        glColorMask(mask[0], mask[1], mask[2], mask[3]);
        glDepthMask(dmask);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        glBlendEquationSeparate((GLenum)eq[0], (GLenum)eq[1]);
        glBlendFuncSeparate((GLenum)src[0], (GLenum)dst[0], (GLenum)src[1], (GLenum)dst[1]);
        for (int i = 2; i >= 0; --i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, (GLuint)tex[i]);
            glBindSampler(i, (GLuint)smp[i]);
        }
        glActiveTexture((GLenum)active);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)buf);
        glBindVertexArray((GLuint)vao);
        glUseProgram((GLuint)prog);
    }
};

// ---- the state over time (once a drawn frame, before the world) ----
int gSeenLoads = -1;
inline void step(int loads) {
    const double now = rnow();
    const float dt = gLast < 0 ? 0.0f : (float)(now - gLast);
    gLast = now;
    const bool fresh = loads != gSeenLoads;  // a level just loaded: as wet as the rain makes it, at once
    gSeenLoads = loads;
    wx::step(wx::g, dt, fresh);
    if (gPinWet >= 0) wx::g.wet = gPinWet;
    if (gPinPuddles >= 0) wx::g.puddles = gPinPuddles;
    wx::g.time = fmod(now, 3600.0);
}

// ---- the cover map ----
inline bool coverEnsure() {
    if (gCoverTex && glIsTexture(gCoverTex) && gCoverFbo && glIsFramebuffer(gCoverFbo)) return true;
    if (gCoverFailed) return false;
    GLint tex = 0, fb = 0, rfb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    glGenTextures(1, &gCoverTex);
    glBindTexture(GL_TEXTURE_2D, gCoverTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT16, kCoverRes, kCoverRes);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glGenFramebuffers(1, &gCoverFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gCoverFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gCoverTex, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    if (!ok) {
        glDeleteFramebuffers(1, &gCoverFbo);
        glDeleteTextures(1, &gCoverTex);
        gCoverFbo = gCoverTex = 0;
        gCoverFailed = true;
        LOG("rain: no cover map (the depth framebuffer is incomplete)");
    }
    return ok;
}

// The eye a view-projection sends to w = 0 (its inverse's third column)
inline bool eyeOf(const float* m, float* e) {
    float inv[16];
    if (!clgl::inverse4(m, inv) || fabsf(inv[11]) < 1e-12f) return false;
    e[0] = inv[8] / inv[11], e[1] = inv[9] / inv[11], e[2] = inv[10] / inv[11];
    return true;
}

// At the start of VoxelRenderer::render (before the shadow maps): the cover map, when due. stable: the frame's
// unjittered view-projection; casters draws the map and the cars with a view-projection (fp_shim.cpp).
inline void cover(const float* stable, void (*casters)(const float* vp, const float* eye)) {
    wx::State& s = wx::g;
    if (!(s.rain > 0 || s.wet > 0.002f) || !stable) {
        s.coverOn = false;
        return;
    }
    float eye[3];
    if (!eyeOf(stable, eye)) return;
    const float texel = 2 * kCoverHalf / kCoverRes;
    const float cx = floorf(eye[0] / texel + 0.5f) * texel, cz = floorf(eye[2] / texel + 0.5f) * texel;
    const double now = rnow();
    // Only the map and the cars standing still are in it (a moving car keeps no ground dry): redrawn once the eye
    // is 6 m off its centre (the streaks, within kR = 15 m, stay inside its 32 m) or every second (a car stopping)
    const bool moved = fabsf(cx - gCoverCx) > 6 || fabsf(cz - gCoverCz) > 6 || fabsf(eye[1] - gCoverEyeY) > 4;
    if (s.coverOn && !moved && now - gCoverAt < 1.0) return;
    if (!coverEnsure()) {
        s.coverOn = false;
        return;
    }
    const float top = eye[1] + kCoverUp;
    // from straight above: screen x = -world x (a turn, not a mirror: the casters' winding holds), y = world z
    float vp[16] = {};
    vp[0] = -1.0f / kCoverHalf, vp[12] = cx / kCoverHalf;
    vp[9] = 1.0f / kCoverHalf, vp[13] = -cz / kCoverHalf;
    vp[6] = -2.0f / kCoverRange, vp[14] = 2.0f * top / kCoverRange - 1.0f;
    vp[15] = 1.0f;
    GLint fb = 0, rfb = 0, view[4];
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    glGetIntegerv(GL_VIEWPORT, view);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST), poly = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    sbgl::Saved saved;
    saved.save();
    glBindFramebuffer(GL_FRAMEBUFFER, gCoverFbo);
    glViewport(0, 0, kCoverRes, kCoverRes);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_BLEND);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glClearDepthf(1.0f);
    glClear(GL_DEPTH_BUFFER_BIT);
    casters(vp, eye);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    glViewport(view[0], view[1], view[2], view[3]);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (poly) glEnable(GL_POLYGON_OFFSET_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    saved.restore();
    gCoverCx = cx, gCoverCz = cz, gCoverEyeY = eye[1], gCoverAt = now;
    ++gCoverRenders;
    gCoverMs = (float)((rnow() - now) * 1000.0);
    s.coverOn = true;
    s.coverTex = gCoverTex;
    s.cover[0] = cx, s.cover[1] = cz, s.cover[2] = kCoverHalf, s.cover[3] = top;
    s.coverRange = kCoverRange;
}

// Before VoxelRenderer::render: the engine's own wet voxels while it rains, the level's own (env 30-32) after.
inline void voxelWet(void* r, const float* env) {
    if (!car::k64 || !r) return;
    float* f = (float*)((char*)r + kVrWet);
    if (wx::g.wet > 0.002f || wx::g.puddles > 0.002f) {
        f[0] = wx::g.wet * 0.85f, f[1] = wx::g.puddles * 0.3f, f[2] = 0.35f;
        gVoxWrote = true;
    } else if (gVoxWrote) {
        if (env) f[0] = env[30], f[1] = env[31], f[2] = env[32];
        gVoxWrote = false;
    }
}

// After the world is in the G-buffer (still bound): its depth and the camera, for the streaks.
inline void capture(const float* stableVp, unsigned frame) {
    GLint fb = 0, type = 0, depth = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    if (!fb || !stableVp) return;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
    if (type != GL_TEXTURE) return;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &depth);
    gDepth = (GLuint)depth;
    memcpy(gVp, stableVp, sizeof gVp);
    gFrame = frame;
    // the camera's velocity (a streak is its drop's path past the camera), smoothed over about 0.1 s
    float e[3];
    if (eyeOf(stableVp, e)) {
        static double at = -1;
        const double now = rnow();
        const float dt = at < 0 ? 0.0f : (float)(now - at);
        at = now;
        if (gHaveEye && dt > 1e-3f && dt < 0.25f) {
            const float k = fminf(1.0f, dt / 0.1f);
            for (int i = 0; i < 3; ++i) {
                const float v = (e[i] - gEye[i]) / dt;
                gCamV[i] += (fmaxf(-60.0f, fminf(60.0f, v)) - gCamV[i]) * k;
            }
        } else {
            gCamV[0] = gCamV[1] = gCamV[2] = 0;
        }
        memcpy(gEye, e, sizeof gEye);
        gHaveEye = true;
    }
}

// ---- the streaks and splashes ----
const char* kVs = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D uDepth;
uniform highp sampler2D uCover;
uniform mediump sampler2D uPic;  // v96: the frame, a quarter of its size, with mips (uPicOk 1: there is one)
uniform mat4 uVp;
uniform vec3 uEye;
uniform vec4 uView;     // the picture's width, height (px), the projection's vertical scale, the rain's opacity
uniform vec2 uDepthAB;  // a scene point's clip w from its window depth z: y / (z * 2 - 1 - x)
uniform vec4 uCoverXf;  // the cover map: centre x, z, half size (m), its top's y
uniform vec2 uCoverZ;   // its depth's range (m), 1 when there is one
uniform vec4 uDrop;     // the drops' fall (m/s), the wind's x, z (m/s), the time (s)
uniform vec3 uCam;      // the camera's velocity (m/s)
uniform float uBarrel;  // the engine's barrel distortion this frame (< 0: none)
uniform float uClear;   // m: no rain this near the eye (the inside view: none in the cab, the car moving or not)
uniform float uPicOk;
uniform vec3 uCol;      // the light without a picture: by the hour
out vec2 vQ;
out float vA;
out vec3 vL;
flat out float vSplash;
const float kR = 15.0, kBelow = 4.0, kH = 18.0;
uint rh(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
// native/barrel.h inverse() (as flare_gl.h): the screen point the barrel pass shows q at
vec2 unbarrel(vec2 q, float a) {
    float rq = length(q);
    if (a <= 0.0 || rq < 1e-7) return q;
    float k = 1.0 - 0.1 * a, r = rq / k;
    for (int i = 0; i < 4; ++i) r -= (r * k + 0.05 * a * r * r * r - rq) / (k + 0.15 * a * r * r);
    return q * (r / rq);
}
float coverY(vec2 xz) {
    if (uCoverZ.y < 0.5) return -1e9;
    vec2 uv = vec2(uCoverXf.x - xz.x, xz.y - uCoverXf.y) / uCoverXf.z * 0.5 + 0.5;
    if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return -1e9;
    float d = textureLod(uCover, uv, 0.0).r;
    return d >= 0.9999 ? -1e9 : uCoverXf.w - d * uCoverZ.x;
}
bool hidden(vec4 clip) {
    vec2 ndc = clip.xy / clip.w;
    ivec2 ds = textureSize(uDepth, 0);
    ivec2 at = clamp(ivec2((ndc * 0.5 + 0.5) * vec2(ds)), ivec2(0), ds - 1);
    float z = texelFetch(uDepth, at, 0).r;
    float w = z >= 1.0 ? 1e9 : uDepthAB.y / (z * 2.0 - 1.0 - uDepthAB.x);
    return w < clip.w - 0.05;
}
// v96: the light a drop at ndc (before the barrel) throws back: the frame round it (a 4 x 4 texel blur of the
// quarter-size picture) and overall (its last mip). Lit rain shows, rain in the dark does not; never darker.
vec3 lightAt(vec2 ndc) {
    if (uPicOk < 0.5) return uCol;
    vec2 uv = clamp(ndc * 0.5 + 0.5, 0.0, 1.0);
    return mix(textureLod(uPic, vec2(0.5), 16.0).rgb, textureLod(uPic, uv, 2.0).rgb, 0.6);
}
void main() {
    int i = gl_VertexID / 6, k = gl_VertexID - i * 6;
    vec2 c = vec2(k == 1 || k == 2 || k == 4 ? 1.0 : -1.0, k == 2 || k == 4 || k == 5 ? 1.0 : -1.0);
    vQ = c;
    vA = 0.0;
    vL = vec3(0.0);
    vSplash = 0.0;
    gl_Position = vec4(0.0, 0.0, 2.0, 1.0);  // outside the clip volume: nothing, unless shown below
    uint h0 = rh(uint(i) * 3u + 1u), h1 = rh(uint(i) * 3u + 2u), h2 = rh(uint(i) * 3u + 3u);
    vec3 r = vec3(float(h0 & 0xffffu), float(h1 & 0xffffu), float(h2 & 0xffffu)) / 65535.0;
    float sp = uDrop.x * (0.85 + 0.3 * float(h0 >> 16) / 65535.0);
    float t = uDrop.w;
    vec2 rel = mod(r.xy * (2.0 * kR) + uDrop.yz * t - uEye.xz + kR, 2.0 * kR) - kR;
    float hd = length(rel);
    if (hd > kR) return;
    vec3 p = vec3(uEye.x + rel.x, mod(r.z * kH - sp * t - (uEye.y - kBelow), kH) + uEye.y - kBelow, uEye.z + rel.y);
    if (distance(p, uEye) < uClear) return;
    float surf = coverY(p.xz);
    if (p.y < surf) {
        // under the surface it fell on: a splash there for its first 0.12 s, within 12 m
        float age = (surf - p.y) / sp;
        vec3 s = vec3(p.x, surf + 0.03, p.z);
        float dist = distance(s, uEye);
        if (age > 0.12 || dist > 12.0 || dist < 0.8) return;
        vec4 clip = uVp * vec4(s, 1.0);
        if (clip.w < 0.2 || hidden(clip)) return;
        float f = age / 0.12;
        float rad = max((0.02 + 0.05 * f) * uView.z / clip.w * 0.5 * uView.y, 1.5);  // a drop's crown: 2-7 cm
        vec2 q = clip.xy / clip.w;
        vL = lightAt(q);
        if (uBarrel >= 0.0) q = unbarrel(q, uBarrel);
        gl_Position = vec4(q + c * vec2(rad, rad * 0.55) * 2.0 / uView.xy, 0.0, 1.0);
        vA = uView.w * 1.6 * (1.0 - f) * (1.0 - smoothstep(6.0, 12.0, dist));
        vSplash = 1.0;
        return;
    }
    // a streak: the drop's path past the camera in 1/30 s, 0.25-1.2 m
    vec3 v = vec3(uDrop.y, -sp, uDrop.z) - uCam;
    float vl = max(length(v), 1e-3);
    vec3 tail = p - v / vl * clamp(vl / 30.0, 0.25, 1.2);
    vec4 ch = uVp * vec4(p, 1.0), ct = uVp * vec4(tail, 1.0);
    if (ch.w < 0.3 || ct.w < 0.3 || hidden(ch)) return;
    vec2 nh = ch.xy / ch.w, nt = ct.xy / ct.w;
    if (max(abs(nh.x), abs(nh.y)) > 1.2 && max(abs(nt.x), abs(nt.y)) > 1.2) return;
    vL = lightAt(nh);
    if (uBarrel >= 0.0) {
        nh = unbarrel(nh, uBarrel);
        nt = unbarrel(nt, uBarrel);
    }
    vec2 sh = nh * 0.5 * uView.xy, st = nt * 0.5 * uView.xy;
    vec2 ax = st - sh;
    float al = length(ax);
    vec2 dir = al > 1e-3 ? ax / al : vec2(0.0, 1.0);
    float wpx = clamp(9.0 / ch.w, 0.7, 2.2) * max(1.0, uView.y / 540.0);  // as thick on a 1080-line phone as at 540
    vec2 q = (c.y < 0.0 ? sh : st) + vec2(-dir.y, dir.x) * (c.x * wpx);
    gl_Position = vec4(q * 2.0 / uView.xy, 0.0, 1.0);
    vA = uView.w * (1.0 - smoothstep(0.55 * kR, kR, hd)) * smoothstep(0.6, 1.8, ch.w);
}
)";
// "screen" blended (GL_ONE, GL_ONE_MINUS_SRC_COLOR): what is behind a streak only ever gets lighter
const char* kFs = R"(#version 300 es
precision mediump float;
in vec2 vQ;
in float vA;
in vec3 vL;
flat in float vSplash;
layout(location=0) out vec4 o;
void main() {
    float a;
    if (vSplash > 0.5) {
        float r = length(vQ);
        a = (1.0 - smoothstep(0.75, 1.0, r)) * smoothstep(0.2, 0.6, r);
    } else {
        a = (1.0 - vQ.x * vQ.x) * (1.0 - smoothstep(0.5, 1.0, abs(vQ.y)));
    }
    o = vec4(vL * (a * vA), 1.0);
}
)";

// ---- the picture: the frame a quarter of its size (4 x 4 pixels averaged by four bilinear taps), with mips ----
const char* kCopyVs = R"(#version 300 es
out vec2 vUv;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    vUv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";
const char* kCopyFs = R"(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uSrc;
layout(location=0) out vec4 o;
void main() {
    vec2 h = 1.0 / vec2(textureSize(uSrc, 0));  // a texel: the four taps together cover 4 x 4 of them
    o = vec4(0.25 * (texture(uSrc, vUv + vec2(-h.x, -h.y)).rgb + texture(uSrc, vUv + vec2(h.x, -h.y)).rgb +
                     texture(uSrc, vUv + vec2(-h.x, h.y)).rgb + texture(uSrc, vUv + vec2(h.x, h.y)).rgb), 1.0);
}
)";
// The quarter-size texture with its mips and its framebuffer for a w x h picture (false: none on this GPU)
inline bool picEnsure(int w, int h) {
    if (gPicFailed) return false;
    if (w == gPicW && h == gPicH && gPicTex && glIsTexture(gPicTex) && gPicFbo && glIsFramebuffer(gPicFbo)) return true;
    GLint tex = 0, fb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    if (gPicTex) glDeleteTextures(1, &gPicTex);
    if (gPicFbo) glDeleteFramebuffers(1, &gPicFbo);
    int levels = 1;
    while (((w > h ? w : h) >> levels) > 0) ++levels;
    glGenTextures(1, &gPicTex);
    glBindTexture(GL_TEXTURE_2D, gPicTex);
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &gPicFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gPicFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gPicTex, 0);
    gPicFailed = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    gPicW = w, gPicH = h;
    gPicFrame = ~0u;
    if (gPicFailed) LOG("rain: no picture for the drops and streaks (the copy's framebuffer is incomplete)");
    return !gPicFailed;
}
// Its level 0 just written: the mips from it
inline void picMade(unsigned frame, int src) {
    GLint active = 0, tex = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glBindTexture(GL_TEXTURE_2D, gPicTex);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    glActiveTexture((GLenum)active);
    gPicFrame = frame;
    gPicSrc = src;
}

// ---- drops on the lens (v96) ----
// The map, summed over the drops: their bump (lensdrops.h pack: kPeak times the radius, a smooth bump: where the
// sum passes kDropT a drop shows, and near drops join), where in its drop each point is (weighted by the bump, as
// 0.5 + 0.5 q: the drop's surface, as raindrop-fx's normal map) and its radius (x 20, for the RGBA8 map's range)
const char* kMapVs = R"(#version 300 es
precision highp float;
layout(location=0) in vec4 aC;  // centre (lens units), its sprite's half axes along and across its major axis
layout(location=1) in vec4 aU;  // that axis (unit), its peak, its radius
uniform vec2 uLens;             // lens units to the map's clip space: 2 / aspect, 2
out vec2 vQ;
flat out vec4 vP;
void main() {
    int k = gl_VertexID;
    vec2 c = vec2(k == 1 || k == 2 || k == 4 ? 1.0 : -1.0, k == 2 || k == 4 || k == 5 ? 1.0 : -1.0);
    vQ = c;
    vP = vec4(aU.zw, aU.xy);
    vec2 p = aC.xy + aU.xy * (c.x * aC.z) + vec2(-aU.y, aU.x) * (c.y * aC.w);
    gl_Position = vec4(p * uLens - 1.0, 0.0, 1.0);
}
)";
const char* kMapFs = R"(#version 300 es
precision highp float;
in vec2 vQ;
flat in vec4 vP;
layout(location=0) out vec4 o;
void main() {
    float b = max(1.0 - dot(vQ, vQ), 0.0);
    float f = vP.x * b * b;
    vec2 q = vQ.x * vP.zw + vQ.y * vec2(-vP.w, vP.z);  // in the lens's frame
    o = vec4(f, f * (0.5 + 0.5 * q), f * vP.y * 20.0);
}
)";
// Over the finished picture: the drops where the summed bumps pass the threshold, each the picture seen through
// it (its surface a sphere's cap from where in it a point is: upside down and small), darker at its rim, lit at
// its top left (raindrop-fx's light), a glint; nothing elsewhere. One read of the map; the picture read at the
// mip the drop's shrinking calls for.
const char* kComposeFs = R"(#version 300 es
precision highp float;
in vec2 vUv;
uniform highp sampler2D uMap;   // the drops summed (RGBA16F: past 1 where they overlap)
uniform mediump sampler2D uPic;
uniform vec4 uP;   // the picture's aspect, the threshold, the shift at the rim, more by thickness (heights)
uniform float uPicPx;  // the picture's texels a screen pixel (0.25)
layout(location=0) out vec4 o;
void main() {
    vec4 m = texture(uMap, vUv);
    if (m.r < uP.y) discard;
    vec2 q = (2.0 * m.gb - m.r) / m.r;
    float qq = min(dot(q, q), 0.96);
    vec3 n = vec3(q, sqrt(1.0 - qq));
    float shift = uP.z + uP.w * m.r;
    float r = max(m.a / (20.0 * m.r), 0.001);
    float lod = max(log2(max(shift / r * uPicPx, 1.0)) - 1.0, 0.0);
    vec3 c = textureLod(uPic, vUv - q * shift * vec2(1.0 / uP.x, 1.0), lod).rgb * 1.04;
    vec3 mean = textureLod(uPic, vec2(0.5), 16.0).rgb;
    float tilt = sqrt(qq);
    // the rim: the light from behind bent away, darkest at its bottom (no sky's light comes through there)
    c *= 1.0 - 0.5 * smoothstep(0.55, 0.92, tilt) * (0.55 + 0.45 * max(-q.y / max(tilt, 1e-3), 0.0));
    vec3 L = normalize(vec3(-0.45, 0.75, 0.6));
    c += (max(dot(n, L), 0.0) - 0.75) * 0.12 * mean;
    c += pow(max(dot(n, normalize(L + vec3(0.0, 0.0, 1.0))), 0.0), 80.0) * 0.8 * (mean + 0.05);
    o = vec4(max(c, vec3(0.0)), smoothstep(uP.y, uP.y * 1.6, m.r));
}
)";

// Are drops on the lens to be drawn this frame? the streaks? either needs the picture
inline bool dropsWanted() { return gSim.n > 0 && gShowDrops && gCovered != 2; }
inline bool streaksWanted() { return gShowStreaks && wx::g.rain > 0; }
inline bool pictureWanted() { return dropsWanted() || streaksWanted(); }
// Is anything of the rain drawn or wetted this frame (the GPU timer's rain part, fp_shim.cpp)?
inline bool active() { return wx::g.rain > 0 || wx::g.wet > 0.002f || wx::g.puddles > 0.002f || dropsWanted(); }

// Is the eye under cover? fp_shim.cpp: 2 the inside view (no lens: the drops go at once, no rain in the cab),
// 1 the map over the eye (no new drops), 0 open to the rain.
int (*gEyeCovered)(const float* eye);
const float kCabClear = 1.4f;  // m round the eye in the inside view: the cab's own air, rain-free

inline float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void unit3(float* a) {
    const float l = sqrtf(dot3(a, a));
    if (l > 1e-9f) a[0] /= l, a[1] /= l, a[2] /= l;
}

// Once a frame, before they are drawn: the drops' step. The camera's axes from its view-projection's rows (no
// jitter in it): the world's down along the lens, the air it meets (its velocity, smoothed over 0.3 s): head-on
// where it looks, across it right and up. pv: the picture's viewport (its aspect)
inline void dropsFrame(unsigned frame, const GLint* pv) {
    if (gSimFrame == frame) return;
    gSimFrame = frame;
    const double now = rnow();
    const float dt = gSimAt < 0 ? 0.0f : (float)fmin(0.1, fmax(0.0, now - gSimAt));
    gSimAt = now;
    if (pv && pv[2] > 8 && pv[3] > 8) gAspect = (float)pv[2] / (float)pv[3];
    if (gFrame == frame) {
        const float* m = gVp;
        float r[3] = {m[0], m[4], m[8]}, u[3] = {m[1], m[5], m[9]}, f[3] = {m[3], m[7], m[11]};
        unit3(r), unit3(u), unit3(f);
        memcpy(gRight, r, sizeof r), memcpy(gUp, u, sizeof u), memcpy(gFwd, f, sizeof f);
    }
    gCovered = gEyeCovered && gHaveEye ? gEyeCovered(gEye) : 0;
    if (gCovered == 2) gSim.n = 0;
    const float k = fminf(1.0f, dt / 0.3f);
    for (int i = 0; i < 3; ++i) gAirV[i] += (gCamV[i] - gAirV[i]) * k;
    ldrop::Input in;
    in.aspect = gAspect;
    in.rain = wx::g.rain;
    in.open = gCovered == 0;
    in.gx = -gRight[1], in.gy = -gUp[1];
    if (gAirOverride >= 0) {
        in.head = gAirOverride;
    } else {
        in.head = dot3(gAirV, gFwd);
        in.latx = -dot3(gAirV, gRight), in.laty = -dot3(gAirV, gUp);
    }
    // how much rain reaches the lens: facing the rain's fall past it, and faster into it
    const float v[3] = {kWindX - gAirV[0], -kFall - gAirV[1], kWindZ - gAirV[2]};
    const float vl = sqrtf(dot3(v, v));
    const float facing = vl > 1e-3f ? -dot3(gFwd, v) / vl : 0.0f;
    in.rate = (0.45f + 0.55f * fmaxf(0.0f, facing)) * fminf(2.5f, fmaxf(1.0f, vl / kFall));
    gAirHead = in.head, gAirLat[0] = in.latx, gAirLat[1] = in.laty;
    ldrop::step(gSim, in, dt);
}

// The harness ("rain drops <big> [tiny]"): the lens holds just these for 30 s; none: cleared, the rain's own come
inline int seedDrops(int big, int tiny) {
    ldrop::seed(gSim, big, tiny, gAspect, big + tiny > 0 ? 30.0f : 0.0f);
    return gSim.n;
}

inline bool ready() {
    if (gTried) return gOk && glIsProgram(gProg);
    gTried = true;
    auto link = [](const char* vsSrc, const char* fsSrc) -> GLuint {
        GLuint vs = clgl::shader(GL_VERTEX_SHADER, vsSrc), fs = clgl::shader(GL_FRAGMENT_SHADER, fsSrc), p = 0;
        if (vs && fs) {
            p = glCreateProgram();
            glAttachShader(p, vs);
            glAttachShader(p, fs);
            glLinkProgram(p);
            GLint ok = 0;
            glGetProgramiv(p, GL_LINK_STATUS, &ok);
            if (!ok) {
                char log[512] = "";
                glGetProgramInfoLog(p, sizeof log, nullptr, log);
                LOG("rain: a program did not link: %s", log);
                glDeleteProgram(p);
                p = 0;
            }
        }
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return p;
    };
    gProg = link(kVs, kFs);
    gCopyProg = link(kCopyVs, kCopyFs);
    gMapProg = link(kMapVs, kMapFs);
    gComposeProg = link(kCopyVs, kComposeFs);
    gOk = gProg != 0;
    if (gOk) {
        static const char* names[16] = {"uDepth", "uCover", "uVp", "uEye", "uView", "uDepthAB", "uCoverXf", "uCoverZ",
                                        "uDrop", "uCam", "uBarrel", "uCol", "uClear", "uPic", "uPicOk", ""};
        for (int i = 0; i < 15; ++i) gLoc[i] = glGetUniformLocation(gProg, names[i]);
        if (gCopyProg) gCopyLoc = glGetUniformLocation(gCopyProg, "uSrc");
        if (gMapProg) gMapLoc = glGetUniformLocation(gMapProg, "uLens");
        if (gComposeProg) {
            static const char* cn[4] = {"uMap", "uPic", "uP", "uPicPx"};
            for (int i = 0; i < 4; ++i) gComposeLoc[i] = glGetUniformLocation(gComposeProg, cn[i]);
        }
        glGenVertexArrays(1, &gVao);
        // the barrel pass's input read through our own filter, whatever the engine set on it
        glGenSamplers(1, &gSampler);
        glSamplerParameteri(gSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(gSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(gSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(gSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        // the drops' per-drop buffer: two vec4 each (lensdrops.h pack)
        if (gMapProg && gComposeProg) {
            GLint vao = 0, buf = 0;
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buf);
            glGenBuffers(1, &gInstBuf);
            glGenVertexArrays(1, &gDropVao);
            glBindVertexArray(gDropVao);
            glBindBuffer(GL_ARRAY_BUFFER, gInstBuf);
            glBufferData(GL_ARRAY_BUFFER, sizeof gInst, nullptr, GL_STREAM_DRAW);
            for (GLuint a = 0; a < 2; ++a) {
                glEnableVertexAttribArray(a);
                glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void*)(a * 4 * sizeof(float)));
                glVertexAttribDivisor(a, 1);
            }
            glBindVertexArray((GLuint)vao);
            glBindBuffer(GL_ARRAY_BUFFER, (GLuint)buf);
        } else {
            LOG("rain: no drops on the lens (their programs did not build)");
        }
    } else {
        LOG("rain: none (a program did not build)");
    }
    return gOk;
}

// The drop map for a picture w x h (half its size from 720 lines up): RGBA16F, else RGBA8 (false: none)
inline bool mapEnsure(int w, int h) {
    if (gMapFailed || !gMapProg || !gComposeProg) return false;
    if (h >= 720) w /= 2, h /= 2;
    if (w == gMapW && h == gMapH && gMapTex && glIsTexture(gMapTex) && gMapFbo && glIsFramebuffer(gMapFbo)) return true;
    GLint tex = 0, fb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    if (gMapTex) glDeleteTextures(1, &gMapTex);
    if (gMapFbo) glDeleteFramebuffers(1, &gMapFbo);
    gMapTex = gMapFbo = 0;
    gMapFmt = 0;
    for (int fmt = 1; fmt <= 2 && !gMapFmt; ++fmt) {
        glGenTextures(1, &gMapTex);
        glBindTexture(GL_TEXTURE_2D, gMapTex);
        glTexStorage2D(GL_TEXTURE_2D, 1, fmt == 1 ? GL_RGBA16F : GL_RGBA8, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &gMapFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gMapFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gMapTex, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            gMapFmt = fmt;
        } else {
            glDeleteFramebuffers(1, &gMapFbo);
            glDeleteTextures(1, &gMapTex);
            gMapTex = gMapFbo = 0;
        }
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    gMapW = w, gMapH = h;
    gMapFailed = !gMapFmt;
    if (gMapFailed) LOG("rain: no drops on the lens (their map's framebuffer is incomplete)");
    return !gMapFailed;
}

// This frame's drop map for a picture w x h, and the drops' extent (for the compose's scissor)
inline void mapRender(unsigned frame, int w, int h) {
    gMapN = 0;
    gMapFrame = frame;
    if (!dropsWanted() || !mapEnsure(w, h)) return;
    const int n = ldrop::pack(gSim, gInst);
    if (n <= 0) return;
    float b[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < n; ++i) {
        const float* o = gInst + 8 * i;
        const float e = fmaxf(o[2], o[3]);
        b[0] = fminf(b[0], o[0] - e), b[1] = fminf(b[1], o[1] - e);
        b[2] = fmaxf(b[2], o[0] + e), b[3] = fmaxf(b[3], o[1] + e);
    }
    memcpy(gMapBox, b, sizeof b);
    Gl st;
    st.save();
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gMapFbo);
    glViewport(0, 0, gMapW, gMapH);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(gMapProg);
    glUniform2f(gMapLoc, 2.0f / gAspect, 2.0f);
    glBindVertexArray(gDropVao);
    glBindBuffer(GL_ARRAY_BUFFER, gInstBuf);
    glBufferSubData(GL_ARRAY_BUFFER, 0, n * 8 * sizeof(float), gInst);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, n);
    st.restore();
    gMapN = n;
}

// The engine's barrel pass (tonemap + barrel, native/barrel.h) is about to draw the finished picture (its
// uTexture) to the screen: the picture is made from that texture now, before anything of this frame is on the
// screen, and the drop map drawn, so neither needs the screen later (on a tiled phone GPU a mid-frame copy is a
// flush). cur: the engine's program, the barrel pass's (flare_gl.h); vp: the viewport it draws with.
inline void beforeBarrel(GLuint cur, const GLint* vp, unsigned frame) {
    dropsFrame(frame, vp);
    if (!pictureWanted() || !ready() || !gCopyProg || !cur || vp[2] < 8 || vp[3] < 8) return;
    if (cur != gBarrelTexProg) gBarrelTexProg = cur, gBarrelTexLoc = glGetUniformLocation(cur, "uTexture");
    if (gBarrelTexLoc < 0) return;
    GLint unit = 0, active = 0, src = 0;
    glGetUniformiv(cur, gBarrelTexLoc, &unit);
    if (unit < 0 || unit > 31) return;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0 + unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &src);
    glActiveTexture((GLenum)active);
    if (!src || !picEnsure(vp[2] / 4, vp[3] / 4)) return;
    Gl st;
    st.save();
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gPicFbo);
    glViewport(0, 0, gPicW, gPicH);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(gCopyProg);
    glUniform1i(gCopyLoc, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)src);
    glBindSampler(0, gSampler);
    glBindVertexArray(gVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    st.restore();
    picMade(frame, 1);
    mapRender(frame, vp[2], vp[3]);
}

// The streaks' light without a picture: the sky's by day, dim at night (the frame is tone-mapped already)
inline void streakColour(const float* env, float* col) {
    const float day = 1.0f - (flgl::gainOf(env) - 0.25f) / 0.75f;
    const float l = 0.05f + 0.25f * fmaxf(0.0f, fminf(1.0f, day));
    col[0] = l * 0.95f, col[1] = l * 0.98f, col[2] = l;
}

// The drops over the picture (its framebuffer bound), within their extent
inline void compose(const GLint* pv) {
    if (gMapN <= 0 || !gComposeProg || gPicFrame == ~0u) return;
    const float sx = (float)pv[2] / gAspect, sy = (float)pv[3];  // a lens unit in pixels
    int x0 = pv[0] + (int)floorf(gMapBox[0] * sx) - 2, y0 = pv[1] + (int)floorf(gMapBox[1] * sy) - 2;
    int x1 = pv[0] + (int)ceilf(gMapBox[2] * sx) + 2, y1 = pv[1] + (int)ceilf(gMapBox[3] * sy) + 2;
    x0 = x0 < pv[0] ? pv[0] : x0, y0 = y0 < pv[1] ? pv[1] : y0;
    x1 = x1 > pv[0] + pv[2] ? pv[0] + pv[2] : x1, y1 = y1 > pv[1] + pv[3] ? pv[1] + pv[3] : y1;
    if (x1 <= x0 || y1 <= y0) return;
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, y0, x1 - x0, y1 - y0);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(gComposeProg);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gPicTex);
    glBindSampler(1, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gMapTex);
    glBindSampler(0, 0);
    glUniform1i(gComposeLoc[0], 0);
    glUniform1i(gComposeLoc[1], 1);
    glUniform4f(gComposeLoc[2], gAspect, kDropT, kRefract, kRefractThick);
    glUniform1f(gComposeLoc[3], (float)gPicH / (float)pv[3]);
    glBindVertexArray(gVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_SCISSOR_TEST);
    gDropsDrawn = gMapN;
}

// Over the finished frame (its framebuffer bound), before the flares: the streaks, the splashes, then the drops
// on the lens. frame: gSwaps; picVp: the picture's viewport (flare_gl.h's), null: the current one.
inline void draw(unsigned frame, const float* env, const GLint* picVp) {
    gStreaks = gDropsDrawn = 0;
    GLint view[4];
    glGetIntegerv(GL_VIEWPORT, view);
    const bool barrel = flgl::gBarrelAt == frame;
    const GLint* pv = barrel && flgl::gBarrelScreen ? flgl::gBarrelVp : picVp ? picVp : view;
    dropsFrame(frame, pv);
    const int nStreaks = gShowStreaks ? (int)(fminf(1.0f, fmaxf(0.0f, wx::g.rain)) * kMaxStreaks + 0.5f) : 0;
    if (nStreaks <= 0 && !dropsWanted()) { gWhy = 3; return; }
    if (!ready()) { gWhy = 1; return; }
    const bool haveDepth = gFrame == frame && gDepth && glIsTexture(gDepth);
    if (nStreaks > 0 && !haveDepth) gWhy = 2;
    Gl st;
    st.save();
    // no barrel pass this frame: the picture copied from the frame so far, every other frame (the drops shrink
    // it, the streaks blur it: a frame old does not show), and the drop map drawn now
    if (pv[2] > 8 && pv[3] > 8 && gPicFrame != frame &&
        (gPicFrame == ~0u || frame - gPicFrame >= 2 || gPicW != pv[2] / 4 || gPicH != pv[3] / 4) && picEnsure(pv[2] / 4, pv[3] / 4)) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)st.fb);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gPicFbo);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(pv[0], pv[1], pv[0] + pv[2], pv[1] + pv[3], 0, 0, gPicW, gPicH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)st.fb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)st.rfb);
        picMade(frame, 2);
    }
    if (gMapFrame != frame && pv[2] > 8 && pv[3] > 8) mapRender(frame, pv[2], pv[3]);
    const bool pic = gPicFrame != ~0u && gPicW == pv[2] / 4 && gPicH == pv[3] / 4 && frame - gPicFrame <= 2u;
    glBindVertexArray(gVao);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glViewport(pv[0], pv[1], pv[2], pv[3]);
    if (nStreaks > 0 && haveDepth) {
        const float* m = gVp;
        const float r3l = m[3] * m[3] + m[7] * m[7] + m[11] * m[11];
        const float a = r3l > 1e-12f ? (m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / r3l : 0.0f, b = m[14] - a * m[15];
        const float p11 = r3l > 1e-12f ? sqrtf((m[1] * m[1] + m[5] * m[5] + m[9] * m[9]) / r3l) : 1.0f;
        float col[3];
        streakColour(env, col);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE);  // screen: only ever lighter
        glUseProgram(gProg);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, pic ? gPicTex : 0);
        glBindSampler(2, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, wx::g.coverOn ? wx::g.coverTex : 0);
        glBindSampler(1, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gDepth);
        glBindSampler(0, 0);
        glUniform1i(gLoc[0], 0);
        glUniform1i(gLoc[1], 1);
        glUniformMatrix4fv(gLoc[2], 1, GL_FALSE, m);
        glUniform3fv(gLoc[3], 1, gEye);
        glUniform4f(gLoc[4], (float)pv[2], (float)pv[3], p11, 0.2f + 0.25f * wx::g.rain);
        glUniform2f(gLoc[5], a, b);
        glUniform4f(gLoc[6], wx::g.cover[0], wx::g.cover[1], wx::g.cover[2], wx::g.cover[3]);
        glUniform2f(gLoc[7], wx::g.coverRange, wx::g.coverOn ? 1.0f : 0.0f);
        glUniform4f(gLoc[8], kFall, kWindX, kWindZ, (float)wx::g.time);
        glUniform3fv(gLoc[9], 1, gCamV);
        glUniform1f(gLoc[10], barrel ? flgl::gBarrel : -1.0f);
        glUniform3fv(gLoc[11], 1, col);
        glUniform1f(gLoc[12], gCovered == 2 ? kCabClear : 0.0f);
        glUniform1i(gLoc[13], 2);
        glUniform1f(gLoc[14], pic ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6 * nStreaks);
        gStreaks = nStreaks;
        gWhy = 0;
    }
    if (dropsWanted() && pic && gMapFrame == frame) compose(pv);
    st.restore();
}

}  // namespace rngl
