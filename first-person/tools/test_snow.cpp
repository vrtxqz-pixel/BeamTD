// Desktop test of native/snow_particles.h: the spawn policy around the eye,
// against a fake world (flat ground at y 0, a 10x10 m house with a roof at y 4).
// Build: c++ -std=c++17 -Wall -Wextra -Werror -o test_snow tools/test_snow.cpp
#include "../native/snow_particles.h"

#include <math.h>
#include <stdio.h>

static int gFails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++gFails; } } while (0)

using snowp::V3;

static bool inHouse(float x, float z) { return fabsf(x) < 5 && fabsf(z) < 5; }

// Distance along d to the ground or the house's roof slab (y 3.8..4.2) and walls.
static float ray(V3 o, V3 d, float maxd) {
    const float step = 0.02f;
    for (float t = 0; t < maxd; t += step) {
        float x = o.x + d.x * t, y = o.y + d.y * t, z = o.z + d.z * t;
        if (y <= 0) return t;
        if (inHouse(x, z) && y >= 3.8f && y <= 4.2f) return t;
        if (inHouse(x, z) && y < 4.2f && (fabsf(fabsf(x) - 5) < 0.1f || fabsf(fabsf(z) - 5) < 0.1f)) return t;
    }
    return maxd;
}

int main() {
    uint32_t seed = 99;
    int made = 0, tries = 0, indoor = 0, overHouse = 0;
    float carry = 0;
    for (int f = 0; f < 600; ++f) {
        int n = snowp::perFrame(0.4f, 1.0f / 30, carry);
        for (int i = 0; i < n; ++i) {
            V3 eye = {f % 2 ? 0.0f : 20.0f, 1.7f, 0.0f};  // inside the house, then outside
            V3 p, v;
            float life;
            ++tries;
            if (!snowp::spawnOne(ray, eye, seed, &p, &v, &life)) continue;
            ++made;
            CHECK(life > 0 && life <= snowp::kLife);
            // The flake's end point is a surface: the roof (over the house) or the ground.
            V3 e = {p.x + v.x * life, p.y + v.y * life, p.z + v.z * life};
            if (fabsf(e.x) < 4.85f && fabsf(e.z) < 4.85f && e.y < 3.7f) ++indoor;  // the room, not its walls
            if (inHouse(e.x, e.z)) ++overHouse;
            CHECK(e.y > -0.1f);
            CHECK(!(inHouse(p.x, p.z) && p.y < 4.2f));  // never spawned inside
        }
    }
    printf("snow: %d tries, %d flakes, %d end on the roof, %d indoors\n", tries, made, overHouse, indoor);
    CHECK(made > tries / 2);
    CHECK(overHouse > 0);   // the roof gets snow
    CHECK(indoor == 0);     // the rooms never do
    int n = 0;
    float c = 0;
    for (int f = 0; f < 60; ++f) n += snowp::perFrame(1.0f, 1.0f / 60, c);
    CHECK(n >= 395 && n <= 405);  // about 400 flakes a second at full snow
    printf(gFails ? "snow checks: %d FAILED\n" : "snow checks passed\n", gFails);
    return gFails ? 1 : 0;
}
