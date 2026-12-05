// The engine's own shaders, corrected as it compiles them (glShaderSource, hooked in fp_shim.cpp).
//
// Normal smoothing: the pass that smooths the G-buffer's normals for pixels nearer than its
// maxSmoothDist (4 m along the view) added and normalised them as the G-buffer stores them
// (n * 0.5 + 0.5), not as normals. Everything within 4 m was lit with its normal turned about 23
// degrees (flat ground: up became (-0.27, 0.92, -0.27)), the light changing in a hard line across
// the ground 4 m ahead, on every map since the first Teardown mobile build. The fix decodes the
// normals before the sum and encodes the result; past 4 m it writes back what it read, as before.
//
// Sun shadow maps (v85, native/shadowmap.h): the sun pass marches each pixel's ray to the sun
// through the engine's voxel volume only, so nothing outside it (a BeamNG map, the soft-body cars)
// casts a shadow. The patch adds a lookup in the shadow maps (fpShadow: up to four cascades, four
// hardware-filtered taps, faded out at the last cascade's reach) and multiplies the sun by it; a
// pixel the maps put in full shadow is dropped before the march. Its uniforms are set by
// shadowmap_gl.h; with shadow maps off (uFpSmMisc.x = 0, as it starts) it returns 1 at once.
//
// The volume's box (v85): the engine marches its shadow, ambient, reflection, lamp and fog rays
// through the voxel volume in steps that double up to 2 m, until the ray's length (24-40 m),
// sampling the clamped volume all the way even when the ray never comes near it. A BeamNG map's
// volume is 1.5 m across, so every pixel of the map paid 10-15 texture reads a ray for nothing. A
// ray that misses the volume's box now returns its length at once (nothing hit), as it would have;
// a ray that starts inside or crosses the box marches as before.
//
// A shader is changed only when every piece below is found exactly once in it; anything else
// (another engine build's text, a shader already fixed) is compiled as the engine gave it.
#pragma once

#include <stdlib.h>
#include <string.h>

