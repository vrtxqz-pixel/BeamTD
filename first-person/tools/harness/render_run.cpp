// Runs the engine's own renderer on the desktop: the real x86_64 engine (optionally with the
// shipped shim on top) draws into a Mesa llvmpipe GLES 3 context. GL/EGL calls go to Mesa through
// trampolines (gen_glfwd.py); the engine's window, command line and assets are interposed here.
// Saves frames as PPM and prints the engine's own GPU profiler zones (-gputimes).
//   render_run <engine-or-shim.so> <assets> <out-dir> <frames> <W> <H> <level> "<engine flags>"
//   (LD_LIBRARY_PATH: the gen_bionic stand-ins, and build/lib/x86_64 for the shim's engine copy)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "glfwd_names.h"

extern "C" void* gGlFwd[];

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
    uint8_t* buf = (uint8_t*)eNew((size_t)(n > 0 ? n : 1));
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 0; }
    fclose(f);
    out->b = buf; out->e = buf + n; out->cap = buf + n;
    return 1;
}

// ---- EGL via Mesa (function pointers from the forward table) ----
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLSurface;
typedef void* EGLContext;
static void* fwd(const char* name) {
    for (int i = 0; i < kGlFwdCount; ++i) if (!strcmp(kGlFwdNames[i], name)) return gGlFwd[i];
    return nullptr;
}
static EGLDisplay gDpy;
static EGLSurface gSurf;
static int gW = 1200, gH = 540;

// ---- the engine's window and platform ----
static int gFrame, gFrames = 120;
static bool gModEnd;  // RH_MOD_SCRIPT's "end": the run stops before gFrames
static const char* gOut = ".";
static const char* gCmdLine = "";
static int gShots[8], gNShots;
static double gFrameMs[4096];
static double gLastSwap;
static double nowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static unsigned (*gEngineSwap)(void*, void*);  // the engine's eglSwapBuffers GOT slot (the shim's hook when loaded)

static NdkString ndkStr(const char* text) {
    NdkString s;
    size_t len = strlen(text);
    s.cap = ((len + 16) & ~(size_t)15) | 1;
    s.size = len;
    s.data = (char*)eNew(s.cap & ~(size_t)1);
    memcpy(s.data, text, len + 1);
    return s;
}
// PlatformFile::writablePath: the run's out-dir. App::init looks there for its start-up guard
// (RH_GUARD=1 plants one, 2 also the shim's retry marker) and the engine saves options there.
extern "C" __attribute__((visibility("default"))) NdkString
_ZN12PlatformFile12writablePathERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE(const NdkString* name) {
    const char* p = (name->cap & 1) ? name->data : (const char*)name + 1;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", gOut, p);
    return ndkStr(full);
}

// RH_TRACE_SET=1: every options.* Registry::setInt the engine makes, with the function making it.
extern "C" __attribute__((visibility("default"))) void
_ZN8Registry6setIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEi(void* reg, const NdkString* key, int v) {
    static void (*real)(void*, const NdkString*, int) = (void (*)(void*, const NdkString*, int))dlsym(RTLD_NEXT,
        "_ZN8Registry6setIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEi");
    const char* k = (key->cap & 1) ? key->data : (const char*)key + 1;
    if (getenv("RH_TRACE_SET") && !strncmp(k, "options.", 8)) {
        Dl_info di = {};
        dladdr(__builtin_return_address(0), &di);
        printf("render_run: setInt %s = %d from %s\n", k, v, di.dli_sname ? di.dli_sname : "?");
    }
    real(reg, key, v);
}

// Geometry submitted per frame (glDraw* wrapped in the forward table), over the second half.
static double gDraws, gTris;
static bool counting() { return gFrame >= gFrames / 2; }
static double tris(unsigned mode, double n) { return mode == 4 ? floor(n / 3) : (mode == 5 || mode == 6) ? fmax(0, n - 2) : 0; }
static void (*rDrawArrays)(unsigned, int, int);
static void (*rDrawElements)(unsigned, int, unsigned, const void*);
static void (*rDrawArraysInstanced)(unsigned, int, int, int);
static void (*rDrawElementsInstanced)(unsigned, int, unsigned, const void*, int);
static void (*rDrawRangeElements)(unsigned, unsigned, unsigned, int, unsigned, const void*);
static void traceDraw(const char* what, int n);
static void cDrawArrays(unsigned m, int f, int n) { traceDraw("drawarrays", n); if (counting()) { ++gDraws; gTris += tris(m, n); } rDrawArrays(m, f, n); }
static void cDrawElements(unsigned m, int n, unsigned t, const void* i) { traceDraw("drawelements", n); if (counting()) { ++gDraws; gTris += tris(m, n); } rDrawElements(m, n, t, i); }
static void cDrawArraysInstanced(unsigned m, int f, int n, int k) { if (counting()) { ++gDraws; gTris += tris(m, n) * k; } rDrawArraysInstanced(m, f, n, k); }
static void cDrawElementsInstanced(unsigned m, int n, unsigned t, const void* i, int k) { if (counting()) { ++gDraws; gTris += tris(m, n) * k; } rDrawElementsInstanced(m, n, t, i, k); }
static void cDrawRangeElements(unsigned m, unsigned s, unsigned e, int n, unsigned t, const void* i) { if (counting()) { ++gDraws; gTris += tris(m, n); } rDrawRangeElements(m, s, e, n, t, i); }

