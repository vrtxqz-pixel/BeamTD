// Rain (v95), over a BeamNG map or a Teardown level, as cheap as it can be: no particle is moved on the CPU.
// - The cover map: once the eye moves 6 m or every second, the highest thing over each point within 32 m of
//   the eye (the map's terrain and meshes, the cars), drawn from straight above into a 256 x 256 depth texture
//   (the shadow maps' own casters, fp_shim.cpp). The map's G-buffer pass reads it (weather.h wxOpen: dry under
//   a roof, a canopy, a car), the rain stops on it and splashes there.
// - The streaks: one draw of up to kMaxStreaks thin quads round the eye, each drop's place worked out in the
//   vertex shader from its number and the time (a grid 2 x kR wide anchored in the world, falling and wrapping
//   kH high), hidden where the frame shows something nearer (its depth) or under the cover map's surface. A drop
//   that went under it is a splash there for 0.12 s. Each streak is its drop's path past the camera in 1/30 s.
//   Drawn over the finished frame (after the anti-aliasing, like the flares: flare_gl.h), under the HUD.
// - Drops on the lens: up to kMaxDrops, each a little upside-down fisheye of what is round it (a quarter-size
//   copy of the frame), darker at its rim, lit at its top; more of them facing into the rain or driving into it,
//   none under a roof or inside a car; big ones slide down.
// - Teardown levels: the engine's own wet voxels (VoxelRenderer's wetness and puddles, read by its G-buffer
//   shader: the level's environment 30-32, copied at load), written each frame while it rains (64-bit builds).
// Every GL state it touches is put back. A new GL context (h_createCtx) calls forget().
#pragma once
#include "weather.h"

