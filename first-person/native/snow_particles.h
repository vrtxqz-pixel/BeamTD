// Snow as the engine's own particles (ParticleSystems::spawn), so flakes are
// drawn, lit, fogged and depth-tested by the engine's particle renderer and
// stop on roofs through its particle collision. Layout of ParticleParams (66 B),
// read from spawnFireEmber/spawnFireSmoke and ParticleSystems::age/integrate on
// x86_64: colour start rgba +0x00, colour end +0x10, +0x20/+0x24 (embers 3->0),
// radius start/end +0x28/+0x2c, vertical acceleration start/end +0x30/+0x34,
// drag start/end +0x38/+0x3c, two flags +0x40/+0x41. Engine independent.
#pragma once
#include <stdint.h>
#include <string.h>

namespace snowp {

struct V3 { float x, y, z; };
struct Params { uint8_t b[66]; };

const int kSystem = 0;          // a colliding system (tools/harness/particle_check)
const int kSprite = 4;          // the solid white disc in gfx/particles.png (embers use it); -1 is soft smoke
const float kLife = 30.0f;      // at most: a flake ends where its path meets a surface
const float kHeight = 12.0f;    // spawned this far above the eye
const float kRadius = 22.0f;    // within this distance of the eye (horizontally)

inline float rnd(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return (float)(s >> 8) / 16777216.0f;
}

inline void put4(Params& p, int off, float a, float b, float c, float d) {
    float v[4] = {a, b, c, d};
    memcpy(p.b + off, v, 16);
}

// amount 0..1 only scales the flake size a little; how many fall is the caller's rate.
inline Params params(float amount) {
    Params p;
    memset(p.b, 0, sizeof p.b);
    put4(p, 0x00, 1.0f, 1.0f, 1.0f, 1.0f);     // colour start: opaque white (v40 was faint, user report)
    put4(p, 0x10, 1.0f, 1.0f, 1.0f, 1.0f);     // colour end (no fade while falling)
    float r = 0.05f + 0.02f * amount;          // v41 0.03-0.042 m read as faint on a phone (user report)
    put4(p, 0x20, 0.0f, 0.0f, r, r);           // (+0x20/+0x24 unused), radius start/end
    put4(p, 0x30, 0.0f, 0.0f, 0.0f, 0.0f);     // no extra acceleration, no drag: steady fall
    p.b[0x40] = 1;
    p.b[0x41] = 1;
    return p;
}

// A falling flake: about 1.1 m/s down with a little drift.
inline V3 velocity(uint32_t& s) {
    return V3{(rnd(s) - 0.5f) * 0.5f + 0.25f, -(0.9f + rnd(s) * 0.5f), (rnd(s) - 0.5f) * 0.5f + 0.1f};
}

// Flakes to spawn this frame for amount 0..1 (about 400/s at 1, 220/s at 0.4).
inline int perFrame(float amount, float dt, float& carry) {
    float want = (100.0f + 300.0f * amount) * dt + carry;
    int n = (int)want;
    carry = want - n;
    return n > 64 ? 64 : n;
}

// One flake near the eye. ray(origin, dir, maxDist) -> distance to the first
// surface (maxDist when none) is the engine's raycastScene. The engine's
// particle collision does not stop flakes (particle_check), so each flake is
// traced once: none spawn under cover (a roof above the spawn point), and each
// lives exactly until it reaches the first surface on its straight path, so
// flakes end on roofs, ground and props and never fall into rooms.
template <class Ray>
inline bool spawnOne(Ray ray, V3 eye, uint32_t& seed, V3* pos, V3* vel, float* life) {
    float a = rnd(seed) * 6.2831853f, r = kRadius * __builtin_sqrtf(rnd(seed));
    V3 p = {eye.x + r * __builtin_cosf(a), eye.y + kHeight * (0.5f + rnd(seed) * 0.6f), eye.z + r * __builtin_sinf(a)};
    if (ray(p, V3{0, 1, 0}, 80.0f) < 80.0f) return false;  // under a roof, or inside something
    V3 v = velocity(seed);
    float speed = __builtin_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    V3 d = {v.x / speed, v.y / speed, v.z / speed};
    float maxd = speed * kLife;
    float hit = ray(p, d, maxd);
    if (hit < 0.3f) return false;
    *pos = p;
    *vel = v;
    *life = hit / speed;
    return true;
}

}  // namespace snowp
