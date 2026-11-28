// Map mod cars on the real x86_64 engine: loads a converted scene, reads its
// mod.json map.vehicles (native/mods.h), registers them as the game does
// (car::World::mod, no wheel records), and drives each one with native/car.h.
// Obey-mode maps list no cars: car::init finds them from the scene's wheel records.
// Checks that every listed car is found, stands on its wheels, and drives.
//   mod_cars <engine.so> <assets dir> <scene under assets> <mod.json>
// Build like harness.cpp (Makefile engine-test), plus -lz.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../native/mods.h"
#include <initializer_list>
#include "../../native/car.h"
#include "plt.h"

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

static void* sym(void* h, const char* n) {
    void* p = dlsym(h, n);
    if (!p) { fprintf(stderr, "mod_cars: missing %s\n", n); exit(2); }
    return p;
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static void* gScene;
static void* gPhys;
static void (*eStep)(void*, void*, float);
static car::World gW;

static void frames(int n) {
    for (int i = 0; i < n; ++i) {
        car::substep(gW, gScene, gPhys, 1.0f / 60);
        eStep(gPhys, gScene, 1.0f / 60);
        car::visuals(gW, gScene);
    }
}

// As the shim's h_collidePair: collide="false" shapes (scene_meta.h) touch nothing.
typedef int (*PairFn)(const void*, int, const void*, int, const void*, const void*, const void*, const void*, void*);
static PairFn oPair;
static int hPair(const void* a, int ai, const void* b, int bi, const void* ta, const void* tb, const void* tc, const void* td, void* out) {
    if (gW.meta && gW.meta->noCollide) {
        car::Span s = car::span(gScene, car::kSdShapes);
        const char *pa = (const char*)a, *pb = (const char*)b;
        const int ia = pa >= s.b && pa < s.e ? (int)((size_t)(pa - s.b) / car::kShapeSz) : -1;
        const int ib = pb >= s.b && pb < s.e ? (int)((size_t)(pb - s.b) / car::kShapeSz) : -1;
        if (meta::noCollide(*gW.meta, ia) || meta::noCollide(*gW.meta, ib)) return 0;
    }
    return oPair(a, ai, b, bi, ta, tb, tc, td, out);
}

int main(int argc, char** argv) {
    if (argc < 5) { fprintf(stderr, "usage: mod_cars <engine.so> <assets> <scene> <mod.json>\n"); return 2; }
    setvbuf(stdout, nullptr, _IOLBF, 0);  // big maps take minutes: show each car as it finishes
    gAssets = argv[2];
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    eNew = (void* (*)(size_t))sym(h, "_Znwm");
    auto parse = (int (*)(const NdkString*, void*, void*))sym(h, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    auto build = (void (*)(void*, void*))sym(h, "_ZN7Physics5buildER9SceneData");
    eStep = (void (*)(void*, void*, float))sym(h, "_ZN7Physics4stepER9SceneDataf");
    gW.api.ray = (int (*)(const void*, const car::V3*, const car::V3*, float, void*))sym(h, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit");
    gW.api.velAt = (car::V3 (*)(const void*, int, const car::V3*))sym(h, "_ZNK7Physics10velocityAtEiRK4Vec3");
    gW.api.impulse = (void (*)(void*, const void*, int, const car::V3*, const car::V3*, float))sym(h, "_ZN7Physics12applyImpulseERK9SceneDataiRK4Vec3S5_f");
    gW.api.wake = (void (*)(void*, int))sym(h, "_ZN7Physics8wakeBodyEi");
    gW.api.gridBuild = (void (*)(void*, const void*, float))sym(h, "_ZN9ShapeGrid5buildERK9SceneDataf");

    static char js[1 << 16];
    size_t len = tdmod::readFile(argv[4], js, sizeof js);
    static tdmod::Manifest m;
    tdmod::Err e;
    CHECK(len && tdmod::parseManifest(js, len, m, e), "mod.json reads: %s", e.msg);
    printf("mod.json: %d vehicles, solid %d, fog %d (%.0f..%.0f m)\n", m.nVehicles, m.solid, m.fog, m.fogStart, m.fogEnd);

    gScene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    gPhys = calloc(1, 1 << 20);
    NdkString path;
    {
        size_t n = strlen(argv[3]);
        path.cap = ((n + 16) & ~(size_t)15) | 1;
        path.size = n;
        path.data = (char*)eNew(path.cap & ~(size_t)1);
        memcpy(path.data, argv[3], n + 1);
    }
    CHECK(parse(&path, stats, gScene), "scene parses");
    build(gPhys, gScene);
    // As the shim does (h_readCompressed, h_collidePair): the mod's vehicle and wheel settings and
    // its collide="false" shapes, from the bytes SceneFile::parse read. MOD_CARS_NO_META=1: without.
    static meta::Scene ms;
    if (!getenv("MOD_CARS_NO_META")) {
        NdkBytes raw = {};
        auto readZ = (bool (*)(const NdkString*, NdkBytes*))sym(h, "_ZN7Content14readCompressedERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE");
        if (readZ(&path, &raw) && meta::read(raw.b, (size_t)(raw.e - raw.b), ms)) gW.meta = &ms;
        CHECK(gW.meta, "scene extras read (scene_meta.h)");
        oPair = (PairFn)hookPlt("libTeardownPerfTest_Recompile.so",
                                "_Z16collideShapePairRK13ShapeInstanceiS1_iRK9TransformS4_S4_S4_RNSt6__ndk16vectorI12VoxelContactNS5_9allocatorIS7_EEEE",
                                (void*)hPair);
    }
    size_t off = 0;
    for (size_t i = 0; i < ms.nShapes; ++i) off += meta::noCollide(ms, (int)i);
    printf("scene extras: %zu collide=\"false\" shapes, %d vehicles with their own settings\n", off, ms.nVehicles);
    // As drv::applyLevel does.
    for (int i = 0; i < m.nVehicles; ++i) {
        memcpy(gW.mod[gW.nMod], m.vehicle[i], sizeof gW.mod[0]);
        gW.modWheels[gW.nMod++] = m.vehicleWheels[i];
    }
    CHECK(car::init(gW, gScene, gPhys), "cars found");
    printf("cars found: %d of %d listed (wheel records in the scene: %zu)\n", gW.n, m.nVehicles,
           car::span(gScene, car::kSdWheels).n(car::kWheelSz));
    // A classic converted map lists its cars in mod.json (map.vehicles, no wheel records);
    // an obey-mode map (convert-map --obey) has the engine's own wheel records and lists none.
    CHECK(m.nVehicles == 0 || gW.n == m.nVehicles, "every listed car is a car");
    frames(120);  // settle on the suspension
    if (getenv("MOD_CARS_LIST")) {  // the cars, then stop
        for (int i = 0; i < gW.n; ++i)
            printf("  car %2d chassis %5d wheels %2d mass %8.0f drivable %d\n", i, gW.cars[i].chassis, gW.cars[i].n, gW.cars[i].mass, gW.cars[i].drivable);
        return 0;
    }
    int standing = 0, drove = 0, drivable = 0;
    // MOD_CARS_ONLY=<car>: drive that car alone (every car is still counted standing or not)
    const int only = getenv("MOD_CARS_ONLY") ? atoi(getenv("MOD_CARS_ONLY")) : -1;
    for (int i = 0; i < gW.n; ++i) {
        car::Car& c = gW.cars[i];
        car::V3 p0 = car::chassisPos(gScene, c);
        float up = car::rot(car::chassisQ(gScene, c), car::v3(0, 1, 0)).y;
        bool stands = up > 0.9f;
        standing += stands;
        if (only >= 0 && i != only) continue;
        if (!c.drivable) {
            printf("  car %2d chassis %4d wheels %d: not drivable (trailer)\n", i, c.chassis, c.n);
            continue;
        }
        ++drivable;
        timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        c.handbrake = false;
        c.throttle = 1;
        if (getenv("MOD_CARS_TRACE")) {  // speed and wheels on the ground every half second
            printf("  car %d: lift %.2f travel %.2f k %.0f top %.1f accel %.1f, wheels:", i, c.lift, c.travel, c.k, c.top, c.accel);
            for (int k = 0; k < c.n; ++k) printf(" (%.1f %.1f %.1f r%.2f%s%s)", c.w[k].local.x, c.w[k].local.y, c.w[k].local.z, c.w[k].radius, c.w[k].steer ? " S" : "", c.w[k].drive ? " D" : "");
            printf("\n");
            {   // where the ground is under the chassis, in its frame, against the box and the wheels' working bottoms
                car::V3 cp = car::chassisPos(gScene, c);
                car::Q cq = car::chassisQ(gScene, c);
                car::V3 up = car::rot(cq, car::v3(0, 1, 0));
                printf("    box y %.2f .. %.2f, x %.2f .. %.2f, z %.2f .. %.2f; ground below (chassis frame y):", c.boxLo.y, c.boxHi.y, c.boxLo.x, c.boxHi.x,
                       c.boxLo.z, c.boxHi.z);
                for (float z : {c.boxLo.z + 0.3f, 0.5f * (c.boxLo.z + c.boxHi.z), c.boxHi.z - 0.3f}) {
                    car::V3 from = car::add(cp, car::rot(cq, car::v3(0, c.boxHi.y + 0.5f, z)));
                    float d = car::castRay(gW, c, gScene, from, car::scl(up, -1.0f), 20.0f);
                    printf(" z %.1f: %.2f", z, d < 0 ? -99.0f : c.boxHi.y + 0.5f - d);
                }
                printf("; wheel bottoms at rest:");
                for (int k = 0; k < c.n; ++k) printf(" %.2f", c.w[k].local.y - c.lift - c.w[k].radius);
                printf("\n");
            }
            for (int t = 0; t < 6; ++t) {
                frames(30);
                int on = 0;
                for (int k = 0; k < c.n; ++k) on += c.w[k].contact;
                car::V3 p = car::chassisPos(gScene, c);
                printf("    t %.1f s: speed %.2f m/s, %d of %d wheels on the ground, moved %.2f m, up %.2f, wheel ext:", (t + 1) * 0.5, c.speed, on, c.n,
                       car::length(car::sub(p, p0)), car::rot(car::chassisQ(gScene, c), car::v3(0, 1, 0)).y);
                for (int k = 0; k < c.n; ++k) printf(c.w[k].contact ? " %+.2f" : " -", c.w[k].ext);
                printf("\n");
                if (getenv("MOD_CARS_RAYS")) {  // each wheel's suspension ray: what it hits (body, distance) against its reach
                    car::V3 cp = car::chassisPos(gScene, c);
                    car::Q cq = car::chassisQ(gScene, c);
                    car::V3 up = car::rot(cq, car::v3(0, 1, 0));
                    printf("      rays (reach %.2f + r):", c.travel);
                    for (int k = 0; k < c.n; ++k) {
                        car::V3 top = car::add(cp, car::rot(cq, car::add(c.w[k].local, car::v3(0, 0.5f * c.travel - c.lift, 0))));
                        car::V3 dn = car::scl(up, -1.0f);
                        alignas(16) unsigned char hit[256];
                        memset(hit, 0, sizeof hit);
                        *(int*)hit = -1;
                        float dist = -1;
                        int body = -2;
                        if (gW.api.ray(gScene, &top, &dn, 3.0f, hit)) {
                            memcpy(&dist, hit + 4, 4);
                            const char* s = car::shape(gScene, *(int*)hit);
                            body = s ? *(const int*)(s + car::kShBody) : -1;
                        }
                        printf(" %d:%.2f@%d=%.2f/%.2f", k, dist, body, car::castRay(gW, c, gScene, top, dn, c.travel + c.w[k].radius),
                               car::castRay(gW, c, gScene, top, dn, 5.0f));
                    }
                    printf("\n");
                }
            }
        } else {
            frames(180);
        }
        c.throttle = 0;
        c.handbrake = true;
        car::V3 p1 = car::chassisPos(gScene, c);
        float d = car::length(car::sub(p1, p0));
        const char* how = "forward";
        if (d < fminf(5.0f, c.top)) {  // parked against something: try reverse
            c.handbrake = false;
            c.throttle = -1;
            frames(180);
            c.throttle = 0;
            c.handbrake = true;
            car::V3 p2 = car::chassisPos(gScene, c);
            float d2 = car::length(car::sub(p2, p1));
            if (d2 > d) { d = d2; p1 = p2; how = "reverse"; }
        }
        // 5 m, or what a third of its top speed covers in those 3 s when the mod made it slower (a tractor)
        bool ok = d > fminf(5.0f, c.top) && fabsf(p1.y - p0.y) < 3;
        drove += ok;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        printf("  car %2d chassis %4d wheels %d r %.2f mass %5.0f: upright %.2f, 3 s throttle %s %.1f m, height %+.1f m (%.0f s)%s\n", i,
               c.chassis, c.n, c.w[0].radius, c.mass, up, how, d, p1.y - p0.y, (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9,
               ok ? "" : "  <- did not drive");
        frames(120);
    }
    printf("standing %d of %d, drove %d of %d drivable\n", standing, gW.n, drove, drivable);
    CHECK(standing >= gW.n * 9 / 10, "cars stand on their wheels");
    CHECK(drove >= drivable * 8 / 10, "cars drive");
    printf(failures ? "mod_cars: %d FAILED\n" : "mod_cars: all passed\n", failures);
    return failures ? 1 : 0;
}
