// Ours: the player's Graphics step survives the start. App::init has two switches to the
// VeryLow mesh renderer (Es2Scene), and both also write options.gfx.quality = 0 over the
// step the player chose, so ray tracing stays off from then on:
//  - a 0.5 s GPU preflight (AutoDetect::quickGpuScore) scoring under veryLowGpuScore (5000).
//    It runs while AutoDetect::needed(): until the Options check stores this device's id,
//    and the shipped options.xml holds the developer's PC. A warm phone or a busy start
//    scores low once and the step is gone.
//  - startup-guard.txt still there from a start that did not finish building the deferred
//    renderer (written before VoxelRenderer::init, removed after ExposurePass::init). Closing
//    the app during the first, slow shader build after an update leaves it too.
// No preflight, then, and the guard counts only when two starts in a row did not finish:
// a renderer that really crashes a device still ends up on VeryLow.
#pragma once
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace sg {

const char kGuard[] = "startup-guard.txt";
const char kRetry[] = "startup-guard-retry.txt";

// AutoDetect::quickGpuScore for App::init: no score, so it keeps the saved step.
inline double preflightScore(double) { return 0.0; }

// App::init's probe of its guard: fopen("<writable dir>/startup-guard.txt", "rb").
inline bool isGuardProbe(const char* path, const char* mode) {
    if (!path || !mode || mode[0] != 'r') return false;
    size_t n = strlen(path), k = sizeof kGuard - 1;
    return n >= k && !strcmp(path + n - k, kGuard) && (n == k || path[n - k - 1] == '/');
}

// The marker beside the guard: "this start is the one retry".
inline void retryPath(const char* guard, char* out, size_t cap) {
    int dir = (int)(strlen(guard) - (sizeof kGuard - 1));
    snprintf(out, cap, "%.*s%s", dir, guard, kRetry);
}

enum Outcome { CLEAN, RETRY, FALLBACK };

// Answers the probe. CLEAN: no guard, the last start finished. RETRY: one start did not -
// the guard goes and the chosen renderer is built again. FALLBACK: the retry did not finish
// either (or the marker cannot be written) - the engine's own VeryLow fallback goes ahead.
// Returns what the engine's fopen returns (nullptr: no guard).
typedef FILE* (*Fopen)(const char*, const char*);
inline FILE* probe(Fopen real, const char* path, const char* mode, Outcome* outcome) {
    char retry[1024];
    retryPath(path, retry, sizeof retry);
    FILE* f = real(path, mode);
    if (!f) {
        remove(retry);
        *outcome = CLEAN;
        return nullptr;
    }
    if (access(retry, F_OK) != 0) {
        if (FILE* r = real(retry, "wb")) {
            fclose(r);
            fclose(f);
            remove(path);
            *outcome = RETRY;
            return nullptr;
        }
    }
    remove(retry);
    *outcome = FALLBACK;
    return f;
}

// ---- the Options machine check (AutoDetect::update, v61) --------------------
// When the check has run for more than 20 s (app sent to the background, a slow first
// shader build) the engine saves a "safe minimum" instead of results: processor Low,
// Graphics Low, memory VeryLow, physics off, ray tracing OFF, render scale 25% on phones,
// autodetect 1 + this phone's id - so the check never runs again and ray tracing stays
// off until the game data is cleared. Its normal result can also pick Graphics VeryLow.
// While AutoDetect::update runs, the engine's Registry::setInt calls are held here and
// written when it returns: a held options.gfx.raytracing means the timeout (only that
// branch writes it), so nothing is written except autodetect 2 (as the Skip button);
// otherwise everything is written except a Graphics step below Low.
const char kRayTracing[] = "options.gfx.raytracing";
const char kQuality[] = "options.gfx.quality";
const char kAutoDetect[] = "options.perf.autodetect";

enum CheckResult { CHECK_NONE, CHECK_KEPT, CHECK_TIMEOUT };

struct CheckWrites {
    struct W { char key[64]; int value; };
    bool active = false;
    int n = 0;
    W w[16];

    void begin() { active = true; n = 0; }
    // true: held, the caller does not write it now.
    bool hold(const char* key, size_t len, int value) {
        if (!active || !key || len >= sizeof w[0].key || n >= (int)(sizeof w / sizeof w[0])) return false;
        memcpy(w[n].key, key, len);
        w[n].key[len] = 0;
        w[n].value = value;
        ++n;
        return true;
    }
    bool held(const char* key) const {
        for (int i = 0; i < n; ++i) if (!strcmp(w[i].key, key)) return true;
        return false;
    }
    // set(key, value) writes to the registry.
    template <typename Set> CheckResult end(Set set) {
        active = false;
        if (n == 0) return CHECK_NONE;
        int count = n;
        n = 0;
        for (int i = 0; i < count; ++i) {
            if (!strcmp(w[i].key, kRayTracing)) {
                set(kAutoDetect, 2);
                return CHECK_TIMEOUT;
            }
        }
        for (int i = 0; i < count; ++i) {
            if (!strcmp(w[i].key, kQuality) && w[i].value < 1) continue;
            set(w[i].key, w[i].value);
        }
        return CHECK_KEPT;
    }
};

// libc++ std::string (default ABI, little endian): short mode is {size << 1, chars...},
// long mode {capacity | 1, size, data}.
inline const char* lcxxView(const void* s, size_t* len) {
    const unsigned char* b = (const unsigned char*)s;
    if (b[0] & 1) {
        const size_t* l = (const size_t*)s;
        *len = l[1];
        return (const char*)l[2];
    }
    *len = b[0] >> 1;
    return (const char*)b + 1;
}

}  // namespace sg
