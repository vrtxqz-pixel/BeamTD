// Loads a map scene with the real x86_64 engine library on the desktop, the way
// the phone does (SceneFile::parse, Physics::build, Physics::step), and probes
// the ground with the engine's own raycast. A check for converted map mods.
//   scene_check <engine.so> <assets dir> <scene path under assets> [x0 z0 x1 z1]
// Build and run like tools/harness/harness.cpp (Makefile `engine-test`).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <cxxabi.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <initializer_list>

#include "../../native/contact_cap.h"
#include "../../native/shadow_budget.h"
#include "../../native/voxel_budget.h"
#include "../../native/scene_meta.h"
#include "plt.h"

typedef struct { size_t cap; size_t size; char* data; } NdkString;
typedef struct { uint8_t* b; uint8_t* e; uint8_t* cap; } NdkBytes;
struct V3 { float x, y, z; };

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

static double nowS() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// RENDER_PROBE: the engine's GL queries answered as by a GLES 3 phone (GL itself is the harness's
// no-op stubs), so its level-load renderer passes run their CPU side. MAX3D: GL_MAX_3D_TEXTURE_SIZE.
extern "C" __attribute__((visibility("default"))) bool _Z9tdGlIsES2v() { return false; }
extern "C" __attribute__((visibility("default"))) int _Z20tdGlMax3DTextureSizev() { return getenv("MAX3D") ? atoi(getenv("MAX3D")) : 2048; }
extern "C" __attribute__((visibility("default"))) int _Z18tdGlMaxTextureSizev() { return 4096; }
// The engine's command line (VoxelRenderer::upload reads "-shadowtexel <m>"): ENGINE_ARGS, or none.
extern "C" __attribute__((visibility("default"))) const char* _ZN8Platform11commandLineEv() { return getenv("ENGINE_ARGS"); }

static long rssKb() {
    FILE* f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "VmRSS:", 6)) kb = atol(line + 6);
    if (f) fclose(f);
    return kb;
}

static void* sym(void* h, const char* n) {
    void* p = dlsym(h, n);
    if (!p) { fprintf(stderr, "scene_check: missing %s\n", n); exit(2); }
    return p;
}


// CONTACTS=1: contacts collideShapePair makes per step (CAP=1 thins big pairs as the
// shim's native/contact_cap.h does on the phone). Called on physics worker threads.
typedef int (*CollidePairFn)(const void*, int, const void*, int, const void*, const void*, const void*, const void*, void*);
static CollidePairFn oPair;
static std::atomic<long> gMade{0}, gKept{0}, gPairs{0};
static bool gCap;
static int hPair(const void* a, int ai, const void* b, int bi, const void* ta, const void* tb, const void* tc, const void* td, void* contacts) {
    uint8_t** vec = (uint8_t**)contacts;
    size_t before = (size_t)(vec[1] - vec[0]);
    int r = oPair(a, ai, b, bi, ta, tb, tc, td, contacts);
    size_t after = (size_t)(vec[1] - vec[0]);
    gPairs.fetch_add(1, std::memory_order_relaxed);
    if (after <= before || (after - before) % cc::kRecord) return r;
    int n = (int)((after - before) / cc::kRecord), kept = n;
    if (gCap) {
        kept = cc::reduce(vec[0] + before, n);
        vec[1] = vec[0] + before + (size_t)kept * cc::kRecord;
    }
    gMade.fetch_add(n, std::memory_order_relaxed);
    gKept.fetch_add(kept, std::memory_order_relaxed);
    return r == n ? kept : r;
}

