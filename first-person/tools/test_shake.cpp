// Desktop test of the first-person camera shake (native/camera_shake.h).
// Build: c++ -std=c++17 tools/test_shake.cpp
#include <initializer_list>
#include <stdio.h>

#include "../native/camera_shake.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

const float kDeg = 180.0f / 3.14159265f;
const float kDt = 1 / 60.0f;

struct Peak { float pitch = 0, yaw = 0, roll = 0; float settle = 0; };

// Run for `secs`, recording the largest angles and when it last exceeded 0.05 deg.
static Peak run(cs::Shake& s, float secs, float walk = 0) {
    Peak p;
    float bob = 0;
    for (int i = 0; i < (int)(secs / kDt); ++i) {
        bob += kDt * (3.0f + walk * 8.0f * 1.6f);
        cs::update(s, kDt, walk, bob);
        p.pitch = fmaxf(p.pitch, fabsf(s.outPitch) * kDeg);
        p.yaw = fmaxf(p.yaw, fabsf(s.outYaw) * kDeg);
        p.roll = fmaxf(p.roll, fabsf(s.outRoll) * kDeg);
        float m = fmaxf(fabsf(s.outPitch), fmaxf(fabsf(s.outYaw), fabsf(s.outRoll))) * kDeg;
        if (m > 0.05f) p.settle = (i + 1) * kDt;
    }
    return p;
}

static float biggest(const Peak& p) { return fmaxf(p.pitch, fmaxf(p.yaw, p.roll)); }

int main() {
    // Walking: mostly roll, very little pitch and yaw; sprinting a bit more.
    for (float walk : {4.5f / 8.0f, 1.0f}) {
        cs::Shake s;
        Peak p = run(s, 3.0f, walk);
        printf("walk %.2f: roll %.2f, pitch %.2f, yaw %.2f deg\n", walk, p.roll, p.pitch, p.yaw);
        CHECK(p.roll > 1.0f && p.roll < 2.5f, "walking roll %.2f deg", p.roll);
        CHECK(p.pitch < p.roll * 0.3f && p.yaw < p.roll * 0.3f, "walk pitch %.2f / yaw %.2f should be far below roll", p.pitch, p.yaw);
    }
    {
        cs::Shake s;
        Peak p = run(s, 1.0f, 0.0f);
        CHECK(biggest(p) == 0.0f && cs::idle(s), "standing still should not shake (%.3f deg)", biggest(p));
    }

    // Each weapon kick: visible, its own feel, and settled within ~1 s.
    const char* names[] = {"", "sledge swing", "sledge hit", "rifle", "shotgun", "place bomb", "rocket"};
    float peaks[7] = {};
    for (int k = cs::SLEDGE_SWING; k <= cs::ROCKET; ++k) {
        cs::Shake s;
        cs::kick(s, k);
        Peak p = run(s, 2.0f);
        peaks[k] = biggest(p);
        printf("%-12s pitch %.2f yaw %.2f roll %.2f deg, settles %.2f s\n", names[k], p.pitch, p.yaw, p.roll, p.settle);
        CHECK(peaks[k] > 0.3f, "%s kick too small", names[k]);
        CHECK(p.settle < 1.2f, "%s takes %.2f s to settle", names[k], p.settle);
    }
    CHECK(peaks[cs::SHOTGUN] > peaks[cs::RIFLE] * 2, "shotgun should kick much harder than the rifle");
    CHECK(peaks[cs::SLEDGE_HIT] > peaks[cs::SLEDGE_SWING], "sledge landing should be harder than the lift");

    // Explosions: a bomb next to you is violent, a far one barely registers.
    float bombNear, bombFar;
    {
        cs::Shake s;
        cs::explosion(s, 3.0f, 1.5f);
        Peak p = run(s, 3.0f);
        bombNear = biggest(p);
        printf("bomb at 3 m: pitch %.2f yaw %.2f roll %.2f deg, settles %.2f s\n", p.pitch, p.yaw, p.roll, p.settle);
        CHECK(bombNear > 1.5f * peaks[cs::SHOTGUN], "a close bomb (%.2f deg) should be more violent than the shotgun (%.2f)", bombNear, peaks[cs::SHOTGUN]);
        CHECK(p.settle > 1.0f && p.settle < 2.5f, "bomb rumble lasts %.2f s", p.settle);
    }
    {
        cs::Shake s;
        cs::explosion(s, 18.0f, 1.5f);
        bombFar = biggest(run(s, 3.0f));
        cs::Shake t;
        cs::explosion(t, 40.0f, 1.5f);
        printf("bomb at 18 m: %.2f deg, at 40 m: %.2f deg\n", bombFar, biggest(run(t, 3.0f)));
        CHECK(bombFar < bombNear * 0.3f, "distant bomb too strong");
        CHECK(cs::idle(t), "out-of-range bomb should not shake");
    }
    {
        cs::Shake s;
        for (int i = 0; i < 5; ++i) cs::explosion(s, 0.5f, 1.5f);
        Peak p = run(s, 3.0f);
        CHECK(biggest(p) <= 0.35f * kDeg + 0.01f, "stacked explosions must stay bounded (%.1f deg)", biggest(p));
    }
    {
        cs::Shake s;
        cs::kick(s, cs::SHOTGUN);
        cs::update(s, 10.0f, 0, 0);  // a long stall
        CHECK(fabsf(s.outPitch) < 0.4f && s.outPitch == s.outPitch, "stall made the spring blow up");
    }

    // View matrix: zero shake is the identity; looking up moves what was straight
    // ahead down the screen; looking left moves it right; rolling keeps it orthonormal.
    {
        float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        cs::Shake s;
        cs::applyToView(s, m);
        CHECK(m[0] == 1 && m[5] == 1 && m[10] == 1 && m[1] == 0, "zero shake changed the view");
        auto ahead = [](const cs::Shake& sh, float* out) {
            float v[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            cs::applyToView(sh, v);
            // world point (0, 0, -1): third column negated
            out[0] = -v[8]; out[1] = -v[9]; out[2] = -v[10];
        };
        float p[3];
        s.outPitch = 0.1f; ahead(s, p);
        CHECK(p[1] < -0.09f, "pitch up should move the forward point down (y %.3f)", p[1]);
        s.outPitch = 0; s.outYaw = 0.1f; ahead(s, p);
        CHECK(p[0] > 0.09f, "yaw left should move the forward point right (x %.3f)", p[0]);
        s.outYaw = 0; s.outRoll = 0.2f; s.outPitch = 0.1f;
        float v[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 3, 4, 5, 1};
        cs::applyToView(s, v);
        float l0 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2], dot = v[0] * v[4] + v[1] * v[5] + v[2] * v[6];
        CHECK(fabsf(l0 - 1) < 1e-5f && fabsf(dot) < 1e-5f && v[15] == 1, "rotation not orthonormal");
        CHECK(fabsf(v[12] * v[12] + v[13] * v[13] + v[14] * v[14] - 50) < 1e-3f, "camera position changed");
    }

    if (failures) { printf("%d camera shake check(s) failed\n", failures); return 1; }
    printf("camera shake checks passed\n");
    return 0;
}
