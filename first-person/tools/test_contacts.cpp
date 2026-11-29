// Desktop test of the contact cap (native/contact_cap.h) on synthetic
// VoxelContact records laid out like collideVoxelShapes writes them.
// Build: c++ -std=c++17 tools/test_contacts.cpp
#include <stdio.h>
#include <vector>

#include "../native/contact_cap.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

struct Rec { int ids[4]; float pos[3], nrm[3], depth, cache[2]; };
static_assert(sizeof(Rec) == cc::kRecord, "record layout");

static Rec make(int id, float x, float y, float z, float nx, float ny, float nz, float depth) {
    Rec r = {{id, id + 1, id + 2, id + 3}, {x, y, z}, {nx, ny, nz}, depth, {3.4e38f, 3.4e38f}};
    return r;
}

static int reduce(std::vector<Rec>& v) {
    int n = cc::reduce((uint8_t*)v.data(), (int)v.size());
    v.resize(n);
    return n;
}

int main() {
    // A 6 m x 6 m slab lying flat: one contact per 0.1 m voxel, normal up.
    std::vector<Rec> slab;
    for (int i = 0; i < 60; ++i)
        for (int j = 0; j < 60; ++j)
            slab.push_back(make((int)slab.size() * 4, 10 + i * 0.1f, 2.0f, 20 + j * 0.1f, 0, 1, 0,
                                0.001f * ((i * 7 + j * 13) % 11)));
    std::vector<Rec> orig = slab;
    int n = reduce(slab);
    printf("slab: %zu contacts -> %d\n", orig.size(), n);
    CHECK(n == 36, "flat slab should keep one contact per cell (%d)", n);
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (const Rec& r : slab) {
        lo[0] = fminf(lo[0], r.pos[0]); hi[0] = fmaxf(hi[0], r.pos[0]);
        lo[1] = fminf(lo[1], r.pos[2]); hi[1] = fmaxf(hi[1], r.pos[2]);
    }
    CHECK(lo[0] < 11.0f && hi[0] > 15.0f && lo[1] < 21.0f && hi[1] > 25.0f,
          "kept contacts must still span the slab (x %.1f..%.1f z %.1f..%.1f)", lo[0], hi[0], lo[1], hi[1]);
    bool idsIntact = true, ordered = true, deepest = true;
    for (size_t i = 0; i < slab.size(); ++i) {
        const Rec& r = slab[i];
        if (r.ids[1] != r.ids[0] + 1 || r.ids[3] != r.ids[0] + 3) idsIntact = false;
        if (i && r.ids[0] <= slab[i - 1].ids[0]) ordered = false;
        // deepest in its 1 m cell
        int cx = (int)((r.pos[0] - 10) / 0.1f + 0.5f) / 10, cz = (int)((r.pos[2] - 20) / 0.1f + 0.5f) / 10;
        for (const Rec& o : orig) {
            int ox = (int)((o.pos[0] - 10) / 0.1f + 0.5f) / 10, oz = (int)((o.pos[2] - 20) / 0.1f + 0.5f) / 10;
            if (ox == cx && oz == cz && o.depth > r.depth + 1e-7f) deepest = false;
        }
    }
    CHECK(idsIntact, "records were corrupted");
    CHECK(ordered, "original order not preserved");
    CHECK(deepest, "each cell should keep its deepest contact");

    // Small pairs are untouched.
    std::vector<Rec> few(orig.begin(), orig.begin() + cc::kCapFrom);
    std::vector<Rec> fewCopy = few;
    CHECK(reduce(few) == cc::kCapFrom && memcmp(few.data(), fewCopy.data(), few.size() * sizeof(Rec)) == 0,
          "pairs at or under the threshold must be left exactly as they are");

    // A block wedged between two walls: both facing directions survive in every cell.
    std::vector<Rec> wedge;
    for (int i = 0; i < 20; ++i)
        for (int j = 0; j < 20; ++j) {
            wedge.push_back(make((int)wedge.size() * 4, 0.0f, i * 0.1f, j * 0.1f, 1, 0, 0, 0.01f));
            wedge.push_back(make((int)wedge.size() * 4, 2.0f, i * 0.1f, j * 0.1f, -1, 0, 0, 0.01f));
        }
    int plus = 0, minus = 0;
    reduce(wedge);
    for (const Rec& r : wedge) (r.nrm[0] > 0 ? plus : minus)++;
    printf("wedge: 800 contacts -> %zu (%d facing +x, %d facing -x)\n", wedge.size(), plus, minus);
    CHECK(plus >= 30 && minus >= 30, "both walls must keep their contacts");

    // Corner: floor and wall contacts in the same cells keep both normals.
    std::vector<Rec> corner;
    for (int i = 0; i < 100; ++i) corner.push_back(make(i * 4, i * 0.01f, 0, 0, 0, 1, 0, 0.01f));
    for (int i = 0; i < 100; ++i) corner.push_back(make(400 + i * 4, i * 0.01f, 0, 0, 0, 0, 1, 0.01f));
    reduce(corner);
    bool up = false, side = false;
    for (const Rec& r : corner) { if (r.nrm[1] > 0.5f) up = true; if (r.nrm[2] > 0.5f) side = true; }
    CHECK(up && side, "a cell must keep one contact per facing direction");

    // NaN positions: leave everything alone.
    std::vector<Rec> bad(orig.begin(), orig.begin() + 200);
    bad[5].pos[1] = NAN;
    CHECK(reduce(bad) == 200, "NaN data must be left untouched");

    if (failures) { printf("%d contact cap check(s) failed\n", failures); return 1; }
    printf("contact cap checks passed\n");
    return 0;
}
