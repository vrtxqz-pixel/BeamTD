// Splits the engine's per-particle scene collision (collideParticles) into
// slices that can run on several threads. The engine function loops over the
// 8 particle systems of a ParticleSystems object (48-byte headers: particle
// vector begin/end at 0/8, collide flag at 0x1c) and pushes each 176-byte
// particle out of the scene on its own, so it can be called on a copy of the
// headers whose vectors cover only one slice; particles are still updated in
// place, and slices never overlap.
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace pp {

const int kSystems = 8, kHeader = 48, kParticle = 176, kFlag = 0x1c;
const int kHeaders = kSystems * kHeader;
const int kMaxSlices = 512;
const size_t kMinSlice = 96;
const size_t kMinParallel = 384;  // fewer particles than this: not worth waking threads

struct Slice { int sys; size_t begin, end; };

inline uint8_t* vecBegin(const uint8_t* sys) { uint8_t* p; memcpy(&p, sys, sizeof p); return p; }
inline uint8_t* vecEnd(const uint8_t* sys) { uint8_t* p; memcpy(&p, sys + sizeof p, sizeof p); return p; }

// Slices of the colliding systems' particles, in order; returns the count and
// the number of particles covered.
inline int plan(const uint8_t* systems, Slice* out, size_t* total) {
    size_t n[kSystems], sum = 0;
    for (int s = 0; s < kSystems; ++s) {
        const uint8_t* h = systems + s * kHeader;
        uint8_t *b = vecBegin(h), *e = vecEnd(h);
        n[s] = (h[kFlag] && e > b && (size_t)(e - b) % kParticle == 0) ? (size_t)(e - b) / kParticle : 0;
        sum += n[s];
    }
    *total = sum;
    if (!sum) return 0;
    size_t per = (sum + kMaxSlices - kSystems - 1) / (kMaxSlices - kSystems);
    if (per < kMinSlice) per = kMinSlice;
    int count = 0;
    for (int s = 0; s < kSystems; ++s)
        for (size_t at = 0; at < n[s]; at += per)
            out[count++] = Slice{s, at, at + per < n[s] ? at + per : n[s]};
    return count;
}

// Header copy in which only `s`'s system is non-empty and covers its slice.
inline void sliceHeaders(const uint8_t* systems, const Slice& s, uint8_t* copy) {
    memcpy(copy, systems, kHeaders);
    for (int i = 0; i < kSystems; ++i) {
        uint8_t* h = copy + i * kHeader;
        uint8_t* b = vecBegin(systems + i * kHeader);
        uint8_t* nb = i == s.sys ? b + s.begin * kParticle : b;
        uint8_t* ne = i == s.sys ? b + s.end * kParticle : b;
        memcpy(h, &nb, sizeof nb);
        memcpy(h + sizeof nb, &ne, sizeof ne);
    }
}

// ---- overdraw budget (v71) ----
// The engine draws particles dithered into its G-buffer and shades every layer of every quad, so a
// dense cloud seen from close by costs all of its layers although a dozen of them already hide what
// is behind: the KVN's blast seen from its own frozen camera inside it was 330 screens of quads a
// frame in v70 (120 with v71's smoke). Above kFillBudget screens a frame, each system but the
// embers (the sparks: small) draws that share of its particles, its first ones (a burst's spawn
// order, spread through the cloud), by a shorter vector for the draw call only.
const int kEmbers = 7, kOffPos = 0x44, kOffRadius = 0x7c;  // particle position, current radius (particleCovers)
const float kFillBudget = 16;

// The share of the screen a particle's quad covers (1: all of it): a disc of radius r at p under the
// column-major view-projection m it is drawn with; sx, sy: the lengths of m's first two rows (the
// projection's scale). 0 behind the eye or off screen.
inline float screens(const float* m, float sx, float sy, const float* p, float r) {
    const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
    if (w < 0.05f || !(r > 0)) return 0;
    const float x = (m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12]) / w, y = (m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13]) / w;
    const float rx = r * sx / w, ry = r * sy / w;
    if (!(x * x < (1 + rx) * (1 + rx)) || !(y * y < (1 + ry) * (1 + ry))) return 0;
    const float a = 3.14159265f * rx * ry / 4;  // NDC is 2 x 2: a screen is 4
    return a < 1 ? a : 1;
}

// Screens each system's particles cover (cover[kSystems]), their sum returned.
inline double cover(const uint8_t* systems, const float* m, double* out) {
    const float sx = sqrtf(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]), sy = sqrtf(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
    double total = 0;
    for (int s = 0; s < kSystems; ++s) {
        const uint8_t* h = systems + s * kHeader;
        double c = 0;
        for (const uint8_t* q = vecBegin(h); q && q + kParticle <= vecEnd(h); q += kParticle) {
            float p[3], r;
            memcpy(p, q + kOffPos, sizeof p);
            memcpy(&r, q + kOffRadius, sizeof r);
            c += screens(m, sx, sy, p, r);
        }
        out[s] = c;
        total += c;
    }
    return total;
}

// How many of a system's n particles are drawn when the systems under the budget cover `total`.
inline size_t fillKeep(size_t n, double total, double budget = kFillBudget) {
    if (!(budget > 0) || !(total > budget) || n == 0) return n;
    size_t k = (size_t)ceil((double)n * budget / total);
    return k < 1 ? 1 : k > n ? n : k;
}

// Shortens the vectors of the systems under the budget for one draw (ends[]: the ends to put back,
// null where unchanged); returns the screens drawn. `covers` as cover() gave them.
inline double budget(uint8_t* systems, const double* covers, uint8_t** ends, double budget = kFillBudget) {
    double under = 0, drawn = 0;
    for (int s = 0; s < kSystems; ++s) under += s == kEmbers ? 0 : covers[s];
    for (int s = 0; s < kSystems; ++s) {
        uint8_t* h = systems + s * kHeader;
        ends[s] = nullptr;
        uint8_t *b = vecBegin(h), *e = vecEnd(h);
        size_t n = b && e > b ? (size_t)(e - b) / kParticle : 0;
        size_t k = s == kEmbers ? n : fillKeep(n, under, budget);
        drawn += n ? covers[s] * k / n : 0;
        if (k == n) continue;
        ends[s] = e;
        uint8_t* ne = b + k * kParticle;
        memcpy(h + sizeof ne, &ne, sizeof ne);
    }
    return drawn;
}

inline void restore(uint8_t* systems, uint8_t* const* ends) {
    for (int s = 0; s < kSystems; ++s)
        if (ends[s]) memcpy(systems + s * kHeader + sizeof ends[s], &ends[s], sizeof ends[s]);
}

}  // namespace pp
