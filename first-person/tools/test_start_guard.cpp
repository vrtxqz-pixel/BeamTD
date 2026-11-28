// Desktop test of the start-up switches to VeryLow (native/start_guard.h).
// Build: c++ -std=c++17 tools/test_start_guard.cpp
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <map>
#include <string>

#include "../native/start_guard.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static bool exists(const char* p) { return access(p, F_OK) == 0; }
static void touch(const char* p) { if (FILE* f = fopen(p, "wb")) { fputs("building the deferred renderer", f); fclose(f); } }

int main() {
    char dir[] = "/tmp/test_start_guard_XXXXXX";
    if (!mkdtemp(dir)) { printf("FAIL: mkdtemp\n"); return 1; }
    char guard[256], retry[256];
    snprintf(guard, sizeof guard, "%s/startup-guard.txt", dir);
    snprintf(retry, sizeof retry, "%s/startup-guard-retry.txt", dir);

    CHECK(sg::preflightScore(0.5) == 0.0, "the preflight gives no score, App::init keeps the step");

    CHECK(sg::isGuardProbe(guard, "rb"), "the engine's probe");
    CHECK(!sg::isGuardProbe(guard, "wb"), "the engine writing its guard is left alone");
    CHECK(sg::isGuardProbe("startup-guard.txt", "rb"), "a bare name");
    CHECK(!sg::isGuardProbe("/data/x/my-startup-guard.txt", "rb"), "another file");
    CHECK(!sg::isGuardProbe("/data/x/options.xml", "rb"), "options");
    CHECK(!sg::isGuardProbe(nullptr, "rb") && !sg::isGuardProbe(guard, nullptr), "null");
    char rp[256];
    sg::retryPath(guard, rp, sizeof rp);
    CHECK(!strcmp(rp, retry), "%s", rp);

    sg::Outcome o;
    // Every start finishes: nothing there, nothing left.
    FILE* f = sg::probe(fopen, guard, "rb", &o);
    CHECK(!f && o == sg::CLEAN, "clean start");
    CHECK(!exists(retry), "no marker");

    // One start did not finish (closed during the shader build): built again, step kept.
    touch(guard);
    f = sg::probe(fopen, guard, "rb", &o);
    CHECK(!f && o == sg::RETRY, "the engine sees no guard (%d)", (int)o);
    CHECK(!exists(guard), "guard removed");
    CHECK(exists(retry), "marker written");
    // The retry finished (the engine removed the guard it wrote): the next start is clean.
    f = sg::probe(fopen, guard, "rb", &o);
    CHECK(!f && o == sg::CLEAN, "retry finished");
    CHECK(!exists(retry), "marker cleared");
    // ...so a later unfinished start gets its own retry again.
    touch(guard);
    f = sg::probe(fopen, guard, "rb", &o);
    CHECK(!f && o == sg::RETRY, "a new retry");

    // The retry did not finish either: the engine's own fallback goes ahead, once.
    touch(guard);
    f = sg::probe(fopen, guard, "rb", &o);
    CHECK(f && o == sg::FALLBACK, "two in a row: the engine gets its guard (%d)", (int)o);
    if (f) fclose(f);
    CHECK(!exists(retry), "marker cleared");
    // (the engine removes the guard itself on that path)
    remove(guard);
    f = sg::probe(fopen, guard, "rb", &o);
    CHECK(!f && o == sg::CLEAN, "after the fallback");

    // No marker can be written: the guard counts as before.
    char ro[300];
    snprintf(ro, sizeof ro, "%s/ro", dir);
    mkdir(ro, 0700);
    char roGuard[340];
    snprintf(roGuard, sizeof roGuard, "%s/startup-guard.txt", ro);
    touch(roGuard);
    chmod(ro, 0500);
    if (access(ro, W_OK) == 0) {
        printf("(root: the read-only case is not testable here)\n");
    } else {
        f = sg::probe(fopen, roGuard, "rb", &o);
        CHECK(f && o == sg::FALLBACK, "no marker possible: fallback (%d)", (int)o);
        if (f) fclose(f);
    }
    chmod(ro, 0700);
    remove(roGuard);
    rmdir(ro);
    remove(guard);
    remove(retry);
    rmdir(dir);

    // The Options machine check: what the engine's AutoDetect::update writes, held and filtered.
    struct Reg { std::map<std::string, int> v; } reg;
    auto set = [&](const char* k, int x) { reg.v[k] = x; };
    auto put = [&](sg::CheckWrites& c, const char* k, int x) { if (!c.hold(k, strlen(k), x)) set(k, x); };
    auto player = [&] {
        reg.v.clear();
        set("options.gfx.raytracing", 1); set("options.gfx.quality", 3); set("options.gfx.renderscale", 75);
        set("options.perf.memory", 3); set("options.perf.processor", 2); set("options.extra.physics", 1);
        set("options.perf.autodetect", 1);
    };
    sg::CheckWrites c;
    put(c, "options.gfx.quality", 0);
    CHECK(reg.v["options.gfx.quality"] == 0, "outside the check, writes go straight through");

    // The 20 s timeout branch, in the engine's order.
    player();
    c.begin();
    put(c, "options.perf.processor", 1); put(c, "options.gfx.quality", 1); put(c, "options.perf.memory", 0);
    put(c, "options.extra.physics", 0); put(c, "options.gfx.raytracing", 0); put(c, "options.gfx.renderscale", 25);
    put(c, "options.perf.autodetect", 1);
    CHECK(reg.v["options.gfx.raytracing"] == 1, "held while the check runs");
    CHECK(c.end(set) == sg::CHECK_TIMEOUT, "timeout recognised");
    CHECK(reg.v["options.gfx.raytracing"] == 1 && reg.v["options.gfx.quality"] == 3 && reg.v["options.gfx.renderscale"] == 75 &&
          reg.v["options.perf.memory"] == 3 && reg.v["options.perf.processor"] == 2 && reg.v["options.extra.physics"] == 1,
          "the timeout's minimum profile is not saved");
    CHECK(reg.v["options.perf.autodetect"] == 2, "marked as skipped, so it is not offered again");
    CHECK(!c.active, "the check has ended");

    // A finished check (applyResults + finish) is saved, but never below Low.
    player();
    c.begin();
    put(c, "options.perf.processor", 3); put(c, "options.gfx.quality", 2); put(c, "options.perf.memory", 3);
    put(c, "options.perf.streaming", 0); put(c, "options.gfx.renderscale", 50); put(c, "options.perf.autodetect", 1);
    CHECK(c.end(set) == sg::CHECK_KEPT, "results");
    CHECK(reg.v["options.gfx.quality"] == 2 && reg.v["options.gfx.renderscale"] == 50 && reg.v["options.perf.processor"] == 3 &&
          reg.v["options.gfx.raytracing"] == 1 && reg.v["options.perf.autodetect"] == 1, "results saved, ray tracing untouched");
    player();
    c.begin();
    put(c, "options.gfx.quality", 0); put(c, "options.gfx.renderscale", 50);
    c.end(set);
    CHECK(reg.v["options.gfx.quality"] == 3 && reg.v["options.gfx.renderscale"] == 50, "a VeryLow result keeps the player's step");

    c.begin();
    CHECK(c.end(set) == sg::CHECK_NONE, "a frame with no writes");

    // libc++ strings as the engine passes them.
    unsigned char shortStr[24] = {(unsigned char)(19 << 1)};
    memcpy(shortStr + 1, "options.gfx.quality", 19);
    size_t len = 0;
    const char* p = sg::lcxxView(shortStr, &len);
    CHECK(len == 19 && !strncmp(p, "options.gfx.quality", len), "short string");
    const char* longKey = "options.perf.autodetect";
    size_t longStr[3] = {(strlen(longKey) + 1) | 1, strlen(longKey), (size_t)longKey};
    p = sg::lcxxView(longStr, &len);
    CHECK(len == 23 && p == longKey, "long string");
    printf("start guard: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
