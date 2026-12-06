// Desktop test of the worker pool (native/par_pool.h) and the particle slicing
// (native/particle_par.h): a fake collideParticles with the engine's loop shape
// run over slices on the pool must touch every colliding particle exactly once
// and leave non-colliding systems alone.
// Build: c++ -std=c++17 tools/test_particles.cpp -lpthread
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>
#include <string.h>
#include <vector>

#include "../native/par_pool.h"
#include "../native/particle_par.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

struct Particle { int touched; unsigned char pad[pp::kParticle - 4]; };
static_assert(sizeof(Particle) == pp::kParticle, "particle size");

// Same traversal as the engine: 8 headers, flag at 0x1c, vector begin/end.
static int fakeCollide(void* systems, const void*) {
    int hits = 0;
    for (int s = 0; s < pp::kSystems; ++s) {
        uint8_t* h = (uint8_t*)systems + s * pp::kHeader;
        if (!h[pp::kFlag]) continue;
        for (uint8_t* p = pp::vecBegin(h); p < pp::vecEnd(h); p += pp::kParticle) {
            __atomic_fetch_add(&((Particle*)p)->touched, 1, __ATOMIC_RELAXED);
            ++hits;
        }
    }
    return hits;
}

struct Job { uint8_t* systems; pp::Slice slices[pp::kMaxSlices]; int hits; int byWorker[par::kWorkers + 1]; };

static void task(void* ctx, int i, int worker) {
    Job& j = *(Job*)ctx;
    uint8_t headers[pp::kHeaders];
    pp::sliceHeaders(j.systems, j.slices[i], headers);
    int r = fakeCollide(headers, nullptr);
    __atomic_fetch_add(&j.hits, r, __ATOMIC_RELAXED);
    __atomic_fetch_add(&j.byWorker[worker], 1, __ATOMIC_RELAXED);
}