namespace rngl {

const int kCoverRes = 256;
const float kCoverHalf = 32.0f, kCoverUp = 40.0f, kCoverRange = 100.0f;
const int kMaxStreaks = 4000, kMaxDrops = 80;
const float kFall = 9.0f;                   // m/s, a heavy rain's drops
const float kWindX = 0.9f, kWindZ = 0.4f;   // m/s: a light slant
const size_t kVrWet = 0x13c;                // VoxelRenderer (64-bit): wetness, puddle amount, puddle frequency

// ---- GL objects and stats ----
GLuint gCoverTex, gCoverFbo, gProg, gDropProg, gVao, gPicTex, gPicFbo;
int gPicW, gPicH;
bool gTried, gOk, gCoverFailed, gPicFailed;
GLint gLoc[14], gDropLoc[4];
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
// the drops' picture: where this frame's came from (1 the barrel pass's input before it drew, 2 a copy of the
// finished frame, 0 none) and the frame it was made in
int gPicSrc;
unsigned gPicFrame = ~0u;
GLuint gCopyProg, gSampler;
GLint gCopyLoc = -1;
GLuint gBarrelTexProg;
GLint gBarrelTexLoc = -1;

inline void forget() {
    gCoverTex = gCoverFbo = gProg = gDropProg = gVao = gPicTex = gPicFbo = 0;
    gCopyProg = gSampler = 0;
    gCopyLoc = -1;
    gBarrelTexProg = 0;
    gBarrelTexLoc = -1;
    gPicW = gPicH = 0;
    gTried = gOk = gCoverFailed = gPicFailed = false;
    gDepth = 0;
    gFrame = gPicFrame = ~0u;
    wx::g.coverOn = false;
    wx::g.coverTex = 0;
}

// ---- the state over time (once a drawn frame, before the world) ----
int gSeenLoads = -1;
inline void step(int loads) {
    const double now = nowSec();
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
    const double now = nowSec();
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
    gCoverMs = (float)((nowSec() - now) * 1000.0);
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
        const double now = nowSec();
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
out vec2 vQ;
out float vA;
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
void main() {
    int i = gl_VertexID / 6, k = gl_VertexID - i * 6;
    vec2 c = vec2(k == 1 || k == 2 || k == 4 ? 1.0 : -1.0, k == 2 || k == 4 || k == 5 ? 1.0 : -1.0);
    vQ = c;
    vA = 0.0;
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
const char* kFs = R"(#version 300 es
precision mediump float;
in vec2 vQ;
in float vA;
flat in float vSplash;
uniform vec3 uCol;
layout(location=0) out vec4 o;
void main() {
    float a;
    if (vSplash > 0.5) {
        float r = length(vQ);
        a = (1.0 - smoothstep(0.75, 1.0, r)) * smoothstep(0.2, 0.6, r);
    } else {
        a = (1.0 - vQ.x * vQ.x) * (1.0 - smoothstep(0.5, 1.0, abs(vQ.y)));
    }
    o = vec4(uCol, a * vA);
}
)";

// ---- drops on the lens ----
const char* kDropVs = R"(#version 300 es
precision highp float;
uniform vec4 uD[80];   // centre (0..1 of the picture), radius (of its height), opacity
uniform vec2 uAspect;  // the picture's width / height
out vec2 vP;
flat out vec4 vD;
void main() {
    int i = gl_VertexID / 6, k = gl_VertexID - i * 6;
    vec2 c = vec2(k == 1 || k == 2 || k == 4 ? 1.0 : -1.0, k == 2 || k == 4 || k == 5 ? 1.0 : -1.0);
    vec4 d = uD[i];
    vP = c;
    vD = d;
    gl_Position = d.w <= 0.0 ? vec4(0.0, 0.0, 2.0, 1.0)
                             : vec4(d.xy * 2.0 - 1.0 + c * vec2(d.z / uAspect.x, d.z) * 2.0, 0.0, 1.0);
}
)";
const char* kDropFs = R"(#version 300 es
precision mediump float;
in vec2 vP;
flat in vec4 vD;
uniform sampler2D uPic;  // the frame so far, a quarter of its size
uniform highp vec2 uAspect;  // highp as in the vertex shader: a uniform's precision must match across stages
layout(location=0) out vec4 o;
void main() {
    float r2 = dot(vP, vP);
    if (r2 >= 1.0) discard;
    float r = sqrt(r2);
    // A drop on the lens is a little fisheye (what is round it, upside down and squeezed into it) far out of focus:
    // it sits on the lens. So a wide, soft blur of the quarter-size frame, a touch brighter (the water gathers the
    // light), its edge fading out with no ring, a faint glint (the user's reference picture: soft pale blobs).
    vec2 asp = vec2(1.0 / uAspect.x, 1.0);
    vec2 uv = vD.xy - vP * vD.z * asp * 2.2;
    vec2 b = vD.z * asp * 0.6;
    vec3 c = 0.2 * (texture(uPic, uv).rgb + texture(uPic, uv + b * vec2(1.0, 0.6)).rgb + texture(uPic, uv + b * vec2(-1.0, 0.6)).rgb +
                    texture(uPic, uv + b * vec2(0.6, -1.0)).rgb + texture(uPic, uv + b * vec2(-0.6, -1.0)).rgb);
    c = c * 1.08 + 0.03;
    c *= 1.0 - 0.18 * smoothstep(0.55, 1.0, r);
    c += vec3(0.12) * (1.0 - smoothstep(0.0, 0.35, length(vP - vec2(-0.25, 0.4))));
    o = vec4(c, vD.w * (1.0 - smoothstep(0.55, 1.0, r)));
}
)";

struct Drop { float x, y, r, age, life, slide; };
Drop gDrops[kMaxDrops];
int gNDrops;
float gDropCarry;
uint32_t gDropSeed = 12345u;
inline float drnd() { gDropSeed = gDropSeed * 1664525u + 1013904223u; return (float)(gDropSeed >> 8) * (1.0f / 16777216.0f); }

