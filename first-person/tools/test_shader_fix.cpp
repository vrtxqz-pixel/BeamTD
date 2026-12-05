// native/shader_fix.h: the engine's normal-smoothing shader corrected as it compiles.
//   test_shader_fix [engine.so]   with the engine library: its shader text is checked to hold the pieces fixed
#include "../native/shader_fix.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int gFails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++gFails;
}

// The engine's fragment shader as it compiles it (render_run RH_SHADER_DUMP, Teardown mobile's libTeardownCore.so).
static const char* kHead = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
precision highp sampler3D;
precision highp samplerCube;
precision highp sampler2DShadow;
precision highp usampler2D;
precision highp usampler3D;
precision highp isampler2D;
precision highp sampler2DArray;
)";
static const char* kBody = R"(in vec2 vTexCoord;
uniform sampler2D uNormal;
uniform sampler2D uDepth;
uniform vec2 uPixelSize;
uniform vec2 uNearFar;
layout(location=0) out vec4 glFragColor;
float linear(vec2 tc) {
    float d = texture(uDepth, tc).r;
    if (d >= 1.0) return 1.0;
    float zn = d * 2.0 - 1.0;
    float z = (2.0 * uNearFar.x * uNearFar.y)
            / (uNearFar.y + uNearFar.x - zn * (uNearFar.y - uNearFar.x));
    return z / uNearFar.y;
}
void main() {
    vec3 n = texture(uNormal, vTexCoord).xyz;
    float depth = linear(vTexCoord);
    const float maxSmoothRadius = 3.0;
    const float maxSmoothDist = 4.0;
    float size = maxSmoothRadius * clamp(1.0 - depth * uNearFar.y / maxSmoothDist, 0.0, 1.0);
    if (size > 0.0) {
        const float goldenAngle = 2.39996323;
        float radius = 0.5;
        float radInc = 0.3;
        float acc = 1.0;
        for (float ang = 0.0; radius < size; ang += goldenAngle) {
            vec2 tc = vTexCoord + vec2(cos(ang), sin(ang)) * uPixelSize * radius;
            float d = linear(tc);
            if (abs(d - depth) < 0.0001) {
                float t = radius / size;
                n += texture(uNormal, tc).xyz * t;
                acc += t;
            }
            radius += radInc;
        }
        float l = length(n) + 0.001;
        n /= l;
    }
    glFragColor = vec4(n, 1.0);
}
)";
// The lighting passes read the result as normalize(stored * 2.0 - 1.0).
struct V { float x, y, z; };
static V decode(V s) {
    V n = {s.x * 2 - 1, s.y * 2 - 1, s.z * 2 - 1};
    float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
    return {n.x / l, n.y / l, n.z / l};
}
static float q8(float v) { return roundf(v * 255.0f) / 255.0f; }  // the 8-bit targets
// The pass on one pixel whose neighbours all share its normal (flat ground), k taps kept.
static V smoothOld(V stored, int k, bool near) {
    V n = stored;
    if (near) {
        float acc = 1;
        for (int i = 0; i < k; ++i) { float t = 0.3f + 0.1f * i; n = {n.x + stored.x * t, n.y + stored.y * t, n.z + stored.z * t}; acc += t; }
        float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z) + 0.001f;
        n = {n.x / l, n.y / l, n.z / l};
    }
    return {q8(n.x), q8(n.y), q8(n.z)};
}
static V smoothNew(V stored, int k, bool near) {
    V n = {stored.x * 2 - 1, stored.y * 2 - 1, stored.z * 2 - 1};
    if (near) {
        for (int i = 0; i < k; ++i) { float t = 0.3f + 0.1f * i; n = {n.x + (stored.x * 2 - 1) * t, n.y + (stored.y * 2 - 1) * t, n.z + (stored.z * 2 - 1) * t}; }
        float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z) + 0.001f;
        n = {n.x / l, n.y / l, n.z / l};
    }
    return {q8(n.x * 0.5f + 0.5f), q8(n.y * 0.5f + 0.5f), q8(n.z * 0.5f + 0.5f)};
}
static float angleDeg(V a, V b) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z;
    d = d > 1 ? 1 : d < -1 ? -1 : d;
    return acosf(d) * 57.29578f;
}

