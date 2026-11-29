// Thins the physics impact list that App::applyCollisionDamage turns into
// carves. Every impact becomes a full App::carve (damage, debris, renderer and
// shadow updates, lamp shadows, island split), and a collapsing building
// reports dozens of overlapping impacts per frame: the v13 overlay showed
// 300-450 ms per frame in carving during a collapse.
// Impact record (20 bytes, Physics::Impact): Vec3 position, int shape, float
// strength; the carve radius is 1.2 x strength.
// Impacts are sorted strongest first, and an impact is dropped when a stronger
// one on the same shape lies within kOverlap of its carve radius, since that
// carve already removes most of the same voxels.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace im {

const int kRecord = 20;
const float kOverlap = 0.75f;  // drop when closer than 0.75 x the stronger impact's radius
const int kMax = 1024;         // longer lists are left alone

struct Impact { float x, y, z; int shape; float strength; };
static_assert(sizeof(Impact) == kRecord, "Physics::Impact layout");

// Reduces n records in place, strongest first; returns the new count.
inline int merge(uint8_t* recs, int n) {
    if (n < 2 || n > kMax) return n;
    Impact* v = (Impact*)recs;
    for (int i = 0; i < n; ++i)
        if (!(v[i].strength == v[i].strength) || !(v[i].x == v[i].x)) return n;  // NaN: untouched
    // Insertion sort by strength, descending (lists are short; stable).
    for (int i = 1; i < n; ++i) {
        Impact t = v[i];
        int j = i - 1;
        while (j >= 0 && v[j].strength < t.strength) { v[j + 1] = v[j]; --j; }
        v[j + 1] = t;
    }
    int out = 0;
    for (int i = 0; i < n; ++i) {
        bool covered = false;
        for (int k = 0; k < out && !covered; ++k) {
            if (v[k].shape != v[i].shape) continue;
            float r = 1.2f * v[k].strength * kOverlap;
            float dx = v[i].x - v[k].x, dy = v[i].y - v[k].y, dz = v[i].z - v[k].z;
            covered = dx * dx + dy * dy + dz * dz < r * r;
        }
        if (!covered) v[out++] = v[i];
    }
    return out;
}

}  // namespace im
