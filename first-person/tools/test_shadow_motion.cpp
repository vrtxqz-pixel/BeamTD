// Desktop test of the moving-shadow tracker (native/shadow_motion.h).
// Build: c++ -std=c++17 tools/test_shadow_motion.cpp
#include <stdio.h>
#include <vector>

#include "../native/shadow_motion.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

struct Shape { int body; float aabb[6]; bool solid; };
struct Scene {
    std::vector<Shape> s;
    std::vector<bool> dyn;
    int bodies() const { return (int)dyn.size(); }
    bool dynamic(int b) const { return dyn[(size_t)b]; }
    int shapes() const { return (int)s.size(); }
    int body(int i) const { return s[(size_t)i].body; }
    bool solid(int i) const { return s[(size_t)i].solid; }
    const float* aabb(int i) const { return s[(size_t)i].aabb; }
    void move(int b, float dx, float dy, float dz) {
        for (Shape& x : s)
            if (x.body == b) { x.aabb[0] += dx; x.aabb[3] += dx; x.aabb[1] += dy; x.aabb[4] += dy; x.aabb[2] += dz; x.aabb[5] += dz; }
    }
};
static Shape box(int body, float x, float y, float z, float sx, float sy, float sz) { return {body, {x, y, z, x + sx, y + sy, z + sz}, true}; }
static bool covers(const sm::Box& r, const float* a) {
    for (int k = 0; k < 3; ++k) if (r.lo[k] > a[k] || r.hi[k] < a[3 + k]) return false;
    return true;
}

int main() {
    const float t = 0.5f;  // texel
    Scene sc;
    sc.dyn = {false, true, true};  // body 0: the static world; 1: a car; 2: a crate
    sc.s = {box(0, -50, -1, -50, 100, 1, 100), box(1, 0, 0, 0, 2, 1.5f, 4), box(1, 0.2f, 1.5f, 1, 1.6f, 0.6f, 2), box(2, 10, 0, 0, 1, 1, 1)};
    sm::Tracker tr;
    sm::Box out[sm::kMaxRegions];

    CHECK(sm::due(tr, sm::OFF, 0.016f), "the first batch after a build primes, even with Off");
    CHECK(sm::collect(tr, sc, t, out) == 0 && tr.primed, "priming updates nothing");
    CHECK(!sm::due(tr, sm::OFF, 0.016f), "Off: no batches");
    CHECK(sm::due(tr, sm::SMOOTH, 0.016f), "Smooth: every frame");
    CHECK(!sm::due(tr, sm::ON, 0.05f) && !sm::due(tr, sm::ON, 0.05f) && !sm::due(tr, sm::ON, 0.05f) && sm::due(tr, sm::ON, 0.06f),
          "On: one batch per 0.2 s");
    CHECK(sm::collect(tr, sc, t, out) == 0, "nothing moved: nothing to do");

    // The car moves 3 m: one region covering where it was and where it is.
    const float wasCar[6] = {0, 0, 0, 2, 2.1f, 4};
    sc.move(1, 3, 0, 0);
    int n = sm::collect(tr, sc, t, out);
    const float nowCar[6] = {3, 0, 0, 5, 2.1f, 4};
    CHECK(n == 1 && covers(out[0], wasCar) && covers(out[0], nowCar), "a short move: one region over both places (%d)", n);
    CHECK(out[0].lo[0] <= -t + 1e-4f && out[0].hi[0] >= 5 + t - 1e-4f, "padded by a texel");
    CHECK(sm::collect(tr, sc, t, out) == 0, "stamped where it is now");

    // A tiny move (under a quarter texel) is ignored; a far one gives two separate regions.
    sc.move(1, 0.1f, 0, 0);
    CHECK(sm::collect(tr, sc, t, out) == 0, "under a quarter texel: ignored");
    sc.move(1, 40, 0, 0);
    n = sm::collect(tr, sc, t, out);
    CHECK(n == 2, "a far move: the old place and the new one, not the space between (%d)", n);

    // The static world never counts, even if its box changes (a carved edge).
    sc.s[0].aabb[3] -= 5;
    CHECK(sm::collect(tr, sc, t, out) == 0, "static bodies are never redone");

    // Debris appears (a new body) and the crate goes away (the list shrinks).
    sc.dyn.push_back(true);
    sc.s.push_back(box(3, 20, 0, 20, 0.4f, 0.4f, 0.4f));
    n = sm::collect(tr, sc, t, out);
    CHECK(n == 1 && covers(out[0], sc.s.back().aabb), "new debris: stamped where it is (%d)", n);
    CHECK(sm::collect(tr, sc, t, out) == 0, "then left alone while it lies still");
    const float crate[6] = {10, 0, 0, 11, 1, 1};
    sc.s.erase(sc.s.begin() + 3);  // the crate's shape
    for (Shape& x : sc.s) if (x.body == 3) x.body = 2;  // the debris takes its index
    sc.dyn.pop_back();
    n = sm::collect(tr, sc, t, out);
    bool clearedCrate = false, debrisThere = false;
    for (int i = 0; i < n; ++i) {
        clearedCrate = clearedCrate || covers(out[i], crate);
        debrisThere = debrisThere || covers(out[i], sc.s.back().aabb);
    }
    CHECK(clearedCrate && debrisThere, "a body list that shrinks: the gone body's place is cleared, the moved index redone");

    // Many movers: at most kMaxRegions per batch, the rest in the next one.
    Scene many;
    many.dyn.push_back(false);
    for (int i = 0; i < 40; ++i) {
        many.dyn.push_back(true);
        many.s.push_back(box(i + 1, i * 10.0f, 0, 0, 1, 1, 1));
    }
    sm::Tracker t2;
    sm::collect(t2, many, t, out);
    for (int i = 1; i <= 40; ++i) many.move(i, 0, 0, 1);
    int first = sm::collect(t2, many, t, out), second = sm::collect(t2, many, t, out), third = sm::collect(t2, many, t, out);
    CHECK(first <= sm::kMaxRegions && first + second == 40 && third == 0, "40 movers: %d then %d then %d", first, second, third);

    // A huge moving body is left alone (one region would redo most of the volume).
    Scene huge;
    huge.dyn = {false, true};
    huge.s = {box(1, 0, 0, 0, 200, 50, 200)};
    sm::Tracker t3;
    sm::collect(t3, huge, t, out);
    huge.move(1, 2, 0, 0);
    CHECK(sm::collect(t3, huge, t, out) == 0, "a body over kMaxTexels: skipped");

    printf("shadow motion: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
