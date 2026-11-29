// native/shadow_budget.h: the shadow volume's size as the engine computes it, and the texel the
// shim builds it with (doubled until it fits the budget).
#include <stdio.h>
#include <string.h>

#include "../native/shadow_budget.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

int main() {
    // The engine's own sizes (tools/harness/scene_check RENDER_PROBE, x86_64 engine, 0.5 m) for the
    // bounds the builders reported.
    const float nyLo[3] = {-494.0f, -58.8f, -439.2f}, nyHi[3] = {516.0f, 58.1f, 398.8f};
    const float lkLo[3] = {-119.2f, -2.8f, -122.8f}, lkHi[3] = {114.8f, 29.6f, 121.2f};
    const float rtLo[3] = {-212.4f, -10.4f, -271.2f}, rtHi[3] = {462.4f, 32.8f, 335.2f};
    CHECK(shadow::texels(nyLo, nyHi, 0.5f) == 2023.0 * 236 * 1679, "New York %.0f", shadow::texels(nyLo, nyHi, 0.5f));
    CHECK(shadow::texels(lkLo, lkHi, 0.5f) == 471.0 * 67 * 491, "Lockelle %.0f", shadow::texels(lkLo, lkHi, 0.5f));
    // New York goes to 1 m (100 M texels); the maps that load keep 0.5 m.
    CHECK(shadow::texel(nyLo, nyHi, 0.5f) == 1.0f, "New York texel %g", shadow::texel(nyLo, nyHi, 0.5f));
    CHECK(shadow::texels(nyLo, nyHi, 1.0f) < shadow::kBudget, "New York at 1 m %.0f", shadow::texels(nyLo, nyHi, 1.0f));
    CHECK(shadow::texel(lkLo, lkHi, 0.5f) == 0.5f, "Lockelle texel %g", shadow::texel(lkLo, lkHi, 0.5f));
    CHECK(shadow::texel(rtLo, rtHi, 0.5f) == 0.5f, "Russian Town texel %g", shadow::texel(rtLo, rtHi, 0.5f));
    CHECK(shadow::texel(lkLo, lkHi, 1.0f) == 1.0f, "phones under 4 GB keep their 1 m");
    // Never past the engine's 4 m cap, and a zero texel is left alone.
    const float hugeLo[3] = {-20000, -100, -20000}, hugeHi[3] = {20000, 100, 20000};
    CHECK(shadow::texel(hugeLo, hugeHi, 0.5f) == shadow::kMaxTexel, "huge map %g", shadow::texel(hugeLo, hugeHi, 0.5f));
    CHECK(shadow::texel(nyLo, nyHi, 0.0f) == 0.0f, "zero texel");

    // bounds(): every shape's world AABB in SceneData's shape vector.
    static char shapes[3][car::kShapeSz];
    memset(shapes, 0, sizeof shapes);
    const float boxes[3][6] = {{0, 0, 0, 1, 1, 1}, {-5, 2, 3, -4, 9, 4}, {10, -3, -7, 12, 0, -6}};
    for (int i = 0; i < 3; ++i) memcpy(shapes[i] + car::kShAabb, boxes[i], sizeof boxes[i]);
    static char scene[1 << 12];
    memset(scene, 0, sizeof scene);
    char* vec[2] = {shapes[0], shapes[0] + sizeof shapes};
    memcpy(scene + car::kSdShapes, vec, sizeof vec);
    float lo[3], hi[3];
    CHECK(shadow::bounds(scene, lo, hi), "three shapes");
    CHECK(lo[0] == -5 && lo[1] == -3 && lo[2] == -7 && hi[0] == 12 && hi[1] == 9 && hi[2] == 4, "box %g %g %g .. %g %g %g", lo[0], lo[1],
          lo[2], hi[0], hi[1], hi[2]);
    vec[1] = vec[0];
    memcpy(scene + car::kSdShapes, vec, sizeof vec);
    CHECK(!shadow::bounds(scene, lo, hi), "no shapes: no box");

    printf(failures ? "test_shadow: %d FAILED\n" : "shadow budget checks passed\n", failures);
    return failures ? 1 : 0;
}