// RH_GLTRACE=<frame>: that frame's framebuffer binds (with the colour target's size), viewports,
// programs, draws and blits, in order; RH_SHADER_DUMP=<dir>: each program's shader sources.
static int gTraceFrame = -1;
static bool tracing() { return gFrame == gTraceFrame; }
struct TexInfo { int w, h; unsigned fmt; };
static std::map<unsigned, TexInfo> gTex;        // texture -> level-0 size and internal format
static std::map<unsigned, unsigned> gFbColor;   // framebuffer -> colour attachment 0 texture
static std::map<unsigned, std::vector<unsigned>> gProgShaders;
static std::map<unsigned, std::string> gShaderSrc;
static std::set<unsigned> gDumped;
static unsigned gBoundTex2D[32], gActiveUnit, gCurProg;
static void (*rBindFramebuffer)(unsigned, unsigned);
static void (*rViewport)(int, int, int, int);
static void (*rUseProgram)(unsigned);
static void (*rBlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned);
static void (*rShaderSource)(unsigned, int, const char* const*, const int*);
static void (*rAttachShader)(unsigned, unsigned);
static void (*rTexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
static void (*rFramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int);
static void (*rBindTexture)(unsigned, unsigned);
static void (*rActiveTexture)(unsigned);
static unsigned gPassFb;   // RH_PASS_DUMP: the framebuffer the traced frame's last draws went to
static int gPassDraws, gPassSeq;
static void passDump(unsigned fb);
static void tBindFramebuffer(unsigned target, unsigned fb) {
    if (tracing()) {
        auto c = gFbColor.find(fb);
        TexInfo t = c != gFbColor.end() && gTex.count(c->second) ? gTex[c->second] : TexInfo{0, 0, 0};
        printf("gltrace bindfb 0x%x %u  colour tex %u %dx%d fmt 0x%x\n", target, fb, c != gFbColor.end() ? c->second : 0, t.w, t.h, t.fmt);
        if (target != 0x8CA8 /*READ*/ && fb != gPassFb) {
            if (gPassDraws) passDump(gPassFb);
            gPassFb = fb;
            gPassDraws = 0;
        }
    }
    rBindFramebuffer(target, fb);
}
// RH_PASS_DUMP=<dir> with RH_GLTRACE: each framebuffer's colour target (attachment 0) in the traced frame
// when its draws are done (another framebuffer bound), as a tone-mapped PPM: pass<seq>_fb<fb>_prog<p>.ppm
static void passDump(unsigned fb) {
    const char* dir = getenv("RH_PASS_DUMP");
    if (!dir) return;
    int w = gW, h = gH;
    auto c = gFbColor.find(fb);
    if (fb && c != gFbColor.end() && gTex.count(c->second)) w = gTex[c->second].w, h = gTex[c->second].h;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return;
    typedef void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void*);
    typedef void (*GetInt)(unsigned, int*);
    ReadPixels rp = (ReadPixels)fwd("glReadPixels");
    GetInt gi = (GetInt)fwd("glGetIntegerv");
    int oldRead = 0;
    gi(0x8CAA /*READ_FRAMEBUFFER_BINDING*/, &oldRead);
    rBindFramebuffer(0x8CA8, fb);
    typedef void (*ReadBuffer)(unsigned);
    ReadBuffer rb = (ReadBuffer)fwd("glReadBuffer");
    // RH_PASS_ATTACH=<n>: n colour attachments of each framebuffer (the G-buffer has five)
    int nAttach = fb && getenv("RH_PASS_ATTACH") ? atoi(getenv("RH_PASS_ATTACH")) : 1;
    float* px = (float*)malloc((size_t)w * h * 16);
    for (int at = 0; at < nAttach && at < 8; ++at) {
    if (fb) rb(0x8CE0 + at);
    if (at) {  // the G-buffer's other targets are 8-bit: read as bytes (GLES refuses FLOAT for them)
        unsigned char* b8 = (unsigned char*)malloc((size_t)w * h * 4);
        rp(0, 0, w, h, 0x1908 /*RGBA*/, 0x1401 /*UNSIGNED_BYTE*/, b8);
        for (size_t i = 0; i < (size_t)w * h * 4; ++i) px[i] = b8[i] / 255.0f;
        free(b8);
    } else {
        rp(0, 0, w, h, 0x1908 /*RGBA*/, 0x1406 /*FLOAT*/, px);
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/pass%03d_fb%u_prog%u%s%d.ppm", dir, gPassSeq, fb, gCurProg, at ? "_at" : "", at);
    if (!at) snprintf(path, sizeof path, "%s/pass%03d_fb%u_prog%u.ppm", dir, gPassSeq, fb, gCurProg);
    if (FILE* f = fopen(path, "wb")) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; --y)
            for (int x = 0; x < w; ++x) {
                const float* p = px + ((size_t)y * w + x) * 4;
                for (int k = 0; k < 3; ++k) {
                    float v = p[k] > 0 ? p[k] : 0;
                    if (at) v = v > 1 ? 1 : v;  // G-buffer data (normal, material, motion): as stored
                    else v = powf(v / (1.0f + v), 1.0f / 2.2f);
                    fputc((int)(v * 255.0f + 0.5f), f);
                }
            }
        fclose(f);
        printf("gltrace passdump %s %dx%d\n", path, w, h);
    }
    }
    if (fb) rb(0x8CE0);
    ++gPassSeq;
    rBindFramebuffer(0x8CA8, (unsigned)oldRead);
    free(px);
}
static void tViewport(int x, int y, int w, int h) { if (tracing()) printf("gltrace viewport %d %d %d %d\n", x, y, w, h); rViewport(x, y, w, h); }
static void tUseProgram(unsigned p) {
    gCurProg = p;
    if (tracing()) {
        printf("gltrace program %u\n", p);
        const char* dir = getenv("RH_SHADER_DUMP");
        if (dir && p && !gDumped.count(p)) {
            gDumped.insert(p);
            char path[1024];
            snprintf(path, sizeof path, "%s/program_%u.glsl", dir, p);
            if (FILE* f = fopen(path, "w")) {
                for (unsigned s : gProgShaders[p]) fprintf(f, "// ---- shader %u ----\n%s\n", s, gShaderSrc[s].c_str());
                fclose(f);
            }
        }
    }
    rUseProgram(p);
}
static void tBlitFramebuffer(int a, int b, int c, int d, int e, int f, int g, int h, unsigned mask, unsigned filter) {
    if (tracing()) printf("gltrace blit %d %d %d %d -> %d %d %d %d mask 0x%x filter 0x%x\n", a, b, c, d, e, f, g, h, mask, filter);
    rBlitFramebuffer(a, b, c, d, e, f, g, h, mask, filter);
}
// RH_SHADER_PATCH=<file>: pairs of lines (find, then replace; "\n" in either is a newline) applied to every
// shader the engine compiles, to look inside a pass (a value written out instead of its light).
static std::vector<std::pair<std::string, std::string>> gShaderPatch;
static void shaderPatchLoad() {
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    const char* p = getenv("RH_SHADER_PATCH");
    FILE* f = p ? fopen(p, "r") : nullptr;
    if (!f) return;
    char a[4096], b[4096];
    auto unesc = [](const char* s) {
        std::string o;
        for (; *s && *s != '\n'; ++s)
            if (s[0] == '\\' && s[1] == 'n') { o += '\n'; ++s; } else o += *s;
        return o;
    };
    while (fgets(a, sizeof a, f) && fgets(b, sizeof b, f)) gShaderPatch.push_back({unesc(a), unesc(b)});
    fclose(f);
    printf("render_run: %zu shader patches\n", gShaderPatch.size());
}
static void tShaderSource(unsigned s, int n, const char* const* str, const int* len) {
    std::string src;
    for (int i = 0; i < n; ++i) src += len && len[i] >= 0 ? std::string(str[i], len[i]) : std::string(str[i]);
    shaderPatchLoad();
    for (auto& pt : gShaderPatch)
        for (size_t at = src.find(pt.first); !pt.first.empty() && at != std::string::npos; at = src.find(pt.first, at + pt.second.size())) {
            src.replace(at, pt.first.size(), pt.second);
            printf("render_run: shader %u patched: %.60s\n", s, pt.first.c_str());
        }
    gShaderSrc[s] = src;
    if (!gShaderPatch.empty()) {
        const char* one = src.c_str();
        rShaderSource(s, 1, &one, nullptr);
        return;
    }
    rShaderSource(s, n, str, len);
}
static void tAttachShader(unsigned p, unsigned s) { gProgShaders[p].push_back(s); rAttachShader(p, s); }
static void tTexImage2D(unsigned target, int level, int ifmt, int w, int h, int border, unsigned fmt, unsigned type, const void* data) {
    if (level == 0 && target == 0x0DE1 /*GL_TEXTURE_2D*/) gTex[gBoundTex2D[gActiveUnit]] = {w, h, (unsigned)ifmt};
    rTexImage2D(target, level, ifmt, w, h, border, fmt, type, data);
}
static void tFramebufferTexture2D(unsigned target, unsigned att, unsigned textarget, unsigned tex, int level) {
    if (att == 0x8CE0 /*COLOR_ATTACHMENT0*/) {
        int fb = 0;
        ((void (*)(unsigned, int*))fwd("glGetIntegerv"))(target == 0x8CA8 /*READ*/ ? 0x8CAA : 0x8CA6, &fb);
        gFbColor[(unsigned)fb] = tex;
    }
    rFramebufferTexture2D(target, att, textarget, tex, level);
}
static void tBindTexture(unsigned target, unsigned tex) {
    if (target == 0x0DE1) gBoundTex2D[gActiveUnit & 31] = tex;
    if (tracing() && target == 0x0DE1 && gTex.count(tex))
        printf("gltrace   unit %u tex %u %dx%d fmt 0x%x\n", gActiveUnit, tex, gTex[tex].w, gTex[tex].h, gTex[tex].fmt);
    rBindTexture(target, tex);
}
static void tActiveTexture(unsigned unit) { gActiveUnit = (unit - 0x84C0) & 31; rActiveTexture(unit); }
// The traced frame's uniform values by name (glGetUniformLocation remembered), and texture parameters.
static std::map<std::pair<unsigned, int>, std::string> gUniName;
static int (*rGetUniformLocation)(unsigned, const char*);
static void (*rUniform1f)(int, float);
static void (*rUniform1i)(int, int);
static void (*rUniform3f)(int, float, float, float);
static void (*rUniform3fv)(int, int, const float*);
static void (*rUniform4fv)(int, int, const float*);
static void (*rTexParameteri)(unsigned, unsigned, int);
static int tGetUniformLocation(unsigned p, const char* n) {
    int l = rGetUniformLocation(p, n);
    if (l >= 0) gUniName[{p, l}] = n;
    return l;
}
static const char* uniName(int l) {
    auto it = gUniName.find({gCurProg, l});
    return it == gUniName.end() ? "?" : it->second.c_str();
}
static void tUniform1f(int l, float a) { if (tracing()) printf("gltrace uniform %s = %g\n", uniName(l), a); rUniform1f(l, a); }
static void tUniform1i(int l, int a) { if (tracing()) printf("gltrace uniform %s = %d\n", uniName(l), a); rUniform1i(l, a); }
static void tUniform3f(int l, float a, float b, float c) {
    if (tracing()) printf("gltrace uniform %s = %g %g %g\n", uniName(l), a, b, c);
    rUniform3f(l, a, b, c);
}
static void tUniform3fv(int l, int n, const float* v) {
    if (tracing() && n > 0) printf("gltrace uniform %s = %g %g %g%s\n", uniName(l), v[0], v[1], v[2], n > 1 ? " ..." : "");
    rUniform3fv(l, n, v);
}
static void tUniform4fv(int l, int n, const float* v) {
    if (tracing() && n > 0) printf("gltrace uniform %s = %g %g %g %g%s\n", uniName(l), v[0], v[1], v[2], v[3], n > 1 ? " ..." : "");
    rUniform4fv(l, n, v);
}
static void tTexParameteri(unsigned t, unsigned p, int v) {
    if (tracing() || gFrame < 3) printf("gltrace texparam target 0x%x tex %u pname 0x%x = 0x%x\n", t, gBoundTex2D[gActiveUnit], p, v);
    rTexParameteri(t, p, v);
}
// RH_GLTRACE also logs every 3D texture upload (the shadow volume), whatever the frame.
static void (*rTexImage3D)(unsigned, int, int, int, int, int, int, unsigned, unsigned, const void*);
static void (*rTexSubImage3D)(unsigned, int, int, int, int, int, int, int, unsigned, unsigned, const void*);
static void tTexImage3D(unsigned t, int l, int fmt, int w, int h, int d, int b, unsigned f, unsigned ty, const void* p) {
    if (gTraceFrame >= 0) printf("gltrace teximage3d frame %d target 0x%x level %d fmt 0x%x %dx%dx%d data %s\n", gFrame, t, l, fmt, w, h, d, p ? "yes" : "null");
    rTexImage3D(t, l, fmt, w, h, d, b, f, ty, p);
}
static void tTexSubImage3D(unsigned t, int l, int x, int y, int z, int w, int h, int d, unsigned f, unsigned ty, const void* p) {
    if (gTraceFrame >= 0) {
        long nz = 0;
        if (p && ty == 0x1401 && f == 0x8D94 /*RED_INTEGER*/)
            for (long i = 0; i < (long)w * h * d; ++i) nz += ((const unsigned char*)p)[i] != 0;
        printf("gltrace texsubimage3d frame %d level %d at %d %d %d size %dx%dx%d fmt 0x%x type 0x%x nonzero %ld\n", gFrame, l, x, y, z, w, h, d, f, ty, nz);
    }
    rTexSubImage3D(t, l, x, y, z, w, h, d, f, ty, p);
}
static void tBindFramebuffer(unsigned target, unsigned fb);
static void passDump(unsigned fb);
static void traceDraw(const char* what, int n) {
    if (!tracing()) return;
    printf("gltrace %s %d (program %u)\n", what, n, gCurProg);
    ++gPassDraws;
}

