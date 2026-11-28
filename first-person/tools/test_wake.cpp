// Desktop test of what a hole wakes (native/wake_limit.h).
// Build: c++ -std=c++17 tools/test_wake.cpp
#include <stdio.h>

#include "../native/wake_limit.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

struct Box { float lo[3], hi[3]; };

int main() {
    // Engine reach: max(1, hole).
    auto engine = [](float hole) { return hole > 1.0f ? hole : 1.0f; };

    // A rifle hole (0.45 m) in the side of a bin, with a second bin 0.4 m away,
    // a bench 0.8 m away and a crate on top of the first bin.
    Box bin{{0, 0, 0}, {1.2f, 1.3f, 0.8f}};
    Box bin2{{1.6f, 0, 0}, {2.8f, 1.3f, 0.8f}};
    Box bench{{-2.0f, 0, 0}, {-0.8f, 0.5f, 0.5f}};
    Box crate{{0.2f, 1.3f, 0.1f}, {0.7f, 1.8f, 0.6f}};
    float hit[3] = {1.2f, 0.7f, 0.4f};
    float hole = 0.45f;

    float re = engine(hole);
    int before = wl::wakes(bin.lo, bin.hi, hit, re) + wl::wakes(bin2.lo, bin2.hi, hit, re) +
                 wl::wakes(bench.lo, bench.hi, hit, re) + wl::wakes(crate.lo, crate.hi, hit, re);
    float r = wl::radius(re, hole, wl::SHOT);
    int after = wl::wakes(bin.lo, bin.hi, hit, r) + wl::wakes(bin2.lo, bin2.hi, hit, r) +
                wl::wakes(bench.lo, bench.hi, hit, r) + wl::wakes(crate.lo, crate.hi, hit, r);
    printf("rifle hole: engine reach %.2f m wakes %d objects, limited reach %.2f m wakes %d\n", re, before, r, after);
    CHECK(before == 3, "the engine wakes the bin, its neighbour and the crate on it (%d)", before);
    CHECK(after == 1, "only the bin that was hit (%d)", after);
    CHECK(wl::wakes(bin.lo, bin.hi, hit, r), "the hit object always wakes");

    // Debris landing carves small holes: same limit.
    CHECK(wl::radius(1.0f, 0.2f, wl::DEBRIS) < 0.2f, "debris reach %.2f", wl::radius(1.0f, 0.2f, wl::DEBRIS));
    // Blasts and anything else keep the engine reach.
    CHECK(wl::radius(3.0f, 3.0f, wl::SHOT) == 3.0f, "rocket blast keeps its reach");
    CHECK(wl::radius(1.0f, 0.4f, wl::OTHER) == 1.0f, "other carves unchanged");
    CHECK(wl::radius(1.0f, 0.0f, wl::SHOT) == 1.0f, "unknown hole size: unchanged");
    CHECK(wl::radius(1.0f, 0.01f, wl::SHOT) >= wl::kMin, "minimum reach");

    if (failures) { printf("test_wake: %d failure(s)\n", failures); return 1; }
    printf("test_wake: all checks passed\n");
    return 0;
}
