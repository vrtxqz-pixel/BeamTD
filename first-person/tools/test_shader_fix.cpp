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
            free(bin);
        }
    }
    free(fixed);
    printf("%s: %d failed\n", gFails ? "FAILED" : "OK", gFails);
    return gFails ? 1 : 0;
}