// ---- the drops' picture: the frame a quarter of its size (4 x 4 pixels averaged by four bilinear taps) ----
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
// The quarter-size texture and its framebuffer for a w x h picture (false: none on this GPU)
inline bool picEnsure(int w, int h) {
    if (gPicFailed) return false;
    if (w == gPicW && h == gPicH && gPicTex && glIsTexture(gPicTex) && gPicFbo && glIsFramebuffer(gPicFbo)) return true;
    GLint tex = 0, fb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    if (gPicTex) glDeleteTextures(1, &gPicTex);
    if (gPicFbo) glDeleteFramebuffers(1, &gPicFbo);
    glGenTextures(1, &gPicTex);
    glBindTexture(GL_TEXTURE_2D, gPicTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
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
    if (gPicFailed) LOG("rain: no drops on the lens (the copy's framebuffer is incomplete)");
    return !gPicFailed;
}

// Are drops on the lens to be drawn this frame (their picture wanted)?
inline bool dropsWanted() { return gNDrops > 0 && gShowDrops && gCovered != 2; }
// Is anything of the rain drawn or wetted this frame (the GPU timer's rain part, fp_shim.cpp)?
inline bool active() { return wx::g.rain > 0 || wx::g.wet > 0.002f || wx::g.puddles > 0.002f || dropsWanted(); }

// The engine's barrel pass (tonemap + barrel, native/barrel.h) is about to draw the finished picture (its
// uTexture) to the screen: the drops' picture is made from that texture now, before anything of this frame
// is on the screen, so the drops need no copy of the screen later (on a tiled phone GPU a mid-frame copy is a
// flush). cur: the engine's program, the barrel pass's (flare_gl.h); vp: the viewport it draws with.
inline void beforeBarrel(GLuint cur, const GLint* vp, unsigned frame) {
    if (!dropsWanted() || !gOk || !gCopyProg || !cur || vp[2] < 8 || vp[3] < 8) return;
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
    GLint view[4], fb = 0, rfb = 0, vao = 0, t0 = 0, s0 = 0;
    glGetIntegerv(GL_VIEWPORT, view);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    const GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
                    scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean mask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t0);
    glGetIntegerv(GL_SAMPLER_BINDING, &s0);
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
    glBindTexture(GL_TEXTURE_2D, (GLuint)src);
    glBindSampler(0, gSampler);
    glBindVertexArray(gVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray((GLuint)vao);
    glBindSampler(0, (GLuint)s0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)t0);
    glActiveTexture((GLenum)active);
    glUseProgram(cur);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    if (stencil) glEnable(GL_STENCIL_TEST);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (blend) glEnable(GL_BLEND);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    glViewport(view[0], view[1], view[2], view[3]);
    gPicFrame = frame;
    gPicSrc = 1;
}

// The drops' life over dt: new ones at the rain's rate times how much the lens faces the rain falling past it
// (fwd: the camera's forward), none under cover; big ones slide down after half a second.
inline void dropsStep(float dt, const float* fwd, bool open) {
    dt = fminf(fmaxf(dt, 0.0f), 0.25f);
    int n = 0;
    for (int i = 0; i < gNDrops; ++i) {
        Drop d = gDrops[i];
        d.age += dt;
        if (d.age > 0.5f && d.r > 0.012f) d.y -= d.slide * dt;
        if (d.age < d.life && d.y > -0.05f) gDrops[n++] = d;
    }
    gNDrops = n;
    if (wx::g.rain <= 0 || !open) return;
    float v[3] = {kWindX - gCamV[0], -kFall - gCamV[1], kWindZ - gCamV[2]};
    const float vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const float facing = vl > 1e-3f ? -(fwd[0] * v[0] + fwd[1] * v[1] + fwd[2] * v[2]) / vl : 0.0f;
    const float rate = wx::g.rain * 26.0f * (0.45f + 0.55f * fmaxf(0.0f, facing)) * fminf(2.0f, fmaxf(1.0f, vl / kFall));
    gDropCarry += rate * dt;
    while (gDropCarry >= 1.0f) {
        gDropCarry -= 1.0f;
        if (gNDrops == kMaxDrops) continue;
        Drop d;
        const float s = drnd();
        d.r = 0.007f + 0.02f * s * s;
        d.x = drnd(), d.y = 0.05f + 0.95f * drnd();
        d.age = 0, d.life = 1.5f + 3.5f * drnd();
        d.slide = 0.02f + 0.06f * drnd();
        gDrops[gNDrops++] = d;
    }
}

