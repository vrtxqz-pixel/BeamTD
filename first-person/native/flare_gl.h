// Light flares (v91): the glare a lit car lamp shows the camera, as BeamNG gives each vehicle light one
// (its props' flareName / flareScale). Drawn over the finished frame before the UI (h_uiBeginFrame, beside
// the held weapon): a soft core, a halo and a thin horizontal streak in the lamp's colour, strongest looking
// straight into the lamp. The lens is tested against this frame's depth (sbgl::gGbDepth, the G-buffer the
// cars were drawn into) in the vertex shader: 9 taps round it, the flare as bright as the share of them that
// leave it in view, so a lens behind a wall or the car's own body shows none. Fainter by day (the engine's
// light and sky light, env 5-7 and 11-13). Nothing without this frame's G-buffer (the mesh renderer,
// Graphics VeryLow). Included by fp_shim.cpp inside its namespace, after daylight_glue.h; its GL names are
// forgotten on a new engine context (h_createCtx, native/glgen.h).
#pragma once

namespace flgl {
const int kMax = 12;
// The flare's quad in its own units: the halo (radius 1) and the core round the middle, the streak to x 3;
// every term reaches 0 inside the quad (v93: the halo was cut at y 1, a faint box the user could see at
// night)
const float kQuadX = 3.0f, kQuadY = 1.7f;
const char* kVs = R"(#version 300 es
precision highp float;
uniform highp sampler2D uDepth;
uniform mat4 uVp;
uniform vec3 uEye;
uniform vec4 uView;     // framebuffer width, height (pixels), the projection's vertical scale, day / night gain
uniform vec2 uDepthAB;  // a scene point's clip w from its window depth z: y / (z * 2 - 1 - x)
uniform int uAll;       // the harness: lenses facing away drawn as if they faced the camera (occlusion alone)
uniform float uBarrel;  // v93: the engine's barrel distortion this frame (its amount; < 0: the pass did not run)
uniform vec4 uAt[12], uDir[12], uCol[12];  // lens xyz, radius (m); facing xyz; rgb, strength
out vec2 vQ;
out vec3 vCol;
out float vHot;
// native/barrel.h inverse() (keep the two alike): the screen point the barrel pass shows q at
vec2 unbarrel(vec2 q, float a) {
    float rq = length(q);
    if (a <= 0.0 || rq < 1e-7) return q;
    float k = 1.0 - 0.1 * a, r = rq / k;
    for (int i = 0; i < 4; ++i) r -= (r * k + 0.05 * a * r * r * r - rq) / (k + 0.15 * a * r * r);
    return q * (r / rq);
}
void main() {
    int i = gl_VertexID / 6, k = gl_VertexID - i * 6;
    vec2 c = vec2(k == 1 || k == 2 || k == 4 ? 1.0 : -1.0, k == 2 || k == 4 || k == 5 ? 1.0 : -1.0);
    vQ = c * vec2(3.0, 1.7);
    vCol = vec3(0.0);
    vHot = 0.0;
    gl_Position = vec4(0.0, 0.0, 2.0, 1.0);  // outside the clip volume: nothing, unless shown below
    vec4 clip = uVp * vec4(uAt[i].xyz, 1.0);
    if (clip.w < 0.1) return;
    vec2 ndc = clip.xy / clip.w;
    if (abs(ndc.x) > 1.1 || abs(ndc.y) > 1.1) return;
    float facing = dot(uDir[i].xyz, normalize(uEye - uAt[i].xyz));
    float f = max(facing, 0.0), look = smoothstep(0.0, 0.8, facing), hot = f * f * f * f;
    if (uAll != 0 && facing <= 0.0) look = hot = 1.0;  // the harness: a lens facing away drawn as if it faced us
    if (look <= 0.0) return;
    ivec2 ds = textureSize(uDepth, 0);
    ivec2 at = ivec2((ndc * 0.5 + 0.5) * vec2(ds));
    float bias = 0.12 + 0.004 * clip.w, seen = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float z = texelFetch(uDepth, clamp(at + ivec2(x, y) * 2, ivec2(0), ds - 1), 0).r;
            float w = z >= 1.0 ? 1e9 : uDepthAB.y / (z * 2.0 - 1.0 - uDepthAB.x);
            seen += w > clip.w - bias ? 1.0 : 0.0;
        }
    float s = uCol[i].a * look * (seen / 9.0) * uView.w;
    if (s < 0.004) return;
    // the lens's glare on screen: its radius at this distance, never under 3 pixels (a far headlight still
    // glares), never over 9 % of the height
    float r = clamp(uAt[i].w * uView.z / clip.w * 0.5 * uView.y, 3.0, 0.09 * uView.y) * (0.6 + 0.4 * look);
    // v93: with the engine's barrel distortion on (the user's phone), where its pass shows the lamp, as large
    // as it shows it there, darkened at the edges as it darkens the picture (native/barrel.h vignette())
    vec2 p = ndc;
    if (uBarrel >= 0.0) {
        p = unbarrel(ndc, uBarrel);
        float rp = length(p), rn = length(ndc);
        r *= rn > 1e-5 ? rp / rn : 1.0 / (1.0 - 0.1 * uBarrel);
        s *= 1.0 - clamp((rp * (0.9 + 0.05 * rp * rp) - 0.6) * 1.5, 0.0, 1.0) * 0.2;
    }
    gl_Position = vec4(p + vQ * (r * 2.0 / uView.xy), 0.0, 1.0);
    vCol = uCol[i].rgb * s;
    vHot = hot;
}
)";
const char* kFs = R"(#version 300 es
precision mediump float;
in vec2 vQ;
in vec3 vCol;
in float vHot;
layout(location=0) out vec4 outColor;
void main() {
    float r2 = dot(vQ, vQ);
    float core = exp(-r2 * 10.0), halo = 0.3 * exp(-r2 * 2.5);
    float ax = 1.0 - abs(vQ.x) / 3.0;
    float streak = exp(-abs(vQ.y) * 18.0) * ax * ax * (0.15 + 0.6 * vHot);
    float peak = max(vCol.r, max(vCol.g, vCol.b));
    vec3 c = vCol * (halo + streak) + mix(vCol, vec3(peak), 0.6) * core * (0.7 + 0.3 * vHot);
    // nothing left at the quad's edges (v93): the halo fades out before y 1.7, everything before x 3
    c *= (1.0 - smoothstep(1.2, 1.7, abs(vQ.y))) * (1.0 - smoothstep(2.4, 3.0, abs(vQ.x)));
    outColor = vec4(c, 0.0);
}
)";