namespace sfix {

// repl nullptr: the piece stays, with `before` put in front of it.
struct Edit { const char* find; const char* repl; const char* before; };

const char* const kSmoothMark = "const float maxSmoothDist = 4.0;";
const Edit kSmooth[3] = {
    {"    vec3 n = texture(uNormal, vTexCoord).xyz;\n    float depth = linear(vTexCoord);",
     "    vec3 n = texture(uNormal, vTexCoord).xyz * 2.0 - 1.0;\n    float depth = linear(vTexCoord);", nullptr},
    {"                n += texture(uNormal, tc).xyz * t;",
     "                n += (texture(uNormal, tc).xyz * 2.0 - 1.0) * t;", nullptr},
    {"        n /= l;\n    }\n    glFragColor = vec4(n, 1.0);",
     "        n /= l;\n    }\n    glFragColor = vec4(n * 0.5 + 0.5, 1.0);", nullptr},
};

// After `origin -= uVolOffset;` (origin is then relative to the volume's corner): the slab test.
#define SFIX_BOX_TEST                                                                                      \
    "    {  // a ray that never enters the volume's box meets nothing in it\n"                                 \
    "        vec3 fpD = mix(dir, vec3(1e-6), lessThan(abs(dir), vec3(1e-6)));\n"                              \
    "        vec3 fpA = -origin / fpD, fpB = (uVolResolution * uVolTexelSize - origin) / fpD;\n"              \
    "        vec3 fpLo = min(fpA, fpB), fpHi = max(fpA, fpB);\n"                                               \
    "        if (max(max(fpLo.x, fpLo.y), max(fpLo.z, 0.0)) > min(min(fpHi.x, fpHi.y), min(fpHi.z, dist))) return dist;\n" \
    "    }\n"
#define SFIX_BOX_HEAD "float raycastShadowVolumeSparse(vec3 origin, vec3 dir, float dist)\n{\n    origin -= uVolOffset;\n"
#define SFIX_BOX2_HEAD "float raycastShadowVolumeSuperSparse(vec3 origin, vec3 dir, float dist)\n{\n    origin -= uVolOffset;\n"
const char* const kBoxMark = SFIX_BOX_HEAD;
const char* const kBoxDone = SFIX_BOX_HEAD SFIX_BOX_TEST;
const Edit kBox[1] = {{SFIX_BOX_HEAD, SFIX_BOX_HEAD SFIX_BOX_TEST, nullptr}};
const char* const kBox2Mark = SFIX_BOX2_HEAD;
const char* const kBox2Done = SFIX_BOX2_HEAD SFIX_BOX_TEST;
const Edit kBox2[1] = {{SFIX_BOX2_HEAD, SFIX_BOX2_HEAD SFIX_BOX_TEST, nullptr}};

const char* const kSunMark = "float raycastDirectional(vec3 pos, vec3 normal, vec3 dir, float dist) {";
const char* const kSunGlsl = R"(uniform highp sampler2DArrayShadow uFpSm;
uniform mat4 uFpSmTex[4];
uniform vec4 uFpSmReach;
uniform vec4 uFpSmTexel;
uniform vec4 uFpSmBias;
uniform vec4 uFpSmMisc;
float fpShadow(vec3 p, vec3 n, float ndl) {
    if (uFpSmMisc.x == 0.0) return 1.0;
    float d = distance(p, uCameraPos);
    if (d >= uFpSmReach.w) return 1.0;
    int c = d < uFpSmReach.x ? 0 : (d < uFpSmReach.y ? 1 : (d < uFpSmReach.z ? 2 : 3));
    float tx = c == 0 ? uFpSmTexel.x : (c == 1 ? uFpSmTexel.y : (c == 2 ? uFpSmTexel.z : uFpSmTexel.w));
    float bias = c == 0 ? uFpSmBias.x : (c == 1 ? uFpSmBias.y : (c == 2 ? uFpSmBias.z : uFpSmBias.w));
    vec4 s = uFpSmTex[c] * vec4(p + n * (tx * (1.0 + 2.0 * (1.0 - ndl))), 1.0);
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
    float o = uFpSmMisc.z, z = s.z - bias, l = float(c);
    float v = texture(uFpSm, vec4(s.x - o, s.y - o, l, z)) + texture(uFpSm, vec4(s.x + o, s.y - o, l, z)) +
              texture(uFpSm, vec4(s.x - o, s.y + o, l, z)) + texture(uFpSm, vec4(s.x + o, s.y + o, l, z));
    return mix(v * 0.25, 1.0, smoothstep(uFpSmMisc.y, uFpSmReach.w, d));
}
)";
// The first piece keeps itself with kSunGlsl put before it.
const Edit kSun[2] = {
    {"float raycastDirectional(vec3 pos, vec3 normal, vec3 dir, float dist) {", nullptr, kSunGlsl},
    {"    float hitDist = raycastDirectional(worldPos, normal, dir, uLightLength);\n    float t = smoothstep(0.8, 1.0, hitDist / uLightLength) * incoming;",
     "    float fpSm = fpShadow(worldPos, normal, incoming);\n    if (fpSm <= 0.0) discard;\n"
     "    float hitDist = raycastDirectional(worldPos, normal, dir, uLightLength);\n"
     "    float t = smoothstep(0.8, 1.0, hitDist / uLightLength) * incoming * fpSm;", nullptr},
};