inline bool ready() {
    if (gTried) return gOk && glIsProgram(gProg) && glIsProgram(gDropProg);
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
    gDropProg = link(kDropVs, kDropFs);
    gCopyProg = link(kCopyVs, kCopyFs);
    gOk = gProg && gDropProg;
    if (gOk) {
        static const char* names[14] = {"uDepth", "uCover", "uVp", "uEye", "uView", "uDepthAB", "uCoverXf", "uCoverZ", "uDrop", "uCam", "uBarrel", "uCol", "uClear", ""};
        for (int i = 0; i < 13; ++i) gLoc[i] = glGetUniformLocation(gProg, names[i]);
        static const char* dn[4] = {"uD", "uAspect", "uPic", ""};
        for (int i = 0; i < 3; ++i) gDropLoc[i] = glGetUniformLocation(gDropProg, dn[i]);
        if (gCopyProg) gCopyLoc = glGetUniformLocation(gCopyProg, "uSrc");
        glGenVertexArrays(1, &gVao);
        // the barrel pass's input read through our own filter, whatever the engine set on it
        glGenSamplers(1, &gSampler);
        glSamplerParameteri(gSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(gSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(gSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(gSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        LOG("rain: none (a program did not build)");
    }
    return gOk;
}

// The streaks' colour by the light: the sky's light by day, dim at night (the frame is tone-mapped already).
inline void streakColour(const float* env, float* col) {
    const float day = 1.0f - (flgl::gainOf(env) - 0.25f) / 0.75f;
    const float l = 0.2f + 0.65f * fmaxf(0.0f, fminf(1.0f, day));
    col[0] = l * 0.95f, col[1] = l * 0.98f, col[2] = l;
}

// Is the eye under cover? fp_shim.cpp: 2 the inside view (no lens: the drops go at once, no rain in the cab),
// 1 the map over the eye (no new drops), 0 open to the rain.
int (*gEyeCovered)(const float* eye);
const float kCabClear = 1.4f;  // m round the eye in the inside view: the cab's own air, rain-free

// Over the finished frame (its framebuffer bound), before the flares: the streaks, the splashes, then the drops
// on the lens. frame: gSwaps; picVp: the picture's viewport (flare_gl.h's), null: the current one.
inline void draw(unsigned frame, const float* env, const GLint* picVp) {
    gStreaks = gDropsDrawn = 0;
    const double now = nowSec();
    static double lastDraw = -1;
    const float dt = lastDraw < 0 ? 0.0f : (float)(now - lastDraw);
    lastDraw = now;
    float fwd[3] = {0, 0, -1};
    {
        float inv[16];
        if (gFrame == frame && clgl::inverse4(gVp, inv)) {
            // the view's forward: towards the far plane's centre from the eye
            const float fx = inv[8] + inv[12], fy = inv[9] + inv[13], fz = inv[10] + inv[14], fw = inv[11] + inv[15];
            if (fabsf(fw) > 1e-9f && gHaveEye) {
                float d[3] = {fx / fw - gEye[0], fy / fw - gEye[1], fz / fw - gEye[2]};
                const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (l > 1e-6f) fwd[0] = d[0] / l, fwd[1] = d[1] / l, fwd[2] = d[2] / l;
            }
        }
    }
    gCovered = gEyeCovered && gHaveEye ? gEyeCovered(gEye) : 0;
    if (gCovered == 2) gNDrops = 0;
    dropsStep(dt, fwd, gCovered == 0);
    const int nStreaks = gShowStreaks ? (int)(fminf(1.0f, fmaxf(0.0f, wx::g.rain)) * kMaxStreaks + 0.5f) : 0;
    if (nStreaks <= 0 && !dropsWanted()) { gWhy = 3; return; }
    if (!ready()) { gWhy = 1; return; }
    const bool haveDepth = gFrame == frame && gDepth && glIsTexture(gDepth);
    if (nStreaks > 0 && !haveDepth) gWhy = 2;
    GLint view[4], prog = 0, active = 0, vao = 0, t0 = 0, t1 = 0, src[2], dst[2], eq[2], fb = 0, rfb = 0;
    glGetIntegerv(GL_VIEWPORT, view);
    const bool barrel = flgl::gBarrelAt == frame;
    const GLint* pv = barrel && flgl::gBarrelScreen ? flgl::gBarrelVp : picVp ? picVp : view;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
              scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST), mask[4], dmask = GL_TRUE;
    glGetIntegerv(GL_BLEND_SRC_RGB, &src[0]); glGetIntegerv(GL_BLEND_SRC_ALPHA, &src[1]);
    glGetIntegerv(GL_BLEND_DST_RGB, &dst[0]); glGetIntegerv(GL_BLEND_DST_ALPHA, &dst[1]);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq[0]); glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq[1]);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &dmask);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t1);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t0);
    glBindVertexArray(gVao);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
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
        glUseProgram(gProg);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, wx::g.coverOn ? wx::g.coverTex : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gDepth);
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
        glDrawArrays(GL_TRIANGLES, 0, 6 * nStreaks);
        gStreaks = nStreaks;
        gWhy = 0;
    }
    if (dropsWanted() && pv[2] > 8 && pv[3] > 8) {
        // the drops' picture: made from the barrel pass's input this frame (beforeBarrel), else a copy of the
        // frame so far, a quarter of its size, every other frame (the drops blur it: a frame old does not show)
        bool pic = gPicFrame == frame && gPicW == pv[2] / 4 && gPicH == pv[3] / 4;
        if (!pic && gPicFrame != ~0u && frame - gPicFrame == 1u && gPicSrc == 2) pic = true;
        if (!pic && picEnsure(pv[2] / 4, pv[3] / 4)) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)fb);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gPicFbo);
            glBlitFramebuffer(pv[0], pv[1], pv[0] + pv[2], pv[1] + pv[3], 0, 0, gPicW, gPicH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fb);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
            gPicFrame = frame;
            gPicSrc = 2;
            pic = true;
        }
        if (pic) {
            float d[4 * kMaxDrops];
            for (int i = 0; i < gNDrops; ++i) {
                const Drop& q = gDrops[i];
                const float a = fminf(1.0f, q.age / 0.08f) * fminf(1.0f, (q.life - q.age) / 0.5f);
                d[4 * i] = q.x, d[4 * i + 1] = q.y, d[4 * i + 2] = q.r, d[4 * i + 3] = 0.9f * fmaxf(0.0f, a);
            }
            glUseProgram(gDropProg);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, gPicTex);
            glUniform1i(gDropLoc[2], 0);
            glUniform4fv(gDropLoc[0], gNDrops, d);
            glUniform2f(gDropLoc[1], (float)pv[2] / (float)pv[3], 0.0f);
            glDrawArrays(GL_TRIANGLES, 0, 6 * gNDrops);
            gDropsDrawn = gNDrops;
        }
    }
    glViewport(view[0], view[1], view[2], view[3]);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    glDepthMask(dmask);
    if (stencil) glEnable(GL_STENCIL_TEST);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (!blend) glDisable(GL_BLEND);
    glBlendEquationSeparate((GLenum)eq[0], (GLenum)eq[1]);
    glBlendFuncSeparate((GLenum)src[0], (GLenum)dst[0], (GLenum)src[1], (GLenum)dst[1]);
    glBindVertexArray((GLuint)vao);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, (GLuint)t1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)t0);
    glActiveTexture((GLenum)active);
    glUseProgram((GLuint)prog);
}

}  // namespace rngl
