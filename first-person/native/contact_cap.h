// Contact reduction for voxel shape pairs. The engine emits one contact per
// touching voxel with no cap, so a big chunk lying on the ground produces
// thousands of contacts that the solver iterates every frame. For pairs above
// kCapFrom contacts this keeps the deepest contact per (cell, normal direction)
// on a kGrid^3 grid over the contacts' bounding box: the support area and every
// facing direction survive, the count drops to tens.
// Record layout (52 bytes, from collideVoxelShapes): ints at 0..15 (shape and
// voxel ids), position at 16, normal at 28, depth at 40, two cached floats.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace cc {

const int kRecord = 52, kPos = 16, kNormal = 28, kDepth = 40;
const int kCapFrom = 96;  // smaller pairs are left exactly as the engine made them
const int kGrid = 6;
const int kSlots = kGrid * kGrid * kGrid * 6;

inline float f(const uint8_t* r, int off) { float v; memcpy(&v, r + off, 4); return v; }

// Normal direction bucket 0..5: dominant axis and its sign.
inline int dirOf(const uint8_t* r) {
    float n[3] = {f(r, kNormal), f(r, kNormal + 4), f(r, kNormal + 8)};
    int a = 0;
    if (fabsf(n[1]) > fabsf(n[a])) a = 1;
    if (fabsf(n[2]) > fabsf(n[a])) a = 2;
    return a * 2 + (n[a] < 0 ? 1 : 0);
}

// Reduces the n records at `recs` in place (order preserved); returns the new count.
inline int reduce(uint8_t* recs, int n) {
    if (n <= kCapFrom) return n;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k) {
            float p = f(recs + i * kRecord, kPos + 4 * k);
            if (!(p == p)) return n;  // NaN: leave the engine's data alone
            lo[k] = fminf(lo[k], p);
            hi[k] = fmaxf(hi[k], p);
        }
    int16_t best[kSlots];
    memset(best, 0xff, sizeof best);  // -1
    for (int i = 0; i < n && i < 32767; ++i) {
        const uint8_t* r = recs + i * kRecord;
        int cell = 0;
        for (int k = 0; k < 3; ++k) {
            float ext = hi[k] - lo[k];
            int c = ext > 1e-4f ? (int)((f(r, kPos + 4 * k) - lo[k]) / ext * kGrid) : 0;
            if (c >= kGrid) c = kGrid - 1;
            if (c < 0) c = 0;
            cell = cell * kGrid + c;
        }
        int s = cell * 6 + dirOf(r);
        if (best[s] < 0) best[s] = (int16_t)i;
        else if (f(r, kDepth) > f(recs + best[s] * kRecord, kDepth)) best[s] = (int16_t)i;
    }
    if (n > 32767) return n;
    // Mark kept records, then compact in original order.
    uint8_t mark[32767 / 8 + 1];
    memset(mark, 0, (n + 7) / 8);
    for (int s = 0; s < kSlots; ++s)
        if (best[s] >= 0) mark[best[s] >> 3] |= (uint8_t)(1 << (best[s] & 7));
    int out = 0;
    for (int i = 0; i < n; ++i)
        if (mark[i >> 3] & (1 << (i & 7))) {
            if (out != i) memmove(recs + out * kRecord, recs + i * kRecord, kRecord);
            ++out;
        }
    return out;
}

}  // namespace cc
