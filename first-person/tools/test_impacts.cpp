// Desktop test of the debris impact merge (native/impact_merge.h).
// Build: c++ -std=c++17 tools/test_impacts.cpp
#include <stdio.h>
#include <vector>

#include "../native/impact_merge.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static int merge(std::vector<im::Impact>& v) {
    int n = im::merge((uint8_t*)v.data(), (int)v.size());
    v.resize(n);
    return n;
}

int main() {
    // A slab landing flat: a 6 x 6 grid of impacts 0.2 m apart, strength 0.5
    // (carve radius 0.6 m), all on the ground shape 0.
    std::vector<im::Impact> slab;
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j)
            slab.push_back({i * 0.2f, 0, j * 0.2f, 0, 0.5f + 0.001f * (i * 6 + j)});
    int n = merge(slab);
    printf("slab landing: 36 impacts -> %d carves\n", n);
    CHECK(n >= 2 && n <= 6, "overlapping impacts should collapse to a few carves (%d)", n);
    for (size_t i = 1; i < slab.size(); ++i)
        CHECK(slab[i - 1].strength >= slab[i].strength, "strongest first");
    // Every original impact lies within the radius of some kept carve.
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j) {
            float best = 1e9f;
            for (const im::Impact& k : slab) {
                float dx = i * 0.2f - k.x, dz = j * 0.2f - k.z;
                best = fminf(best, sqrtf(dx * dx + dz * dz) - 1.2f * k.strength);
            }
            CHECK(best <= 0.0f, "impact (%d,%d) left outside every carve (%.2f m)", i, j, best);
        }

    // Separate impacts are all kept; different shapes at the same point are kept.
    std::vector<im::Impact> apart = {{0, 0, 0, 1, 0.3f}, {5, 0, 0, 1, 0.3f}, {0, 0, 5, 1, 0.3f}, {0, 0, 0, 2, 0.3f}};
    CHECK(merge(apart) == 4, "distant impacts and other shapes must all be carved");

    // The strongest of a cluster survives.
    std::vector<im::Impact> cluster = {{0, 0, 0, 3, 0.2f}, {0.05f, 0, 0, 3, 0.9f}, {0.1f, 0, 0, 3, 0.4f}};
    CHECK(merge(cluster) == 1 && cluster[0].strength == 0.9f, "the strongest impact should be kept");

    // Single impacts and NaN data are left alone.
    std::vector<im::Impact> one = {{1, 2, 3, 4, 0.5f}};
    CHECK(merge(one) == 1, "single impact");
    std::vector<im::Impact> bad = {{0, 0, 0, 0, NAN}, {0, 0, 0, 0, 0.5f}};
    CHECK(merge(bad) == 2, "NaN data must be left untouched");

    if (failures) { printf("%d impact check(s) failed\n", failures); return 1; }
    printf("impact merge checks passed\n");
    return 0;
}