// Ambient occlusion with Ray tracing on (v85): the traced ambient pass finds the sky's occluders in
// the voxel volume only, so a BeamNG map's meshes and the cars had none (the floating look). The
// fix multiplies it by the engine's own screen-space AO (its Ray tracing off pass, the same
// formula with 6 samples instead of 8), switched on by shadowmap_gl.h only on a BeamNG map, where
// the volume holds nothing (on a voxel map the traced AO already has every occluder).
const char* const kAoMark = "glFragColor = vec4(ambientLight(worldPos, normal, uAmbientColorAvg), 1.0);";
const char* const kAoGlsl = R"(uniform mat4 uFpVp;
uniform vec4 uFpAo;
float fpAo(vec3 pos, vec3 normal) {
    if (uFpAo.x == 0.0 || distance(pos, uCameraPos) >= 60.0) return 1.0;  // (v94: past 60 m it is faded out)
    vec3 t0 = abs(normal.z) > 0.5 ? vec3(0.0, -normal.z, normal.y) : vec3(-normal.y, normal.x, 0.0);
    t0 = normalize(t0);
    vec3 t1 = cross(normal, t0);
    float occ = 0.0, weight = 0.0;
    for (int i = 0; i < 6; ++i) {
        vec3 h = cosineSampleHemisphere(blueNoise2());
        vec3 dir = t0 * h.x + t1 * h.y + normal * h.z;
        float step = 0.35 * pow(8.0 / 0.35, float(i) / 5.0);
        vec4 cp = uFpVp * vec4(pos + dir * step, 1.0);
        if (cp.w <= 0.0) continue;
        vec2 stc = cp.xy / cp.w * 0.5 + vec2(0.5);
        if (stc.x < 0.0 || stc.x > 1.0 || stc.y < 0.0 || stc.y > 1.0) continue;
        weight += 1.0;
        float sd = texture(uDepth, stc).r;
        if (sd >= 1.0) continue;
        float diff = cp.w - uFpAo.z / (sd * 2.0 - 1.0 - uFpAo.y);
        if (diff <= 0.02) continue;
        occ += clamp(step / diff, 0.0, 1.0);
    }
    float ao = weight > 0.0 ? clamp(1.0 - occ / weight, 0.0, 1.0) : 1.0;
    ao = pow(ao, 2.5);
    return mix(ao, 1.0, clamp((distance(pos, uCameraPos) - 30.0) / 30.0, 0.0, 1.0));
}
)";
const Edit kAo[2] = {
    {"void main() {\n    float depth = texture(uDepth, vUv).r;", nullptr, kAoGlsl},
    {"glFragColor = vec4(ambientLight(worldPos, normal, uAmbientColorAvg), 1.0);",
     "glFragColor = vec4(ambientLight(worldPos, normal, uAmbientColorAvg) * fpAo(worldPos, normal), 1.0);", nullptr},
};

// The night's floor (v92): both ambient passes (traced, and the screen-space one with Ray tracing off)
// add a constant light of 0.003 a sample, up to 4 times that in the open, so nothing is ever black: at
// the night's exposure the land past the lamps stayed a flat grey (46 of 255 on Grid Map at midnight).
// uFpDark takes it away (0 as a program links: the engine's floor); daylight_glue.h sets it to the
// night's depth while Pause > Sky is on, so a moonless night is black where no lamp shines.
const char* const kDarkMark = "        acc += vec3(0.003) * (incoming * max(1.0, hitDist / 4.0));";
const Edit kDark[2] = {
    {"vec3 ambientLight(vec3 pos, vec3 normal, vec3 ambientAvg) {", nullptr, "uniform float uFpDark;\n"},
    {"        acc += vec3(0.003) * (incoming * max(1.0, hitDist / 4.0));",
     "        acc += vec3(0.003 - 0.003 * uFpDark) * (incoming * max(1.0, hitDist / 4.0));", nullptr},
};
const char* const kDark2Mark = "             + vec3(0.003) * (incoming * mix(1.0, 4.0, ao));";
const Edit kDark2[2] = {
    {"uniform vec3 uAmbientColorAvg;", nullptr, "uniform float uFpDark;\n"},
    {"             + vec3(0.003) * (incoming * mix(1.0, 4.0, ao));",
     "             + vec3(0.003 - 0.003 * uFpDark) * (incoming * mix(1.0, 4.0, ao));", nullptr},
};

// The traced ambient pass's rays when none can reach the voxel volume (v94): with Ray tracing on, each pixel traces
// AMBIENT_SAMPLES rays through the volume, each with three blue-noise draws and a jittered start. A BeamNG map's
// volume is 1.5 m across, so there every ray goes its whole length and the sum is the same each time: the sky's
// average by the cosine-weighted rays' mean (0.8 + 0.2 x 2/3 of the normal's up) and the night's floor (after
// DARK, uFpDark) at the whole length. A pixel farther from the volume's box than a ray reaches takes that sum at
// once; nearer (any voxel map, a voxel prop on a BeamNG map) the rays are traced as before.
const char* const kAmbFastMark = "        acc += vec3(0.003 - 0.003 * uFpDark) * (incoming * max(1.0, hitDist / 4.0));";
const Edit kAmbFast[1] = {
    {"    vec3 acc = vec3(0.0);\n    for (int i = 0; i < AMBIENT_SAMPLES; ++i) {",
     "    vec3 acc = vec3(0.0);\n"
     "    {\n"
     "        vec3 fpVolLo = uVolOffset, fpVolHi = uVolOffset + uVolResolution * uVolTexelSize;\n"
     "        if (distance(pos, clamp(pos, fpVolLo, fpVolHi)) > kAmbientDist + 2.0 * uVolTexelSize) {\n"
     "            float incoming = 0.8 + 0.4 / 3.0 * normal.y;\n"
     "            return ambientAvg * incoming + vec3(0.003 - 0.003 * uFpDark) * (incoming * max(1.0, kAmbientDist / 4.0));\n"
     "        }\n"
     "    }\n"
     "    for (int i = 0; i < AMBIENT_SAMPLES; ++i) {", nullptr},
};