// PROFILE=1: SIGPROF samples of the interrupted program counter on every thread while
// the physics steps run, summed per engine function (dladdr) at the end.
static const int kMaxSamples = 1 << 20;
static uintptr_t gSample[kMaxSamples];
static std::atomic<int> gNSample{0};
static volatile int gSampling;
static void onProf(int, siginfo_t*, void* ctx) {
    if (!gSampling) return;
    int i = gNSample.fetch_add(1, std::memory_order_relaxed);
    if (i < kMaxSamples) gSample[i] = (uintptr_t)((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
}
static void profileReport() {
    int n = gNSample.load() < kMaxSamples ? gNSample.load() : kMaxSamples;
    struct Row { const char* name; uintptr_t key; int hits; };
    static Row rows[4096];
    int nr = 0;
    for (int i = 0; i < n; ++i) {
        Dl_info di;
        const char* name = "?";
        uintptr_t key = gSample[i] & ~(uintptr_t)0xfff;  // unknown code: per 4 KiB page
        if (dladdr((void*)gSample[i], &di) && di.dli_fname) {
            if (di.dli_sname) { name = di.dli_sname; key = (uintptr_t)di.dli_saddr; }
            else name = strrchr(di.dli_fname, '/') ? strrchr(di.dli_fname, '/') + 1 : di.dli_fname;
        }
        int k = 0;
        while (k < nr && rows[k].key != key) ++k;
        if (k == nr) { if (nr == 4096) continue; rows[nr++] = Row{name, key, 0}; }
        ++rows[k].hits;
    }
    std::sort(rows, rows + nr, [](const Row& x, const Row& y) { return x.hits > y.hits; });
    printf("profile: %d CPU samples, all threads\n", n);
    for (int k = 0; k < nr && k < 40; ++k) {
        char dem[300];
        int st = 0;
        char* d = abi::__cxa_demangle(rows[k].name, nullptr, nullptr, &st);
        snprintf(dem, sizeof dem, "%s", d && !st ? d : rows[k].name);
        free(d);
        printf("  %5.1f%%  %6d  %s @%lx\n", 100.0 * rows[k].hits / (n ? n : 1), rows[k].hits, dem, (unsigned long)rows[k].key);
    }
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: scene_check <engine.so> <assets> <scene> [x0 z0 x1 z1]\n"); return 2; }
    gAssets = argv[2];
    // SHIM: the shipped x86_64 shim, loaded first so its constructor hooks the engine's PLT as on a
    // phone (argv[1] is then its libTeardownCore.so, found through LD_LIBRARY_PATH).
    if (getenv("SHIM") && !dlopen(getenv("SHIM"), RTLD_NOW | RTLD_GLOBAL)) { fprintf(stderr, "dlopen shim: %s\n", dlerror()); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    eNew = (void* (*)(size_t))sym(h, "_Znwm");
    auto parse = (int (*)(const NdkString*, void*, void*))sym(h, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    auto build = (void (*)(void*, void*))sym(h, "_ZN7Physics5buildER9SceneData");
    auto step = (void (*)(void*, void*, float))sym(h, "_ZN7Physics4stepER9SceneDataf");
    auto ray = (int (*)(const void*, const V3*, const V3*, float, void*))sym(h, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit");
    void* scene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    void* phys = calloc(1, 1 << 20);
    NdkString path = ndkString(argv[3]);
    // VOXEL_STORE=<MiB>: the engine's compressed voxel store (VoxelStore mode 1, what
    // App::applyMemoryTier sets below MemTier 3) with that budget, set before parse as on a phone.
    if (getenv("VOXEL_STORE")) {
        ((void (*)(int))sym(h, "_ZN10VoxelStore7setModeENS_4ModeE"))(1);
        ((void (*)(long long))sym(h, "_ZN10VoxelStore14setBudgetBytesEx"))(atoll(getenv("VOXEL_STORE")) << 20);
    }
    double tp = nowS();
    if (!parse(&path, stats, scene)) { printf("FAIL: the engine did not parse %s\n", argv[3]); return 1; }
    printf("time: parse %.2f s\n", nowS() - tp);
    printf("voxel store: mode %d, resident %lld MB, compressed %lld MB\n", ((int (*)())sym(h, "_ZN10VoxelStore4modeEv"))(),
           ((long long (*)(const void*))sym(h, "_ZN10VoxelStore13residentBytesERK9SceneData"))(scene) >> 20,
           ((long long (*)(const void*))sym(h, "_ZN10VoxelStore15compressedBytesERK9SceneData"))(scene) >> 20);
    if (getenv("SHIM")) {  // native/voxel_budget.h: compressed exactly when the level is too big, and swept while it loaded
        const long long cells = vbud::cells(scene);
        const int mb = ((int (*)())sym(h, "_ZN8Platform13totalMemoryMBEv"))();
        const bool expect = vbud::pack(cells, mb);
        const bool packed = ((int (*)())sym(h, "_ZN10VoxelStore4modeEv"))() == 1;
        const long long resident = ((long long (*)(const void*))sym(h, "_ZN10VoxelStore13residentBytesERK9SceneData"))(scene);
        long long biggest = 0;  // the last kSweepEvery shapes may be unswept
        char** sv = (char**)((char*)scene + car::kSdShapes);
        for (char* s = sv[0]; s < sv[1]; s += car::kShapeSz) {
            const int* d = (const int*)(s + car::kShDims);
            biggest = std::max(biggest, (long long)d[0] * d[1] * d[2]);
        }
        printf("voxel budget: %.0f M cells on %d MB: %s, %lld MB unpacked\n", cells / 1e6, mb, packed ? "compressed" : "unpacked", resident >> 20);
        if (packed != expect) { printf("FAIL: voxels %s, expected %s\n", packed ? "compressed" : "unpacked", expect ? "compressed" : "unpacked"); return 1; }
        if (packed && resident > vbud::budget(0) + biggest * vbud::kSweepEvery) { printf("FAIL: %lld MB unpacked after loading\n", resident >> 20); return 1; }
    }
    if (getenv("META")) {
        // native/scene_meta.h on the bytes the shim gets (Content::readCompressed, as SceneFile::parse
        // reads them) against what the engine built from them: as many shapes and vehicles, and each
        // wheel record's chassis and wheel body found among the mod's vehicles and wheels.
        NdkBytes raw = {};
        NdkString rp = ndkString(argv[3]);
        auto readZ = (bool (*)(const NdkString*, NdkBytes*))sym(h, "_ZN7Content14readCompressedERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE");
        if (!readZ(&rp, &raw)) { printf("FAIL: Content::readCompressed %s\n", argv[3]); return 1; }
        meta::Scene ms;
        if (!meta::read(raw.b, (size_t)(raw.e - raw.b), ms)) { printf("FAIL: scene_meta.h did not read %s\n", argv[3]); return 1; }
        char** sv = (char**)((char*)scene + 0x30);
        char** vv = (char**)((char*)scene + 0xa8);
        char** wv = (char**)((char*)scene + 0xc0);
        const size_t ns = (size_t)(sv[1] - sv[0]) / 256, nv = (size_t)(vv[1] - vv[0]) / 0x68, nw = (size_t)(wv[1] - wv[0]) / 0x80;
        size_t off = 0, lost = 0;
        for (size_t i = 0; i < ms.nShapes; ++i) off += meta::noCollide(ms, (int)i);
        for (size_t i = 0; i < nw; ++i) {
            const int wheel = *(const int*)(wv[0] + i * 0x80 + 0x68), chassis = *(const int*)(wv[0] + i * 0x80 + 0x6c);
            const meta::VehicleP* v = chassis >= 0 ? meta::vehicleOfWheel(ms, wheel) : nullptr;
            const meta::WheelP* w = v ? meta::wheel(*v, wheel) : nullptr;
            if (chassis >= 0 && (!w || w->parent != chassis)) {
                if (++lost <= 4) printf("  wheel record %zu: body %d on body %d not among the mod's\n", i, wheel, chassis);
            }
        }
        printf("meta: %zu shapes (%zu collide=\"false\"), %d vehicles, engine %zu shapes, %zu vehicles, %zu wheel records\n", ms.nShapes, off,
               ms.nVehicles, ns, nv, nw);
        if (ms.nShapes != ns || (size_t)ms.nVehicles != nv || lost) { printf("FAIL: scene_meta.h and the engine disagree\n"); return 1; }
        if (getenv("META_OFF") && off != (size_t)atoi(getenv("META_OFF"))) { printf("FAIL: %zu collide=\"false\" shapes, expected %s\n", off, getenv("META_OFF")); return 1; }
        meta::release(ms);
    }
    if (getenv("SHAPE_VECTORS")) {  // bytes held by each vector-shaped field of ShapeInstance (256 B), over all shapes
        char** sv = (char**)((char*)scene + 0x30);
        const size_t ns = (size_t)(sv[1] - sv[0]) / 256;
        for (size_t off = 0; off + 24 <= 256; off += 8) {
            unsigned long long total = 0, cap = 0;
            size_t used = 0;
            for (size_t i = 0; i < ns; ++i) {
                char* const* v = (char* const*)(sv[0] + i * 256 + off);
                if (v[0] && v[0] <= v[1] && v[1] <= v[2] && (size_t)(v[2] - v[0]) < (1ull << 33)) {
                    total += (size_t)(v[1] - v[0]);
                    cap += (size_t)(v[2] - v[0]);
                    ++used;
                }
            }
            if (cap >= (1u << 20)) printf("shape vector +0x%zx: %zu shapes, %llu MB used, %llu MB capacity\n", off, used, total >> 20, cap >> 20);
        }
    }
    // SceneData vectors (references/vehicles.md): bodies +0x18 (88 B), shapes +0x30 (256 B).
    auto count = [&](size_t off, size_t sz) { char** v = (char**)((char*)scene + off); return (size_t)(v[1] - v[0]) / sz; };
    printf("parsed: %zu bodies, %zu shapes\n", count(0x18, 88), count(0x30, 256));
    // The last body and its first shape (BodyInstance 88 B: pos +0, dynamic +0x34;
    // ShapeInstance 256 B: world pos +0, body +0xd0, local pos +0xd4).
    auto lastBody = [&](const char* when) {
        char** bv = (char**)((char*)scene + 0x18);
        char** sv = (char**)((char*)scene + 0x30);
        size_t nb = (size_t)(bv[1] - bv[0]) / 88, ns = (size_t)(sv[1] - sv[0]) / 256;
        if (!nb) return;
        const char* b = bv[0] + (nb - 1) * 88;
        const float* bp = (const float*)b;
        printf("%s: body %zu pos %.2f %.2f %.2f dynamic %d awake %d", when, nb - 1, bp[0], bp[1], bp[2], b[0x34], b[0x35]);
        for (size_t i = 0; i < ns; ++i) {
            const char* s = sv[0] + i * 256;
            if (*(const int*)(s + 0xd0) != (int)(nb - 1)) continue;
            const float* sp = (const float*)s;
            const float* lp = (const float*)(s + 0xd4);
            printf(" | shape %zu world %.2f %.2f %.2f local %.2f %.2f %.2f", i, sp[0], sp[1], sp[2], lp[0], lp[1], lp[2]);
            break;
        }
        printf("\n");
    };
    lastBody("loaded");
    if (getenv("DUMP_BODIES")) {  // body: dynamic, awake, shape count (vector<int> at +0x40), position
        char** bv = (char**)((char*)scene + 0x18);
        size_t nb = (size_t)(bv[1] - bv[0]) / 88;
        int dyn = 0, awake = 0;
        for (size_t i = 0; i < nb; ++i) {
            const char* b = bv[0] + i * 88;
            int** sv = (int**)(b + 0x40);
            const float* p = (const float*)b;
            dyn += b[0x34] != 0;
            awake += b[0x35] != 0;
            // Voxel grid of the body's shapes (ShapeInstance dims at +0x1c).
            long cells = 0;
            int maxd = 0;
            char** shv = (char**)((char*)scene + 0x30);
            for (int* k = sv[0]; k < sv[1]; ++k) {
                const int* d = (const int*)(shv[0] + (size_t)*k * 256 + 0x1c);
                cells += (long)d[0] * d[1] * d[2];
                for (int a = 0; a < 3; ++a) if (d[a] > maxd) maxd = d[a];
            }
            printf("BODY %zu dyn %d awake %d shapes %ld pos %.1f %.1f %.1f cells %ld maxdim %d\n", i, b[0x34], b[0x35], (long)(sv[1] - sv[0]), p[0], p[1], p[2], cells, maxd);
        }
        printf("BODIES %zu dynamic %d awake %d\n", nb, dyn, awake);
    }
    if (getenv("EXPAND")) {  // as the game does before play: voxels unpacked, surfaces built
        tp = nowS();
        ((void (*)(void*))sym(h, "_Z17expandShapeVoxelsR9SceneData"))(scene);
        printf("time: expandShapeVoxels %.2f s\n", nowS() - tp);
        tp = nowS();
        ((void (*)(void*))sym(h, "_Z21buildAllVoxelSurfacesR9SceneData"))(scene);
        printf("time: buildAllVoxelSurfaces %.2f s\n", nowS() - tp);
    }
    if (getenv("RENDER_PROBE")) {  // the renderer's level-load passes, CPU side (time, resident memory)
        static char water[1 << 20], voxr[8 << 20];
        long r0 = rssKb();
        tp = nowS();
        ((void (*)(void*))sym(h, "_ZN13WaterRenderer4initEv"))(water);
        ((void (*)(void*, const void*))sym(h, "_ZN13WaterRenderer4loadERK9SceneData"))(water, scene);
        printf("time: WaterRenderer::load %.2f s, +%ld MB\n", nowS() - tp, (rssKb() - r0) / 1024);
        // App::loadLevel's VoxelRenderer::upload: every shape's volume (tier 3: no streaming), the
        // shadow volume (ShadowVolume::build at MemTier::shadowTexel, 0.5 m), the lights
        ((void (*)(void*, int))sym(h, "_ZN13VoxelRenderer4initEi"))(voxr, 0);
        r0 = rssKb();
        tp = nowS();
        ((void (*)(void*, const void*))sym(h, "_ZN13VoxelRenderer6uploadERK9SceneData"))(voxr, scene);
        printf("time: VoxelRenderer::upload %.2f s, +%ld MB\n", nowS() - tp, (rssKb() - r0) / 1024);
        const char* sv = voxr + 0x148;  // VoxelRenderer's ShadowVolume (upload passes this + 0x148)
        printf("shadow volume: texel %.2f, words", *(const float*)(sv + 0x1c));
        for (int i = 1; i < 7; ++i) printf(" %d", ((const int*)sv)[i]);
        printf(", bytes %zu\n", (size_t)(((char* const*)(sv + 0x38))[1] - ((char* const*)(sv + 0x38))[0]));
        // The bounds ShadowVolume::build sizes the volume from (SceneData +0x32c, x86_64) against
        // the box of every shape the shim's budget uses (native/shadow_budget.h).
        const float* eb = (const float*)((const char*)scene + 0x32c);
        float lo[3], hi[3];
        const bool have = shadow::bounds(scene, lo, hi);
        bool same = have;
        for (int a = 0; a < 3; ++a) same = same && lo[a] == eb[a] && hi[a] == eb[3 + a];
        printf("scene bounds %.2f %.2f %.2f .. %.2f %.2f %.2f, shapes %s; budget texel at 0.5 m: %.2f (%.0f M texels)\n", eb[0], eb[1],
               eb[2], eb[3], eb[4], eb[5], same ? "equal" : "DIFFER", have ? shadow::texel(lo, hi, 0.5f) : 0.0f,
               have ? shadow::texels(lo, hi, shadow::texel(lo, hi, 0.5f)) / 1e6 : 0.0);
        // With the shim (maps-test): the volume was sized from the true bounds, fits the budget
        // (unless at the 4 m cap), and is built at the texel the engine would pick itself (its
        // MemTier texel, doubled while a side is over GL_MAX_3D_TEXTURE_SIZE) unless that is over
        // the budget: 777td's 1,036 m doubles to 1 m in the engine alone.
        if (getenv("SHIM")) {
            const float t = *(const float*)(sv + 0x1c);
            const size_t bytes = (size_t)(((char* const*)(sv + 0x38))[1] - ((char* const*)(sv + 0x38))[0]);
            const int max3d = _Z20tdGlMax3DTextureSizev();
            auto fitGpu = [&](float x) {
                while (x < shadow::kMaxTexel && (shadow::side(lo[0], hi[0], x) > max3d || shadow::side(lo[1], hi[1], x) > max3d ||
                                                 shadow::side(lo[2], hi[2], x) > max3d))
                    x *= 2;
                return x;
            };
            const float tier = ((float (*)())sym(h, "_ZN7MemTier11shadowTexelEv"))();
            const float expect = fitGpu(shadow::texel(lo, hi, tier));
            if (!same) { printf("FAIL: the shapes' box is not the scene bounds the shadow volume covers\n"); return 1; }
            if (bytes > shadow::kBudget && t < shadow::kMaxTexel) { printf("FAIL: shadow volume of %zu bytes at %.2f m\n", bytes, t); return 1; }
            if (t != expect) { printf("FAIL: texel %.2f, expected %.2f (engine alone: %.2f)\n", t, expect, fitGpu(tier)); return 1; }
            printf("shadow budget: texel %.2f (engine alone %.2f), %zu MB\n", t, fitGpu(tier), bytes >> 20);
            return 0;
        }
    }
    // DUMP_JOINTS=n: the first n JointInstances (SceneData +0x90, 200 B) after loading and
    // after stepping: type, shape ids (+4/+8), the shape indices SceneFile::parse resolved
    // them to (+0xc/+0x10, -1 = attached to nothing), attach points, connected (+0xa8).
    auto dumpJoints = [&](const char* when) {
        char** jv = (char**)((char*)scene + 0x90);
        size_t nj = (size_t)(jv[1] - jv[0]) / 200, show = (size_t)atoi(getenv("DUMP_JOINTS"));
        printf("JOINTS %zu %s\n", nj, when);
        for (size_t i = 0; i < nj && i < show; ++i) {
            const char* j = jv[0] + i * 200;
            const int* n = (const int*)j;
            const float* f = (const float*)j;
            printf("JOINT %zu type %d a %d b %d ia %d ib %d pos_a %.2f %.2f %.2f pos_b %.2f %.2f %.2f connected %d\n", i, n[0], n[1], n[2], n[3], n[4],
                   f[5], f[6], f[7], f[8], f[9], f[10], j[0xa8]);
        }
    };
    if (getenv("DUMP_JOINTS")) dumpJoints("loaded");
    if (getenv("DUMP_WATER")) {  // WaterInstance (SceneData +0x60, 96 B) as 24 words
        char** wv = (char**)((char*)scene + 0x60);
        for (char* w = wv[0]; w < wv[1]; w += 96) {
            printf("WATER");
            for (int k = 0; k < 24; ++k) printf(" %g", ((const float*)w)[k]);
            printf("\n");
        }
    }
    tp = nowS();
    long rssParsed = rssKb();
    build(phys, scene);
    printf("time: Physics::build %.2f s\n", nowS() - tp);
    printf("memory: %ld MB after parse, %ld MB after Physics::build\n", rssParsed / 1024, rssKb() / 1024);
    if (getenv("VOXEL_STORE")) {  // App::run sweeps every frame: shapes unused for 2 frames go back to their RLE
        auto sweep = (void (*)(void*))sym(h, "_ZN10VoxelStore5sweepER9SceneData");
        for (int i = 0; i < 3; ++i) sweep(scene);
        printf("voxel store after 3 sweeps: resident %lld MB, evictions %lld, memory %ld MB\n",
               ((long long (*)(const void*))sym(h, "_ZN10VoxelStore13residentBytesERK9SceneData"))(scene) >> 20,
               (long long)((int (*)())sym(h, "_ZN10VoxelStore9evictionsEv"))(), rssKb() / 1024);
    }
    if (getenv("SPLIT_GRID")) {
        // "x0 z0 x1 z1 step half": hit-sized boxes (2*half m) over the map at three heights,
        // each split with the engine's splitBodyIntoIslands as after a hit there. Counts what
        // of the fixed world breaks off and falls.
        float x0, z0, x1, z1, st, hf;
        sscanf(getenv("SPLIT_GRID"), "%f %f %f %f %f %f", &x0, &z0, &x1, &z1, &st, &hf);
        typedef struct { int* b; int* e; int* c; } VecI;
        auto split = (void (*)(void*, int, const V3*, const V3*, VecI*, VecI*))sym(h,
            "_Z20splitBodyIntoIslandsR9SceneDataiRK4Vec3S3_RNSt6__ndk16vectorIiNS4_9allocatorIiEEEES9_");
        char** bvs = (char**)((char*)scene + 0x18);
        char** shv = (char**)((char*)scene + 0x30);
        size_t before = (size_t)(bvs[1] - bvs[0]) / 88;
        int boxes = 0;
        for (float y : {1.5f, 5.0f, 10.0f})
            for (float x = x0; x < x1; x += st)
                for (float z = z0; z < z1; z += st) {
                    V3 lo = {x - hf, y - hf, z - hf}, hi = {x + hf, y + hf, z + hf};
                    VecI a = {0, 0, 0}, b = {0, 0, 0};
                    split(scene, 0, &lo, &hi, &a, &b);
                    ++boxes;
                }
        size_t after = (size_t)(bvs[1] - bvs[0]) / 88;
        long cells = 0, big = 0;
        for (size_t i = before; i < after; ++i) {
            int** sv = (int**)(bvs[0] + i * 88 + 0x40);
            long c = 0;
            for (int* k = sv[0]; k < sv[1]; ++k) {
                const int* d = (const int*)(shv[0] + (size_t)*k * 256 + 0x1c);
                c += (long)d[0] * d[1] * d[2];
            }
            cells += c;
            big += c > 100000;
            if (getenv("SPLIT_ALL")) {
                const float* w = sv[1] > sv[0] ? (const float*)(shv[0] + (size_t)*sv[0] * 256) : (const float*)(bvs[0] + i * 88);
                printf("  piece %zu shapes %ld cells %ld at %.1f %.1f %.1f\n", i, (long)(sv[1] - sv[0]), c, w[0], w[1], w[2]);
            }
        }
        printf("split grid: %d boxes of %.0f m, %zu pieces broke off (%ld cells, %ld over 100k cells)\n", boxes, 2 * hf, after - before, cells, big);
        build(phys, scene);
    }
    if (getenv("SPLIT")) {
        // "x0 y0 z0 x1 y1 z1": the engine's own splitBodyIntoIslands on the fixed world
        // (body 0) over that box, as App::splitDamaged runs it after any hole there.
        // Shapes of the box that do not touch the anchored part become loose bodies.
        V3 lo, hi;
        sscanf(getenv("SPLIT"), "%f %f %f %f %f %f", &lo.x, &lo.y, &lo.z, &hi.x, &hi.y, &hi.z);
        typedef struct { int* b; int* e; int* c; } VecI;
        VecI a = {0, 0, 0}, b = {0, 0, 0};
        auto split = (void (*)(void*, int, const V3*, const V3*, VecI*, VecI*))sym(h,
            "_Z20splitBodyIntoIslandsR9SceneDataiRK4Vec3S3_RNSt6__ndk16vectorIiNS4_9allocatorIiEEEES9_");
        char** bvs = (char**)((char*)scene + 0x18);
        size_t before = (size_t)(bvs[1] - bvs[0]) / 88;
        split(scene, 0, &lo, &hi, &a, &b);
        size_t after = (size_t)(bvs[1] - bvs[0]) / 88;
        printf("split fixed world in box: %zu new bodies (out lists %ld, %ld)\n", after - before, (long)(a.e - a.b), (long)(b.e - b.b));
        { int** s0 = (int**)(bvs[0] + 0x40); printf("fixed world keeps %ld shapes, first shape index %d\n", (long)(s0[1] - s0[0]), s0[1] > s0[0] ? *s0[0] : -1); }
        for (size_t i = before; i < after && (getenv("SPLIT_ALL") || i < before + 12); ++i) {
            const char* bb = bvs[0] + i * 88;
            int** sv = (int**)(bb + 0x40);
            const float* p = (const float*)bb;
            long cells = 0;
            const float* w = 0;
            char** shv = (char**)((char*)scene + 0x30);
            for (int* k = sv[0]; k < sv[1]; ++k) {
                const int* d = (const int*)(shv[0] + (size_t)*k * 256 + 0x1c);
                cells += (long)d[0] * d[1] * d[2];
                if (!w) w = (const float*)(shv[0] + (size_t)*k * 256);
            }
            printf("  new body %zu dyn %d shapes %ld cells %ld first shape at %.1f %.1f %.1f\n", i, bb[0x34], (long)(sv[1] - sv[0]), cells,
                   w ? w[0] : p[0], w ? w[1] : p[1], w ? w[2] : p[2]);
        }
        build(phys, scene);
    }
    {
        char** bv = (char**)((char*)scene + 0x18);
        size_t nb = (size_t)(bv[1] - bv[0]) / 88;
        // PRINT_MASS=n: the engine's inverse mass of the first n dynamic bodies (PhysicsBody,
        // 0xe0 B, +0x70; scene body -> slot vector<int> at Physics +0x18).
        if (getenv("PRINT_MASS")) {
            char** pv = (char**)phys;
            int** slots = (int**)((char*)phys + 0x18);
            int left = atoi(getenv("PRINT_MASS"));
            for (size_t i = 0; i < nb && left > 0; ++i) {
                if (!bv[0][i * 88 + 0x34] || i >= (size_t)(slots[1] - slots[0]) || slots[0][i] < 0) continue;
                float im = *(const float*)(pv[0] + (size_t)slots[0][i] * 0xe0 + 0x70);
                printf("MASS body %zu inv_mass %.6g mass %.4g\n", i, im, im > 0 ? 1 / im : 0.0);
                --left;
            }
        }
        auto wake = (void (*)(void*, int))sym(h, "_ZN7Physics8wakeBodyEi");
        if (getenv("WAKE")) for (size_t i = 0; i < nb; ++i) wake(phys, (int)i);
        if (getenv("WAKE_ONE")) wake(phys, atoi(getenv("WAKE_ONE")));  // one object hit, as by a shot
        if (getenv("WAKE_NEAR")) {  // "x z r": everything near an impact, as a shot or blast wakes it
            float wx = 0, wz = 0, wr = 0;
            sscanf(getenv("WAKE_NEAR"), "%f %f %f", &wx, &wz, &wr);
            int n = 0;
            for (size_t i = 0; i < nb; ++i) {
                const float* p = (const float*)(bv[0] + i * 88);
                if (bv[0][i * 88 + 0x34] && (p[0] - wx) * (p[0] - wx) + (p[2] - wz) * (p[2] - wz) < wr * wr) { wake(phys, (int)i); ++n; }
            }
            printf("woke %d loose bodies within %.0f m\n", n, wr);
        }
        if (getenv("WAKE_HOLE")) {  // "body r": the engine's own Physics::wakeNear at that body's origin, as App::carve calls it
            int bi = 0;
            float wr = 1;
            sscanf(getenv("WAKE_HOLE"), "%d %f", &bi, &wr);
            auto wakeNear = (void (*)(void*, const void*, const V3*, float))sym(h, "_ZN7Physics8wakeNearERK9SceneDataRK4Vec3f");
            V3 at;
            memcpy(&at, bv[0] + (size_t)bi * 88, 12);
            wakeNear(phys, scene, &at, wr);
            // Physics bodies (Physics::wakeNear): vector at +0, 0xe0 B each, dynamic +0x80, awake frames +0x84.
            char** pv = (char**)phys;
            int woke = 0;
            for (char* pb = pv[0]; pb < pv[1]; pb += 0xe0) woke += pb[0x80] && *(int*)(pb + 0x84) > 0;
            printf("hole at body %d (%.1f %.1f %.1f), wake reach %.2f m: %d woken\n", bi, at.x, at.y, at.z, wr, woke);
        }
    }
    // Loose bodies: where they start, how far physics moves them, and step time.
    // STEPS=n steps n frames (default 120 = 2 s); DUMP_BODIES=file writes every body's
    // start and end transform (index dynamic pos quat pos quat; BodyInstance +0 pos,
    // +12 quat) for tools/obey_check.py, which measures joints, ropes and water.
    char** bv0 = (char**)((char*)scene + 0x18);
    size_t nbody = (size_t)(bv0[1] - bv0[0]) / 88;
    int steps = getenv("STEPS") ? atoi(getenv("STEPS")) : 120;
    if (steps < 1) steps = 1;
    float* start = (float*)calloc(nbody * 7 + 7, sizeof(float));
    for (size_t i = 0; i < nbody; ++i) memcpy(start + i * 7, bv0[0] + i * 88, 28);
    struct timespec t0, t1;
    double worst = 0, sum = 0;
    // As App::run does every frame: water buoyancy and drag, then one physics step.
    auto water = (void (*)(const void*, void*))dlsym(h, "_Z18updateWaterPhysicsRK9SceneDataR7Physics");
    if (getenv("CONTACTS")) {
        gCap = getenv("CAP") != nullptr;
        oPair = (CollidePairFn)hookPlt("libTeardownPerfTest_Recompile.so",
                                       "_Z16collideShapePairRK13ShapeInstanceiS1_iRK9TransformS4_S4_S4_RNSt6__ndk16vectorI12VoxelContactNS5_9allocatorIS7_EEEE",
                                       (void*)hPair);
    }
    if (getenv("PROFILE")) {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = onProf;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &sa, nullptr);
        struct itimerval it = {{0, 1000}, {0, 1000}};
        setitimer(ITIMER_PROF, &it, nullptr);
        gSampling = 1;
    }
    // TRACE=n: every n steps, the average step time, the bodies awake and the contacts of
    // those steps. DT=seconds: the time step (the game passes the frame time, at most 0.1 s).
    int trace = getenv("TRACE") ? atoi(getenv("TRACE")) : 0;
    float dt = getenv("DT") ? (float)atof(getenv("DT")) : 1.0f / 60;
    double tsum = 0;
    long tMade = 0, tKept = 0;
    // AWAKE_LIST=1: the bodies still awake at the end, with how far each moved in the last 60 steps.
    float* recent = (float*)calloc(nbody * 7 + 7, sizeof(float));
    for (int i = 0; i < steps; ++i) {
        if (i == (steps > 60 ? steps - 60 : 0))
            for (size_t k = 0; k < nbody; ++k) memcpy(recent + k * 7, bv0[0] + k * 88, 28);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (water && !getenv("NO_WATER")) water(scene, phys);
        step(phys, scene, dt);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        sum += ms;
        tsum += ms;
        if (ms > worst) worst = ms;
        if (trace > 0 && (i + 1) % trace == 0) {
            int awake = 0;
            char** bv = (char**)((char*)scene + 0x18);
            size_t nb = (size_t)(bv[1] - bv[0]) / 88;
            for (size_t k = 0; k < nb; ++k) awake += bv[0][k * 88 + 0x34] && bv[0][k * 88 + 0x35];
            long m = gMade.load(), kp = gKept.load();
            printf("trace: steps %4d-%4d  %7.2f ms/step  awake %5d of %zu bodies  contacts %6ld made %6ld kept per step\n", i + 2 - trace, i + 1,
                   tsum / trace, awake, nb, (m - tMade) / trace, (kp - tKept) / trace);
            tsum = 0;
            tMade = m;
            tKept = kp;
        }
    }
    if (getenv("PROFILE")) {
        gSampling = 0;
        struct itimerval off = {{0, 0}, {0, 0}};
        setitimer(ITIMER_PROF, &off, nullptr);
    }
    printf("physics: %d steps ran, %.2f ms average, %.2f ms worst (desktop x86_64)\n", steps, sum / steps, worst);
    if (getenv("CONTACTS"))
        printf("contacts per step: %ld made, %ld kept%s, %ld shape pairs tested\n", gMade.load() / steps, gKept.load() / steps,
               gCap ? " (contact cap as on the phone)" : "", gPairs.load() / steps);
    if (getenv("PROFILE")) profileReport();
    if (getenv("DUMP_JOINTS")) dumpJoints("after stepping");
    if (const char* dp = getenv("DUMP_BODIES")) {
        FILE* df = fopen(dp, "w");
        for (size_t i = 0; df && i < nbody; ++i) {
            const char* b = bv0[0] + i * 88;
            const float* p = (const float*)b;
            const float* s = start + i * 7;
            fprintf(df, "%zu %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n", i, b[0x34],
                    s[0], s[1], s[2], s[3], s[4], s[5], s[6], p[0], p[1], p[2], p[3], p[4], p[5], p[6]);
        }
        if (df) fclose(df);
    }
    int dyn = 0, moved = 0, far = 0, fell = 0, awake = 0;
    for (size_t i = 0; i < nbody; ++i) {
        const char* b = bv0[0] + i * 88;
        if (!b[0x34]) continue;
        ++dyn;
        const float* p = (const float*)b;
        float dx = p[0] - start[i * 7], dy = p[1] - start[i * 7 + 1], dz = p[2] - start[i * 7 + 2];
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d > 0.05f) ++moved;
        if (d > 3) ++far;
        if (d > 0.05f && getenv("SHOW_MOVED")) printf("  moved: body %zu start %.2f %.2f %.2f by %.2f %.2f %.2f\n", i, start[i * 7], start[i * 7 + 1], start[i * 7 + 2], dx, dy, dz);
        if (p[1] < -8) {
            if (fell < 8 && getenv("SHOW_FELL")) {
                float g = 200;
                alignas(16) unsigned char hit[256];
                memset(hit, 0, sizeof hit);
                *(int*)hit = -1;
                V3 o = {start[i * 7], 200, start[i * 7 + 2]}, dn = {0, -1, 0};
                if (ray(scene, &o, &dn, 400, hit)) { float t; memcpy(&t, hit + 4, 4); g = 200 - t; }
                printf("  fell: body %zu start %.2f %.2f %.2f (surface below %.2f) now y %.2f\n", i, start[i * 7], start[i * 7 + 1], start[i * 7 + 2], g, p[1]);
            }
            ++fell;
        }
        if (b[0x35]) {
            ++awake;
            if (getenv("AWAKE_LIST")) {
                const float* r = recent + i * 7;
                float rx = p[0] - r[0], ry = p[1] - r[1], rz = p[2] - r[2];
                // How far the body turned in the last 60 steps: 2 acos |dot(q_now, q_then)|.
                float dq = fabsf(p[3] * r[3] + p[4] * r[4] + p[5] * r[5] + p[6] * r[6]);
                float turn = 2 * acosf(dq > 1 ? 1 : dq) * 57.29578f;
                int** sv = (int**)(b + 0x40);
                char** shv = (char**)((char*)scene + 0x30);
                long cells = 0;
                for (int* k = sv[0]; k < sv[1]; ++k) {
                    const int* dd = (const int*)(shv[0] + (size_t)*k * 256 + 0x1c);
                    cells += (long)dd[0] * dd[1] * dd[2];
                }
                printf("  awake: body %zu at %.2f %.2f %.2f, last 1 s moved %.3f m (dy %.3f) turned %.2f deg, since start %.2f m, %ld shapes %ld cells\n",
                       i, p[0], p[1], p[2], sqrtf(rx * rx + ry * ry + rz * rz), ry, turn, d, (long)(sv[1] - sv[0]), cells);
            }
        }
    }
    printf("loose bodies: %d dynamic; after %.1f s %d moved > 5 cm, %d moved > 3 m, %d below the safety floor, %d still awake\n",
           dyn, steps / 60.0, moved, far, fell, awake);
    lastBody("after stepping");
    if (const char* ly = getenv("LAST_Y")) {  // "y tol": where the last body must come to rest
        float want = 0, tol = 0;
        sscanf(ly, "%f %f", &want, &tol);
        char** bv = (char**)((char*)scene + 0x18);
        const size_t nb = (size_t)(bv[1] - bv[0]) / 88;
        const float y = nb ? ((const float*)(bv[0] + (nb - 1) * 88))[1] : NAN;
        if (!(fabsf(y - want) <= tol)) { printf("FAIL: the last body rests at y %.2f, expected %.2f\n", y, want); return 1; }
    }
    float x0 = -150, z0 = -150, x1 = 150, z1 = 150;
    if (argc >= 8) { x0 = atof(argv[4]); z0 = atof(argv[5]); x1 = atof(argv[6]); z1 = atof(argv[7]); }
    int hits = 0, total = 0;
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 40; ++i)
        for (int k = 0; k < 40; ++k) {
            V3 o = {x0 + (x1 - x0) * (i + 0.5f) / 40, 200, z0 + (z1 - z0) * (k + 0.5f) / 40}, d = {0, -1, 0};
            alignas(16) unsigned char hit[256];
            memset(hit, 0, sizeof hit);
            *(int*)hit = -1;
            ++total;
            if (ray(scene, &o, &d, 400, hit)) {
                float dist;
                memcpy(&dist, hit + 4, 4);
                float y = 200 - dist;
                lo = fminf(lo, y);
                hi = fmaxf(hi, y);
                ++hits;
            }
        }
    printf("ground: %d of %d rays hit (top surface y %.1f .. %.1f)\n", hits, total, lo, hi);
    return 0;
}