// ---- v85: the sun's shadow maps, the volume's box, AO with Ray tracing on ----------------------------
// The engine's text around the pieces (render_run RH_SHADER_DUMP): the volume functions every lit pass
// includes (bodies cut short), the sun pass's main and the traced ambient pass's main.
static const char* kVolume = R"(uniform usampler3D uVolTex;
uniform vec3 uVolResolution;
uniform float uVolTexelSize;
uniform vec3 uVolOffset;
uniform int uVolMaxLod;
uniform int uVolProbe;
float raycastShadowVolumeSparse(vec3 origin, vec3 dir, float dist)
{
    origin -= uVolOffset;
    float step = uVolTexelSize;
    vec3 invRes = vec3(1.0) / uVolResolution;
    return dist;
}
float raycastShadowVolumeSuperSparse(vec3 origin, vec3 dir, float dist)
{
    origin -= uVolOffset;
    float step = uVolTexelSize;
    return dist;
}
)";
static const char* kSunMain = R"(in vec2 vUv;
uniform sampler2D uDepth;
uniform sampler2D uNormal;
uniform mat4 uVpInvMatrix;
uniform vec3 uCameraPos;
uniform vec3 uLightColor;
uniform vec3 uLightDir;
uniform float uLightLength;
uniform float uLightSpread;
layout(location=0) out vec4 glFragColor;
float raycastDirectional(vec3 pos, vec3 normal, vec3 dir, float dist) {
    pos += dir * uVolTexelSize * 0.5;
    pos += normal * uVolTexelSize * (0.6 * (1.0 - max(0.0, dot(dir, normal))));
    return raycastShadowVolumeSparse(pos, dir, dist);
}
void main() {
    float depth = texture(uDepth, vUv).r;
    if (depth >= 1.0) discard;
    vec3 normal = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);

    vec4 wc = uVpInvMatrix * vec4(vUv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec3 worldPos = wc.xyz / wc.w;
    vec3 dir = normalize(uLightDir);
    float incoming = dot(dir, normal);
    if (incoming <= 0.0) discard;
    float hitDist = raycastDirectional(worldPos, normal, dir, uLightLength);
    float t = smoothstep(0.8, 1.0, hitDist / uLightLength) * incoming;
    if (t <= 0.0) discard;
    glFragColor = vec4(uLightColor * t, 1.0);
}
)";
static const char* kAmbMain = R"(vec3 ambientLight(vec3 pos, vec3 normal, vec3 ambientAvg) {
    return ambientAvg * raycastShadowVolumeSuperSparse(pos, normal, 24.0) / 24.0;
}
in vec2 vUv;
uniform sampler2D uDepth;
uniform sampler2D uNormal;
uniform mat4 uVpInvMatrix;
uniform vec3 uCameraPos;
uniform vec3 uAmbientColorAvg;
layout(location=0) out vec4 glFragColor;
void main() {
    float depth = texture(uDepth, vUv).r;
    if (depth >= 1.0) discard;
    vec3 normal = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);
    vec4 wc = uVpInvMatrix * vec4(vUv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec3 worldPos = wc.xyz / wc.w;
    blueNoiseInit(gl_FragCoord.xy);
    glFragColor = vec4(ambientLight(worldPos, normal, uAmbientColorAvg), 1.0);
}
)";

// The box test's GLSL, in C: true when the ray (origin relative to the volume's corner) never enters
// the box 0..ext within dist.
static bool boxMiss(const float o[3], const float d[3], const float ext[3], float dist) {
    float enter = 0, leave = dist;
    for (int k = 0; k < 3; ++k) {
        float dk = fabsf(d[k]) < 1e-6f ? 1e-6f : d[k];
        float a = -o[k] / dk, b = (ext[k] - o[k]) / dk;
        enter = fmaxf(enter, fminf(a, b));
        leave = fminf(leave, fmaxf(a, b));
    }
    return enter > leave;
}