extern "C" __attribute__((visibility("default"))) bool _ZN6Window6createEiiiPKc(char* self, int, int, int, const char*) {
    char* native = (char*)calloc(1, 0x30);
    *(char**)(native + 0x20) = self;
    native[0x28] = 1;
    *(char**)self = native;
    *(int*)(self + 8) = gW;
    *(int*)(self + 0xc) = gH;
    self[0x10] = 0;
    return true;
}
extern "C" __attribute__((visibility("default"))) void _ZN6Window10pollEventsEv(char* self) {
    if (gFrame >= gFrames || gModEnd) self[0x10] = 1;  // App::run ends its loop
}
// App::shutdown's (the game's Quit): on the phone it destroys the window's EGL surface and context too;
// here RH_RESTART does that itself.
extern "C" __attribute__((visibility("default"))) void _ZN6Window7destroyEv(char* self) {
    if (self && *(char**)self) {
        free(*(char**)self);
        *(char**)self = nullptr;
    }
}
static void savePpm(int frame) {
    typedef void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void*);
    ReadPixels rp = (ReadPixels)fwd("glReadPixels");
    typedef void (*BindFb)(unsigned, unsigned);
    BindFb bind = (BindFb)fwd("glBindFramebuffer");
    unsigned char* px = (unsigned char*)malloc((size_t)gW * gH * 4);
    bind(0x8CA8 /*READ_FRAMEBUFFER*/, 0);
    rp(0, 0, gW, gH, 0x1908 /*RGBA*/, 0x1401 /*UNSIGNED_BYTE*/, px);
    char path[512];
    snprintf(path, sizeof path, "%s/frame%04d.ppm", gOut, frame);
    FILE* f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", gW, gH);
        for (int y = gH - 1; y >= 0; --y)
            for (int x = 0; x < gW; ++x) fwrite(px + ((size_t)y * gW + x) * 4, 1, 3, f);
        fclose(f);
        printf("render_run: saved %s\n", path);
    }
    free(px);
}
// RH_LIGHTS=<frame>: the level's lights then (x86_64 LightInstance, 0xa4 bytes: active +0x08,
// shape +0x28, body +0x2c, world position +0x30, the voxel under it at load +0x84), a carve at
// each one and 0.3 m under it (App::carve, as a shot does), and the lights again 15 frames later
// (updateLights: a light whose shape took damage goes out).
static int gLightsFrame = -1;
static char* gAppPtr;
static void* (*gDebugScene)();
static void (*gCarve)(void*, const float*, float, float, float, int, bool);
static void printLights(const char* when) {
    char* scene = gDebugScene ? (char*)gDebugScene() : nullptr;
    if (!scene) { printf("lights %s: no scene\n", when); return; }
    char* b = *(char**)(scene + 0x48);
    char* e = *(char**)(scene + 0x50);
    for (char* r = b; r < e; r += 0xa4) {
        const float* p = (const float*)(r + 0x30);
        printf("light %d %s: shape %d body %d voxel %d active %d at %.2f %.2f %.2f\n", (int)((r - b) / 0xa4), when,
               *(int*)(r + 0x28), *(int*)(r + 0x2c), *(int*)(r + 0x84) & 0xff, r[0x08], p[0], p[1], p[2]);
    }
}
static void lightsStep() {
    if (gFrame == gLightsFrame) {
        printLights("before");
        char* scene = gDebugScene ? (char*)gDebugScene() : nullptr;
        if (!scene || !gCarve) return;
        char* b = *(char**)(scene + 0x48);
        char* e = *(char**)(scene + 0x50);
        int n = (int)((e - b) / 0xa4);
        for (int i = 0; i < n; ++i) {
            b = *(char**)(scene + 0x48);  // a carve may add debris, not lights; read again anyway
            float p[3];
            memcpy(p, b + (size_t)i * 0xa4 + 0x30, sizeof p);
            gCarve(gAppPtr, p, 0.5f, 0.42f, 0.3f, -1, true);
            p[1] -= 0.3f;  // and just under it: the lamp a light floats over
            gCarve(gAppPtr, p, 0.5f, 0.42f, 0.3f, -1, true);
        }
        printf("lights: carved at %d lights\n", n);
    }
    if (gFrame == gLightsFrame + 15) printLights("after");
}