// Reflections on a BeamNG map (v94): with Ray tracing on, the reflection pass traces each shiny pixel's ray
// through the voxel volume (and one screen-space step); a ray that meets nothing there takes the sky's cubemap.
// A BeamNG map has no voxels, so there the cars' paint and glass reflected the sky only (the Test level reflects
// its voxels). While a BeamNG map is loaded (uFpSsr.x, set by shadowmap_gl.h each frame as uFpAo is) a ray the
// volume missed from a pixel smoother than uFpSsr.w is marched against the depth buffer instead (fpSsr: 14 growing
// steps to 32 m, then 4 halvings; y and z map a depth value to its view depth), and the engine's own code takes
// the picture's colour where it hits, its depth tolerance growing with the distance, and fading to the cubemap
// towards the screen's edges (a voxel hit off screen fades to black, as before). Ray tracing off: no rays, no change.
const char* const kReflMark = "    float d = reflRay(pos, normal, dir, maxDist, rnd3.x);";
const char* const kReflGlsl = R"(uniform vec4 uFpSsr;
float fpSsr(vec3 pos, vec3 normal, vec3 dir, float maxDist, float rnd) {
    vec4 c0 = uVpMatrix * vec4(pos + normal * 0.03, 1.0);
    vec4 cd = uVpMatrix * vec4(dir, 0.0);
    float t = 0.1 + 0.1 * rnd, prev = 0.0;
    for (int i = 0; i < 14; ++i) {
        vec4 c = c0 + cd * t;
        if (c.w < 0.05) break;
        vec2 uv = c.xy / c.w * 0.5 + vec2(0.5);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) break;
        float sd = texture(uDepth, uv).r;
        if (sd < 1.0) {
            float behind = c.w - uFpSsr.z / (sd * 2.0 - 1.0 - uFpSsr.y);
            if (behind > 0.0) {
                if (behind > max(0.3, (t - prev) * 2.0)) break;
                float lo = prev, hi = t;
                for (int k = 0; k < 4; ++k) {
                    float m = 0.5 * (lo + hi);
                    vec4 cm = c0 + cd * m;
                    float sm = texture(uDepth, cm.xy / cm.w * 0.5 + vec2(0.5)).r;
                    if (cm.w > uFpSsr.z / (sm * 2.0 - 1.0 - uFpSsr.y)) hi = m; else lo = m;
                }
                return hi;
            }
        }
        prev = t;
        t = t * 1.45 + 0.05;
        if (t > maxDist) break;
    }
    return maxDist;
}
)";
const Edit kRefl[4] = {
    {"#if RT_REFLECT\nfloat reflRay(vec3 pos, vec3 normal, vec3 dir, float dist, float rnd) {", nullptr, kReflGlsl},
    {kReflMark,
     "    float d = reflRay(pos, normal, dir, maxDist, rnd3.x);\n"
     "    if (d >= maxDist && uFpSsr.x > 0.0 && material.g > uFpSsr.w) d = fpSsr(pos, normal, dir, maxDist, rnd3.x);", nullptr},
    {"        float thickness = 2.0 * uVolTexelSize * uInvFar;",
     "        float thickness = max(2.0 * uVolTexelSize, uFpSsr.x * 0.05 * d) * uInvFar;", nullptr},
    {"        glFragColor.rgb = texture(uDiffuse, xy).rgb * a;",
     "        glFragColor.rgb = uFpSsr.x > 0.0 ? mix(env.rgb, texture(uDiffuse, xy).rgb, a) : texture(uDiffuse, xy).rgb * a;", nullptr},
};