static void v85Fixes() {
    char sun[16384], amb[16384], lamp[8192];
    snprintf(sun, sizeof sun, "%s%s%s", kHead, kVolume, kSunMain);
    snprintf(amb, sizeof amb, "%s%s%s", kHead, kVolume, kAmbMain);
    snprintf(lamp, sizeof lamp, "%s%s", kHead, kVolume);
    sfix::Which w = sfix::NONE;
    char* s = sfix::patch(sun, &w);
    check(s && w == (sfix::SUN | sfix::BOX | sfix::BOX2), "the sun pass: shadow maps and the volume's box both fixed");
    if (s) {
        const char* glsl = strstr(s, "uniform highp sampler2DArrayShadow uFpSm;");
        const char* dirl = strstr(s, sfix::kSunMark);
        check(glsl && dirl && glsl < dirl && sfix::count(s, "float fpShadow(") == 1, "fpShadow declared once, before raycastDirectional (uCameraPos is above it)");
        check(strstr(s, "    float fpSm = fpShadow(worldPos, normal, incoming);\n    if (fpSm <= 0.0) discard;\n") &&
                  strstr(s, "* incoming * fpSm;"), "the sun is multiplied by the maps; a pixel they shade fully skips the march");
        check(sfix::count(s, "fpD = mix(dir") == 2, "both volume marches test the box first");
        check(strncmp(s, kHead, strlen(kHead)) == 0, "the header is unchanged");
        check(sfix::patch(s) == nullptr, "a sun shader already fixed is left alone");
    }
    free(s);
    char* a = sfix::patch(amb, &w);
    check(a && w == (sfix::AO | sfix::BOX | sfix::BOX2), "the traced ambient pass: AO and the volume's box fixed");
    if (a) {
        const char* f = strstr(a, "float fpAo(");
        const char* m = strstr(a, "void main() {");
        check(f && m && f < m && strstr(a, "uniform sampler2D uDepth;") < f, "fpAo declared after uDepth, before main");
        check(strstr(a, "glFragColor = vec4(ambientLight(worldPos, normal, uAmbientColorAvg) * fpAo(worldPos, normal), 1.0);") != nullptr,
              "the ambient light is multiplied by the screen-space AO");
        check(sfix::patch(a) == nullptr, "an ambient shader already fixed is left alone");
    }
    free(a);
    char* l = sfix::patch(lamp, &w);
    check(l && w == (sfix::BOX | sfix::BOX2), "any other pass marching the volume: only the box test");
    free(l);
    char changed[16384];
    snprintf(changed, sizeof changed, "%s", sun);
    char* p = strstr(changed, "smoothstep(0.8, 1.0, hitDist");
    if (p) memcpy(p, "smoothstep(0.7, 1.0, hitDist", strlen("smoothstep(0.7, 1.0, hitDist"));
    char* c = sfix::patch(changed, &w);
    check(c && w == (sfix::BOX | sfix::BOX2) && !strstr(c, "fpShadow"), "a changed sun pass (a piece missing): no shadow maps, the box still");
    free(c);

    // the box test misses only rays that never enter the box (dense samples along each)
    unsigned seed = 12345;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; };
    const float ext[3] = {1.5f, 1.5f, 1.5f};
    int wrongMiss = 0, missed = 0, insideMiss = 0;
    for (int i = 0; i < 20000; ++i) {
        float o[3], d[3];
        for (int k = 0; k < 3; ++k) o[k] = (rnd() - 0.5f) * 60.0f, d[k] = rnd() - 0.5f;
        if (i % 7 == 0) d[i % 3] = 0.0f;  // axis-parallel rays (a zero component)
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l < 1e-3f) continue;
        for (int k = 0; k < 3; ++k) d[k] /= l;
        if (i % 5 == 0)
            for (int k = 0; k < 3; ++k) o[k] = rnd() * ext[k];  // starts inside
        const float dist = 40.0f;
        const bool miss = boxMiss(o, d, ext, dist);
        bool inside = o[0] >= 0 && o[0] <= ext[0] && o[1] >= 0 && o[1] <= ext[1] && o[2] >= 0 && o[2] <= ext[2];
        if (miss && inside) ++insideMiss;
        if (!miss) continue;
        ++missed;
        for (float t = 0; t <= dist; t += 0.005f) {
            float q[3] = {o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t};
            if (q[0] > 0.01f && q[0] < ext[0] - 0.01f && q[1] > 0.01f && q[1] < ext[1] - 0.01f && q[2] > 0.01f && q[2] < ext[2] - 0.01f) {
                ++wrongMiss;
                break;
            }
        }
    }
    printf("     box test: %d of 20000 rays skip the march, %d of them wrongly, %d starting inside\n", missed, wrongMiss, insideMiss);
    check(missed > 15000 && wrongMiss == 0 && insideMiss == 0, "a ray skips the march only when it never enters the volume's box");
}

