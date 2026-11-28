// Ours: shadows follow moving objects. The engine's shadow volume (ShadowVolume: one byte per
// texel, 0.5 m on phones, also its ambient occlusion and reflections) is stamped with every
// shape when the level loads and redone only where something breaks
// (VoxelRenderer::updateShadowsForDamage -> ShadowVolume::updateRegion). A car driven away, a
// crate pushed over, debris that falls: their shadow stayed where they were at load or broke
// off, and nothing cast one where they are now.
//
// Here each dynamic body's box (its shapes' world AABBs) is remembered as it was last stamped.
// When it has moved, ShadowVolume::updateRegion is called on the old box and the new one: it
// clears that part of the volume, stamps again every shape now there, and uploads it (with its
// LODs, or the atlas on phones that use one). On phones the engine waits for the GPU
// (glFinish, tdGlWaitBeforeTextureUpdate) before that upload, so updates are batched: about 5
// times a second ("On"), or every frame ("Smooth"); nothing at all while nothing moves.
#pragma once
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace sm {

struct Box { float lo[3], hi[3]; };

inline Box empty() { return {{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}}; }
inline bool valid(const Box& b) { return b.lo[0] <= b.hi[0] && b.lo[1] <= b.hi[1] && b.lo[2] <= b.hi[2]; }
inline void add(Box& b, const float* aabb) {  // aabb: lo xyz, hi xyz
    for (int a = 0; a < 3; ++a) {
        b.lo[a] = fminf(b.lo[a], aabb[a]);
        b.hi[a] = fmaxf(b.hi[a], aabb[3 + a]);
    }
}
inline Box unite(const Box& a, const Box& b) {
    Box u = a;
    add(u, b.lo);
    add(u, b.hi);
    return u;
}
inline Box pad(const Box& b, float d) {
    return {{b.lo[0] - d, b.lo[1] - d, b.lo[2] - d}, {b.hi[0] + d, b.hi[1] + d, b.hi[2] + d}};
}
inline float volume(const Box& b) { return valid(b) ? (b.hi[0] - b.lo[0]) * (b.hi[1] - b.lo[1]) * (b.hi[2] - b.lo[2]) : 0.0f; }
inline bool overlap(const Box& a, const Box& b) {
    for (int k = 0; k < 3; ++k)
        if (a.lo[k] > b.hi[k] || b.lo[k] > a.hi[k]) return false;
    return true;
}
// Any face moved more than eps (or the body gained or lost all its shapes).
inline bool moved(const Box& was, const Box& now, float eps) {
    if (valid(was) != valid(now)) return true;
    if (!valid(was)) return false;
    for (int k = 0; k < 3; ++k)
        if (fabsf(was.lo[k] - now.lo[k]) > eps || fabsf(was.hi[k] - now.hi[k]) > eps) return true;
    return false;
}

enum Mode { OFF = 0, ON = 1, SMOOTH = 2 };
const float kOnInterval = 0.2f;  // s between batches in "On"
const int kMaxRegions = 24;      // updateRegion calls per batch; the rest wait for the next one
const float kMaxTexels = 2.0e6f; // a box bigger than this (a whole falling building) is left alone

struct Tracker {
    Box* stamped = nullptr;  // per body: its box when last stamped (load, or our last update)
    Box* now = nullptr;      // scratch
    int n = 0, cap = 0;
    bool primed = false;     // stamped matches the volume (set by the first batch after a build)
    int cursor = 0;          // where the next batch starts when one runs out of regions
    float sinceFlush = 0;

    void reset() { primed = false; n = 0; cursor = 0; sinceFlush = 0; }
    bool reserve(int nb) {
        if (nb <= cap) return true;
        int c = nb + nb / 2 + 16;
        Box* s = (Box*)realloc(stamped, sizeof(Box) * (size_t)c);
        if (!s) return false;
        stamped = s;
        Box* w = (Box*)realloc(now, sizeof(Box) * (size_t)c);
        if (!w) return false;
        now = w;
        cap = c;
        return true;
    }
};

// Whether a batch runs this frame. The first one after a build only records where everything
// is (no GPU work), whatever the mode: turned on later, it redoes what moved since the load.
inline bool due(Tracker& t, int mode, float dt) {
    if (!t.primed) return true;
    if (mode == OFF) return false;
    t.sinceFlush += dt;
    if (mode == SMOOTH || t.sinceFlush >= kOnInterval) {
        t.sinceFlush = 0;
        return true;
    }
    return false;
}

// One batch. View: int bodies() const; bool dynamic(int b) const; int shapes() const;
// int body(int s) const; bool solid(int s) const; const float* aabb(int s) const.
// texel: the volume's texel size (m). Regions to update go to out (at most kMaxRegions);
// returns how many. Bodies left over keep their stamped box for the next batch.
template <class View>
int collect(Tracker& t, const View& v, float texel, Box* out) {
    const int nb = v.bodies();
    if (nb < 0 || !t.reserve(nb > 0 ? nb : 1)) return 0;
    for (int b = 0; b < nb; ++b) t.now[b] = empty();
    const int ns = v.shapes();
    for (int s = 0; s < ns; ++s) {
        if (!v.solid(s)) continue;
        int b = v.body(s);
        if (b >= 0 && b < nb) add(t.now[b], v.aabb(s));
    }
    if (!t.primed) {  // the volume was just built: everything is where it was stamped
        memcpy(t.stamped, t.now, sizeof(Box) * (size_t)nb);
        t.n = nb;
        t.primed = true;
        t.cursor = 0;
        return 0;
    }
    const float eps = 0.25f * texel, padBy = texel, maxVol = kMaxTexels * texel * texel * texel;
    int k = 0;
    auto put = [&](const Box& b) {
        if (!valid(b) || volume(b) > maxVol) return;
        Box p = pad(b, padBy);
        for (int i = 0; i < k; ++i)  // join a region it overlaps when the result stays small
            if (overlap(out[i], p) && volume(unite(out[i], p)) <= maxVol) {
                out[i] = unite(out[i], p);
                return;
            }
        out[k++] = p;
    };
    // Bodies that vanished (debris removed, the list shortened): clear where they were.
    for (int b = nb; b < t.n && k < kMaxRegions; ++b) {
        put(t.stamped[b]);
        t.stamped[b] = empty();
    }
    if (k >= kMaxRegions) return k;  // the next batch carries on; t.n stays until then
    for (int b = t.n; b < nb; ++b) t.stamped[b] = empty();  // new bodies: never stamped by us
    const int last = t.n < nb ? t.n : nb;
    t.n = nb;
    if (nb == 0) return k;
    if (t.cursor >= nb) t.cursor = 0;
    int b = t.cursor, seen = 0;
    for (; seen < nb && k <= kMaxRegions - 2; ++seen, b = (b + 1) % nb) {
        Box& was = t.stamped[b];
        const Box& cur = t.now[b];
        bool fresh = b >= last && !valid(was);
        if (fresh) {  // new since the last batch (debris): stamp where it is now, and around it
            if (v.dynamic(b) && valid(cur)) put(pad(cur, texel));
            was = cur;
            continue;
        }
        if (!v.dynamic(b) || !moved(was, cur, eps)) continue;
        Box u = unite(was, cur);
        if (!valid(was) || !valid(cur) || volume(u) <= 2.0f * (volume(was) + volume(cur))) {
            put(valid(was) && valid(cur) ? u : (valid(was) ? was : cur));
        } else {
            put(was);
            put(cur);
        }
        was = cur;
    }
    t.cursor = b;
    return k;
}

}  // namespace sm