// The fixes (bits of Which), each applied when its mark is there and its done mark is not.
enum Which { NONE = 0, SMOOTH = 1, SUN = 2, BOX = 4, BOX2 = 8, AO = 16, DARK = 32, REFL = 64, AMBFAST = 128 };
struct Fix { Which which; const char* mark; const char* done; const Edit* edits; int n; };
const Fix kFixes[] = {
    {SMOOTH, kSmoothMark, "(texture(uNormal, tc).xyz * 2.0 - 1.0)", kSmooth, 3},
    {BOX, kBoxMark, kBoxDone, kBox, 1},
    {BOX2, kBox2Mark, kBox2Done, kBox2, 1},
    {SUN, kSunMark, "fpShadow", kSun, 2},
    {AO, kAoMark, "fpAo(", kAo, 2},
    {DARK, kDarkMark, "uFpDark", kDark, 2},
    {DARK, kDark2Mark, "uFpDark", kDark2, 2},
    {AMBFAST, kAmbFastMark, "fpVolLo", kAmbFast, 1},  // after DARK: its mark is DARK's line
    {REFL, kReflMark, "fpSsr(", kRefl, 4},
};

inline int count(const char* s, const char* sub) {
    int n = 0;
    for (const char* p = strstr(s, sub); p; p = strstr(p + 1, sub)) ++n;
    return n;
}

inline size_t replLen(const Edit& e) { return e.repl ? strlen(e.repl) : strlen(e.before) + strlen(e.find); }
inline char* replWrite(char* o, const Edit& e) {
    const char* a = e.repl ? e.repl : e.before;
    memcpy(o, a, strlen(a));
    o += strlen(a);
    if (!e.repl) {
        memcpy(o, e.find, strlen(e.find));
        o += strlen(e.find);
    }
    return o;
}

// One fix's edits applied to src (malloc'd), or nullptr when a piece is not there exactly once.
inline char* apply(const char* src, const Edit* edits, int nEdit) {
    size_t len = strlen(src);
    for (int i = 0; i < nEdit; ++i) {
        if (count(src, edits[i].find) != 1) return nullptr;
        len += replLen(edits[i]) - strlen(edits[i].find);
    }
    char* out = (char*)malloc(len + 1);
    if (!out) return nullptr;
    char* o = out;
    const char* s = src;
    for (;;) {  // the edits in the order they appear in the source
        const char* at = nullptr;
        int k = -1;
        for (int i = 0; i < nEdit; ++i) {
            const char* p = strstr(s, edits[i].find);
            if (p && (!at || p < at)) at = p, k = i;
        }
        if (!at) break;
        memcpy(o, s, (size_t)(at - s));
        o += at - s;
        o = replWrite(o, edits[k]);
        s = at + strlen(edits[k].find);
    }
    const size_t rest = strlen(s);
    memcpy(o, s, rest + 1);
    return out;
}

// The fixed source (malloc'd, the caller frees it), or nullptr when src is not a shader we fix;
// which (optional): the fixes made (bits of Which).
inline char* patch(const char* src, Which* which = nullptr) {
    if (which) *which = NONE;
    if (!src) return nullptr;
    char* cur = nullptr;
    int made = 0;
    for (const Fix& f : kFixes) {
        const char* s = cur ? cur : src;
        if (!strstr(s, f.mark) || (f.done && strstr(s, f.done))) continue;
        char* next = apply(s, f.edits, f.n);
        if (!next) continue;
        free(cur);
        cur = next;
        made |= f.which;
    }
    if (which) *which = (Which)made;
    return cur;
}

// glShaderSource's arguments joined (len null or a negative entry: that string is NUL-terminated)
// and fixed; nullptr when there is nothing to fix.
inline char* patchParts(int n, const char* const* str, const int* len, Which* which = nullptr) {
    if (which) *which = NONE;
    if (n <= 0 || !str) return nullptr;
    size_t total = 0;
    for (int i = 0; i < n; ++i) {
        if (!str[i]) return nullptr;
        total += len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
    }
    char* all = (char*)malloc(total + 1);
    if (!all) return nullptr;
    size_t at = 0;
    for (int i = 0; i < n; ++i) {
        const size_t l = len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
        memcpy(all + at, str[i], l);
        at += l;
    }
    all[at] = 0;
    char* fixed = patch(all, which);
    free(all);
    return fixed;
}

}  // namespace sfix