// ---- v92: the ambient floor follows the night ------------------------------------------------------------
// The engine's traced ambient light (the chunk the traced ambient pass includes) and its screen-space
// ambient pass (Ray tracing off), the floor's lines as in the library (the rest cut short).
static const char* kAmbLight = R"(const float kAmbientDist = AMBIENT_DIST;
float raycastAmbient(vec3 pos, vec3 normal, vec3 dir, float dist) {
    return raycastShadowVolumeSuperSparse(pos, dir, dist);
}
vec3 ambientLight(vec3 pos, vec3 normal, vec3 ambientAvg) {
    vec3 acc = vec3(0.0);
    for (int i = 0; i < AMBIENT_SAMPLES; ++i) {
        vec3 dir = normal;
        float incoming = dir.y * 0.2 + 0.8;
        float hitDist = raycastAmbient(pos, normal, dir, kAmbientDist);
        float t = pow(hitDist / kAmbientDist, 1.3);
        acc += ambientAvg * (incoming * t);
        acc += vec3(0.003) * (incoming * max(1.0, hitDist / 4.0));
    }
    return acc / float(AMBIENT_SAMPLES);
}
)";
static const char* kSsaoMain = R"(in vec2 vUv;
uniform sampler2D uDepth;
uniform sampler2D uNormal;
uniform vec3 uAmbientColorAvg;
layout(location=0) out vec4 glFragColor;
void main() {
    float ao = texture(uDepth, vUv).r;
    vec3 normal = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);
    float incoming = normal.y * 0.2 + 0.8;
    vec3 col = uAmbientColorAvg * (incoming * ao)
             + vec3(0.003) * (incoming * mix(1.0, 4.0, ao));
    glFragColor = vec4(col, 1.0);
}
)";
static void v92Dark() {
    static char amb[16384], ss[8192];
    snprintf(amb, sizeof amb, "%s%s%s%s", kHead, kVolume, kAmbLight, strstr(kAmbMain, "in vec2 vUv;"));
    sfix::Which w = sfix::NONE;
    char* a = sfix::patch(amb, &w);
    check(a && w == (sfix::AO | sfix::BOX | sfix::BOX2 | sfix::DARK | sfix::AMBFAST), "v92: the traced ambient pass's floor follows the night (AO and the box as before; v94 its rays' sum)");
    if (a) {
        const char* u = strstr(a, "uniform float uFpDark;\nvec3 ambientLight(");
        check(u && sfix::count(a, "uniform float uFpDark;") == 1, "uFpDark declared once, just before ambientLight");
        check(strstr(a, "        acc += vec3(0.003 - 0.003 * uFpDark) * (incoming * max(1.0, hitDist / 4.0));") && !strstr(a, "vec3(0.003) *"),
              "the floor scaled by 1 - uFpDark (0, as a program links: the engine's)");
        // v94: a pixel no ray can take into the volume's box gets the rays' sum at once, the floor as DARK has it
        const char* fast = strstr(a, "distance(pos, clamp(pos, fpVolLo, fpVolHi)) > kAmbientDist + 2.0 * uVolTexelSize");
        const char* loop = strstr(a, "    for (int i = 0; i < AMBIENT_SAMPLES; ++i) {");
        check(fast && loop && fast < loop && strstr(a, "return ambientAvg * incoming + vec3(0.003 - 0.003 * uFpDark) * (incoming * max(1.0, kAmbientDist / 4.0));"),
              "v94: past the volume's reach the rays' sum is taken at once, before the loop, with the night's floor");
        check(sfix::patch(a) == nullptr, "a traced ambient pass already fixed is left alone");
    }
    {   // v94: the sum: the rays' mean "incoming" (dir.y * 0.2 + 0.8) over cosine-weighted directions is 0.8 + 0.4/3 n.y
        unsigned s = 12345u;
        auto rnd = [&]() { s = s * 1664525u + 1013904223u; return (s >> 8) * (1.0f / 16777216.0f); };
        float worst = 0;
        for (int k = 0; k < 6; ++k) {
            const float ny = -1.0f + k * 0.4f, nx = sqrtf(fmaxf(0.0f, 1.0f - ny * ny));
            double sum = 0;
            const int n = 200000;
            for (int i = 0; i < n; ++i) {  // the engine's cosineSampleHemisphere about the normal (nx, ny, 0)
                const float r = sqrtf(rnd()), th = 6.28f * rnd(), z = sqrtf(fmaxf(0.0f, 1.0f - r * r));
                const float lx = r * cosf(th), ly = r * sinf(th);
                // t0 = (-n.y, n.x, 0), t1 = n x t0 = (0, 0, nx * nx + ny * ny): dir.y = t0.y lx + t1.y ly + n.y z
                sum += (nx * lx + ny * z) * 0.2 + 0.8;
                (void)ly;
            }
            worst = fmaxf(worst, fabsf((float)(sum / n) - (0.8f + 0.4f / 3.0f * ny)));
        }
        printf("     the rays' mean against 0.8 + 0.4/3 n.y: %.4f off at most\n", worst);
        check(worst < 0.002f, "v94: the rays' sum taken at once is their mean (cosine-weighted, 0.8 + 0.4/3 of the normal's up)");
    }
    free(a);
    snprintf(ss, sizeof ss, "%s%s", kHead, kSsaoMain);
    char* s = sfix::patch(ss, &w);
    check(s && w == sfix::DARK, "v92: the screen-space ambient pass's floor follows the night too");
    if (s) {
        const char* u = strstr(s, "uniform float uFpDark;\nuniform vec3 uAmbientColorAvg;");
        check(u && sfix::count(s, "uniform float uFpDark;") == 1 && u < strstr(s, "void main() {"), "uFpDark declared once, with the pass's uniforms");
        check(strstr(s, "             + vec3(0.003 - 0.003 * uFpDark) * (incoming * mix(1.0, 4.0, ao));") && !strstr(s, "vec3(0.003) *"),
              "its floor scaled the same way");
        check(sfix::patch(s) == nullptr, "a screen-space ambient pass already fixed is left alone");
    }
    free(s);
}

