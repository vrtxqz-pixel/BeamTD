// First-person camera shake: a small walking sway plus per-weapon kicks and an
// explosion rumble. Pure maths, so tools/test_shake.cpp can check it on the
// desktop; fp_shim.cpp applies the result to the engine's view matrix.
// Angles are radians: pitch > 0 looks up, yaw > 0 turns left, roll > 0 tilts
// the view anticlockwise.
#pragma once
#include <math.h>

namespace cs {

enum Kind { SLEDGE_SWING = 1, SLEDGE_HIT, RIFLE, SHOTGUN, PLACE, ROCKET };

// Damped spring, kicked by adding velocity. Settles in ~0.4 s.
struct Spring {
    float x = 0, v = 0;
    void step(float dt) {
        const float k = 260.0f, c = 20.0f;
        for (int i = 0; i < 4; ++i) {  // substeps keep it stable at 10 fps
            float h = dt * 0.25f;
            v += (-k * x - c * v) * h;
            x += v * h;
        }
    }
};

struct Shake {
    Spring pitch, yaw, roll;
    float trauma = 0;  // 0..1 explosion rumble; the shake grows with its square
    float clock = 0;
    unsigned seed = 12345;
    float outPitch = 0, outYaw = 0, outRoll = 0;
};

inline float rnd(Shake& s) {  // -1..1
    s.seed = s.seed * 1664525u + 1013904223u;
    return (float)((s.seed >> 8) & 0xFFFF) / 32767.5f - 1.0f;
}

// Smooth noise in -1..1 from a few incommensurate sines.
inline float wobble(float t, float phase) {
    return (sinf(t * 23.0f + phase) + 0.6f * sinf(t * 37.3f + phase * 2.1f) + 0.4f * sinf(t * 13.7f + phase * 3.7f)) / 2.0f;
}

// Per-weapon kick, each with its own feel.
inline void kick(Shake& s, int kind) {
    switch (kind) {
    case SLEDGE_SWING:  // lean into the lift
        s.pitch.v += 0.25f; s.roll.v -= 0.25f;
        break;
    case SLEDGE_HIT:  // heavy jolt down and a twist as it lands
        s.pitch.v -= 0.75f; s.roll.v += 0.55f; s.yaw.v += 0.15f * rnd(s);
        s.trauma = fminf(1.0f, s.trauma + 0.12f);
        break;
    case RIFLE:  // short, crisp climb
        s.pitch.v += 0.9f; s.yaw.v += 0.25f * rnd(s); s.roll.v += 0.35f * rnd(s);
        s.trauma = fminf(1.0f, s.trauma + 0.12f);
        break;
    case SHOTGUN:  // big shove up and a roll
        s.pitch.v += 2.2f; s.yaw.v += 0.5f * rnd(s); s.roll.v += 1.1f * (rnd(s) > 0 ? 1 : -1);
        s.trauma = fminf(1.0f, s.trauma + 0.3f);
        break;
    case PLACE:  // crouch-and-place dip
        s.pitch.v -= 0.2f; s.roll.v += 0.08f;
        break;
    case ROCKET:  // shoulder kick and a launch rumble
        s.pitch.v += 1.6f; s.roll.v -= 0.8f; s.yaw.v += 0.3f * rnd(s);
        s.trauma = fminf(1.0f, s.trauma + 0.5f);
        break;
    }
}

// An explosion `dist` metres away, App::explode size (bomb 1.5, pipe bomb 0.75,
// rocket 1). Up close it is violent; it fades out by 8 m + 14 m per unit size.
inline void explosion(Shake& s, float dist, float size) {
    float reach = 8.0f + 14.0f * size;
    float f = 1.0f - dist / reach;
    if (f <= 0) return;
    f = f * f * size;
    s.trauma = fminf(1.0f, s.trauma + 0.9f * f);
    s.pitch.v += 1.6f * f * (0.6f + 0.4f * rnd(s));
    s.roll.v += 1.4f * f * rnd(s);
    s.yaw.v += 0.8f * f * rnd(s);
}

// walk is 0..1 (wv::Anim::walk), bob the stride phase (one cycle = two steps).
inline void update(Shake& s, float dt, float walk, float bob) {
    if (!(dt > 0)) return;
    if (dt > 0.1f) dt = 0.1f;
    s.clock += dt;
    s.pitch.step(dt); s.yaw.step(dt); s.roll.step(dt);
    s.trauma = fmaxf(0.0f, s.trauma - dt * 0.65f);

    // Walking: mostly roll with the stride, a hint of pitch per step and yaw per stride.
    float wr = 0.035f * walk * sinf(bob);
    float wp = 0.007f * walk * cosf(2.0f * bob);
    float wy = 0.005f * walk * sinf(bob + 0.5f);

    float t2 = s.trauma * s.trauma;
    float np = 0.10f * t2 * wobble(s.clock, 0.0f);
    float ny = 0.07f * t2 * wobble(s.clock, 1.7f);
    float nr = 0.14f * t2 * wobble(s.clock, 4.2f);

    auto lim = [](float v) { return v > 0.35f ? 0.35f : (v < -0.35f ? -0.35f : v); };
    s.outPitch = lim(s.pitch.x + wp + np);
    s.outYaw = lim(s.yaw.x + wy + ny);
    s.outRoll = lim(s.roll.x + wr + nr);
}

inline bool idle(const Shake& s) {
    return fabsf(s.outPitch) < 1e-5f && fabsf(s.outYaw) < 1e-5f && fabsf(s.outRoll) < 1e-5f;
}

// view = C^-1 * view, where C turns the camera by yaw, then pitch, then roll in
// its own frame. Column-major 4x4, as Mat4::lookAt writes it.
inline void applyToView(const Shake& s, float* m) {
    float cy = cosf(s.outYaw), sy = sinf(s.outYaw);
    float cp = cosf(s.outPitch), sp = sinf(s.outPitch);
    float cr = cosf(s.outRoll), sr = sinf(s.outRoll);
    // C = Ry * Rx * Rz (row-major c[row][col]); R = C transposed.
    float c[3][3] = {
        {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp},
        {cp * sr, cp * cr, -sp},
        {-sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp},
    };
    float out[16];
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) {
            float v;
            if (row == 3) v = m[col * 4 + 3];
            else v = c[0][row] * m[col * 4 + 0] + c[1][row] * m[col * 4 + 1] + c[2][row] * m[col * 4 + 2];
            out[col * 4 + row] = v;
        }
    for (int i = 0; i < 16; ++i) m[i] = out[i];
}

}  // namespace cs
