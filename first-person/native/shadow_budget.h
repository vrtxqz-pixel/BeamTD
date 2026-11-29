// The level's shadow volume (the engine's ShadowVolume::build): one byte per texel, in memory and
// as a GPU 3D texture with its LODs, over the box of every shape, at MemTier::shadowTexel (0.5 m
// on phones with 4 GB of RAM or more, 1 m below). Its size follows how far apart a map's shapes
// are, not how many voxels it has: New York mini MODERN (1,010 x 117 x 838 m) made 802 MB where
// Lockelle makes 15 MB, and the phone stopped responding while loading it. The engine only
// doubles the texel when a side is longer than the GPU's 3D texture size (2048 on most phones,
// which New York's 2023 texels fit), so the shim's ShadowVolume::build hook first doubles it
// until the volume fits kBudget, as the engine already does on phones under 4 GB.
#pragma once
#include <math.h>
#include <stddef.h>

#include "car.h"

namespace shadow {

const double kBudget = 256.0 * 1024 * 1024;  // texels (bytes): Russian Town Winter's is 146 M
const float kMaxTexel = 4.0f;                // the engine's cap on -shadowtexel

// Texels along one side, in the engine's float arithmetic (ShadowVolume::build).
inline int side(float lo, float hi, float t) {
    const int n = (int)((hi - lo + (t + t)) / t);
    return n < 0 ? 1 : n + 1;
}

inline double texels(const float* lo, const float* hi, float t) {
    return (double)side(lo[0], hi[0], t) * side(lo[1], hi[1], t) * side(lo[2], hi[2], t);
}

inline float texel(const float* lo, const float* hi, float t) {
    while (t > 0 && t < kMaxTexel && texels(lo, hi, t) > kBudget) t *= 2;
    return t;
}

// The box of every shape's world AABB: the scene bounds SceneFile::parse stores and the volume
// covers (equal on every map tools/harness/scene_check RENDER_PROBE compares). False: no shapes.
inline bool bounds(const void* scene, float* lo, float* hi) {
    car::Span s = car::span(scene, car::kSdShapes);
    const size_t n = s.n(car::kShapeSz);
    for (int a = 0; a < 3; ++a) {
        lo[a] = INFINITY;
        hi[a] = -INFINITY;
    }
    for (size_t i = 0; i < n; ++i) {
        const float* b = (const float*)(s.b + i * car::kShapeSz + car::kShAabb);
        for (int a = 0; a < 3; ++a) {
            lo[a] = fminf(lo[a], b[a]);
            hi[a] = fmaxf(hi[a], b[3 + a]);
        }
    }
    return n > 0 && lo[0] <= hi[0] && lo[1] <= hi[1] && lo[2] <= hi[2];
}

}  // namespace shadow