// v94: the reflection pass (Teardown mobile's libTeardownCore.so, its text as compiled after the engine's common
// pieces: the volume's uniforms and marches, blue noise, the fog): screen-space rays on BeamNG maps.
static const char* kReflBody = R"(in vec2 vTexCoord;
uniform sampler2D uNormal;
uniform sampler2D uMaterial;
uniform sampler2D uDiffuse;
uniform sampler2D uDepth;
uniform mat3 uCubeMapRot;
uniform samplerCube uCubeMap;
uniform mat4 uVpMatrix;
uniform mat4 uVpInvMatrix;
uniform vec3 uCameraPos;
uniform float uInvFar;
uniform float uJitter;
layout(location=0) out vec4 glFragColor;

vec3 worldAt(vec2 tc, float d) {
    vec4 wc = uVpInvMatrix * vec4(tc * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    return wc.xyz / wc.w;
}
float linearAt(vec2 tc) {
    float d = texture(uDepth, tc).r;
    if (d >= 1.0) return 1.0;
    return length(worldAt(tc, d) - uCameraPos) * uInvFar;
}

bool blockedInScreenspace(vec3 start, vec3 dir, float rnd) {
    vec3 mid = start + dir * (uVolTexelSize * 0.5 * rnd);
    float thickness = uVolTexelSize * uInvFar;
    vec4 p = uVpMatrix * vec4(mid, 1.0);
    vec2 tc = (p.xy / p.w) * 0.5 + vec2(0.5);
    if (tc.x < 0.0 || tc.x > 1.0 || tc.y < 0.0 || tc.y > 1.0) return false;
    float pDepth = p.w * uInvFar * 0.99;
    float depth = linearAt(tc);
    return (pDepth > depth && pDepth < depth + thickness);
}

#if RT_REFLECT
float reflRay(vec3 pos, vec3 normal, vec3 dir, float dist, float rnd) {
    if (blockedInScreenspace(pos, dir, rnd)) return uVolTexelSize * 0.5;
    pos += normal * uVolTexelSize * 0.5;
    return raycastShadowVolumeSparse(pos, dir, dist);
}
#endif

void main() {
    vec2 tc = vTexCoord;
    float sceneDepth = texture(uDepth, tc).r;
    if (sceneDepth >= 1.0) { glFragColor = vec4(0.0); return; }
    vec3 normal = normalize(texture(uNormal, tc).xyz * 2.0 - 1.0);
    if (dot(normal, normal) == 0.0) { glFragColor = vec4(0.0); return; }

    vec3 pos = worldAt(tc, sceneDepth);
    vec4 material = texture(uMaterial, tc);

    vec3 toPix = pos - uCameraPos;
    vec3 refDir = normalize(toPix - normal * (2.0 * dot(normal, toPix)));

    float roughness = 1.0 - material.g;
    float deviation = 0.1 * roughness;

    float reflectivity = material.r;
    float t = clamp(-dot(normalize(toPix), normal), 0.0, 1.0);
    t = exp2(-8.656170 * t);
    float roughFresnel = (0.1 + 0.9 * material.g);
    reflectivity += t * (1.0 - reflectivity) * roughFresnel;
    reflectivity -= 0.01;
    if (reflectivity <= 0.0) { glFragColor = vec4(0.0); return; }

#if RT_REFLECT
    blueNoiseInit(gl_FragCoord.xy);
    vec3 rnd3 = blueNoise3();
    vec3 rndDir = rnd3 * 2.0 - vec3(1.0);
    vec3 dir = normalize(refDir + rndDir * deviation);

    float maxDist = 32.0;
    float d = reflRay(pos, normal, dir, maxDist, rnd3.x);
#else
    vec3 dir = refDir;
    float maxDist = 32.0;
    float d = maxDist;
#endif

    vec4 env;
    env.rgb = textureLod(uCubeMap, uCubeMapRot * refDir, 5.0 * roughness).rgb;
    env = applyDistanceFog(env, refDir, 1.0);
    env.a = reflectivity;

    if (d < maxDist) {
        vec3 hitPos = pos + dir * d;
        vec4 hp = uVpMatrix * vec4(hitPos, 1.0);
        vec2 xy = hp.xy / hp.w * 0.5 + vec2(0.5);
        float rDepth = length(hitPos - uCameraPos) * uInvFar;
        vec2 a2 = clamp(hp.xy / hp.w, vec2(-1.0), vec2(1.0));
        a2 = pow(abs(a2), vec2(1.0));
        float a = (1.0 - a2.x) * (1.0 - a2.y);
        float dDiff = (linearAt(xy) - rDepth);
        float thickness = 2.0 * uVolTexelSize * uInvFar;
        a *= smoothstep(thickness, 0.0, abs(dDiff));
        glFragColor.rgb = texture(uDiffuse, xy).rgb * a;

        float envT = d / maxDist;
        envT *= envT;
        envT *= envT;
        glFragColor = mix(glFragColor, env, envT);
        glFragColor.a = reflectivity;
    } else {
        glFragColor = env;
    }
}
)";
static void v94Refl() {
    static const char* kVol = "uniform float uVolTexelSize;\nuniform vec3 uVolOffset;\nuniform vec3 uVolResolution;\n"
                              "float raycastShadowVolumeSparse(vec3 origin, vec3 dir, float dist)\n{\n    origin -= uVolOffset;\n    return dist;\n}\n";
    char src[16384];
    snprintf(src, sizeof src, "%s#define RT_REFLECT 1\n%s%s", kHead, kVol, kReflBody);
    sfix::Which w = sfix::NONE;
    char* r = sfix::patch(src, &w);
    check(r && (w & sfix::REFL) && (w & sfix::BOX), "v94: the reflection pass gets screen-space rays (and the volume's box)");
    if (r) {
        const char* fn = strstr(r, "float fpSsr(");
        const char* refl = strstr(r, "float reflRay(");
        const char* depth = strstr(r, "uniform sampler2D uDepth;");
        const char* vp = strstr(r, "uniform mat4 uVpMatrix;");
        check(fn && refl && depth && vp && depth < fn && vp < fn && fn < refl && sfix::count(r, "float fpSsr(") == 1,
              "fpSsr declared once, after uDepth and uVpMatrix and before reflRay");
        check(strstr(r, "#if RT_REFLECT\nfloat reflRay(") != nullptr, "reflRay still opens its own #if RT_REFLECT");
        check(strstr(r, "    float d = reflRay(pos, normal, dir, maxDist, rnd3.x);\n    if (d >= maxDist && uFpSsr.x > 0.0 && material.g > uFpSsr.w) d = fpSsr(") != nullptr,
              "a ray the volume missed is marched on screen, only on a BeamNG map and a smooth pixel");
        check(strstr(r, "float thickness = max(2.0 * uVolTexelSize, uFpSsr.x * 0.05 * d) * uInvFar;") != nullptr,
              "its depth tolerance grows with the distance on a BeamNG map (the voxel one as before)");
        check(strstr(r, "mix(env.rgb, texture(uDiffuse, xy).rgb, a) : texture(uDiffuse, xy).rgb * a;") != nullptr,
              "towards the screen's edges it fades to the cubemap on a BeamNG map, to black as before elsewhere");
        check(sfix::count(r, "uniform vec4 uFpSsr;") == 1 && sfix::patch(r) == nullptr, "uFpSsr declared once; a pass already fixed is left alone");
        check(strlen(r) > strlen(src) && strncmp(r, src, strlen(kHead)) == 0, "the header is unchanged");
        free(r);
    }
    char changed[16384];
    snprintf(changed, sizeof changed, "%s", src);
    char* p = strstr(changed, "glFragColor.rgb = texture(uDiffuse, xy).rgb * a;");
    if (p) memcpy(p, "glFragColor.rgb = texture(uDiffuse, xy).rgb * A;", strlen("glFragColor.rgb = texture(uDiffuse, xy).rgb * a;"));
    char* c = sfix::patch(changed, &w);
    check(p && !(w & sfix::REFL) && (!c || !strstr(c, "fpSsr")), "a changed reflection pass (a piece missing): no screen-space rays");
    free(c);
    // the temporal pass after it has the same roughness line but no rays: not touched by this fix
    const char* temporal = "uniform sampler2D uMaterial;\nvoid main() {\n    vec4 material = texture(uMaterial, vTexCoord);\n    float roughness = 1.0 - material.g;\n}\n";
    check(sfix::patch(temporal) == nullptr, "the reflections' temporal pass is not touched");
}

