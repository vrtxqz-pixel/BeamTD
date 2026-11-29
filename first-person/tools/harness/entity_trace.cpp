// Shows how the real x86_64 engine reads a scene, entity by entity: loads the scene
// with SceneFile::parse and interposes readEntity (exported, called through the PLT).
//   ranges:  every entity's byte range in the decompressed scene (TSV)
//   layout:  for entities of the given types, the engine's own reader is single-stepped
//            (CPU trap flag) and every move of its read cursor (SceneReader+8) is printed
//            as payload offset:size; child entities are not stepped. This is how the
//            layouts in tdmod_scene.LAYOUTS were decoded (docs/SCENE-ENTITIES.md).
//   entity_trace <engine.so> <assets dir> <scene under assets> ranges
//   entity_trace <engine.so> <assets dir> <scene under assets> layout <types, e.g. 7,8> [max per type]
// Build and run like tools/harness/harness.cpp (Makefile `entity-trace`).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

typedef struct { size_t cap; size_t size; char* data; } NdkString;
typedef struct { uint8_t* b; uint8_t* e; uint8_t* cap; } NdkBytes;
struct EntityCtx { unsigned char b[0x60]; };  // passed by value on the stack (SceneFile::parse copies 0x60 bytes)

static const char* gAssets;
static void* (*eNew)(size_t);
static int (*origRead)(void*, EntityCtx, int, int);
static const uint8_t* gBase;  // SceneReader+0: start of the decompressed scene
static bool gLayout;
static int gWant[32], gDone[32], gMax = 1 << 30;

struct Range { long start, end; int parent, depth, type; uint32_t id; };
static Range* gRanges;
static int gN, gCap, gStack[128], gSp;

// layout mode state
static volatile int gTracing;
static void* gRd;
static const uint8_t* gLastCur;
static long gReads[1 << 16][2];
static int gNReads, gChildAt;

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

static inline void setTF() { __asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq" ::: "cc", "memory"); }
static inline void clearTF() { __asm__ volatile("pushfq\n\tandq $~0x100, (%%rsp)\n\tpopfq" ::: "cc", "memory"); }

static void onTrap(int, siginfo_t*, void*) {
    if (!gTracing) return;
    const uint8_t* cur = *(const uint8_t* volatile*)((char*)gRd + 8);
    if (cur != gLastCur && gNReads < (1 << 16)) {
        gReads[gNReads][0] = gLastCur - gBase;
        gReads[gNReads++][1] = cur - gLastCur;
        gLastCur = cur;
    }
}

// Payload start: after u8 type, u32 id, u8 tag count, tag key/value strings, name.
static long payloadStart(long at) {
    const uint8_t* p = gBase + at + 5;
    int tags = *p++;
    for (int i = 0; i < 2 * tags + 1; ++i) p += strlen((const char*)p) + 1;
    return p - gBase;
}

static void printLayout(int type, uint32_t id, long start) {
    long ps = payloadStart(start);
    // Reads before the first child, minus the trailing child count (and sentinel if childless).
    int n = gChildAt >= 0 ? gChildAt - 1 : gNReads - 2;
    long len = n > 0 ? gReads[n - 1][0] + gReads[n - 1][1] - ps : 0;
    printf("T%d id=%u payload=%ld:", type, id, len);
    for (int i = 0; i < n; ++i) {
        long off = gReads[i][0] - ps, sz = gReads[i][1];
        if (off < 0) continue;
        int j = i;
        while (sz == 1 && j + 1 < n && gReads[j + 1][1] == 1 && gReads[j + 1][0] == gReads[j][0] + 1) ++j;
        if (j > i) { printf(" %ld:s%d", off, j - i + 1); i = j; continue; }  // a string or byte run
        printf(" %ld:%ld", off, sz);
    }
    printf("\n");
}

extern "C" __attribute__((visibility("default"))) int _Z10readEntityR11SceneReader9EntityCtxii(void* rd, EntityCtx ctx, int a, int depth) {
    const uint8_t* cur = *(const uint8_t**)((char*)rd + 8);
    if (!gBase) gBase = *(const uint8_t**)rd;
    int type = cur[0];
    uint32_t id;
    memcpy(&id, cur + 1, 4);
    if (!gLayout) {
        if (gN == gCap) { gCap = gCap ? gCap * 2 : 4096; gRanges = (Range*)realloc(gRanges, sizeof(Range) * gCap); }
        int me = gN++;
        gRanges[me] = Range{cur - gBase, 0, gSp ? gStack[gSp - 1] : -1, depth, type, id};
        gStack[gSp++] = me;
        int r = origRead(rd, ctx, a, depth);
        --gSp;
        gRanges[me].end = *(const uint8_t**)((char*)rd + 8) - gBase;
        return r;
    }
    if (gTracing) {  // inside a traced entity: its children run untraced
        static int nest;
        clearTF();
        if (nest++ == 0 && gChildAt < 0) gChildAt = gNReads;
        int r = origRead(rd, ctx, a, depth);
        if (--nest == 0) {
            gLastCur = *(const uint8_t**)((char*)rd + 8);
            setTF();
        }
        return r;
    }
    if (type < 32 && gWant[type] && gDone[type] < gMax) {
        ++gDone[type];
        gRd = rd;
        gLastCur = cur;
        gNReads = 0;
        gChildAt = -1;
        gTracing = 1;
        setTF();
        int r = origRead(rd, ctx, a, depth);
        clearTF();
        gTracing = 0;
        printLayout(type, id, cur - gBase);
        return r;
    }
    return origRead(rd, ctx, a, depth);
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

int main(int argc, char** argv) {
    if (argc < 5 || (strcmp(argv[4], "ranges") && (strcmp(argv[4], "layout") || argc < 6))) {
        fprintf(stderr, "usage: entity_trace <engine.so> <assets> <scene> ranges | layout <types> [max per type]\n");
        return 2;
    }
    gAssets = argv[2];
    gLayout = !strcmp(argv[4], "layout");
    if (gLayout) {
        for (char* t = strtok(argv[5], ","); t; t = strtok(NULL, ",")) { int v = atoi(t); if (v > 0 && v < 32) gWant[v] = 1; }
        if (argc > 6) gMax = atoi(argv[6]);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = onTrap;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGTRAP, &sa, NULL);
    }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    eNew = (void* (*)(size_t))dlsym(h, "_Znwm");
    origRead = (int (*)(void*, EntityCtx, int, int))dlsym(h, "_Z10readEntityR11SceneReader9EntityCtxii");
    auto parse = (int (*)(const NdkString*, void*, void*))dlsym(h, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    if (!eNew || !origRead || !parse) { fprintf(stderr, "entity_trace: engine symbols missing\n"); return 2; }
    void* scene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    NdkString path = ndkString(argv[3]);
    int ok = parse(&path, stats, scene);
    if (!gLayout) {
        printf("idx\tparent\tdepth\ttype\tid\tstart\tend\n");
        for (int i = 0; i < gN; ++i)
            printf("%d\t%d\t%d\t%d\t%u\t%ld\t%ld\n", i, gRanges[i].parent, gRanges[i].depth, gRanges[i].type, gRanges[i].id, gRanges[i].start, gRanges[i].end);
    }
    fprintf(stderr, "entity_trace: the engine %s %s\n", ok ? "parsed" : "did NOT parse", argv[3]);
    return ok ? 0 : 1;
}
