// Runs the shipped shim (libTeardownPerfTest_Recompile.so, x86_64) on top of
// the real engine on the desktop: the shim's constructor hooks the engine as on
// a phone, and the engine's hooked functions are called through the engine's
// own PLT slots, the way the game calls them. Checks the parts of the vehicle
// glue the car.h harness cannot reach: that the shim finds the cars from inside
// Physics::step and that the HUD is told a car is in reach.
//   shim_run <shim.so> <assets dir>   (LD_LIBRARY_PATH: stand-ins + libTeardownCore.so)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../native/car.h"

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

// The engine's PLT slot for `name` (after the shim hooked it: the shim's function).
static void* gotEntry(const char* soname, const char* name) {
    struct Q { const char* so; const char* name; void* out; } q = {soname, name, nullptr};
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* data) -> int {
        Q* q = (Q*)data;
        if (!info->dlpi_name || !strstr(info->dlpi_name, q->so)) return 0;
        const ElfW(Dyn)* dyn = nullptr;
        for (int i = 0; i < info->dlpi_phnum; ++i)
            if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn)*)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
        if (!dyn) return 0;
        const ElfW(Rela)* rel = nullptr; size_t relsz = 0; const ElfW(Sym)* syms = nullptr; const char* strs = nullptr;
        for (; dyn->d_tag != DT_NULL; ++dyn) {
            if (dyn->d_tag == DT_JMPREL) rel = (const ElfW(Rela)*)dyn->d_un.d_ptr;
            if (dyn->d_tag == DT_PLTRELSZ) relsz = dyn->d_un.d_val;
            if (dyn->d_tag == DT_SYMTAB) syms = (const ElfW(Sym)*)dyn->d_un.d_ptr;
            if (dyn->d_tag == DT_STRTAB) strs = (const char*)dyn->d_un.d_ptr;
        }
        for (size_t i = 0; rel && i < relsz / sizeof *rel; ++i)
            if (!strcmp(strs + syms[ELF64_R_SYM(rel[i].r_info)].st_name, q->name)) {
                q->out = *(void**)(info->dlpi_addr + rel[i].r_offset);
                return 1;
            }
        return 0;
    }, &q);
    if (!q.out) { fprintf(stderr, "shim_run: no PLT slot for %s\n", name); exit(2); }
    return q.out;
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

// One finger, delivered through the engine's input queue (the shim hooks
// AInputQueue_getEvent there); these stand in for libandroid's accessors.
static struct { int pending; int action; float x, y; } gTouch;
static char gEvent[64];
extern "C" __attribute__((visibility("default"))) int32_t AInputQueue_getEvent(void*, void** out) {
    if (!gTouch.pending) { *out = nullptr; return -1; }
    gTouch.pending = 0;
    *out = gEvent;
    return 0;
}
extern "C" __attribute__((visibility("default"))) void AInputQueue_finishEvent(void*, void*, int) {}
extern "C" __attribute__((visibility("default"))) int32_t AInputEvent_getType(const void*) { return 2; }       // MOTION
extern "C" __attribute__((visibility("default"))) int32_t AInputEvent_getSource(const void*) { return 0x1002; } // TOUCHSCREEN
extern "C" __attribute__((visibility("default"))) int32_t AMotionEvent_getAction(const void*) { return gTouch.action; }
extern "C" __attribute__((visibility("default"))) size_t AMotionEvent_getPointerCount(const void*) { return 1; }
extern "C" __attribute__((visibility("default"))) int32_t AMotionEvent_getPointerId(const void*, size_t) { return 0; }
extern "C" __attribute__((visibility("default"))) float AMotionEvent_getX(const void*, size_t) { return gTouch.x; }
extern "C" __attribute__((visibility("default"))) float AMotionEvent_getY(const void*, size_t) { return gTouch.y; }

struct lua_State;
static lua_State* L;
static int (*lLoad)(lua_State*, const char*);
static int (*lPcall)(lua_State*, int, int, int);
static void (*lGetfield)(lua_State*, int, const char*);
static const char* (*lTostring)(lua_State*, int, size_t*);
static double (*lTonumber)(lua_State*, int);
static void (*lSettop)(lua_State*, int);
static void lua(const char* code) {
    if (lLoad(L, code) || lPcall(L, 0, 0, 0)) { printf("lua error: %s\n", lTostring(L, -1, nullptr)); lSettop(L, 0); ++failures; }
}
static double luaNum(const char* expr) {  // value of a Lua expression
    char code[256];
    snprintf(code, sizeof code, "gN = (%s)", expr);
    lua(code);
    lGetfield(L, -10002, "gN");
    double v = lTonumber(L, -1);
    lSettop(L, 0);
    return v;
}
static const char* vehicleState(float* kmh) {
    lua("gV, gK = FpVehicle()");
    lGetfield(L, -10002, "gK");
    *kmh = (float)lTonumber(L, -1);
    lGetfield(L, -10002, "gV");
    static char s[16];
    snprintf(s, sizeof s, "%s", lTostring(L, -1, nullptr));
    lSettop(L, 0);
    return s;
}

