// Obey-the-mod phone builder (map loader rewrite step 3): shared pieces. The
// builder runs inside the game shim (no C++ standard library, no exceptions), so
// memory goes through a tracked allocator with a budget, and containers are the
// small POD ones below. Engine independent; desktop tools/obey_cli.cpp.
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#undef far  // zconf.h; the shim uses these as names
#undef near

#ifdef __clang__
// Byte-identical output with the Python reference needs plain IEEE double
// arithmetic: no fused multiply-add (clang contracts by default on arm64).
#pragma clang fp contract(off)
#endif

namespace obey {

const int kBuilderVersion = 12;  // bump whenever the output for a ZIP can change (12: lights belong to the shape they sit in - they go out when it breaks and move with it; 3: rot order Y, Z, X; 4: layers, voxagons, voxbox colour/material, density; 5: named objects centred on their filled voxels; 6: holes, start layers, digit attribute names, 255-colour palettes, heightmap colour parameters; 7: Teardown's built-in walls/floor/roof/foundation voxscripts, big voxboxes and voxagons in pieces, caps of 100,000 shapes, 8,192 palettes, 255 vehicles; 8: MagicaVoxel palette display order (IMAP), heightmap scripts tiled to the last pixel, water without an outline; 9: stacked terrain copies built as one shape per tile, the multiplayer heightmap script; 10: stacked terrain copies built as PC builds them again, each its own shapes; 11: collide="false" (shape flags without Physical), Teardown's group properties (prop0="key=value"))

enum Stage { kIdle, kHashing, kReading, kWalking, kResolving, kSnow, kAssembling, kCompressing, kWriting, kDone };

// Written by the build thread, read by the UI thread (atomics, no lock). The 64-bit
// fields are 8-byte aligned so 32-bit x86 can update them atomically.
struct Progress {
    int stage;
    alignas(8) int64_t done, total;  // within the stage
    int cancel;                      // the UI stores 1; the build stops at its next check
    alignas(8) int64_t peakBytes;    // peak of the tracked allocations
};

struct Options {
    int step = 2;                   // voxel size in 0.1 m: 1, 2 or 4
    const char* xml = "main.xml";   // scene XML inside the mod
    const char* layers = "";        // the layers the level starts with (StartLevel's third argument)
    size_t memBudget = 768u << 20;  // tracked allocations above this fail the build
    const char* const* data = nullptr;  // the player's Teardown data ZIPs, for BUILT-IN/ paths
    int ndata = 0;
};

struct Result {
    char err[256];
    char modId[40], name[48];
    char sceneSha256[65];
    int64_t sceneBytes, rawBytes;
    int shapes, palettes, lights, loose, vehicles, wheels, joints, ropes, waters, locations;
};

inline void setStage(Progress* p, int stage, int64_t total) {
    if (!p) return;
    __atomic_store_n(&p->done, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&p->total, total, __ATOMIC_RELAXED);
    __atomic_store_n(&p->stage, stage, __ATOMIC_RELAXED);
}
inline void setDone(Progress* p, int64_t done) {
    if (p) __atomic_store_n(&p->done, done, __ATOMIC_RELAXED);
}
inline bool cancelled(const Progress* p) { return p && __atomic_load_n(&p->cancel, __ATOMIC_RELAXED) != 0; }

// An error with Python's wording. fatal: a budget/limit failure (tdmod_pack.Fatal),
// never turned into an omission; cancelled: the user stopped the build.
struct Err {
    char msg[512];
    bool fatal;
    bool cancelled;
};
inline bool fail(Err& e, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(e.msg, sizeof e.msg, fmt, a);
    va_end(a);
    return false;
}
inline bool fatal(Err& e, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(e.msg, sizeof e.msg, fmt, a);
    va_end(a);
    e.fatal = true;
    return false;
}
inline bool cancelErr(Err& e) {
    snprintf(e.msg, sizeof e.msg, "cancelled");
    e.fatal = e.cancelled = true;
    return false;
}

// ---- tracked allocations (one build at a time) ---------------------------------
struct MemState {
    size_t limit, used, peak;
    bool over;  // an allocation was refused: the build fails with the budget message
    Progress* prog;
};
inline MemState& mem() {
    static MemState s = {(size_t)-1, 0, 0, false, nullptr};
    return s;
}
inline void memReset(size_t limit, Progress* p) {
    MemState& m = mem();
    m.limit = limit;
    m.used = m.peak = 0;
    m.over = false;
    m.prog = p;
}

const size_t kHdr = 16;  // keeps 16-byte alignment
inline void* xmalloc(size_t n) {
    MemState& m = mem();
    if (n > m.limit || m.used > m.limit - n) { m.over = true; return nullptr; }
    uint8_t* q = (uint8_t*)malloc(n + kHdr);
    if (!q) { m.over = true; return nullptr; }
    memcpy(q, &n, sizeof n);
    m.used += n;
    if (m.used > m.peak) {
        m.peak = m.used;
        if (m.prog) __atomic_store_n(&m.prog->peakBytes, (int64_t)m.peak, __ATOMIC_RELAXED);
    }
    return q + kHdr;
}
inline void xfree(void* p) {
    if (!p) return;
    uint8_t* q = (uint8_t*)p - kHdr;
    size_t n;
    memcpy(&n, q, sizeof n);
    mem().used -= n;
    free(q);
}
inline void* xcalloc(size_t n) {
    void* p = xmalloc(n);
    if (p) memset(p, 0, n);
    return p;
}
inline void* xrealloc(void* p, size_t n) {
    if (!p) return xmalloc(n);
    uint8_t* q = (uint8_t*)p - kHdr;
    size_t old;
    memcpy(&old, q, sizeof old);
    MemState& m = mem();
    if (n > old && (n - old > m.limit || m.used > m.limit - (n - old))) { m.over = true; return nullptr; }
    uint8_t* r = (uint8_t*)realloc(q, n + kHdr);
    if (!r) { m.over = true; return nullptr; }
    memcpy(r, &n, sizeof n);
    m.used = m.used - old + n;
    if (m.used > m.peak) {
        m.peak = m.used;
        if (m.prog) __atomic_store_n(&m.prog->peakBytes, (int64_t)m.peak, __ATOMIC_RELAXED);
    }
    return r + kHdr;
}
inline char* xstrndup(const char* s, size_t n) {
    char* d = (char*)xmalloc(n + 1);
    if (d) { memcpy(d, s, n); d[n] = 0; }
    return d;
}
inline char* xstrdup(const char* s) { return xstrndup(s, strlen(s)); }

// zlib through the tracked allocator: z.zalloc = zAlloc; z.zfree = zFree.
inline voidpf zAlloc(voidpf, uInt items, uInt size) {
    return (size_t)items * size / size == items ? xmalloc((size_t)items * size) : nullptr;
}
inline void zFree(voidpf, voidpf p) { xfree(p); }

// ---- POD containers --------------------------------------------------------------
template <class T>
struct Vec {
    T* p = nullptr;
    size_t n = 0, cap = 0;
    bool reserve(size_t c) {
        if (c <= cap) return true;
        size_t nc = cap ? cap : 8;
        while (nc < c) nc = nc * 2;
        T* q = (T*)xrealloc(p, nc * sizeof(T));
        if (!q) return false;
        p = q;
        cap = nc;
        return true;
    }
    bool push(const T& v) {
        if (n == cap && !reserve(n + 1)) return false;
        p[n++] = v;
        return true;
    }
    bool resize(size_t m) {  // new items are zeroed
        if (!reserve(m)) return false;
        if (m > n) memset((void*)(p + n), 0, (m - n) * sizeof(T));
        n = m;
        return true;
    }
    T& operator[](size_t i) { return p[i]; }
    const T& operator[](size_t i) const { return p[i]; }
    T& back() { return p[n - 1]; }
    void clear() { n = 0; }
    void release() {
        xfree(p);
        p = nullptr;
        n = cap = 0;
    }
};

// Stable merge sort, like Python's list.sort. less(a, b): a sorts before b.
// Returns false when the scratch buffer cannot be allocated.
template <class T, class Less>
bool sortStable(T* a, size_t n, Less less) {
    if (n < 2) return true;
    if (n <= 16) {
        for (size_t i = 1; i < n; ++i) {
            T v = a[i];
            size_t k = i;
            while (k > 0 && less(v, a[k - 1])) { a[k] = a[k - 1]; --k; }
            a[k] = v;
        }
        return true;
    }
    T* tmp = (T*)xmalloc(n * sizeof(T));
    if (!tmp) return false;
    for (size_t w = 1; w < n; w *= 2) {
        for (size_t lo = 0; lo < n; lo += 2 * w) {
            size_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, i = lo, j = mid, k = lo;
            while (i < mid && j < hi) tmp[k++] = less(a[j], a[i]) ? a[j++] : a[i++];
            while (i < mid) tmp[k++] = a[i++];
            while (j < hi) tmp[k++] = a[j++];
        }
        memcpy((void*)a, tmp, n * sizeof(T));
    }
    xfree(tmp);
    return true;
}

// A growable byte string (also used for text).
struct Bytes {
    uint8_t* p = nullptr;
    size_t n = 0, cap = 0;
    bool reserve(size_t c) {
        if (c <= cap) return true;
        size_t nc = cap ? cap : 64;
        while (nc < c) nc = nc * 2;
        uint8_t* q = (uint8_t*)xrealloc(p, nc);
        if (!q) return false;
        p = q;
        cap = nc;
        return true;
    }
    bool add(const void* d, size_t k) {
        if (!reserve(n + k + 1)) return false;
        memcpy(p + n, d, k);
        n += k;
        p[n] = 0;  // always NUL-terminated for text use
        return true;
    }
    bool add(const char* s) { return add(s, strlen(s)); }
    bool addc(char c) { return add(&c, 1); }
    bool addf(const char* fmt, ...) {
        char buf[512];
        va_list a;
        va_start(a, fmt);
        int k = vsnprintf(buf, sizeof buf, fmt, a);
        va_end(a);
        return k >= 0 && (size_t)k < sizeof buf && add(buf, (size_t)k);
    }
    const char* c_str() const { return p ? (const char*)p : ""; }
    void release() {
        xfree(p);
        p = nullptr;
        n = cap = 0;
    }
};

}  // namespace obey