GLuint gProg, gVao;
GLint gLoc[11];  // uDepth uVp uEye uView uDepthAB uAll uAt uDir uCol uBarrel
bool gTried, gOk;
bool gOff;      // the harness: "flare off" draws none (frames with and without)
bool gAll;      // the harness: "flare all" (lenses facing away drawn: occlusion alone)
int gN;         // flares the lit lamps gave last frame
int gFacing;    // ... of them facing the camera
int gForced;    // ... facing away but drawn by "flare all"
int gWhy;       // 0 drawn or none to draw, 1 no program, 2 no G-buffer this frame
float gGain;    // the day / night gain last used
float gNdc[6];  // the harness: flare 0 on screen by gGbVp, the engine's m0 (gGbStable) and gGbView
float gNdcAll[2 * kMax];  // the harness (v92): every flare on screen by gGbVp, the picture's own matrix
GLint gVpPic[4], gVpUi[4];  // the overlay: the viewport the flares were drawn through (the 3D picture's), the UI's
bool gVpKnown;  // the 3D picture's viewport was seen this frame (else the UI's is used)
unsigned gAt = ~0u;  // the frame last drawn
// v93: the engine's barrel distortion pass (native/barrel.h): its program (known by its uniforms when it is
// linked), the amount it drew with and the frame, the viewport it drew the picture to the screen with
GLuint gBarrelProg;
GLint gBarrelAmount = -1;
float gBarrel = -1;  // the amount last drawn with (-1: never)
unsigned gBarrelAt = ~0u;
GLint gBarrelVp[4];
bool gBarrelScreen;  // it drew to the screen (its viewport is the picture's)

inline void forget() { gTried = gOk = false; gProg = gVao = 0; gBarrelProg = 0; gBarrelAmount = -1; gBarrelAt = ~0u; }

// Engine glLinkProgram: the barrel pass is the program with uAmount, uRandom and uPixelSize.
inline void noteLink(GLuint p) {
    if (!p) return;
    const GLint a = glGetUniformLocation(p, "uAmount");
    if (a >= 0 && glGetUniformLocation(p, "uRandom") >= 0 && glGetUniformLocation(p, "uPixelSize") >= 0) {
        gBarrelProg = p;
        gBarrelAmount = a;
    } else if (p == gBarrelProg) {
        gBarrelProg = 0;
        gBarrelAmount = -1;
    }
}
// Engine glDrawArrays with program cur: the barrel pass's amount this frame.
inline void onDraw(GLuint cur, unsigned frame) {
    if (!cur || cur != gBarrelProg || gBarrelAmount < 0) return;
    float a = 0;
    glGetUniformfv(cur, gBarrelAmount, &a);
    gBarrel = fminf(1.0f, fmaxf(0.0f, a));
    gBarrelAt = frame;
    GLint fb = -1;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    gBarrelScreen = fb == 0;
    if (gBarrelScreen) glGetIntegerv(GL_VIEWPORT, gBarrelVp);
}

