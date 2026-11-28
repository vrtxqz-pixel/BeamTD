// native/voxel_budget.h: which levels the shim loads with compressed voxels, and their budget.
#include <stdio.h>
#include <string.h>

#include "../native/voxel_budget.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

int main() {
    // Voxel cells of maps on the desktop engine (scene_check): New York as PC builds it (three
    // stacked terrain copies), New York with one, Lockelle and the bundled Russian Town (both
    // loaded on the user's 12 GB phone), Russian Town's phone import, Vida Hospital.
    const long long nyAll = 948000000, nyOne = 465000000, lockelle = 384000000, rtBundled = 355000000,
                    rtImport = 805000000, vida = 1280000000;
    const int phone12 = 11264, phone8 = 7680, phone4 = 3840;
    CHECK(vbud::pack(nyAll, phone12), "New York as PC builds it: compressed on a 12 GB phone");
    CHECK(!vbud::pack(nyOne, phone12), "465 M cells unpacked on a 12 GB phone");
    CHECK(!vbud::pack(lockelle, phone12) && !vbud::pack(rtBundled, phone12), "maps that loaded stay as they were");
    CHECK(vbud::pack(rtImport, phone12) && vbud::pack(vida, phone12), "the other big imports");
    CHECK(vbud::pack(lockelle, phone4) && !vbud::pack(lockelle, phone8), "Lockelle: 4 GB packs, 8 GB does not");
    CHECK(!vbud::pack(nyAll, 0) && !vbud::pack(nyAll, -1), "unknown RAM: left to the engine");
    CHECK(!vbud::pack(0, phone4), "empty level");

    // The budget: the tier's own if it has a smaller one (tiers 0-1), else the tier-2 value.
    CHECK(vbud::budget(0) == vbud::kStoreBudget, "tier 3 has none");
    CHECK(vbud::budget(96ll << 20) == (96ll << 20), "tier 0");
    CHECK(vbud::budget(1ll << 40) == vbud::kStoreBudget, "never above the tier-2 budget");

    // cells(): the product of every shape's voxel dims in SceneData's shape vector.
    static char shapes[3][car::kShapeSz];
    memset(shapes, 0, sizeof shapes);
    const int dims[3][3] = {{10, 20, 30}, {0, 5, 5}, {256, 450, 256}};
    for (int i = 0; i < 3; ++i) memcpy(shapes[i] + car::kShDims, dims[i], sizeof dims[i]);
    static char scene[1 << 12];
    memset(scene, 0, sizeof scene);
    char* vec[2] = {shapes[0], shapes[0] + sizeof shapes};
    memcpy(scene + car::kSdShapes, vec, sizeof vec);
    CHECK(vbud::cells(scene) == 6000 + 256ll * 450 * 256, "cells %lld", vbud::cells(scene));
    char* none[2] = {nullptr, nullptr};
    memcpy(scene + car::kSdShapes, none, sizeof none);
    CHECK(vbud::cells(scene) == 0, "no shapes");

    if (failures) { printf("%d voxel budget check(s) failed\n", failures); return 1; }
    printf("voxel budget checks passed\n");
    return 0;
}
