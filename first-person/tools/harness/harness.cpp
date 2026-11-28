// Runs the real x86_64 engine library on the desktop, on its own scene data:
// loads the test map with SceneFile::parse, builds Physics, steps it, and
// drives the cars through native/car.h exactly as the game shim does. Checks
// what can only be checked against the engine: that cars stand on their
// wheels, drive, steer, climb, stop or break at walls, and that the layouts
// car.h assumes match the engine.
//
// Build (see Makefile `engine-test`): gen_bionic.py makes the stand-in Android
// libraries; run with LD_LIBRARY_PATH=<their dir>.
//   harness <engine.so> <assets dir>
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// libc++ (std::__ndk1) layouts on x86_64.
typedef struct { size_t cap; size_t size; char* data; } NdkString;  // long mode: cap | 1
typedef struct { uint8_t* b; uint8_t* e; uint8_t* cap; } NdkBytes;

static const char* gAssets;
static void* (*eNew)(size_t);
static int gReads;

// Interposes the engine's own PlatformFile::readAsset (exported, called through
// the PLT): assets come from a directory instead of the APK.
extern "C" __attribute__((visibility("default"))) int _ZN12PlatformFile9readAssetERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE(
    const NdkString* path, NdkBytes* out) {
    const char* p = (path->cap & 1) ? path->data : (const char*)path + 1;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", gAssets, p);
    FILE* f = fopen(full, "rb");
    if (!f) { fprintf(stderr, "harness: no asset %s\n", full); return 0; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = (uint8_t*)eNew((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 0; }
    fclose(f);
    out->b = buf; out->e = buf + n; out->cap = buf + n;
    ++gReads;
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

typedef int (*ParseFn)(const NdkString*, void* stats, void* scene);
typedef void (*BuildFn)(void* phys, void* scene);
typedef void (*StepFn)(void* phys, void* scene, float dt);
typedef void (*PhysFn)(void* phys);

#define ENGINE_HARNESS 1
#include "harness_body.h"