int main(int argc, char** argv) {
    char src[8192];
    snprintf(src, sizeof src, "%s%s", kHead, kBody);

    char* fixed = sfix::patch(src);
    check(fixed != nullptr, "the engine's normal-smoothing shader is recognised");
    if (fixed) {
        check(strstr(fixed, "vec3 n = texture(uNormal, vTexCoord).xyz * 2.0 - 1.0;") != nullptr, "its own normal is decoded");
        check(strstr(fixed, "n += (texture(uNormal, tc).xyz * 2.0 - 1.0) * t;") != nullptr, "the neighbours' normals are decoded");
        check(strstr(fixed, "glFragColor = vec4(n * 0.5 + 0.5, 1.0);") != nullptr, "the result is encoded as the G-buffer stores normals");
        check(sfix::count(fixed, "2.0 - 1.0") - sfix::count(src, "2.0 - 1.0") == 2 &&
              sfix::count(fixed, "* 0.5 + 0.5") - sfix::count(src, "* 0.5 + 0.5") == 1, "two decodes and one encode added");
        check(strlen(fixed) == strlen(src) + strlen(" * 2.0 - 1.0") + strlen("( * 2.0 - 1.0)") + strlen(" * 0.5 + 0.5"), "only those characters added");
        check(strncmp(fixed, src, strlen(kHead)) == 0, "the header is unchanged");
        check(sfix::patch(fixed) == nullptr, "a shader already fixed is left alone");
    }

    // glShaderSource with the source in pieces, lengths given or not
    const char* parts[3] = {kHead, kBody, ""};
    const int lens[3] = {(int)strlen(kHead), -1, 0};
    char* a = sfix::patchParts(3, parts, lens);
    char* b = sfix::patchParts(2, parts, nullptr);
    check(a && fixed && strcmp(a, fixed) == 0, "pieces with lengths: the same fix");
    check(b && fixed && strcmp(b, fixed) == 0, "NUL-terminated pieces: the same fix");
    const int cut[2] = {20, -1};  // a length shorter than the string: only that much is the source
    char* c = sfix::patchParts(2, parts, cut);
    check(c != nullptr && strncmp(c, kHead, 20) == 0 && strstr(c, "precision highp int") == nullptr, "a piece's length is respected");
    free(a);
    free(b);
    free(c);

    // left as the engine gave them
    const char* sun = "#version 300 es\nvoid main() {\n    float hitDist = raycastDirectional(worldPos, normal, dir, uLightLength);\n}\n";
    check(sfix::patch(sun) == nullptr, "another shader is not touched");
    char twice[16384];
    snprintf(twice, sizeof twice, "%s%s", src, kBody);
    check(sfix::patch(twice) == nullptr, "a piece found twice: not touched");
    char other[8192];
    snprintf(other, sizeof other, "%s", src);
    char* p = strstr(other, "                n += texture(uNormal, tc).xyz * t;");
    if (p) memcpy(p, "                n += texture(uNormal, tc).xyz * T;", strlen("                n += texture(uNormal, tc).xyz * t;"));
    check(sfix::patch(other) == nullptr, "a changed engine shader (a piece missing): not touched");
    check(sfix::patch(nullptr) == nullptr && sfix::patchParts(0, parts, nullptr) == nullptr, "no source: nothing");

    // what the lighting passes see: flat ground (stored up = 0.5 1 0.5 as 8 bits), a wall facing +x
    const V up = {q8(0.5f), 1.0f, q8(0.5f)}, east = {1.0f, q8(0.5f), q8(0.5f)};
    const V upN = {0, 1, 0}, eastN = {1, 0, 0};
    float oldNear = angleDeg(decode(smoothOld(up, 8, true)), upN), oldFar = angleDeg(decode(smoothOld(up, 8, false)), upN);
    float newNear = angleDeg(decode(smoothNew(up, 8, true)), upN), newFar = angleDeg(decode(smoothNew(up, 8, false)), upN);
    float oldWall = angleDeg(decode(smoothOld(east, 8, true)), eastN), newWall = angleDeg(decode(smoothNew(east, 8, true)), eastN);
    printf("     ground nearer than 4 m: old %.1f deg off, fixed %.2f; past 4 m: old %.2f, fixed %.2f; a wall: old %.1f, fixed %.2f\n",
           oldNear, newNear, oldFar, newFar, oldWall, newWall);
    check(oldNear > 20.0f && oldWall > 20.0f, "the engine's version turns near normals by over 20 degrees (the line)");
    check(newNear < 0.6f && newWall < 0.6f, "fixed: near normals stay within the 8-bit target's step");
    check(fabsf(newNear - newFar) < 0.6f, "fixed: the same normal either side of 4 m (no line)");
    check(oldFar < 0.6f && newFar < 0.6f, "past 4 m the normal is passed on as before");

    // the engine library itself holds the text this fix looks for
    if (argc > 1) {
        FILE* f = fopen(argv[1], "rb");
        check(f != nullptr, "engine library opened");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            char* bin = (char*)malloc((size_t)sz + 1);
            size_t got = bin ? fread(bin, 1, (size_t)sz, f) : 0;
            fclose(f);
            auto has = [&](const char* s) {
                size_t l = strlen(s);
                for (size_t i = 0; i + l <= got; ++i)
                    if (bin[i] == s[0] && memcmp(bin + i, s, l) == 0) return true;
                return false;
            };
            bool all = bin && has(sfix::kSmoothMark);
            for (const auto& e : sfix::kSmooth) all = all && has(e.find);
            check(all, "the engine library's shader text holds every piece the fix replaces");
            bool v85 = bin && has(sfix::kSunMark) && has(sfix::kBoxMark) && has(sfix::kBox2Mark) && has(sfix::kAoMark);
            for (const auto& e : sfix::kSun) v85 = v85 && has(e.find);
            for (const auto& e : sfix::kAo) v85 = v85 && has(e.find);
            check(v85, "... and every piece the sun shadow-map, volume-box and AO fixes look for (v85)");
            bool v92 = bin && has(sfix::kDarkMark) && has(sfix::kDark2Mark);
            for (const auto& e : sfix::kDark) v92 = v92 && has(e.find);
            for (const auto& e : sfix::kDark2) v92 = v92 && has(e.find);
            check(v92, "... and both ambient passes' floor lines (v92)");
            bool v94 = bin && has(sfix::kReflMark) && has(sfix::kAmbFast[0].find);
            for (const auto& e : sfix::kRefl) v94 = v94 && has(e.find);
            check(v94, "... and every piece of the reflection pass the screen-space rays go into, and the ambient rays' loop (v94)");
            free(bin);
        }
    }
    v85Fixes();
    v92Dark();
    v94Refl();
    free(fixed);
    printf("%s: %d failed\n", gFails ? "FAILED" : "OK", gFails);
    return gFails ? 1 : 0;
}