// RH_SHADOWS=<frame>: moving shadows (native/shadow_motion.h). At that frame a loose body
// (1-6 m, the biggest) is pushed 6 m sideways where the shadow volume is emptiest; 40 frames
// later the volume's solid texels are counted where it was and where it is now. The volume
// (x86_64 ShadowVolume): origin +0x04, texels per side +0x10, texel size +0x1c, one byte per
// texel at +0x38 (x fastest, then y, then z).
static int gShadowsFrame = -1;
static void* (*gDebugShadow)();
static int (*gDebugDynamic)(int);
static void (*gDebugPushFn)(int, float, float, float);
static void (*gShadowStats)(double*, double*, int*, int*);
static int gPushBody = -1;
static float gOldBox[6];
static long solidIn(const float* box) {
    char* sv = gDebugShadow ? (char*)gDebugShadow() : nullptr;
    if (!sv) return -1;
    const float* o = (const float*)(sv + 0x04);
    const int* n = (const int*)(sv + 0x10);
    const float t = *(const float*)(sv + 0x1c);
    const unsigned char* d = *(const unsigned char**)(sv + 0x38);
    const unsigned char* e = *(const unsigned char**)(sv + 0x40);
    if (!d || (size_t)(e - d) < (size_t)n[0] * n[1] * n[2]) return -1;
    int lo[3], hi[3];
    for (int k = 0; k < 3; ++k) {
        lo[k] = (int)floorf((box[k] - o[k]) / t);
        hi[k] = (int)ceilf((box[3 + k] - o[k]) / t);
        if (lo[k] < 0) lo[k] = 0;
        if (hi[k] > n[k]) hi[k] = n[k];
    }
    long c = 0;
    for (int z = lo[2]; z < hi[2]; ++z)
        for (int y = lo[1]; y < hi[1]; ++y)
            for (int x = lo[0]; x < hi[0]; ++x) c += d[((size_t)z * n[1] + y) * n[0] + x] != 0;
    return c;
}
static bool bodyBox(char* scene, int b, float* box) {
    char* s = *(char**)(scene + 0x30);
    char* e = *(char**)(scene + 0x38);
    bool any = false;
    for (char* p = s; p < e; p += 256) {
        if (*(int*)(p + 0xd0) != b) continue;
        const int* dims = (const int*)(p + 0x1c);
        if (dims[0] <= 0 || dims[1] <= 0 || dims[2] <= 0) continue;
        const float* a = (const float*)(p + 0xb8);
        for (int k = 0; k < 3; ++k) {
            box[k] = any ? fminf(box[k], a[k]) : a[k];
            box[3 + k] = any ? fmaxf(box[3 + k], a[3 + k]) : a[3 + k];
        }
        any = true;
    }
    return any;
}
static void shadowsStep() {
    char* scene = gDebugScene ? (char*)gDebugScene() : nullptr;
    if (!scene) return;
    if (gFrame == gShadowsFrame) {
        int nb = (int)((*(char**)(scene + 0x20) - *(char**)(scene + 0x18)) / 88);
        float best = 0, box[6];
        for (int b = 0; b < nb; ++b) {
            if (!gDebugDynamic(b) || !bodyBox(scene, b, box)) continue;
            float sx = box[3] - box[0], sy = box[4] - box[1], sz = box[5] - box[2];
            if (sx < 1 || sz < 1 || sy < 0.5f || sx > 6 || sy > 6 || sz > 6) continue;
            if (sx * sy * sz > best) { best = sx * sy * sz; gPushBody = b; memcpy(gOldBox, box, sizeof box); }
        }
        if (gPushBody < 0) { printf("shadows: no loose body to push\n"); return; }
        const float dirs[4][3] = {{6, 0, 0}, {-6, 0, 0}, {0, 0, 6}, {0, 0, -6}};
        int pick = 0;
        long fewest = -1;
        for (int i = 0; i < 4; ++i) {
            float to[6];
            for (int k = 0; k < 6; ++k) to[k] = gOldBox[k] + dirs[i][k % 3];
            long c = solidIn(to);
            if (fewest < 0 || c < fewest) { fewest = c; pick = i; }
        }
        float to[6];
        for (int k = 0; k < 6; ++k) to[k] = gOldBox[k] + dirs[pick][k % 3];
        printf("shadows: body %d %.1f x %.1f x %.1f m, solid texels where it is %ld, where it goes %ld\n", gPushBody,
               gOldBox[3] - gOldBox[0], gOldBox[4] - gOldBox[1], gOldBox[5] - gOldBox[2], solidIn(gOldBox), solidIn(to));
        gDebugPushFn(gPushBody, dirs[pick][0], 0.3f, dirs[pick][2]);
    }
    if (gFrame == gShadowsFrame + 40 && gPushBody >= 0) {
        float now[6];
        bodyBox(scene, gPushBody, now);
        printf("shadows: after: moved %.1f m, solid texels where it was %ld, where it is %ld\n",
               sqrtf((now[0] - gOldBox[0]) * (now[0] - gOldBox[0]) + (now[2] - gOldBox[2]) * (now[2] - gOldBox[2])),
               solidIn(gOldBox), solidIn(now));
        double ms = 0, waitMs = 0;
        int batches = 0, regions = 0;
        if (gShadowStats) gShadowStats(&ms, &waitMs, &batches, &regions);
        printf("shadows: %d batches, %d regions, %.1f ms in them of which %.1f ms waiting for the GPU\n", batches, regions, ms, waitMs);
    }
}

