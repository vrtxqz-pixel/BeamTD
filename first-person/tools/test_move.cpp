// Desktop test of the first-person body collision (native/movement.h) in a
// world of boxes: sliding along walls at shallow angles must neither climb them
// nor sink into them, steps must still be walkable and tall ledges must block.
// Runs twice, because it is unknown what the engine's raycast reports for a ray
// that starts inside solid: a hit at 0, or nothing until the far side.
// Build: c++ -std=c++17 tools/test_move.cpp
#include <stdio.h>
#include <vector>

#include "../native/movement.h"

struct Box { float x0, y0, z0, x1, y1, z1; };
static std::vector<Box> gWorld;
static bool gHitInside;  // a ray starting inside a box hits it at distance 0
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static float boxRay(Vec3 o, Vec3 d, float maxDist) {
    float best = maxDist;
    for (const Box& b : gWorld) {
        float lo[3] = {b.x0, b.y0, b.z0}, hi[3] = {b.x1, b.y1, b.z1};
        float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
        float tmin = -1e30f, tmax = 1e30f;
        bool miss = false;
        for (int i = 0; i < 3 && !miss; ++i) {
            if (fabsf(dd[i]) < 1e-9f) {
                if (oo[i] < lo[i] || oo[i] > hi[i]) miss = true;
                continue;
            }
            float a = (lo[i] - oo[i]) / dd[i], c = (hi[i] - oo[i]) / dd[i];
            if (a > c) { float t = a; a = c; c = t; }
            if (a > tmin) tmin = a;
            if (c < tmax) tmax = c;
        }
        if (miss || tmax < tmin || tmax < 0) continue;
        float t = tmin >= 0 ? tmin : (gHitInside ? 0.0f : -1.0f);
        if (t >= 0 && t < best) best = t;
    }
    return best;
}

struct Walker { Vec3 p; float eye = mv::kStand, velY = 0; bool grounded = false; };

static Walker spawn(float x, float z, float floorY = 0) {
    Walker w;
    w.p = {x, floorY + mv::kStand, z};
    for (int i = 0; i < 30; ++i) mv::fall(w.p, w.eye, w.velY, w.grounded, false, 1 / 60.0f);
    return w;
}

// Walk along (dx, dz) at 4.5 m/s for `secs`, as walk() in fp_shim does.
static void walkFor(Walker& w, float dx, float dz, float secs, float* minWallGap = nullptr, float wallZ = 0) {
    const float dt = 1 / 60.0f;
    Vec3 dir = norm(Vec3{dx, 0, dz});
    for (int i = 0; i < (int)(secs / dt); ++i) {
        mv::slide(w.p, w.eye, mul(dir, 4.5f * dt));
        mv::fall(w.p, w.eye, w.velY, w.grounded, false, dt);
        if (minWallGap && wallZ - w.p.z < *minWallGap) *minWallGap = wallZ - w.p.z;
    }
}

static void run() {
    const float floorTop = 0;
    Box floor = {-200, -1, -200, 200, floorTop, 200};

    // A house wall (front face at z = 5), 3 m high, with a flat roof on top.
    for (float deg : {3.0f, 8.0f, 15.0f, 30.0f, 60.0f, 89.0f}) {
        gWorld = {floor, {-200, 0, 5, 200, 3, 9}};
        Walker w = spawn(0, 4.2f);
        float rad = deg * 3.14159265f / 180.0f, gap = 1e9f;
        walkFor(w, cosf(rad), sinf(rad), 5.0f, &gap, 5.0f);
        float feet = w.p.y - w.eye;
        CHECK(fabsf(feet - floorTop) < 0.05f, "slide at %.0f deg: feet at %.2f m, climbed the wall", deg, feet);
        CHECK(gap >= mv::kRadius * 0.9f, "slide at %.0f deg: came within %.3f m of the wall", deg, gap);
    }

    // Thin plank wall (10 cm) at a shallow angle: no passing through.
    gWorld = {floor, {-200, 0, 5, 200, 2.5f, 5.1f}};
    {
        Walker w = spawn(0, 4.3f);
        float gap = 1e9f;
        walkFor(w, 1, 0.15f, 4.0f, &gap, 5.0f);
        CHECK(w.p.z < 5.0f && gap >= mv::kRadius * 0.9f, "thin wall: z %.2f, gap %.3f", w.p.z, gap);
        CHECK(fabsf(w.p.y - w.eye) < 0.05f, "thin wall: feet at %.2f", w.p.y - w.eye);
    }

    // Inside corner: pushing into it diagonally.
    gWorld = {floor, {-20, 0, 5, 20, 3, 6}, {5, 0, -20, 6, 3, 20}};
    {
        Walker w = spawn(3, 3);
        walkFor(w, 1, 1, 3.0f);
        float feet = w.p.y - w.eye;
        CHECK(fabsf(feet) < 0.05f && w.p.x <= 5 - 0.27f && w.p.z <= 5 - 0.27f,
              "corner: at (%.2f, %.2f), feet %.2f", w.p.x, w.p.z, feet);
    }

    // Wall made of stacked logs, each sticking out 6 cm more than the one below it
    // (a ledge every 0.3 m): sliding along it must not ride up the ledges.
    gWorld = {floor};
    for (int i = 0; i < 10; ++i) gWorld.push_back({-200, i * 0.3f, 5 - 0.06f * i, 200, i * 0.3f + 0.3f, 8});
    {
        Walker w = spawn(0, 3.5f);
        walkFor(w, 1, 0.3f, 5.0f);
        CHECK(fabsf(w.p.y - w.eye) < 0.05f, "log wall: feet at %.2f", w.p.y - w.eye);
    }

    // Stairs of 0.3 m are still walked up; a 0.6 m ledge blocks.
    gWorld = {floor};
    for (int i = 1; i <= 5; ++i) gWorld.push_back({-5, 0, 2.0f + i * 0.4f, 5, i * 0.3f, 20});
    {
        Walker w = spawn(0, 0);
        walkFor(w, 0, 1, 4.0f);
        CHECK(fabsf(w.p.y - w.eye - 1.5f) < 0.05f, "stairs: feet at %.2f, expected 1.50", w.p.y - w.eye);
    }
    gWorld = {floor, {-5, 0, 3, 5, 0.6f, 20}};
    {
        Walker w = spawn(0, 0);
        walkFor(w, 0, 1, 3.0f);
        CHECK(fabsf(w.p.y - w.eye) < 0.05f && w.p.z < 3, "0.6 m ledge: feet %.2f z %.2f", w.p.y - w.eye, w.p.z);
    }
}

int main() {
    mv::ray = boxRay;
    for (bool inside : {true, false}) {
        gHitInside = inside;
        int before = failures;
        run();
        printf("movement (%s): %s\n", inside ? "ray from inside solid hits at 0" : "ray from inside solid passes",
               failures == before ? "ok" : "FAILED");
    }
    if (failures) { printf("%d movement check(s) failed\n", failures); return 1; }
    printf("movement checks passed\n");
    return 0;
}