inline bool ready() {
    if (gTried) return gOk && glIsProgram(gProg);
    gTried = true;
    GLuint vs = clgl::shader(GL_VERTEX_SHADER, kVs), fs = clgl::shader(GL_FRAGMENT_SHADER, kFs);
    if (vs && fs) {
        gProg = glCreateProgram();
        glAttachShader(gProg, vs);
        glAttachShader(gProg, fs);
        glLinkProgram(gProg);
        GLint ok = 0;
        glGetProgramiv(gProg, GL_LINK_STATUS, &ok);
        gOk = ok != 0;
        static const char* names[10] = {"uDepth", "uVp", "uEye", "uView", "uDepthAB", "uAll", "uAt", "uDir", "uCol", "uBarrel"};
        for (int i = 0; i < 10 && gOk; ++i) gLoc[i] = glGetUniformLocation(gProg, names[i]);
        glGenVertexArrays(1, &gVao);
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    if (!gOk) LOG("flares: none (the program did not build)");
    return gOk;
}

// The day / night gain from the engine's environment: its light (5-7) and sky light (11-13), brightest
// channels: a quarter by day, all of it by night (null: night).
inline float gainOf(const float* env) {
    if (!env) return 1.0f;
    const float lit = fmaxf(env[5], fmaxf(env[6], env[7])) + fmaxf(env[11], fmaxf(env[12], env[13]));
    float t = fminf(1.0f, fmaxf(0.0f, (lit - 0.03f) / 0.5f));
    t = t * t * (3 - 2 * t);
    return 1.0f - 0.75f * t;
}

// Over the finished frame (the framebuffer bound for it), this frame's flares; frame: gSwaps, as the G-buffer
// was captured; picVp: the viewport the engine's tonemap pass drew the 3D picture to the screen with this frame
// (null: not seen, the current one), which the flares are drawn through so they land where the picture's lamps do.
inline void draw(unsigned frame, const float* env, const GLint* picVp) {
    gN = gFacing = gForced = gWhy = 0;
    if (gOff) return;
    // the camera the cars were drawn with, without its anti-aliasing jitter (sbgl::gGbView): the flares are
    // drawn after the anti-aliasing, so they would otherwise shift by up to a pixel every frame (the depth
    // taps 2 pixels apart do not mind the jitter). The eye: the point it sends to w = 0 (the inverse's third
    // column); each flare sits on its lens's glass as seen from there (v92, sb::lensAt).
    float inv[16];
    const float* m = sbgl::gGbView;
    const bool eyeOk = clgl::inverse4(m, inv) && fabsf(inv[11]) >= 1e-12f;
    const Vec3 eyeV = eyeOk ? Vec3{inv[8] / inv[11], inv[9] / inv[11], inv[10] / inv[11]} : Vec3{0, 0, 0};
    sbg::LampFlare f[kMax];
    int n = 0;
    for (int i = 0; i < sbg::kMaxCars && n < kMax; ++i) n += sbg::lampFlares(i, f + n, kMax - n, eyeOk ? &eyeV : nullptr);
    gN = n;
    if (!n) return;
    if (gTried && gOk && !glIsProgram(gProg)) forget();
    if (!ready()) { gWhy = 1; return; }
    // the harness: the first flare's place on screen by the drawing's matrix, the engine's m0 and this one
    {
        const float* ms[3] = {sbgl::gGbVp, sbgl::gGbStable, m};
        for (int k = 0; k < 3; ++k) {
            const float* q = ms[k];
            const float x = q[0] * f[0].at.x + q[4] * f[0].at.y + q[8] * f[0].at.z + q[12];
            const float y = q[1] * f[0].at.x + q[5] * f[0].at.y + q[9] * f[0].at.z + q[13];
            const float w = q[3] * f[0].at.x + q[7] * f[0].at.y + q[11] * f[0].at.z + q[15];
            gNdc[2 * k] = w > 1e-6f ? x / w : 0;
            gNdc[2 * k + 1] = w > 1e-6f ? y / w : 0;
        }
        const float* q = sbgl::gGbVp;
        for (int k = 0; k < n; ++k) {
            const float x = q[0] * f[k].at.x + q[4] * f[k].at.y + q[8] * f[k].at.z + q[12];
            const float y = q[1] * f[k].at.x + q[5] * f[k].at.y + q[9] * f[k].at.z + q[13];
            const float w = q[3] * f[k].at.x + q[7] * f[k].at.y + q[11] * f[k].at.z + q[15];
            gNdcAll[2 * k] = w > 1e-6f ? x / w : 9;
            gNdcAll[2 * k + 1] = w > 1e-6f ? y / w : 9;
        }
    }
    if (sbgl::gGbFrame != frame || !sbgl::gGbDepth || !glIsTexture(sbgl::gGbDepth) || !eyeOk) { gWhy = 2; return; }
    // the depth's clip w: z = a w + b along the view (its third row a multiple of the fourth, plus b)
    const float eye[3] = {eyeV.x, eyeV.y, eyeV.z};
    const float r3l = m[3] * m[3] + m[7] * m[7] + m[11] * m[11];
    if (r3l < 1e-12f) { gWhy = 2; return; }
    const float a = (m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / r3l, b = m[14] - a * m[15];
    const float p11 = sqrtf((m[1] * m[1] + m[5] * m[5] + m[9] * m[9]) / r3l);
    gGain = gainOf(env);
    float at[4 * kMax], dir[4 * kMax], col[4 * kMax];
    for (int k = 0; k < n; ++k) {
        const sbg::LampFlare& F = f[k];
        at[4 * k] = F.at.x; at[4 * k + 1] = F.at.y; at[4 * k + 2] = F.at.z; at[4 * k + 3] = F.radius;
        dir[4 * k] = F.dir.x; dir[4 * k + 1] = F.dir.y; dir[4 * k + 2] = F.dir.z; dir[4 * k + 3] = 0;
        col[4 * k] = F.colour.x; col[4 * k + 1] = F.colour.y; col[4 * k + 2] = F.colour.z; col[4 * k + 3] = F.strength;
        const float tx = eye[0] - F.at.x, ty = eye[1] - F.at.y, tz = eye[2] - F.at.z;
        if (F.dir.x * tx + F.dir.y * ty + F.dir.z * tz > 0) ++gFacing;
    }
    gForced = gAll ? n - gFacing : 0;
    GLint view[4], prog = 0, active = 0, vao = 0, t0 = 0, src[2], dst[2], eq[2];
    glGetIntegerv(GL_VIEWPORT, view);
    // the picture's viewport: the barrel pass's when it drew the picture to the screen this frame (v93; the
    // tonemap pass then draws into its texture), else the tonemap pass's, else the UI's
    const bool barrel = gBarrelAt == frame;
    const GLint* pv = barrel && gBarrelScreen ? gBarrelVp : picVp ? picVp : view;
    gVpKnown = pv != view;
    for (int k = 0; k < 4; ++k) gVpPic[k] = pv[k], gVpUi[k] = view[k];
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
              scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST), mask[4], dmask = GL_TRUE;
    glGetIntegerv(GL_BLEND_SRC_RGB, &src[0]); glGetIntegerv(GL_BLEND_SRC_ALPHA, &src[1]);
    glGetIntegerv(GL_BLEND_DST_RGB, &dst[0]); glGetIntegerv(GL_BLEND_DST_ALPHA, &dst[1]);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq[0]); glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq[1]);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &dmask);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t0);

    glUseProgram(gProg);
    glBindTexture(GL_TEXTURE_2D, sbgl::gGbDepth);
    const float viewU[4] = {(float)pv[2], (float)pv[3], p11, gGain};
    glUniform1i(gLoc[0], 0);
    glUniformMatrix4fv(gLoc[1], 1, GL_FALSE, m);
    glUniform3fv(gLoc[2], 1, eye);
    glUniform4fv(gLoc[3], 1, viewU);
    glUniform2f(gLoc[4], a, b);
    glUniform1i(gLoc[5], gAll ? 1 : 0);
    glUniform1f(gLoc[9], barrel ? gBarrel : -1.0f);
    glUniform4fv(gLoc[6], n, at);
    glUniform4fv(gLoc[7], n, dir);
    glUniform4fv(gLoc[8], n, col);
    glBindVertexArray(gVao);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glViewport(pv[0], pv[1], pv[2], pv[3]);
    glDrawArrays(GL_TRIANGLES, 0, 6 * n);
    gAt = frame;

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
    glBindTexture(GL_TEXTURE_2D, (GLuint)t0);
    glActiveTexture((GLenum)active);
    glUseProgram((GLuint)prog);
}
}  // namespace flgl