// RH_MOD_SCRIPT=<file>: lines "<frame> <command>" for the shim's fp_debug_mod (spawn mods and
// their scripts: install, place, key, look, state, reg, body), each run at the start of its frame.
// "+<n> <command>": n frames after the level's physics first ran (fp_debug_scene), however long the
// level took to load (the mesh renderer's: about 110 frames here). Two commands are render_run's
// own: "shot" saves the frame, "end" ends the run.
static const char* (*gModCmd)(const char*);
static void* (*gModScene)();
static char gModLines[256][320];
static int gModFrames[256], gNModLines, gModLevel = -1;
static bool gModRel[256];
static bool loadModScript(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return false;
    gNModLines = 0;
    char line[400];
    while (gNModLines < 256 && fgets(line, sizeof line, f)) {
        int fr, used = 0;
        if (sscanf(line, "%d %n", &fr, &used) < 1 || line[0] == '#') continue;
        char* c = line + used;
        c[strcspn(c, "\r\n")] = 0;
        gModRel[gNModLines] = line[strspn(line, " \t")] == '+';
        if (gModRel[gNModLines] && !gModScene) { fclose(f); return false; }
        gModFrames[gNModLines] = fr;
        snprintf(gModLines[gNModLines++], sizeof gModLines[0], "%s", c);
    }
    fclose(f);
    return true;
}
static void modStep() {
    if (gModLevel < 0 && gModScene && gModScene()) {
        gModLevel = gFrame;
        printf("mod: level running at frame %d\n", gFrame);
    }
    for (int i = 0; i < gNModLines; ++i) {
        int at = gModRel[i] ? (gModLevel < 0 ? -1 : gModLevel + gModFrames[i]) : gModFrames[i];
        if (at != gFrame) continue;
        const char* c = gModLines[i];
        const char* r = !strcmp(c, "shot") ? (savePpm(gFrame), "saved") : !strcmp(c, "end") ? (gModEnd = true, "ending") : gModCmd(c);
        printf(gModRel[i] ? "mod +%d: %s -> %s\n" : "mod %d: %s -> %s\n", gModFrames[i], c, r);
        fflush(stdout);
    }
}
// RH_PROF=<from>-<to>: a CPU sample every millisecond of process time (every thread, the GL driver's
// too) between those frames, then the 30 functions most samples fell in (dladdr: exported names).
static uintptr_t gProfPc[1 << 20];
static volatile int gProfN;
static volatile bool gProfOn;
static int gProfFrom = -1, gProfTo = -1;
static void profSignal(int, siginfo_t*, void* uc) {
    int n = gProfN;
    if (gProfOn && n < (int)(sizeof gProfPc / sizeof gProfPc[0])) {
        gProfPc[n] = (uintptr_t)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
        gProfN = n + 1;
    }
}
static void profStep() {
    if (gFrame == gProfFrom) {
        struct sigaction sa = {};
        sa.sa_sigaction = profSignal;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &sa, nullptr);
        itimerval it = {{0, 1000}, {0, 1000}};
        gProfOn = true;
        setitimer(ITIMER_PROF, &it, nullptr);
    } else if (gFrame == gProfTo) {
        itimerval off = {};
        setitimer(ITIMER_PROF, &off, nullptr);
        gProfOn = false;
        std::map<std::string, int> by;
        for (int i = 0; i < gProfN; ++i) {
            Dl_info d = {};
            const char* name = dladdr((void*)gProfPc[i], &d) && d.dli_sname ? d.dli_sname : d.dli_fname ? d.dli_fname : "?";
            ++by[name];
        }
        std::vector<std::pair<int, std::string>> top;
        for (auto& kv : by) top.push_back({kv.second, kv.first});
        std::sort(top.rbegin(), top.rend());
        printf("render_run: profile frames %d-%d, %d samples\n", gProfFrom, gProfTo, (int)gProfN);
        for (size_t i = 0; i < top.size() && i < 30; ++i) printf("prof %5.1f%% %6d %s\n", 100.0 * top[i].first / gProfN, top[i].first, top[i].second.c_str());
    }
}
extern "C" __attribute__((visibility("default"))) void _ZN6Window11swapBuffersEv(char*) {
    if (gModCmd) modStep();
    if (gLightsFrame >= 0) lightsStep();
    if (gShadowsFrame >= 0) shadowsStep();
    if (gProfFrom >= 0) profStep();
    for (int i = 0; i < gNShots; ++i) if (gShots[i] == gFrame) savePpm(gFrame);
    if (gEngineSwap) gEngineSwap(gDpy, gSurf);
    double t = nowMs();
    if (gFrame > 0 && gFrame < 4096) gFrameMs[gFrame] = t - gLastSwap;
    gLastSwap = t;
    ++gFrame;
}
extern "C" __attribute__((visibility("default"))) void _ZN6Window15setSwapIntervalEi(char*, int) {}
extern "C" __attribute__((visibility("default"))) void _ZN6Window13endFrameInputEv(char*) {}
extern "C" __attribute__((visibility("default"))) void _ZN6Window8pressKeyEi(char*, int) {}
extern "C" __attribute__((visibility("default"))) void _ZN6Window10releaseKeyEi(char*, int) {}
extern "C" __attribute__((visibility("default"))) void _ZN6Window14releaseAllKeysEv(char*) {}
extern "C" __attribute__((visibility("default"))) void _ZN6Window14setTouchEnabledEb(char*, bool) {}

// RH_TOUCH=<file>: one finger as a phone's touch layer hands it to the game's UI in menus, lines
// "<frame> down <x> <y>", "<frame> move <x> <y>", "<frame> up" (window pixels) and "<frame> pause"
// (App::command("game.pause")). In menus App::updateTouchControls gives the UI the finger with
// Input::setPointer(x, y, true) every frame it is down and calls Input::releasePointer() when it
// lifts; Input::update has already put back the window's mouse position, which touches never move,
// so in the frame the finger lifts the UI no longer sees where it was (read from the x86_64 engine).
static void* gCoreLib;
static char gTouchLines[256][64];
static int gTouchFrames[256], gNTouch;
static bool gFingerDown;
static float gFingerX, gFingerY;
static void (*gAppCommand)(void*, const NdkString*, const void*);
static void appCommand(char* app, const char* cmd, const char* arg) {
    if (!gAppCommand) return;
    NdkString name = ndkStr(cmd);
    NdkString* a = (NdkString*)eNew(sizeof(NdkString));
    *a = ndkStr(arg);
    NdkString* vec[3] = {a, a + 1, a + 1};
    gAppCommand(app, &name, vec);
}
extern "C" __attribute__((visibility("default"))) void _ZN3App19updateTouchControlsEb(char* app, bool playing) {
    static void (*orig)(char*, bool) = (void (*)(char*, bool))dlsym(gCoreLib, "_ZN3App19updateTouchControlsEb");
    static void (*setPointer)(void*, float, float, bool) = (void (*)(void*, float, float, bool))dlsym(gCoreLib, "_ZN5Input10setPointerEffb");
    static void (*releasePointer)(void*) = (void (*)(void*))dlsym(gCoreLib, "_ZN5Input14releasePointerEv");
    for (int i = 0; i < gNTouch; ++i) {
        if (gTouchFrames[i] != gFrame) continue;
        const char* l = gTouchLines[i];
        float x, y;
        if (sscanf(l, "down %f %f", &x, &y) == 2 || sscanf(l, "move %f %f", &x, &y) == 2) {
            gFingerDown = true;
            gFingerX = x;
            gFingerY = y;
        } else if (!strcmp(l, "up")) {
            // as the phone's App::updateTouchControls does when the finger lifts (the original here
            // never saw the finger, so it would not): the next finger is a new press
            gFingerDown = false;
            if (releasePointer) releasePointer(app + 0x6c0);
        } else if (!strcmp(l, "pause")) {
            appCommand(app, "game.pause", "");
        } else if (!strncmp(l, "cmd ", 4)) {  // "cmd <name> [arg]": App::command, as the Lua UI's Command(name, arg)
            char name[64] = "", arg[64] = "";
            sscanf(l + 4, "%63s %63s", name, arg);
            appCommand(app, name, arg);
        }
        printf("touch %d: %s\n", gFrame, l);
        fflush(stdout);
    }
    // x86_64: the App's Input at +0x6c0 (the one its Ui reads)
    if (gFingerDown && setPointer) setPointer(app + 0x6c0, gFingerX, gFingerY, true);
    else if (orig) orig(app, playing);
}
extern "C" __attribute__((visibility("default"))) const char* _ZN8Platform11commandLineEv() { return gCmdLine; }
extern "C" __attribute__((visibility("default"))) bool _ZN8Platform8isMobileEv() { return true; }
extern "C" __attribute__((visibility("default"))) int _ZN8Platform13totalMemoryMBEv() { return 12288; }
// RH_CLOCK_JUMP=<s>: the engine's clock jumps <s> seconds ahead from frame 2 on, as when the
// phone sleeps or the app is in the background while the Options machine check runs.
// RH_DT=<s>: the clock moves <s> a frame (a phone's frame time) instead of llvmpipe's: the engine
// steps by the frame's time (at most 0.1 s), so slow frames run particles and physics in big steps.
extern "C" __attribute__((visibility("default"))) double _ZN8Platform10nowSecondsEv() {
    static double (*real)() = (double (*)())dlsym(RTLD_NEXT, "_ZN8Platform10nowSecondsEv");
    static const char* jump = getenv("RH_CLOCK_JUMP");
    static const char* fixed = getenv("RH_DT");
    static double base = -1;  // the real clock when frames start (App::init's GPU test waits on it)
    static int f0;
    double t = real ? real() : 0.0;
    if (fixed && gFrame >= 1) {
        if (base < 0) base = t, f0 = gFrame;
        t = base + (gFrame - f0) * atof(fixed);
    }
    return t + (jump && gFrame >= 2 ? atof(jump) : 0.0);
}
// App::init's 0.5 s GPU test (llvmpipe always scores "very low", which forces the mesh renderer):
// RH_GPUSCORE=<score> answers for it (0: no score, the saved Graphics setting stays).
static double (*gRealGpuScore)(double);
extern "C" __attribute__((visibility("default"))) double _ZN10AutoDetect13quickGpuScoreEd(double seconds) {
    if (getenv("RH_GPUSCORE")) return atof(getenv("RH_GPUSCORE"));
    return gRealGpuScore ? gRealGpuScore(seconds) : 0.0;
}

