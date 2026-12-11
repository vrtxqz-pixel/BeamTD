// The soft-body cars' lamps lighting the world (v89): each lit lamp's light (sbg::lampLights) added to the
// engine's light buffer right after its own lamps (LampPass::render, hooked in fp_shim.cpp), so the
// compose pass lights the street, walls and cars with it like any lamp (albedo * light). The engine's
// fire lights (App::FireBridge::fireLight, which v88's headlights used) never reach its deferred lamp
// pass: in the harness a 50x one at the camera changed no pixel. Headlights and reverse lamps are cones.
// The depth, normals and inverse view-projection are the ones the lamp pass has just used (its program's
// uniforms), read back once a frame; nothing is drawn if they cannot be found. No shadows: a car lamp's
// reach is short. Included by fp_shim.cpp inside its namespace, after softbody_glue.h.
#pragma once

namespace clgl {
const int kMax = sbg::kLampBudget;
static_assert(kMax == 16, "keep the shader lamp arrays in sync");
const char* kVs = "#version 300 es\nout vec2 vUv;\nvoid main() {\n"
                  "    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
                  "    vUv = p * 0.5 + 0.5;\n    gl_Position = vec4(p, 0.0, 1.0);\n}\n";
// the engine's lamp falloff (its window over the range), softened near the lamp (d^2 + 2, not + 0.1): a
// headlight's brightest patch is a few metres ahead, not on the bumper
const char* kFs = R"(#version 300 es
precision highp float;
in vec2 vUv;
uniform highp sampler2D uDepth;
uniform sampler2D uNormal;
uniform mat4 uVpInv;
uniform int uN;
uniform vec4 uPos[16], uCol[16], uDir[16];  // xyz, range; rgb, cos outer (< -1: all round); xyz, cos inner
layout(location=0) out vec4 outLight;
void main() {
    float d = texture(uDepth, vUv).r;
    if (d >= 1.0) discard;
    vec4 w = uVpInv * vec4(vUv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    vec3 p = w.xyz / w.w;
    vec3 n = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 16; ++i) {
        if (i >= uN) break;
        vec3 L = uPos[i].xyz - p;
        float dist = length(L), r = uPos[i].w;
        if (dist >= r || dist < 1e-3) continue;
        float win = dist / r;
        win *= win; win *= win; win = max(0.0, 1.0 - win); win *= win;
        float att = win / (dist * dist + 2.0);
        vec3 l = L / dist;
        if (uCol[i].w > -1.5) att *= smoothstep(uCol[i].w, uDir[i].w, dot(uDir[i].xyz, -l));
        sum += uCol[i].rgb * (att * max(dot(n, l), 0.0));
    }
    if (sum.r + sum.g + sum.b <= 0.0) discard;
    outLight = vec4(sum, 0.0);
}
)";

GLuint gProg, gVao;
GLint gLoc[7];  // uDepth uNormal uVpInv uN uPos uCol uDir
bool gTried, gOk;
int gDrawn;  // lights drawn in the last frame (harness)
int gWhy;    // 0 drawn or nothing to draw, 1 no program, 2 no lamp pass state found (harness)
unsigned gAt = ~0u;  // the frame the engine's lamp pass last ran (the overlay: whether it runs at all)

