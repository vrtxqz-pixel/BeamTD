// Health and damage rules for first person and multiplayer: fall damage,
// bullet damage that falls off with distance, explosion damage, and hit tests
// of shots against other players' bodies. No engine code here.
#pragma once
#include <math.h>

namespace dmg {

const float kMaxHealth = 100.0f;
const float kPlayerHeight = 1.8f, kPlayerRadius = 0.35f;
const float kRespawnTime = 5.0f;

// Weapon / cause ids carried in kill messages (match wv:: tool ids 1..6).
enum Cause { WORLD = 0, SLEDGE = 1, RIFLE, SHOTGUN, PIPEBOMB, BOMB, ROCKET, CAR = 7, FALL = 10, CRASH = 11 };

inline const char* causeName(int c) {
    switch (c) {
    case SLEDGE: return "Sledge";
    case RIFLE: return "Rifle";
    case SHOTGUN: return "Shotgun";
    case PIPEBOMB: return "Pipe bomb";
    case BOMB: return "Bomb";
    case ROCKET: return "Rocket";
    case FALL: return "Fall";
    case CAR: return "Car explosion";
    case CRASH: return "Crash";
    default: return "World";
    }
}

inline float lerpClamp(float d, float d0, float d1, float v0, float v1) {
    if (d <= d0) return v0;
    if (d >= d1) return v1;
    return v0 + (v1 - v0) * (d - d0) / (d1 - d0);
}

// Landing at `speed` m/s (gravity 22 m/s^2): harmless below 13 m/s (a ~4 m drop),
// ~40 at 8 m, lethal from ~18 m.
inline float fall(float speed) { return speed > 13.0f ? (speed - 13.0f) * 6.8f : 0.0f; }

// Cars. Crash strength = horizontal speed lost in one hit (m/s).
// Driver and passenger: nothing below 7 m/s (25 km/h), 25 at 12 m/s, 48 at 60 km/h.
inline float crash(float strength) { return strength > 7.0f ? (strength - 7.0f) * 5.0f : 0.0f; }
// The car: 100 health; 40 lost at 12 m/s, so about three hard hits wreck it.
inline float carWear(float strength) { return strength > 4.0f ? (strength - 4.0f) * 5.0f : 0.0f; }
const float kCarFireStrength = 14.0f;  // one hit this hard (50 km/h) sets the hood on fire
const float kCarFireTime = 5.0f;       // ...and it explodes this long after
const float kCarExplosion = 1.8f;      // explosion size (the bomb is 1.5)

// Per bullet / pellet / swing: close = higher, far = lower.
inline float bullet(int tool, float dist) {
    switch (tool) {
    case RIFLE: return lerpClamp(dist, 10.0f, 80.0f, 45.0f, 15.0f);
    case SHOTGUN: return lerpClamp(dist, 4.0f, 30.0f, 14.0f, 2.0f);  // x9 pellets
    case SLEDGE: return dist <= 2.6f ? 60.0f : 0.0f;
    default: return 0.0f;
    }
}

// Explosion of App::explode size `size` (pipe bomb 0.75, rocket 1, bomb 1.5).
inline float explosionRadius(float size) { return 3.0f + 3.0f * size; }
inline float explosion(float size, float dist, bool blocked) {
    float r = explosionRadius(size);
    if (dist >= r) return 0.0f;
    float f = 1.0f - dist / r;
    float d = (60.0f + 60.0f * size) * f * f;
    return blocked ? d * 0.5f : d;
}

// Ray (origin o, unit direction d) against a standing player: a vertical
// capsule from feet to feet + kPlayerHeight. Returns the hit distance, or -1.
inline float rayPlayer(const float o[3], const float d[3], const float feet[3], float maxDist) {
    const float r = kPlayerRadius;
    float a0 = feet[1] + r, a1 = feet[1] + kPlayerHeight - r;  // segment ends (y)
    // Closest approach of the ray to the vertical axis, in the horizontal plane.
    float ox = o[0] - feet[0], oz = o[2] - feet[2];
    float best = -1.0f;
    float A = d[0] * d[0] + d[2] * d[2];
    if (A > 1e-8f) {
        float B = 2 * (ox * d[0] + oz * d[2]);
        float C = ox * ox + oz * oz - r * r;
        float disc = B * B - 4 * A * C;
        if (disc >= 0) {
            float t = (-B - sqrtf(disc)) / (2 * A);
            if (t < 0) t = (-B + sqrtf(disc)) / (2 * A);
            float y = o[1] + d[1] * t;
            if (t >= 0 && y >= a0 && y <= a1) best = t;
        }
    }
    // End caps (spheres).
    for (int k = 0; k < 2; ++k) {
        float c[3] = {feet[0], k ? a1 : a0, feet[2]};
        float m[3] = {o[0] - c[0], o[1] - c[1], o[2] - c[2]};
        float b = m[0] * d[0] + m[1] * d[1] + m[2] * d[2];
        float cc = m[0] * m[0] + m[1] * m[1] + m[2] * m[2] - r * r;
        float disc = b * b - cc;
        if (disc < 0) continue;
        float t = -b - sqrtf(disc);
        if (t < 0) t = -b + sqrtf(disc);
        if (t >= 0 && (best < 0 || t < best)) best = t;
    }
    return best >= 0 && best <= maxDist ? best : -1.0f;
}

// Red overlay strength for a hit of `amount` health: 50+ is the full 70 %.
inline float hurtAlpha(float amount) {
    float a = 0.7f * amount / 50.0f;
    return a > 0.7f ? 0.7f : (a < 0 ? 0 : a);
}

}  // namespace dmg