// The engine's GOT slot for `name` (after the shim hooked it: the shim's function).
static void* gotEntry(const char* soname, const char* name) {
    struct Q { const char* soname; const char* name; void* out; } q = {soname, name, nullptr};
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* data) -> int {
        Q* q = (Q*)data;
        if (!info->dlpi_name || !strstr(info->dlpi_name, q->soname)) return 0;
        const ElfW(Dyn)* dyn = nullptr;
        for (int i = 0; i < info->dlpi_phnum; ++i)
            if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn)*)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
        if (!dyn) return 0;
        const ElfW(Sym)* syms = nullptr; const char* strs = nullptr; const ElfW(Rela)* rel = nullptr; size_t relsz = 0;
        const ElfW(Rela)* rela = nullptr; size_t relasz = 0;
        for (const ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; ++d) {
            if (d->d_tag == DT_SYMTAB) syms = (const ElfW(Sym)*)d->d_un.d_ptr;
            if (d->d_tag == DT_STRTAB) strs = (const char*)d->d_un.d_ptr;
            if (d->d_tag == DT_JMPREL) rel = (const ElfW(Rela)*)d->d_un.d_ptr;
            if (d->d_tag == DT_PLTRELSZ) relsz = d->d_un.d_val;
            if (d->d_tag == DT_RELA) rela = (const ElfW(Rela)*)d->d_un.d_ptr;
            if (d->d_tag == DT_RELASZ) relasz = d->d_un.d_val;
        }
        for (int pass = 0; pass < 2 && !q->out; ++pass) {
            const ElfW(Rela)* r = pass ? rela : rel;
            size_t n = (pass ? relasz : relsz) / sizeof(ElfW(Rela));
            for (size_t i = 0; r && i < n; ++i)
                if (ELF64_R_SYM(r[i].r_info) && !strcmp(strs + syms[ELF64_R_SYM(r[i].r_info)].st_name, q->name)) {
                    q->out = *(void**)(info->dlpi_addr + r[i].r_offset);
                    return 1;
                }
        }
        return 0;
    }, &q);
    return q.out;
}