int main() {
    const size_t counts[pp::kSystems] = {5000, 0, 37, 20000, 1, 0, 3000, 900};
    const bool collide[pp::kSystems] = {true, true, true, true, false, true, false, true};
    std::vector<Particle> store[pp::kSystems];
    alignas(16) uint8_t systems[pp::kHeaders];
    memset(systems, 0, sizeof systems);
    size_t expect = 0;
    for (int s = 0; s < pp::kSystems; ++s) {
        store[s].assign(counts[s], Particle{});
        uint8_t* b = (uint8_t*)store[s].data();
        uint8_t* e = b + counts[s] * pp::kParticle;
        memcpy(systems + s * pp::kHeader, &b, sizeof b);
        memcpy(systems + s * pp::kHeader + 8, &e, sizeof e);
        systems[s * pp::kHeader + pp::kFlag] = collide[s];
        if (collide[s]) expect += counts[s];
    }
    uint8_t before[pp::kHeaders];
    memcpy(before, systems, sizeof before);

    static Job job;
    job.systems = systems;
    size_t total = 0;
    int n = pp::plan(systems, job.slices, &total);
    printf("%zu colliding particles in %d slices\n", total, n);
    CHECK(total == expect, "plan covers %zu, expected %zu", total, expect);
    CHECK(n > 1 && n <= pp::kMaxSlices, "slice count %d", n);

    par::Pool pool;
    for (int round = 0; round < 50; ++round) {
        job.hits = 0;
        par::run(pool, n, task, &job);
        CHECK(job.hits == (int)expect, "round %d: %d hits, expected %zu", round, job.hits, expect);
    }
    bool exact = true;
    for (int s = 0; s < pp::kSystems; ++s)
        for (const Particle& p : store[s])
            if (p.touched != (collide[s] ? 50 : 0)) exact = false;
    CHECK(exact, "every colliding particle once per round, the others never");
    CHECK(memcmp(before, systems, sizeof before) == 0, "the engine's headers must not be modified");
    int helpers = 0;
    for (int w = 1; w <= par::kWorkers; ++w) helpers += job.byWorker[w] > 0;
    // v97: on two busy vCPUs the caller, which works too, could finish all 50 rounds before a pool thread woke
    // (correct, but the check failed about one run in three): more rounds, yielding, until a pool thread takes one
    for (int extra = 0; extra < 2000 && helpers == 0; ++extra) {
        sched_yield();
        par::run(pool, n, task, &job);
        for (int w = 1; w <= par::kWorkers; ++w) helpers += job.byWorker[w] > 0;
    }
    printf("slices run by caller %d, by pool threads", job.byWorker[0]);
    for (int w = 1; w <= par::kWorkers; ++w) printf(" %d", job.byWorker[w]);
    printf("\n");
    CHECK(helpers >= 1, "pool threads never ran a slice");

    // Nothing to do / a single slice.
    alignas(16) uint8_t empty[pp::kHeaders] = {};
    CHECK(pp::plan(empty, job.slices, &total) == 0 && total == 0, "empty systems");
    par::run(pool, 0, task, &job);

    // The overdraw budget (v71). A 90-degree, square view down -z from the origin (column-major).
    float m[16] = {};
    m[0] = m[5] = 1;
    m[10] = -1.002f;
    m[11] = -1;
    m[14] = -0.2f;
    const float ahead[3] = {0, 0, -2}, behind[3] = {0, 0, 2}, aside[3] = {10, 0, -2};
    CHECK(fabsf(pp::screens(m, 1, 1, ahead, 1) - 3.14159265f / 16) < 1e-5f, "a 1 m disc 2 m ahead: a quarter of the height across");
    CHECK(pp::screens(m, 1, 1, behind, 1) == 0 && pp::screens(m, 1, 1, aside, 1) == 0, "behind the eye or off screen: nothing");
    CHECK(pp::screens(m, 1, 1, ahead, 10) == 1, "a quad over the whole screen counts one screen");
    CHECK(pp::fillKeep(100, 32, 16) == 50 && pp::fillKeep(100, 10, 16) == 100 && pp::fillKeep(100, 32, 0) == 100 && pp::fillKeep(3, 1000, 16) == 1,
          "the share kept: budget / total, all under the budget or with it off, at least one");
    // Systems 2 (flames, 50), 6 (smoke, 100) and 7 (embers, 200) in particle arrays, 30 + 10 screens over a budget of 16.
    static Particle smoke[100], flames[50], embers[200];
    alignas(16) uint8_t sys[pp::kHeaders] = {};
    auto setVec = [&](int s, Particle* b, size_t n) {
        uint8_t *pb = (uint8_t*)b, *pe = (uint8_t*)(b + n);
        memcpy(sys + s * pp::kHeader, &pb, sizeof pb);
        memcpy(sys + s * pp::kHeader + sizeof pb, &pe, sizeof pe);
    };
    setVec(2, flames, 50);
    setVec(6, smoke, 100);
    setVec(7, embers, 200);
    double covers[pp::kSystems] = {0, 0, 10, 0, 0, 0, 30, 2};
    uint8_t* ends[pp::kSystems];
    double drawn = pp::budget(sys, covers, ends, 16);
    size_t n2 = (size_t)(pp::vecEnd(sys + 2 * pp::kHeader) - pp::vecBegin(sys + 2 * pp::kHeader)) / pp::kParticle;
    size_t n6 = (size_t)(pp::vecEnd(sys + 6 * pp::kHeader) - pp::vecBegin(sys + 6 * pp::kHeader)) / pp::kParticle;
    size_t n7 = (size_t)(pp::vecEnd(sys + 7 * pp::kHeader) - pp::vecBegin(sys + 7 * pp::kHeader)) / pp::kParticle;
    CHECK(n2 == 20 && n6 == 40 && n7 == 200 && fabs(drawn - 18) < 1e-9 && !ends[7] && ends[6] == (uint8_t*)(smoke + 100),
          "over the budget: flames and smoke draw 40%% (their first ones), the embers all (%zu %zu %zu, %.1f screens)", n2, n6, n7, drawn);
    pp::restore(sys, ends);
    CHECK(pp::vecEnd(sys + 6 * pp::kHeader) == (uint8_t*)(smoke + 100) && pp::vecEnd(sys + 2 * pp::kHeader) == (uint8_t*)(flames + 50) &&
              pp::vecEnd(sys + 7 * pp::kHeader) == (uint8_t*)(embers + 200),
          "after the draw every vector is whole again");
    double low[pp::kSystems] = {0, 0, 5, 0, 0, 0, 5, 30};
    drawn = pp::budget(sys, low, ends, 16);
    bool none = true;
    for (int s = 0; s < pp::kSystems; ++s) none = none && !ends[s];
    CHECK(none && fabs(drawn - 40) < 1e-9, "under the budget (the embers do not count): nothing shortened");

    if (failures) { printf("%d particle check(s) failed\n", failures); return 1; }
    printf("particle slicing and overdraw budget checks passed\n");
    return 0;
}