inline GLuint shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        LOG("car lamps: shader failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}
inline bool ready() {
    if (gTried) return gOk && glIsProgram(gProg);
    gTried = true;
    GLuint vs = shader(GL_VERTEX_SHADER, kVs), fs = shader(GL_FRAGMENT_SHADER, kFs);
    if (vs && fs) {
        gProg = glCreateProgram();
        glAttachShader(gProg, vs);
        glAttachShader(gProg, fs);
        glLinkProgram(gProg);
        GLint ok = 0;
        glGetProgramiv(gProg, GL_LINK_STATUS, &ok);
        gOk = ok != 0;
        static const char* names[7] = {"uDepth", "uNormal", "uVpInv", "uN", "uPos", "uCol", "uDir"};
        for (int i = 0; i < 7 && gOk; ++i) gLoc[i] = glGetUniformLocation(gProg, names[i]);
        glGenVertexArrays(1, &gVao);
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    if (!gOk) LOG("car lamps: no light pass (the program did not build)");
    return gOk;
}
// A lost context took the program with it (ready() then fails glIsProgram): build it again.
inline void lost() { gTried = gOk = false; gProg = gVao = 0; }

// A 4x4 matrix's inverse (column-major), false when singular.
inline bool inverse4(const float* m, float* out) {
    double a[16], inv[16];
    for (int i = 0; i < 16; ++i) a[i] = m[i];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (!(fabs(det) > 1e-30)) return false;
    for (int i = 0; i < 16; ++i) out[i] = (float)(inv[i] / det);
    return true;
}

typedef void (*BindLightFn)(const void* hdr);
BindLightFn e_bindLight;  // HdrTarget::bindLightBuffer (fp_shim.cpp resolves it)

// After the engine's lamp pass, into its light buffer (hdr's): the lit lamps' light over this frame's
// G-buffer as the cars were drawn into it. The framebuffer and viewport bound before are put back.
inline void afterLamps(const void* hdr, unsigned frame) {
    gDrawn = 0;
    gWhy = 0;
    gAt = frame;
    sbg::LampLight ll[kMax];
    int n = 0;
    for (int i = 0; i < sbg::kMaxCars && n < kMax; ++i) n += sbg::lampLights(i, ll + n, kMax - n);
    if (!n) return;
    if (gTried && gOk && !glIsProgram(gProg)) lost();
    if (!ready()) { gWhy = 1; return; }
    float vpInv[16];
    if (sbgl::gGbFrame != frame || !sbgl::gGbDepth || !sbgl::gGbNormal || !glIsTexture(sbgl::gGbDepth) || !glIsTexture(sbgl::gGbNormal) ||
        !inverse4(sbgl::gGbVp, vpInv)) { gWhy = 2; return; }
    if (!e_bindLight || !hdr) { gWhy = 3; return; }
    GLint fbo = 0, view[4], prog = 0, active = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_VIEWPORT, view);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    e_bindLight(hdr);
    // the state we change, put back after
    GLint vao = 0, t0 = 0, t1 = 0, src[2], dst[2], eq[2];
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), mask[4], dmask = GL_TRUE;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_BLEND_SRC_RGB, &src[0]); glGetIntegerv(GL_BLEND_SRC_ALPHA, &src[1]);
    glGetIntegerv(GL_BLEND_DST_RGB, &dst[0]); glGetIntegerv(GL_BLEND_DST_ALPHA, &dst[1]);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq[0]); glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq[1]);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &dmask);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t0);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t1);

    float pos[4 * kMax], col[4 * kMax], dir[4 * kMax];
    for (int k = 0; k < n; ++k) {
        const sbg::LampLight& L = ll[k];
        pos[4 * k] = L.at.x; pos[4 * k + 1] = L.at.y; pos[4 * k + 2] = L.at.z; pos[4 * k + 3] = L.reach;
        col[4 * k] = L.colour.x; col[4 * k + 1] = L.colour.y; col[4 * k + 2] = L.colour.z; col[4 * k + 3] = L.cosOuter;
        dir[4 * k] = L.dir.x; dir[4 * k + 1] = L.dir.y; dir[4 * k + 2] = L.dir.z; dir[4 * k + 3] = L.cosInner;
    }
    glUseProgram(gProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sbgl::gGbDepth);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sbgl::gGbNormal);
    glUniform1i(gLoc[0], 0);
    glUniform1i(gLoc[1], 1);
    glUniformMatrix4fv(gLoc[2], 1, GL_FALSE, vpInv);
    glUniform1i(gLoc[3], n);
    glUniform4fv(gLoc[4], n, pos);
    glUniform4fv(gLoc[5], n, col);
    glUniform4fv(gLoc[6], n, dir);
    glBindVertexArray(gVao);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    gDrawn = n;

    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    glDepthMask(dmask);
    if (cull) glEnable(GL_CULL_FACE);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (!blend) glDisable(GL_BLEND);
    glBlendEquationSeparate((GLenum)eq[0], (GLenum)eq[1]);
    glBlendFuncSeparate((GLenum)src[0], (GLenum)dst[0], (GLenum)src[1], (GLenum)dst[1]);
    glBindVertexArray((GLuint)vao);
    glBindTexture(GL_TEXTURE_2D, (GLuint)t1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)t0);
    glActiveTexture((GLenum)active);
    glUseProgram((GLuint)prog);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)fbo);
    glViewport(view[0], view[1], view[2], view[3]);
}
}  // namespace clgl
