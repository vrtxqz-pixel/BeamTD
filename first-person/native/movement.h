// First-person body collision, independent of the engine so it can be tested
// on the desktop (tools/test_move.cpp). The body is a vertical capsule of radius
// kRadius from the feet to just above the eye; `p` is the eye position.
#pragma once
#include <math.h>

struct Vec3 { float x, y, z; };

inline float len(Vec3 v) { return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); }
inline Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 norm(Vec3 v) { float l = len(v); return l > 1e-6f ? mul(v, 1.0f / l) : Vec3{0, 0, 0}; }

namespace mv {

const float kStand = 1.7f, kCrouch = 1.0f, kRadius = 0.3f;
const float kStepUp = 0.45f;  // tallest ledge walked onto without jumping

// Distance to the first hit along dir, or maxDist. Set by the caller.
inline float (*ray)(Vec3 o, Vec3 dir, float maxDist) = nullptr;

// Heights (above the feet) the body is probed at: just above step height up to the head.
template <class F> void forHeights(float feet, float eyeY, F f) {
    float top = eyeY + 0.1f;
    for (float hgt = feet + kStepUp + 0.05f;; hgt += 0.3f) {
        if (hgt > top) hgt = top;
        f(hgt);
        if (hgt >= top) break;
    }
}

// Would moving `dist` along `dir` push the body into something? Rays from the
// centre and both sides of the body: a single centre ray runs almost parallel
// to a wall when sliding along it and misses, letting the body creep in.
inline bool blocked(Vec3 p, float eye, Vec3 dir, float dist) {
    Vec3 side = {-dir.z * kRadius * 0.9f, 0, dir.x * kRadius * 0.9f};
    bool hit = false;
    forHeights(p.y - eye, p.y, [&](float h) {
        if (hit) return;
        Vec3 c = {p.x, h, p.z};
        if (ray(c, dir, dist + kRadius) < dist + kRadius) { hit = true; return; }
        for (int s = -1; s <= 1; s += 2) {
            Vec3 o = {c.x + side.x * s, h, c.z + side.z * s};
            if (ray(o, dir, dist + 0.5f * kRadius) < dist + 0.5f * kRadius) { hit = true; return; }
        }
    });
    return hit;
}

// Push the body back out to kRadius from any wall it got closer to (corners,
// thin geometry the move rays slipped past). Rays start at the body centre.
inline void pushOut(Vec3& p, float eye) {
    const float s = 0.70710678f;
    const float dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {s, s}, {s, -s}, {-s, s}, {-s, -s}};
    for (int iter = 0; iter < 2; ++iter) {
        float px = 0, pz = 0;
        forHeights(p.y - eye, p.y, [&](float h) {
            for (const auto& d : dirs) {
                float hit = ray(Vec3{p.x, h, p.z}, Vec3{d[0], 0, d[1]}, kRadius);
                if (hit < kRadius) {
                    float push = kRadius - hit;
                    if (d[0] * px < push * fabsf(d[0])) px = -d[0] * push;  // strongest push per axis
                    if (d[1] * pz < push * fabsf(d[1])) pz = -d[1] * push;
                }
            }
        });
        if (px == 0 && pz == 0) break;
        p.x += px; p.z += pz;
    }
}

// Free space above the feet: eye height that fits under whatever is overhead.
inline float headroomEye(Vec3 p, float eye) {
    float feet = p.y - eye;
    float up = ray(Vec3{p.x, feet + 0.3f, p.z}, Vec3{0, 1, 0}, kStand + 0.2f);
    return 0.3f + up - 0.15f;  // keep the eye 15 cm under the ceiling
}

// Height of the highest ground under a small footprint around (x, z): the
// distance down from `from`, or maxDist. Several rays keep the height from
// flickering on single-voxel bumps and gaps.
inline float groundBelow(Vec3 from, float maxDist) {
    const float r = 0.18f;
    const float off[5][2] = {{0, 0}, {r, 0}, {-r, 0}, {0, r}, {0, -r}};
    float best = maxDist;
    for (const auto& o : off) {
        float d = ray(Vec3{from.x + o[0], from.y, from.z + o[1]}, Vec3{0, -1, 0}, maxDist);
        if (d < best) best = d;
    }
    return best;
}

// Horizontal move with sliding; returns false when a wall stopped part of it.
inline bool slide(Vec3& p, float eye, Vec3 h) {
    float hl = len(h);
    if (hl <= 1e-5f) return true;
    bool free = !blocked(p, eye, norm(h), hl);
    if (free) {
        p.x += h.x; p.z += h.z;
    } else {
        if (fabsf(h.x) > 1e-5f && !blocked(p, eye, Vec3{h.x > 0 ? 1.0f : -1.0f, 0, 0}, fabsf(h.x))) p.x += h.x;
        if (fabsf(h.z) > 1e-5f && !blocked(p, eye, Vec3{0, 0, h.z > 0 ? 1.0f : -1.0f}, fabsf(h.z))) p.z += h.z;
    }
    pushOut(p, eye);
    return free;
}

// Gravity, jumping, ceilings and ground. Returns true on a hard landing;
// *landSpeed gets the downward speed of any landing this step (for fall damage).
inline bool fall(Vec3& p, float eye, float& velY, bool& grounded, bool jump, float fdt, float* landSpeed = nullptr) {
    bool wasGrounded = grounded;
    if (jump && grounded) { velY = 7.0f; grounded = false; }
    velY -= 22.0f * fdt;
    if (velY < -40.0f) velY = -40.0f;
    float dy = velY * fdt;
    float fallSpeed = -velY;

    if (dy > 0.0f) {
        float c = ray(p, Vec3{0, 1, 0}, dy + 0.15f);
        if (c < dy + 0.15f) { dy = fmaxf(0.0f, c - 0.15f); velY = 0.0f; }
    }

    // Ground is searched from step height down, never from the eye: under a low
    // roof the eye can be inside it, and a ray started there found the roof's top.
    float feet = p.y - eye;
    float start = feet + kStepUp + 0.05f;  // above anything blocked() lets us walk onto
    float probe = kStepUp + 0.05f + fmaxf(0.0f, -dy) + (grounded ? 0.5f : 0.05f);
    float g = groundBelow(Vec3{p.x, start, p.z}, probe);
    float groundY = start - g;
    // Only step up onto ground with room to stand on it. A hit at the probe's
    // start means the probe began inside a wall; stepping onto that walked the
    // player up the wall a step at a time.
    bool stepUp = groundY > feet + 0.001f;
    if (g < probe && stepUp) {
        bool insideWall = g < 0.02f;
        float room = ray(Vec3{p.x, groundY + 0.05f, p.z}, Vec3{0, 1, 0}, 0.7f);
        if (insideWall || room < 0.7f) g = probe;
    }
    if (g < probe && velY <= 0.0f && (feet + dy <= groundY + 0.001f || grounded)) {
        p.y = groundY + eye;
        velY = 0.0f;
        grounded = true;
    } else {
        p.y += dy;
        grounded = false;
    }
    if (landSpeed) *landSpeed = grounded && !wasGrounded ? fallSpeed : 0.0f;
    return grounded && !wasGrounded && fallSpeed > 4.0f;
}

}  // namespace mv