struct V { float x, y, z; };
static V bodyPos(void* scene, int b) { char* const* bv = (char* const*)((char*)scene + 0x18); V v; memcpy(&v, bv[0] + (size_t)b * 88, 12); return v; }
static float dist(V a, V b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

// ---- the grab checks' view of the engine (x86_64 layouts, grab.h / car.h) ----
static V vadd(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V vsub(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V vscl(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static float vdot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V vunit(V a) { float l = sqrtf(vdot(a, a)); return l > 1e-6f ? vscl(a, 1 / l) : a; }
static char* physBodyOf(void* phys, int b) {
    char** pv = (char**)phys;
    int** sl = (int**)((char*)phys + 0x18);
    if (b < 0 || b >= (int)(sl[1] - sl[0])) return nullptr;
    int s = sl[0][b];
    return s >= 0 && s < (int)((pv[1] - pv[0]) / 0xe0) ? pv[0] + (size_t)s * 0xe0 : nullptr;
}
static float massOf(void* phys, int b) {
    char* pb = physBodyOf(phys, b);
    float inv = 0;
    if (pb && pb[0x80]) memcpy(&inv, pb + 0x70, 4);
    return inv > 0 ? 1 / inv : 0;
}
static int shapeBody(void* scene, int sh) {
    char** sv = (char**)((char*)scene + 0x30);
    return sh >= 0 && sh < (int)((sv[1] - sv[0]) / 256) ? *(int*)(sv[0] + (size_t)sh * 256 + 0xd0) : -1;
}
static void bodyBox(void* scene, int b, V* lo, V* hi) {
    char* bi = *(char**)((char*)scene + 0x18) + (size_t)b * 88;
    int** sl = (int**)(bi + 0x40);
    *lo = {1e9f, 1e9f, 1e9f};
    *hi = {-1e9f, -1e9f, -1e9f};
    for (int* s = sl[0]; s < sl[1]; ++s) {
        const float* a = (const float*)(*(char**)((char*)scene + 0x30) + (size_t)*s * 256 + 0xb8);
        *lo = {fminf(lo->x, a[0]), fminf(lo->y, a[1]), fminf(lo->z, a[2])};
        *hi = {fmaxf(hi->x, a[3]), fmaxf(hi->y, a[4]), fmaxf(hi->z, a[5])};
    }
}
static V bodyMid(void* scene, int b) { V lo, hi; bodyBox(scene, b, &lo, &hi); return vscl(vadd(lo, hi), 0.5f); }
static void bodyQ(void* scene, int b, float q[4]) { memcpy(q, *(char**)((char*)scene + 0x18) + (size_t)b * 88 + 12, 16); }
// Angle (rad) between two rotations given as quaternions.
static float qangle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2 * acosf(d < 1 ? d : 1);
}
// conj(a) * b: b's rotation relative to a.
static void qrel(const float a[4], const float b[4], float o[4]) {
    float ax = -a[0], ay = -a[1], az = -a[2], aw = a[3];
    o[0] = aw * b[0] + ax * b[3] + ay * b[2] - az * b[1];
    o[1] = aw * b[1] - ax * b[2] + ay * b[3] + az * b[0];
    o[2] = aw * b[2] + ax * b[1] - ay * b[0] + az * b[3];
    o[3] = aw * b[3] - ax * b[0] - ay * b[1] - az * b[2];
}
static V qrot(const float q[4], V v) {  // rotate v by q
    V u = {q[0], q[1], q[2]};
    V t = vscl({u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x}, 2);
    V c = {u.y * t.z - u.z * t.y, u.z * t.x - u.x * t.z, u.x * t.y - u.y * t.x};
    return vadd(vadd(v, vscl(t, q[3])), c);
}
static int (*eRay)(const void*, const V*, const V*, float, void*);
static int rayBody(void* scene, V o, V d, float maxDist, float* at) {
    unsigned char hit[256];
    memset(hit, 0, sizeof hit);
    *(int*)hit = -1;
    if (!eRay(scene, &o, &d, maxDist, hit)) return -1;
    if (at) memcpy(at, hit + 4, 4);
    return shapeBody(scene, *(int*)hit);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: shim_run <shim.so> <assets>\n"); return 2; }
    gAssets = argv[2];
    void* shim = dlopen(argv[1], RTLD_LAZY | RTLD_GLOBAL);
    if (!shim) { fprintf(stderr, "shim_run: dlopen: %s\n", dlerror()); return 2; }
    void* core = dlopen("libTeardownCore.so", RTLD_LAZY | RTLD_NOLOAD);
    if (!core) { fprintf(stderr, "shim_run: engine not loaded\n"); return 2; }
    eNew = (void* (*)(size_t))dlsym(core, "_Znwm");
    typedef int (*ParseFn)(const NdkString*, void*, void*);
    ParseFn parse = (ParseFn)dlsym(core, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    void (*build)(void*, void*) = (void (*)(void*, void*))dlsym(core, "_ZN7Physics5buildER9SceneData");
    void* realStep = dlsym(core, "_ZN7Physics4stepER9SceneDataf");
    void (*step)(void*, void*, float) = (void (*)(void*, void*, float))gotEntry("libTeardownCore.so", "_ZN7Physics4stepER9SceneDataf");
    CHECK((void*)step != realStep, "the shim hooked Physics::step");

    void* scene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    void* phys = calloc(1, 1 << 20);
    NdkString path;
    // SHIM_SCENE=<scene under assets>: that scene with the shim on top, STEPS steps (default
    // 600), every 60 the step time and the bodies awake (a map mod as the phone plays it).
    const char* p = getenv("SHIM_SCENE") ? getenv("SHIM_SCENE") : "bin/test.bin";
    path.size = strlen(p);
    path.cap = ((path.size + 16) & ~(size_t)15) | 1;
    path.data = (char*)eNew(path.cap & ~(size_t)1);
    memcpy(path.data, p, path.size + 1);
    if (getenv("SHIM_SCENE")) {
        if (!parse(&path, stats, scene)) { printf("FAIL: the engine did not parse %s\n", p); return 1; }
        void (*buildHooked)(void*, void*) = (void (*)(void*, void*))gotEntry("libTeardownCore.so", "_ZN7Physics5buildER9SceneData");
        buildHooked(phys, scene);  // as App::loadLevel: the shim sees the level load
        int steps = getenv("STEPS") ? atoi(getenv("STEPS")) : 600;
        double sum = 0, worst = 0;
        char** bv0 = (char**)((char*)scene + 0x18);
        size_t nb0 = (size_t)(bv0[1] - bv0[0]) / 88;
        float* prev = (float*)calloc(nb0 * 3 + 3, sizeof(float));
        float* prevQ = (float*)calloc(nb0 * 4 + 4, sizeof(float));
        float* maxD = (float*)calloc(nb0 + 1, sizeof(float));
        float* maxA = (float*)calloc(nb0 + 1, sizeof(float));
        for (int i = 0; i < steps; ++i) {
            if (i == steps - 60)
                for (size_t k = 0; k < nb0; ++k) memcpy(prev + k * 3, bv0[0] + k * 88, 12), memcpy(prevQ + k * 4, bv0[0] + k * 88 + 12, 16);
            if (i > steps - 60)  // how far each body strays from where it was a second before the end
                for (size_t k = 0; k < nb0; ++k) {
                    const float* p = (const float*)(bv0[0] + k * 88);
                    float dx = p[0] - prev[k * 3], dy = p[1] - prev[k * 3 + 1], dz = p[2] - prev[k * 3 + 2];
                    float d = sqrtf(dx * dx + dy * dy + dz * dz);
                    float dot = fabsf(p[3] * prevQ[k * 4] + p[4] * prevQ[k * 4 + 1] + p[5] * prevQ[k * 4 + 2] + p[6] * prevQ[k * 4 + 3]);
                    float a = 2 * acosf(dot < 1 ? dot : 1) * 57.2958f;
                    if (d > maxD[k]) maxD[k] = d;
                    if (a > maxA[k]) maxA[k] = a;
                }
            // WAKE_BODY="i j ...": those bodies woken at step 30, as a knock would (the
            // engine wakes their joint partners itself).
            if (i == 30 && getenv("WAKE_BODY")) {
                auto wake = (void (*)(void*, int))dlsym(core, "_ZN7Physics8wakeBodyEi");
                const char* s = getenv("WAKE_BODY");
                char* end = nullptr;
                for (long b = strtol(s, &end, 10); end != s; s = end, b = strtol(s, &end, 10)) wake(phys, (int)b);
            }
            timespec t0, t1;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            step(phys, scene, 1.0f / 60);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
            sum += ms;
            worst = ms > worst ? ms : worst;
            if ((i + 1) % 60 == 0) {
                char** bv = (char**)((char*)scene + 0x18);
                size_t nb = (size_t)(bv[1] - bv[0]) / 88;
                int awake = 0;
                for (size_t k = 0; k < nb; ++k) awake += bv[0][k * 88 + 0x34] && bv[0][k * 88 + 0x35];
                printf("shim scene: steps %4d-%4d  %7.2f ms/step  awake %5d of %zu bodies\n", i - 58, i + 1, sum / 60, awake, nb);
                sum = 0;
            }
        }
        printf("shim scene: worst step %.2f ms (desktop x86_64)\n", worst);
        // AWAKE_LIST=1: what is still awake: wheels the shim took over (parked far below),
        // and the rest with how far each moved in the last second.
        if (getenv("AWAKE_LIST")) {
            int far = 0, still = 0, moving = 0;
            for (size_t k = 0; k < nb0; ++k) {
                const char* b = bv0[0] + k * 88;
                if (!b[0x34] || !b[0x35]) continue;
                const float* p = (const float*)b;
                if (p[1] < -10000) { ++far; continue; }
                float dx = p[0] - prev[k * 3], dy = p[1] - prev[k * 3 + 1], dz = p[2] - prev[k * 3 + 2];
                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                d < 0.01f ? ++still : ++moving;
                printf("  awake: body %zu at %.2f %.2f %.2f moved %.3f m in the last second (at most %.3f m, %.1f deg)\n", k, p[0], p[1], p[2], d, maxD[k], maxA[k]);
            }
            printf("shim scene: awake at the end: %d wheels taken over by the shim, %d bodies resting (< 1 cm in 1 s), %d moving\n", far, still, moving);
            // The engine's own view of them: PhysicsBody (0xe0 B) awake counter +0x84,
            // velocity +0x3c, angular velocity +0x48; scene body -> slot vector<int> at +0x18.
            char** pv = (char**)phys;
            int** slots = (int**)((char*)phys + 0x18);
            int hist[7] = {0};
            for (size_t k = 0; k < nb0; ++k) {
                const char* b = bv0[0] + k * 88;
                if (!b[0x34] || !b[0x35] || (size_t)k >= (size_t)(slots[1] - slots[0])) continue;
                int s = slots[0][k];
                if (s < 0) continue;
                const char* pb = pv[0] + (size_t)s * 0xe0;
                int c = *(const int*)(pb + 0x84);
                const float* v = (const float*)(pb + 0x3c);
                const float* w = (const float*)(pb + 0x48);
                float sv = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), sw = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                hist[c >= 60 ? 6 : c >= 55 ? 5 : c >= 40 ? 4 : c >= 20 ? 3 : c >= 2 ? 2 : c > 0 ? 1 : 0]++;
                if (getenv("AWAKE_LIST")[0] == '2') printf("  body %zu counter %d speed %.4f m/s spin %.4f rad/s\n", k, c, sv, sw);
            }
            printf("shim scene: awake counters: 0:%d 1:%d 2-19:%d 20-39:%d 40-54:%d 55-59:%d 60:%d\n", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6]);
        }
        return 0;
    }
    CHECK(parse(&path, stats, scene), "test map parses");
    build(phys, scene);
    for (int i = 0; i < 30; ++i) step(phys, scene, 1.0f / 60);
    // The shim found the cars inside Physics::step: their wheels are off their pins.
    {
        char* const* wv = (char* const*)((char*)scene + 0xc0);
        size_t n = (size_t)(wv[1] - wv[0]) / 0x80, taken = 0;
        for (size_t i = 0; i < n; ++i) taken += *(int*)(wv[0] + i * 0x80 + 0x68) == -1;
        printf("wheel records: %zu, taken over by the shim: %zu\n", n, taken);
        CHECK(n > 0 && taken >= 14, "the shim took over the cars' wheels (pickup, loader, semi cab + trailer)");
    }

    // The game around it: Lua with the game API (the shim adds its functions),
    // projectiles (gives the shim the scene), the camera hook every frame.
    L = ((lua_State * (*)(void)) dlsym(core, "luaL_newstate"))();
    ((void (*)(lua_State*))dlsym(core, "luaL_openlibs"))(L);
    lLoad = (int (*)(lua_State*, const char*))dlsym(core, "luaL_loadstring");
    lPcall = (int (*)(lua_State*, int, int, int))dlsym(core, "lua_pcall");
    lGetfield = (void (*)(lua_State*, int, const char*))dlsym(core, "lua_getfield");
    lTostring = (const char* (*)(lua_State*, int, size_t*))dlsym(core, "lua_tolstring");
    lTonumber = (double (*)(lua_State*, int))dlsym(core, "lua_tonumber");
    lSettop = (void (*)(lua_State*, int))dlsym(core, "lua_settop");
    void* app = calloc(1, 1 << 20);
    ((void (*)(lua_State*, void*))gotEntry("libTeardownCore.so", "_ZN7GameApi4bindEP9lua_StateP3App"))(L, app);
    lua("FpSetEnabled(true)");
    void (*projUpdate)(void*, const void*, float, void*, void*) =
        (void (*)(void*, const void*, float, void*, void*))gotEntry("libTeardownCore.so", "_ZN11Projectiles6updateERK9SceneDatafRNSt6__ndk16vectorI6ImpactNS3_9allocatorIS5_EEEERNS4_I6SplashNS6_ISA_EEEE");
    void (*applyTouch)(void*, float, float, bool, bool, bool, float, float, double) =
        (void (*)(void*, float, float, bool, bool, bool, float, float, double))gotEntry("libTeardownCore.so", "_ZN6Camera10applyTouchEffbbbffd");
    int (*getEvent)(void*, void**) = (int (*)(void*, void**))gotEntry("libTeardownCore.so", "AInputQueue_getEvent");
    void* proj = calloc(1, 1 << 16);
    void* impacts = calloc(1, 64);
    void* splashes = calloc(1, 64);
    float* cam = (float*)calloc(1, 4096);
    bool gas = false, brake = false;
    float fdt = 1.0f / 60;  // frame time; phones vary it frame to frame
    float lookX = 0;        // right-side look drag this frame
    auto frame = [&]() {
        lua("FpSetDriveButton(1500, 270, 300, 84)");  // what hud.lua does while the button shows
        projUpdate(proj, scene, fdt, impacts, splashes);
        // Like App::run on a phone: touch controls, then the gamepad (all zero).
        applyTouch(cam, 0, 0, gas, brake, false, lookX, 0, fdt);
        applyTouch(cam, 0, 0, false, false, false, 0, 0, fdt);
        step(phys, scene, fdt);
    };
    auto tap = [&](float x, float y) {
        void* ev;
        gTouch = {1, 0, x, y};  // DOWN
        getEvent(nullptr, &ev);
        frame();
        gTouch = {1, 1, x, y};  // UP
        getEvent(nullptr, &ev);
        frame();
    };

    // ---- grabbing (native/grab.h) on the engine: a finger held still on a loose object grabs
    // it; it lifts, turns with the view and is thrown by FIRE; a hinged lid opens on its joint;
    // a car shows no hand. ----
    {
        typedef void (*BasisFn)(const void*, V*, V*, V*);
        BasisFn basis = (BasisFn)dlsym(core, "_ZNK6Camera5basisER4Vec3S1_S1_");
        eRay = (int (*)(const void*, const V*, const V*, float, void*))dlsym(core, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit");
        CHECK(basis && eRay, "camera basis and ray cast found");
        float yaw0 = cam[3], pitch0 = cam[4];
        frame();  // the body's one fall step happens here, not in the checks
        auto aimAt = [&](V eye, V target, bool near) {
            cam[0] = eye.x; cam[1] = eye.y; cam[2] = eye.z;
            V want = vunit(vsub(target, eye));
            float by = cam[3], bp = cam[4], best = -2, step = near ? 0.005f : 0.05f;
            for (int pass = 0; pass < 3; ++pass) {
                float cy = by, cp = bp, span = pass || near ? step * 24 : 3.1416f, pspan = pass || near ? step * 24 : 1.55f;
                for (float y = cy - span; y <= cy + span; y += step)
                    for (float p = cp - pspan; p <= cp + pspan; p += step) {
                        cam[3] = y; cam[4] = p;
                        V r, u, f;
                        basis(cam, &r, &u, &f);
                        float d = vdot(f, want);
                        if (d > best) { best = d; by = y; bp = p; }
                    }
                step *= 0.1f;
            }
            cam[3] = by; cam[4] = bp;
        };
        // Stand there looking at it until the body's own height logic (auto-crouch) settles.
        auto settle = [&](V eye, V target) {
            aimAt(eye, target, false);
            for (int i = 0; i < 20; ++i) { aimAt(eye, target, true); frame(); }
        };
        auto grabState = [&]() { return (int)luaNum("(FpGrab())"); };
        auto finger = [&](int action) { void* ev; gTouch = {1, action, 1700, 620}; getEvent(nullptr, &ev); };
        size_t nb = (size_t)(*(char**)((char*)scene + 0x20) - *(char**)((char*)scene + 0x18)) / 88;
        char** jv = (char**)((char*)scene + 0x90);
        size_t nj = (size_t)(jv[1] - jv[0]) / 0xc8;
        auto jointedB = [&](int b) {
            for (size_t j = 0; j < nj; ++j) {
                int sa = *(int*)(jv[0] + j * 0xc8 + 0xc), sb = *(int*)(jv[0] + j * 0xc8 + 0x10);
                int ba = shapeBody(scene, sa), bb = shapeBody(scene, sb);
                if (sa >= 0 && sb >= 0 && ba >= 0 && bb >= 0 && ba != bb && (ba == b || bb == b)) return true;
            }
            return false;
        };
        V pickupAt = bodyPos(scene, 555);
        // A loose 20-150 kg object in the open, seen from 1.6 m away by someone standing on the
        // floor it rests on (eye 1.7 m up, no ceiling within 1 m), with room above it.
        int light = -1;
        V eye = {0, 0, 0}, mid = {0, 0, 0};
        const V sides[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        const V upDir = {0, 1, 0};
        for (size_t b = 0; b < nb && light < 0; ++b) {
            float m = massOf(phys, (int)b);
            if (m < 20 || m > 150 || jointedB((int)b)) continue;
            V lo, hi;
            bodyBox(scene, (int)b, &lo, &hi);
            mid = vscl(vadd(lo, hi), 0.5f);
            if (hi.x - lo.x > 1.2f || hi.y - lo.y > 1.2f || hi.z - lo.z > 1.2f || dist(mid, pickupAt) < 15) continue;
            V top = {mid.x, hi.y + 0.05f, mid.z};
            if (rayBody(scene, top, upDir, 2.0f, nullptr) >= 0) continue;
            for (const V& s : sides) {
                V e = vadd(mid, vscl(s, 1.6f));
                e.y = lo.y + 1.7f;
                if (rayBody(scene, e, upDir, 1.0f, nullptr) < 0 && rayBody(scene, e, vunit(vsub(mid, e)), 3.0f, nullptr) == (int)b) {
                    light = (int)b;
                    eye = e;
                    break;
                }
            }
        }
        CHECK(light >= 0, "a loose light object to grab in test.bin");
        if (light >= 0) {
            float m = massOf(phys, light);
            settle(eye, mid);
            CHECK(grabState() == 1, "the hand shows over the loose %.0f kg body %d", m, light);
            finger(0);  // a finger down on the look side...
            for (int i = 0; i < 12; ++i) frame();
            CHECK(grabState() == 1, "not grabbed after 0.2 s");
            for (int i = 0; i < 18; ++i) frame();  // ...held still 0.5 s
            CHECK(grabState() == 2, "held still for 0.35 s: grabbed");
            V p0 = bodyMid(scene, light);
            V e0 = {cam[0], cam[1], cam[2]};
            for (int i = 1; i <= 30; ++i) { aimAt(e0, vadd(mid, V{0, 0.03f * i, 0}), true); frame(); }  // look up: lift it 0.9 m
            for (int i = 0; i < 45; ++i) frame();
            V p1 = bodyMid(scene, light);
            printf("grab: body %d (%.0f kg) rose %.2f m when the view went 0.90 m up at it\n", light, m, p1.y - p0.y);
            CHECK(p1.y - p0.y > 0.6f, "a light object lifts with the view");
            V e1 = {cam[0], cam[1], cam[2]};
            float a0 = atan2f(p1.x - e1.x, p1.z - e1.z);
            for (int i = 0; i < 30; ++i) { cam[3] += 0.02f; frame(); }  // turn 0.6 rad
            for (int i = 0; i < 45; ++i) frame();
            V p2 = bodyMid(scene, light);
            float a1 = atan2f(p2.x - e1.x, p2.z - e1.z), turned = fabsf(remainderf(a1 - a0, 6.2832f));
            printf("grab: the view turned 0.60 rad, the object went round %.2f rad, held %.2f m above where it lay\n", turned, p2.y - p0.y);
            CHECK(fabsf(turned - 0.6f) < 0.15f, "it follows the view round");
            CHECK(grabState() == 2, "still held");
            lua("FpFire()");  // holding: FIRE throws
            frame();
            char* pb = physBodyOf(phys, light);
            V vel;
            memcpy(&vel, pb + 0x3c, 12);
            float speed = sqrtf(vdot(vel, vel));
            printf("grab: FIRE threw it at %.1f m/s\n", speed);
            CHECK(grabState() != 2 && speed > 6, "FIRE throws what is held");
            finger(1);
            frame();
        }
        // A hinged lid (two dynamic bodies on a hinge joint): grab its front edge and lift.
        int lid = -1, base = -1;
        size_t jl = 0;
        for (size_t j = 0; j < nj && lid < 0; ++j) {
            char* r = jv[0] + j * 0xc8;
            int sa = *(int*)(r + 0xc), sb = *(int*)(r + 0x10);
            if (*(int*)r != 2 || sa < 0 || sb < 0) continue;
            for (int end = 0; end < 2 && lid < 0; ++end) {
                int bl = shapeBody(scene, end ? sb : sa), bo = shapeBody(scene, end ? sa : sb);
                if (bl < 0 || bo < 0 || dist(bodyMid(scene, bl), pickupAt) < 15) continue;
                float ml = massOf(phys, bl);
                if (ml <= 0 || ml > 1000) continue;
                V lo, hi;
                bodyBox(scene, bl, &lo, &hi);
                if (hi.y - lo.y > 0.6f) continue;  // flat: a lid or a flap
                V top = {(lo.x + hi.x) / 2, hi.y + 0.05f, (lo.z + hi.z) / 2};
                if (rayBody(scene, top, upDir, 1.2f, nullptr) >= 0) continue;
                lid = bl;
                base = bo;
                jl = j;
            }
        }
        CHECK(lid >= 0, "a hinged lid in test.bin");
        if (lid >= 0) {
            char* r = jv[0] + jl * 0xc8;
            bool lidIsA = shapeBody(scene, *(int*)(r + 0xc)) == lid;
            float qa[4], qb[4], rel0[4], rel1[4];
            bodyQ(scene, lid, qa);
            bodyQ(scene, base, qb);
            qrel(qb, qa, rel0);
            V pl, po;  // the joint's attach points in the lid's and the base's frames
            memcpy(&pl, r + (lidIsA ? 0x14 : 0x20), 12);
            memcpy(&po, r + (lidIsA ? 0x20 : 0x14), 12);
            V hinge = vadd(bodyPos(scene, lid), qrot(qa, pl));
            V lo, hi;
            bodyBox(scene, lid, &lo, &hi);
            V c = vscl(vadd(lo, hi), 0.5f);
            V away = vunit(V{c.x - hinge.x, 0, c.z - hinge.z});
            float half = fabsf(away.x) * (hi.x - lo.x) / 2 + fabsf(away.z) * (hi.z - lo.z) / 2;
            // Stand in front of it, eye a little above the lid; aim at the furthest point of its
            // top the eye really sees (the box is axis-aligned, the lid may not be).
            V e = vadd(c, vscl(away, half + 1.0f));
            e.y = hi.y + 0.7f;
            V edge = c;
            for (float k = 0.9f; k > 0.05f; k -= 0.1f) {
                V t = {c.x + away.x * half * k, hi.y - 0.03f, c.z + away.z * half * k};
                if (rayBody(scene, e, vunit(vsub(t, e)), 4.0f, nullptr) == lid) { edge = t; break; }
            }
            settle(e, edge);
            V e0 = {cam[0], cam[1], cam[2]};
            int seen = rayBody(scene, e0, vunit(vsub(edge, e0)), 3.0f, nullptr);
            CHECK(seen == lid && grabState() == 1, "the hand shows over the lid (body %d, the ray meets %d)", lid, seen);
            finger(0);
            for (int i = 0; i < 30; ++i) frame();
            CHECK(grabState() == 2, "the lid is grabbed");
            for (int i = 1; i <= 40; ++i) { aimAt(e0, vadd(edge, V{0, 0.02f * i, 0}), true); frame(); }  // look up 0.8 m
            for (int i = 0; i < 60; ++i) frame();
            bodyQ(scene, lid, qa);
            bodyQ(scene, base, qb);
            qrel(qb, qa, rel1);
            V wl = vadd(bodyPos(scene, lid), qrot(qa, pl)), wo = vadd(bodyPos(scene, base), qrot(qb, po));
            float opened = qangle(rel0, rel1), gap = dist(wl, wo);
            printf("grab: lid %d on base %d opened %.0f deg on its hinge, joint gap %.3f m (%.0f kg lid, %.0f kg base)\n", lid, base,
                   opened * 57.3f, gap, massOf(phys, lid), massOf(phys, base));
            CHECK(opened > 0.35f, "pulling the lid's edge up opens it on its hinge");
            CHECK(gap < 0.1f, "the hinge holds (the joint, not the grab, decides the motion)");
            finger(1);
            frame();
            CHECK(grabState() != 2, "lifting the finger lets go");
        }
        // No hand on a car.
        {
            V c = bodyMid(scene, 555);
            V e = {c.x + 2.5f, c.y + 0.4f, c.z};
            settle(e, c);
            V e0 = {cam[0], cam[1], cam[2]};
            CHECK(rayBody(scene, e0, vunit(vsub(c, e0)), 3.0f, nullptr) == 555 && grabState() == 0, "no hand on the pickup");
        }
        cam[3] = yaw0;
        cam[4] = pitch0;
    }

    // Stand beside the pickup (body 555), 1 m from its side.
    V car0 = bodyPos(scene, 555);
    cam[0] = car0.x + 2.1f; cam[1] = car0.y + 1.0f; cam[2] = car0.z;
    for (int i = 0; i < 30; ++i) frame();
    float kmh;
    const char* st = vehicleState(&kmh);
    printf("beside the pickup: FpVehicle() = %s\n", st);
    CHECK(!strcmp(st, "near"), "the HUD shows DRIVE beside the pickup");
    CHECK(luaNum("(FpAccount == nil and FpModLibrary == nil and FpModDownload == nil) and 1 or 0") == 1, "no account gate and no online mod library");

    tap(1600, 300);
    st = vehicleState(&kmh);
    printf("after tapping DRIVE: %s\n", st);
    CHECK(!strcmp(st, "driving"), "tapping DRIVE gets in");

    // Parked nose-in at a fence: BRAKE reverses it out, then GAS drives off.
    brake = true;
    for (int i = 0; i < 150; ++i) frame();
    brake = false;
    V carR = bodyPos(scene, 555);
    st = vehicleState(&kmh);
    printf("after 2.5 s of BRAKE: %s, %.0f km/h, moved %.1f m\n", st, kmh, dist(car0, carR));
    CHECK(dist(car0, carR) > 4, "BRAKE reverses the car");
    for (int i = 0; i < 90; ++i) frame();
    car0 = bodyPos(scene, 555);
    gas = true;
    for (int i = 0; i < 180; ++i) frame();
    gas = false;
    V car1 = bodyPos(scene, 555);
    V eye = {cam[0], cam[1], cam[2]};
    st = vehicleState(&kmh);
    printf("after 3 s of GAS: %s, %.0f km/h, moved %.1f m, camera %.1f m from the car, %.1f m above it\n", st, kmh, dist(car0, car1), dist(eye, car1), eye.y - car1.y);
    CHECK(kmh > 20 && dist(car0, car1) > 8, "GAS drives the car");
    CHECK(dist(eye, car1) > 3 && dist(eye, car1) < 16 && eye.y > car1.y + 0.5f, "third-person camera behind and above the car");

    // Uneven frame times, as on a phone (1/60 s and 1/30 s in turn) at speed:
    // the camera keeps its distance to the car (v25 placed it before the
    // physics step, a step behind: the car jumped back and forth on screen).
    gas = true;
    float worstJump = 0, lastD = -1;
    for (int i = 0; i < 90; ++i) {
        fdt = (i & 1) ? 1.0f / 30 : 1.0f / 60;
        frame();
        V e = {cam[0], cam[1], cam[2]}, cp = bodyPos(scene, 555);
        float d = dist(e, cp);
        if (i > 30 && lastD >= 0) worstJump = fmaxf(worstJump, fabsf(d - lastD));
        lastD = d;
    }
    fdt = 1.0f / 60;
    gas = false;
    printf("uneven frames at %.0f km/h: camera-to-car distance changes by at most %.3f m a frame\n", luaNum("select(2, FpVehicle())"), worstJump);
    CHECK(worstJump < 0.05f, "camera steady behind the car with uneven frame times (%.3f m)", worstJump);

    // Looking around from the car: a right-side drag turns the camera (v26 dropped it).
    {
        float yaw0 = cam[3];
        lookX = 40;
        for (int i = 0; i < 10; ++i) frame();
        lookX = 0;
        float turned = fabsf(cam[3] - yaw0);
        printf("look drag while driving: camera yaw turned %.2f rad\n", turned);
        CHECK(turned > 0.3f, "dragging on the right looks around from the car");
    }

    for (int i = 0; i < 120; ++i) frame();  // coast / stop
    tap(1600, 300);
    st = vehicleState(&kmh);
    V car2 = bodyPos(scene, 555);
    V feet = {cam[0], cam[1], cam[2]};
    printf("after tapping EXIT: %s, player %.1f m from the car\n", st, dist(feet, car2));
    CHECK(strcmp(st, "driving") != 0 && dist(feet, car2) < 5, "EXIT puts the player beside the car");
    // Left alone it stays where it was left (v24: parked cars crept away).
    for (int i = 0; i < 600; ++i) frame();
    V car3 = bodyPos(scene, 555);
    printf("10 s after EXIT the car moved %.3f m\n", dist(car2, car3));
    CHECK(dist(car2, car3) < 0.1f, "the car stays where it was left");

    // The spawn menu's list and request, through the shipped shim (the spawn
    // itself is checked against the engine in harness; the renderer call needs the game).
    {
        double names = luaNum("#(FpSpawnList())"), room = luaNum("select(2, FpSpawnList())");
        lua("gS1, gS2, gS3 = unpack((FpSpawnList()))");
        printf("spawn menu: %.0f cars (%s), %.0f more fit\n", names, "Pickup / Front loader / Semi truck", room);
        CHECK(names == 3 && room == 12, "the spawn menu offers the level's 3 drivable cars, 12 more fit");
        CHECK(luaNum("(gS1 == 'Front loader' and gS2 == 'Pickup' and gS3 == 'Semi truck') and 1 or 0") == 1, "car names");
        double ok = luaNum("FpSpawnCar(2) and 1 or 0");
        lua("gMsg = select(3, FpSpawnList())");
        lGetfield(L, -10002, "gMsg");
        printf("FpSpawnCar(2) beside the parked pickup: %s (%s)\n", ok ? "queued" : "refused", lTostring(L, -1, nullptr));
        lSettop(L, 0);
        CHECK(ok == 0, "no spawn into the car in front of you");
        int turns = 0;
        for (; turns < 16 && ok == 0; ++turns) {  // turn around until there is room
            lookX = 40;
            for (int i = 0; i < 3; ++i) frame();
            lookX = 0;
            ok = luaNum("FpSpawnCar(2) and 1 or 0");
        }
        printf("after turning %d times: %s\n", turns, ok ? "queued" : "still refused");
        CHECK(ok == 1, "a spawn request with room in front is accepted");
    }

    // Getting out of a car lying on its left side: the player lands on solid
    // ground beside or on it, never inside the ground (v28 put them on the car's
    // own left, here under the street, and they fell into the void).
    {
        for (int i = 0; i < 10; ++i) frame();
        tap(1600, 300);
        CHECK(!strcmp(vehicleState(&kmh), "driving"), "in the pickup to flip it");
        char* cb = car::body(scene, 555);
        char* pb = car::physBody(phys, 555);
        car::V3 p = car::v3(-32.0f, 2.6f, -64.0f);  // the open square (ground 1.6), on its side
        car::Q yawQ = car::qaxis(car::v3(0, 1, 0), 0.4f), roll = car::qaxis(car::v3(0, 0, 1), 1.5708f);  // right side up, left side down
        car::Q q = car::qnorm(car::qmul(yawQ, roll));

        memcpy(cb, &p, 12); memcpy(cb + 0xc, &q, 16);
        memcpy(pb + car::kPbPos, &p, 12); memcpy(pb + car::kPbQ, &q, 16);
        memset(pb + car::kPbVel, 0, 24);
        for (int i = 0; i < 120; ++i) frame();  // settles on its side
        car::Q now = car::rdq(car::body(scene, 555) + 0xc);
        float sideUp = car::rot(now, car::v3(1, 0, 0)).y;
        tap(1600, 300);
        V feet0 = {cam[0], cam[1], cam[2]};
        for (int i = 0; i < 120; ++i) frame();  // 2 s on foot
        V feet1 = {cam[0], cam[1], cam[2]};
        V cc = bodyPos(scene, 555);
        float side = (feet1.x - cc.x) * cosf(0.4f) - (feet1.z - cc.z) * sinf(0.4f);  // + toward the car's right (now up)
        printf("exit from a car on its left side (right side up %.2f): eye %.2f -> %.2f after 2 s (ground 1.6), %.1f m to the side, %s\n", sideUp, feet0.y, feet1.y, side, vehicleState(&kmh));
        CHECK(sideUp > 0.8f, "the car lies on its left side");
        CHECK(strcmp(vehicleState(&kmh), "driving") != 0, "got out");
        CHECK(fabsf(feet1.y - feet0.y) < 0.3f && feet1.y > 1.6f + 1.4f && feet1.y < 1.6f + 2.2f, "the player stands on the street beside it, no fall");
        CHECK(!strcmp(vehicleState(&kmh), "near"), "next to the car");
        // Back on its wheels for what follows.
        car::Q flat = car::qaxis(car::v3(0, 1, 0), 0.4f);
        car::V3 p2 = car::rd3(car::body(scene, 555));
        p2.y += 1.0f;
        memcpy(car::body(scene, 555), &p2, 12); memcpy(car::body(scene, 555) + 0xc, &flat, 16);
        memcpy(pb + car::kPbPos, &p2, 12); memcpy(pb + car::kPbQ, &flat, 16);
        memset(pb + car::kPbVel, 0, 24);
        for (int i = 0; i < 120; ++i) frame();
        cam[0] = p2.x + 2.5f; cam[1] = p2.y + 1.0f; cam[2] = p2.z;
        for (int i = 0; i < 30; ++i) frame();
    }

    // A hard crash, end to end: back in, rolling at 72 km/h across the square,
    // then stopped dead within a step as by a solid wall (real wall hits are
    // measured in the car.h engine test). Driver hurt, car damaged, hood on
    // fire; 5 s later it explodes and the car is wrecked.
    for (int i = 0; i < 10; ++i) frame();
    tap(1600, 300);
    CHECK(!strcmp(vehicleState(&kmh), "driving"), "back in the pickup");
    float hp0 = (float)luaNum("FpGetHealth()");
    {
        char* cb = car::body(scene, 555);
        char* pb = car::physBody(phys, 555);
        float yaw = 270.0f / 57.2958f;
        car::V3 fwd = car::v3(-sinf(yaw), 0, -cosf(yaw));
        car::V3 at = car::v3(-32.0f, 2.25f, -64.0f);
        car::Q q = car::qaxis(car::v3(0, 1, 0), yaw);
        car::V3 vel = car::scl(fwd, 20.0f);
        memcpy(cb, &at, 12); memcpy(cb + 0xc, &q, 16);
        memcpy(pb + car::kPbPos, &at, 12); memcpy(pb + car::kPbQ, &q, 16);
        memset(pb + car::kPbVel, 0, 24);
        memcpy(pb + car::kPbVel, &vel, 12);
        for (int i = 0; i < 20; ++i) frame();  // rolling (the start itself is no crash)
        memset(pb + car::kPbVel, 0, 24);       // the wall
    }
    for (int i = 0; i < 30; ++i) frame();
    float hp1 = (float)luaNum("FpGetHealth()"), carHp = (float)luaNum("select(3, FpVehicle())");
    bool fire = luaNum("select(4, FpVehicle()) and 1 or 0") > 0.5;
    printf("crash at 72 km/h (stopped dead): player health %.0f -> %.0f, car health %.0f, hood on fire %d\n", hp0, hp1, carHp, fire);
    CHECK(hp1 < hp0 - 10, "the crash hurts the driver");
    CHECK(carHp < 70, "the crash damages the car");
    CHECK(fire, "a hit this hard sets the hood on fire");
    for (int i = 0; i < 330; ++i) frame();  // 5.5 s
    carHp = (float)luaNum("select(3, FpVehicle())");
    fire = luaNum("select(4, FpVehicle()) and 1 or 0") > 0.5;
    printf("5.5 s later: car health %.0f, on fire %d\n", carHp, fire);
    CHECK(carHp == 0 && !fire, "it exploded: wrecked, fire out");
    // Wrecked: GAS does nothing.
    V w0 = bodyPos(scene, 555);
    gas = true;
    for (int i = 0; i < 120; ++i) frame();
    gas = false;
    V w1 = bodyPos(scene, 555);
    printf("GAS in the wreck: moved %.2f m\n", dist(w0, w1));
    CHECK(dist(w0, w1) < 1.0f, "a wrecked car cannot be driven");
    if (failures) { printf("%d shim check(s) failed\n", failures); return 1; }
    printf("shim run checks passed\n");
    return 0;
}