int main(int argc, char** argv) {
    if (argc < 9) {
        fprintf(stderr, "usage: render_run <engine-or-shim.so> <assets> <out> <frames> <W> <H> <level|-> \"<flags>\" [shot frames...]\n");
        return 2;
    }
    gAssets = argv[2];
    gOut = argv[3];
    gFrames = atoi(argv[4]);
    gW = atoi(argv[5]);
    gH = atoi(argv[6]);
    const char* level = argv[7];
    gCmdLine = argv[8];
    for (int i = 9; i < argc && gNShots < 8; ++i) gShots[gNShots++] = atoi(argv[i]);
    if (const char* pr = getenv("RH_PROF")) sscanf(pr, "%d-%d", &gProfFrom, &gProfTo);
    // Mesa first: the forward table must be filled before anything calls GL/EGL.
    void* egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    void* gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!egl || !gles) { fprintf(stderr, "render_run: no Mesa EGL/GLES: %s\n", dlerror()); return 2; }
    typedef void* (*GetProc)(const char*);
    GetProc getProc = (GetProc)dlsym(egl, "eglGetProcAddress");
    int missing = 0;
    for (int i = 0; i < kGlFwdCount; ++i) {
        void* p = dlsym(gles, kGlFwdNames[i]);
        if (!p) p = dlsym(egl, kGlFwdNames[i]);
        if (!p && getProc) p = getProc(kGlFwdNames[i]);
        if (!p) { fprintf(stderr, "render_run: no %s\n", kGlFwdNames[i]); ++missing; }
        gGlFwd[i] = p;
    }
    if (const char* t = getenv("RH_GLTRACE")) gTraceFrame = atoi(t);
    struct { const char* name; void* wrap; void** real; } counted[] = {
        {"glDrawArrays", (void*)cDrawArrays, (void**)&rDrawArrays},
        {"glDrawElements", (void*)cDrawElements, (void**)&rDrawElements},
        {"glDrawArraysInstanced", (void*)cDrawArraysInstanced, (void**)&rDrawArraysInstanced},
        {"glDrawElementsInstanced", (void*)cDrawElementsInstanced, (void**)&rDrawElementsInstanced},
        {"glDrawRangeElements", (void*)cDrawRangeElements, (void**)&rDrawRangeElements},
        {"glBindFramebuffer", (void*)tBindFramebuffer, (void**)&rBindFramebuffer},
        {"glViewport", (void*)tViewport, (void**)&rViewport},
        {"glUseProgram", (void*)tUseProgram, (void**)&rUseProgram},
        {"glBlitFramebuffer", (void*)tBlitFramebuffer, (void**)&rBlitFramebuffer},
        {"glShaderSource", (void*)tShaderSource, (void**)&rShaderSource},
        {"glAttachShader", (void*)tAttachShader, (void**)&rAttachShader},
        {"glTexImage2D", (void*)tTexImage2D, (void**)&rTexImage2D},
        {"glFramebufferTexture2D", (void*)tFramebufferTexture2D, (void**)&rFramebufferTexture2D},
        {"glBindTexture", (void*)tBindTexture, (void**)&rBindTexture},
        {"glActiveTexture", (void*)tActiveTexture, (void**)&rActiveTexture},
        {"glGetUniformLocation", (void*)tGetUniformLocation, (void**)&rGetUniformLocation},
        {"glUniform1f", (void*)tUniform1f, (void**)&rUniform1f},
        {"glUniform1i", (void*)tUniform1i, (void**)&rUniform1i},
        {"glUniform3f", (void*)tUniform3f, (void**)&rUniform3f},
        {"glUniform3fv", (void*)tUniform3fv, (void**)&rUniform3fv},
        {"glUniform4fv", (void*)tUniform4fv, (void**)&rUniform4fv},
        {"glTexParameteri", (void*)tTexParameteri, (void**)&rTexParameteri},
        {"glTexImage3D", (void*)tTexImage3D, (void**)&rTexImage3D},
        {"glTexSubImage3D", (void*)tTexSubImage3D, (void**)&rTexSubImage3D},
    };
    for (auto& c : counted)
        for (int i = 0; i < kGlFwdCount; ++i)
            if (!strcmp(kGlFwdNames[i], c.name) && gGlFwd[i]) { *c.real = gGlFwd[i]; gGlFwd[i] = c.wrap; }
    typedef EGLDisplay (*GetDisplay)(void*);
    typedef unsigned (*Init)(EGLDisplay, int*, int*);
    typedef unsigned (*BindApi)(unsigned);
    typedef unsigned (*Choose)(EGLDisplay, const int*, EGLConfig*, int, int*);
    typedef EGLSurface (*Pbuffer)(EGLDisplay, EGLConfig, const int*);
    typedef EGLContext (*CreateCtx)(EGLDisplay, EGLConfig, EGLContext, const int*);
    typedef unsigned (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    typedef const char* (*GetString)(unsigned);
    gDpy = ((GetDisplay)dlsym(egl, "eglGetDisplay"))(nullptr);
    if (!((Init)dlsym(egl, "eglInitialize"))(gDpy, nullptr, nullptr)) { fprintf(stderr, "render_run: eglInitialize failed\n"); return 2; }
    ((BindApi)dlsym(egl, "eglBindAPI"))(0x30A0 /*EGL_OPENGL_ES_API*/);
    const int cfgAttr[] = {0x3033 /*SURFACE_TYPE*/, 0x0001 /*PBUFFER*/, 0x3040 /*RENDERABLE_TYPE*/, 0x0040 /*ES3*/,
                           0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025 /*DEPTH*/, 24, 0x3026 /*STENCIL*/, 8, 0x3038};
    EGLConfig cfg = nullptr;
    int n = 0;
    if (!((Choose)dlsym(egl, "eglChooseConfig"))(gDpy, cfgAttr, &cfg, 1, &n) || n < 1) { fprintf(stderr, "render_run: no config\n"); return 2; }
    const int pb[] = {0x3057 /*WIDTH*/, gW, 0x3056 /*HEIGHT*/, gH, 0x3038};
    gSurf = ((Pbuffer)dlsym(egl, "eglCreatePbufferSurface"))(gDpy, cfg, pb);
    const int ctxAttr[] = {0x3098 /*MAJOR*/, 3, 0x30FB /*MINOR*/, 2, 0x3038};
    EGLContext ctx = ((CreateCtx)dlsym(egl, "eglCreateContext"))(gDpy, cfg, nullptr, ctxAttr);
    if (!((MakeCurrent)dlsym(egl, "eglMakeCurrent"))(gDpy, gSurf, gSurf, ctx)) { fprintf(stderr, "render_run: makeCurrent failed\n"); return 2; }
    GetString gs = (GetString)fwd("glGetString");
    printf("render_run: %s / %s, %d GL/EGL functions (%d missing), %dx%d\n", gs(0x1F02), gs(0x1F01), kGlFwdCount, missing, gW, gH);

    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL);
    if (lib && getenv("RH_UPSCALE")) {
        // The shim's sharp upscaling (native/upscale.h), as the Options toggle sends it.
        void (*setUpscale)(int) = (void (*)(int))dlsym(lib, "fp_set_upscale");
        if (setUpscale) setUpscale(atoi(getenv("RH_UPSCALE")));
        printf("render_run: sharp upscaling %s\n", setUpscale ? getenv("RH_UPSCALE") : "not in this library");
    }
    if (!lib) { fprintf(stderr, "render_run: dlopen: %s\n", dlerror()); return 2; }
    void* core = dlopen("libTeardownCore.so", RTLD_NOW | RTLD_NOLOAD);
    const char* coreName = "libTeardownCore.so";
    if (!core) { core = lib; coreName = "libTeardownPerfTest_Recompile.so"; }
    gCoreLib = core;
    gAppCommand = (void (*)(void*, const NdkString*, const void*))dlsym(core,
        "_ZN3App7commandERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKNS0_6vectorIS6_NS4_IS6_EEEE");
    if (const char* tf = getenv("RH_TOUCH")) {
        FILE* f = fopen(tf, "r");
        if (!f) { fprintf(stderr, "render_run: RH_TOUCH: cannot read %s\n", tf); return 2; }
        char line[200];
        while (gNTouch < 256 && fgets(line, sizeof line, f)) {
            int fr, used = 0;
            if (line[0] == '#' || sscanf(line, "%d %n", &fr, &used) < 1) continue;
            char* c = line + used;
            c[strcspn(c, "\r\n")] = 0;
            gTouchFrames[gNTouch] = fr;
            snprintf(gTouchLines[gNTouch++], sizeof gTouchLines[0], "%s", c);
        }
        fclose(f);
    }
    eNew = (void* (*)(size_t))dlsym(core, "_Znwm");
    gRealGpuScore = (double (*)(double))dlsym(core, "_ZN10AutoDetect13quickGpuScoreEd");
    gEngineSwap = (unsigned (*)(void*, void*))gotEntry(coreName, "eglSwapBuffers");
    printf("render_run: engine %s, swap through %s\n", coreName,
           gEngineSwap == (void*)dlsym(RTLD_DEFAULT, "eglSwapBuffers") ? "Mesa" : "the shim's hook");
    void (*ctor)(void*) = (void (*)(void*))dlsym(core, "_ZN3AppC2Ev");
    bool (*init)(void*) = (bool (*)(void*))dlsym(core, "_ZN3App4initEv");
    void (*run)(void*) = (void (*)(void*))dlsym(core, "_ZN3App3runEv");
    void (*load)(void*, const NdkString*) = (void (*)(void*, const NdkString*))dlsym(core, "_ZN3App9loadLevelERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEE");
    if (!ctor || !init || !run || !load) { fprintf(stderr, "render_run: App symbols missing\n"); return 2; }
    char* app = (char*)calloc(1, 1 << 16);
    gAppPtr = app;
    if (const char* sf = getenv("RH_SHADOWS")) {
        gShadowsFrame = atoi(sf);
        gDebugScene = (void* (*)())dlsym(lib, "fp_debug_scene");
        gDebugShadow = (void* (*)())dlsym(lib, "fp_debug_shadow");
        gDebugDynamic = (int (*)(int))dlsym(lib, "fp_debug_dynamic");
        gDebugPushFn = (void (*)(int, float, float, float))dlsym(lib, "fp_debug_push");
        gShadowStats = (void (*)(double*, double*, int*, int*))dlsym(lib, "fp_debug_shadow_stats");
        void (*setMode)(int) = (void (*)(int))dlsym(lib, "fp_set_moving_shadows");
        if (!gDebugScene || !gDebugShadow || !gDebugDynamic || !gDebugPushFn || !setMode) { fprintf(stderr, "render_run: RH_SHADOWS needs the shim\n"); return 2; }
        setMode(getenv("RH_SHADOW_MODE") ? atoi(getenv("RH_SHADOW_MODE")) : 1);
    }
    if (getenv("RH_NO_LIGHT_ATTACH")) {  // the engine alone: lights with no shape stay that way
        void (*attach)(int) = (void (*)(int))dlsym(lib, "fp_set_light_attach");
        if (attach) attach(0);
    }
    if (const char* mf = getenv("RH_MOD_SCRIPT")) {
        gModCmd = (const char* (*)(const char*))dlsym(lib, "fp_debug_mod");
        gModScene = (void* (*)())dlsym(lib, "fp_debug_scene");
        if (!gModCmd || !gModScene || !loadModScript(mf)) { fprintf(stderr, "render_run: RH_MOD_SCRIPT needs the shim (fp_debug_mod, fp_debug_scene) and the file\n"); return 2; }
    }
    if (const char* lf = getenv("RH_LIGHTS")) {
        gLightsFrame = atoi(lf);
        gDebugScene = (void* (*)())dlsym(lib, "fp_debug_scene");
        gCarve = (void (*)(void*, const float*, float, float, float, int, bool))dlsym(core, "_ZN3App5carveERK4Vec3fffib");
        if (!gDebugScene || !gCarve) { fprintf(stderr, "render_run: RH_LIGHTS needs the shim (fp_debug_scene) and App::carve\n"); return 2; }
    }
    // One run of the game: a new App, App::init, the level, App::run (twice with RH_RESTART).
    auto ndk = [](const char* text) { return ndkStr(text); };
    auto play = [&](char* app) -> int {
    ctor(app);
    char guardPath[1024], retryPath[1024];
    snprintf(guardPath, sizeof guardPath, "%s/startup-guard.txt", gOut);
    snprintf(retryPath, sizeof retryPath, "%s/startup-guard-retry.txt", gOut);
    if (const char* g = getenv("RH_GUARD")) {
        // As a start the app was closed in, or crashed in, while building the renderer leaves it.
        if (atoi(g) >= 1) if (FILE* f = fopen(guardPath, "wb")) { fputs("building the deferred renderer", f); fclose(f); }
        if (atoi(g) >= 2) if (FILE* f = fopen(retryPath, "wb")) fclose(f);
        printf("render_run: planted the start-up guard%s\n", atoi(g) >= 2 ? " and the retry marker" : "");
    }
    double t0 = nowMs();
    if (!init(app)) { fprintf(stderr, "render_run: App::init failed\n"); return 1; }
    printf("render_run: App::init %.0f ms\n", nowMs() - t0);
    printf("render_run: start-up guard tripped %d, guard left %d, retry marker %d\n", app[0x2b72],
           access(guardPath, F_OK) == 0, access(retryPath, F_OK) == 0);
    // RH_SET="key=value,key=value": registry ints set after App::init, as the Options screen does.
    if (const char* set = getenv("RH_SET")) {
        void (*setInt)(void*, const NdkString*, int) = (void (*)(void*, const NdkString*, int))dlsym(core,
            "_ZN8Registry6setIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEi");
        char buf[512];
        snprintf(buf, sizeof buf, "%s", set);
        for (char* tok = strtok(buf, ","); tok && setInt; tok = strtok(nullptr, ",")) {
            char* eq = strchr(tok, '=');
            if (!eq) continue;
            *eq = 0;
            NdkString k = ndk(tok);
            setInt(app + 0x698, &k, atoi(eq + 1));
        }
    }
    if (getenv("RH_AUTODETECT")) {
        // As options.lua does on the Graphics tab: Command("game.autodetect", "start").
        void (*command)(void*, const NdkString*, const void*) = (void (*)(void*, const NdkString*, const void*))dlsym(core,
            "_ZN3App7commandERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKNS0_6vectorIS6_NS4_IS6_EEEE");
        if (!command) { fprintf(stderr, "render_run: App::command missing\n"); return 2; }
        NdkString name = ndk("game.autodetect");
        NdkString* arg = (NdkString*)eNew(sizeof(NdkString));
        *arg = ndk("start");
        NdkString* vec[3] = {arg, arg + 1, arg + 1};
        command(app, &name, vec);
        printf("render_run: game.autodetect start\n");
    }
    if (!strncmp(level, "mission:", 8)) {
        // As menu.lua does: Command("game.startmission", <id>) loads assets/bin/<id>.bin.
        void (*command)(void*, const NdkString*, const void*) = (void (*)(void*, const NdkString*, const void*))dlsym(core,
            "_ZN3App7commandERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKNS0_6vectorIS6_NS4_IS6_EEEE");
        if (!command) { fprintf(stderr, "render_run: App::command missing\n"); return 2; }
        if (getenv("RH_FREECAM")) {  // as menu.lua does before a map (its Freecam toggle, on by default): first person
            NdkString fname = ndk("game.freecam");
            NdkString* farg = (NdkString*)eNew(sizeof(NdkString));
            *farg = ndk("true");
            NdkString* fvec[3] = {farg, farg + 1, farg + 1};
            command(app, &fname, fvec);
            printf("render_run: game.freecam true\n");
        }
        NdkString name = ndk("game.startmission");
        NdkString* arg = (NdkString*)eNew(sizeof(NdkString));
        *arg = ndk(level + 8);
        NdkString* vec[3] = {arg, arg + 1, arg + 1};
        command(app, &name, vec);
        printf("render_run: game.startmission %s\n", level + 8);
    } else if (strcmp(level, "-")) {
        NdkString s = ndk(level);
        t0 = nowMs();
        load(app, &s);
        printf("render_run: loadLevel(%s) %.0f ms\n", level, nowMs() - t0);
    }
    gLastSwap = nowMs();
    run(app);
    return 0;
    };
    if (int rc = play(app)) return rc;
    if (const char* rs = getenv("RH_RESTART")) {
        // The game closed and opened again in the same process, as on the phone: Quit runs App::shutdown and
        // its window destroys the EGL context, the activity finishes, Android keeps the process (and every
        // library's statics); opening the game makes a new context (the engine's own eglCreateContext import,
        // which the shim may hook) and a new App. RH_MOD_SCRIPT2: the second run's commands.
        void (*shutdown)(void*) = (void (*)(void*))dlsym(core, "_ZN3App8shutdownEv");
        if (atoi(rs) != 2 && shutdown) shutdown(app);
        typedef unsigned (*DestroyCtx)(EGLDisplay, EGLContext);
        ((MakeCurrent)dlsym(egl, "eglMakeCurrent"))(gDpy, nullptr, nullptr, nullptr);
        ((DestroyCtx)dlsym(egl, "eglDestroyContext"))(gDpy, ctx);
        CreateCtx cc = (CreateCtx)gotEntry(coreName, "eglCreateContext");
        if (!cc) cc = (CreateCtx)dlsym(egl, "eglCreateContext");
        ctx = cc(gDpy, cfg, nullptr, ctxAttr);
        if (!ctx || !((MakeCurrent)dlsym(egl, "eglMakeCurrent"))(gDpy, gSurf, gSurf, ctx)) { fprintf(stderr, "render_run: restart: no new context\n"); return 2; }
        printf("render_run: restart at frame %d: App::shutdown %s, a new context through %s\n", gFrame,
               atoi(rs) != 2 && shutdown ? "ran" : "skipped", cc == (CreateCtx)dlsym(egl, "eglCreateContext") ? "Mesa" : "the engine's import");
        fflush(stdout);
        gModEnd = false;
        gModLevel = -1;
        gNModLines = 0;
        if (const char* m2 = getenv("RH_MOD_SCRIPT2"))
            if (!gModCmd || !loadModScript(m2)) { fprintf(stderr, "render_run: RH_MOD_SCRIPT2 needs the shim and the file\n"); return 2; }
        char* app2 = (char*)calloc(1, 1 << 16);
        gAppPtr = app2;
        if (int rc = play(app2)) return rc;
        app = app2;
    }
    // Frame times (llvmpipe: relative costs only) and the engine's own GPU profiler zones
    // (App+0x2330, -gputimes: zones of 0x28 bytes, name, total ms, frames).
    double sum = 0;
    int cnt = 0;
    for (int i = gFrames / 2; i < gFrames && i < 4096; ++i) if (gFrameMs[i] > 0) { sum += gFrameMs[i]; ++cnt; }
    printf("render_run: %d frames, %.1f ms per frame over the second half\n", gFrame, cnt ? sum / cnt : 0.0);
    // RH_FRAMEMS=<file>: every frame's time, "<frame> <ms>" per line
    if (const char* fm = getenv("RH_FRAMEMS")) {
        if (FILE* f = fopen(fm, "w")) {
            for (int i = 1; i < gFrame && i < 4096; ++i) fprintf(f, "%d %.2f\n", i, gFrameMs[i]);
            fclose(f);
        }
    }
    const int nCounted = gFrame - gFrames / 2;
    if (nCounted > 0) printf("render_run: %.0f draw calls, %.0f triangles per frame\n", gDraws / nCounted, gTris / nCounted);
    // What the engine ran with: its registry (App+0x698) and the mesh-renderer flag (App+0x2b71).
    int (*getInt)(const void*, const NdkString*, int) = (int (*)(const void*, const NdkString*, int))dlsym(core,
        "_ZNK8Registry6getIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEi");
    if (getInt) {
        const char* keys[] = {"options.gfx.quality", "options.gfx.raytracing", "options.gfx.renderscale", "options.perf.memory",
                              "options.perf.processor", "options.perf.autodetect", "options.extra.physics", "game.graphics.width", "game.graphics.height"};
        for (const char* k : keys) {
            NdkString s = ndk(k);
            printf("registry %-26s %d\n", k, getInt(app + 0x698, &s, -1));
        }
    }
    printf("render_run: mesh renderer (ES2 path) %d\n", app[0x2b71]);
    char* prof = app + 0x2330;
    if (prof[0]) {
        char* zb = *(char**)(prof + 0x20);
        char* ze = *(char**)(prof + 0x28);
        for (char* z = zb; z && z < ze; z += 0x28) {
            const char* name = (z[0] & 1) ? *(const char**)(z + 0x10) : z + 1;
            double ms = *(double*)(z + 0x18);
            int frames = *(int*)(z + 0x20);
            if (frames > 0) printf("gpu zone %-24s %8.2f ms/frame over %d frames\n", name, ms / frames, frames);
        }
    } else {
        printf("render_run: GPU profiler off (no -gputimes, or no timer queries)\n");
    }
    fflush(stdout);
    _Exit(0);
}
