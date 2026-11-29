// Snow as engine particles, checked against the real x86_64 engine library:
// which particle systems collide with the scene, and whether falling flakes
// spawned above a converted map stop on roofs instead of reaching indoors.
//   particle_check <engine.so> <assets dir> <scene> <x> <z>
// <x> <z>: a point under a roof (its floor and roof are found with rays).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../native/snow_particles.h"

typedef struct { size_t cap; size_t size; char* data; } NdkString;
typedef struct { uint8_t* b; uint8_t* e; uint8_t* cap; } NdkBytes;

static const char* gAssets;
static void* (*eNew)(size_t);

extern "C" __attribute__((visibility("default"))) int _ZN12PlatformFile9readAssetERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE(
    const NdkString* path, NdkBytes* out) {
    const char* p = (path->cap & 1) ? path->data : (const char*)path + 1;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", gAssets, p);
    FILE* f = fopen(full, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = (uint8_t*)eNew((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 0; }
    fclose(f);
    out->b = buf; out->e = buf + n; out->cap = buf + n;
    return 1;
}
static NdkString ndkString(const char* s) {
    NdkString r;
    size_t n = strlen(s);
    r.cap = ((n + 16) & ~(size_t)15) | 1;
    r.size = n;
    r.data = (char*)eNew(r.cap & ~(size_t)1);
    memcpy(r.data, s, n + 1);
    return r;
}
static void* sym(void* h, const char* n) {
    void* p = dlsym(h, n);
    if (!p) { fprintf(stderr, "particle_check: missing %s\n", n); exit(2); }
    return p;
}

static int (*eRay)(const void*, const snowp::V3*, const snowp::V3*, float, void*);
static void* gScene;
static float rayDist(snowp::V3 o, snowp::V3 d, float maxd) {
    alignas(16) unsigned char hit[256];
    memset(hit, 0, sizeof hit);
    *(int*)hit = -1;
    if (!eRay(gScene, &o, &d, maxd, hit)) return maxd;
    float t;
    memcpy(&t, hit + 4, 4);
    return t;
}

int main(int argc, char** argv) {
    if (argc < 6) { fprintf(stderr, "usage: particle_check <engine.so> <assets> <scene> <x> <z>\n"); return 2; }
    gAssets = argv[2];
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    eNew = (void* (*)(size_t))sym(h, "_Znwm");
    auto parse = (int (*)(const NdkString*, void*, void*))sym(h, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    eRay = (int (*)(const void*, const snowp::V3*, const snowp::V3*, float, void*))sym(h, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit");
    auto ctor = (void (*)(void*))sym(h, "_ZN15ParticleSystemsC1Ev");
    auto spawn = (int (*)(void*, int, const void*, const snowp::V3*, const snowp::V3*, float, int))sym(h, "_ZN15ParticleSystems5spawnEiRK14ParticleParamsRK4Vec3S5_fi");
    auto age = (void (*)(void*, float))sym(h, "_ZN15ParticleSystems3ageEf");
    auto integrate = (void (*)(void*, float))sym(h, "_ZN15ParticleSystems9integrateEf");
    auto collide = (void (*)(void*, const void*))sym(h, "_Z16collideParticlesR15ParticleSystemsRK9SceneData");
    auto budget = (int (*)())sym(h, "_ZN8ProcTier14particleBudgetEv");
    gScene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    NdkString path = ndkString(argv[3]);
    if (!parse(&path, stats, gScene)) { printf("FAIL: scene did not parse\n"); return 1; }
    // As in the game: physics built and voxel surfaces made (closestScenePoint uses them).
    void* phys = calloc(1, 1 << 20);
    ((void (*)(void*, void*))sym(h, "_ZN7Physics5buildER9SceneData"))(phys, gScene);
    ((void (*)(void*))sym(h, "_Z21buildAllVoxelSurfacesR9SceneData"))(gScene);
    void* ps = calloc(1, 1 << 16);
    ctor(ps);
    printf("particle budget per system: %d\n", budget());
    for (int s = 0; s < 8; ++s) printf("system %d collides %d\n", s, ((uint8_t*)ps)[s * 48 + 0x1c]);
    int sys = snowp::kSystem;

    float x = atof(argv[4]), z = atof(argv[5]);
    snowp::V3 down = {0, -1, 0};
    snowp::V3 eye = {x, 0, z};
    eye.y = 100 - rayDist({x, 100, z}, down, 200) + 1.7f;
    printf("eye %.1f %.2f %.1f\n", eye.x, eye.y, eye.z);
    auto ray = [](snowp::V3 o, snowp::V3 d, float m) { return rayDist(o, d, m); };
    snowp::Params prm = snowp::params(0.4f);
    uint32_t seed = 7;
    float carry = 0, dt = 1.0f / 30;
    int tried = 0, made = 0, covered = 0, checks = 0;
    auto count = [&](int s) { char** v = (char**)((char*)ps + s * 48); return (size_t)(v[1] - v[0]) / 176; };
    for (int f = 0; f < 30 * 40; ++f) {
        if (f < 30 * 20) {
            int n = snowp::perFrame(0.4f, dt, carry);
            for (int i = 0; i < n; ++i) {
                snowp::V3 p, v;
                float life;
                ++tried;
                if (!snowp::spawnOne(ray, eye, seed, &p, &v, &life)) continue;
                spawn(ps, sys, &prm, &p, &v, life, -1);
                ++made;
            }
        }
        collide(ps, gScene);
        integrate(ps, dt);
        age(ps, dt);
        if (f % 15 == 0) {  // every half second: is any flake under cover?
            char** vv = (char**)((char*)ps + sys * 48);
            size_t nn = count(sys);
            for (size_t i = 0; i < nn; ++i) {
                const float* pp = (const float*)(vv[0] + i * 176 + 0x44);
                ++checks;
                if (rayDist({pp[0], pp[1] + 0.05f, pp[2]}, {0, 1, 0}, 80) < 80) ++covered;
            }
        }
        if (f % 150 == 149) printf("  t=%2ds alive %zu\n", (f + 1) / 30, count(sys));
    }
    printf("flakes: %d spawn tries, %d spawned (the rest under cover or blocked); %d of %d checks found a flake under cover\n",
           tried, made, covered, checks);
    int inside2 = covered;
    return inside2 == 0 ? 0 : 1;
}
