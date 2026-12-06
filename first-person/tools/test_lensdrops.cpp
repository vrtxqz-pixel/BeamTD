// v96: the drops on the lens (native/lensdrops.h, after raindrop-fx). Stopped in the rain: the big drops slide down
// in jerks and leave trails, the tiny ones stay, drops merge, some run off the bottom. Driving: they hold and shake,
// then run out from the centre off the screen, the big ones first, the tiny ones only fast; stopping again, gravity.
// Air across the lens; looking straight down; under a roof; the same each run; the caps; the cost.
#include "../native/lensdrops.h"
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <map>

static int fails = 0;
static void check(bool ok, const char* fmt, ...) {
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    printf("%-110s %s\n", buf, ok ? "ok" : "FAIL");
    if (!ok) ++fails;
}

struct Pos { float x, y, r; };
static std::map<uint32_t, Pos> where(const ldrop::Sim& s) {
    std::map<uint32_t, Pos> m;
    for (int i = 0; i < s.n; ++i) m[s.d[i].id] = {s.d[i].x, s.d[i].y, ldrop::radius(s.d[i])};
    return m;
}
static void run(ldrop::Sim& s, const ldrop::Input& in, float secs, float dt = 1.0f / 60.0f) {
    for (float t = 0; t < secs - 1e-4f; t += dt) ldrop::step(s, in, dt);
}

int main() {
    const float A = 2400.0f / 1080.0f;
    static ldrop::Sim s;
    ldrop::Input in;
    in.aspect = A;

    // ---- stopped in heavy rain, a level camera ----
    in.rain = 1;
    run(s, in, 10);
    ldrop::Stats st = ldrop::stats(s, A);
    check(st.big >= 10 && st.tiny >= 60, "stopped, 10 s of heavy rain: %d drops and %d tiny droplets on the lens", st.big, st.tiny);
    const auto at10 = where(s);
    const int merges0 = s.merges, trails0 = s.trails;
    // one big drop's path, a step at a time: jerks (runs and stops)
    uint32_t follow = 0;  // the biggest drop in the upper half
    float fr = 0;
    for (int i = 0; i < s.n; ++i)
        if (s.d[i].y > 0.5f && ldrop::radius(s.d[i]) > fr) fr = ldrop::radius(s.d[i]), follow = s.d[i].id;
    int runs = 0, stops = 0;
    float lastY = -1;
    for (int k = 0; k < 120; ++k) {
        ldrop::step(s, in, 1.0f / 60.0f);
        for (int i = 0; i < s.n; ++i)
            if (s.d[i].id == follow) {
                if (lastY >= 0) (lastY - s.d[i].y > 1e-4f ? runs : stops) += 1;
                lastY = s.d[i].y;
            }
    }
    const auto at12 = where(s);
    int down = 0, up = 0, tinyStill = 0, tinyBoth = 0, goneLow = 0;
    for (const auto& kv : at10) {
        auto it = at12.find(kv.first);
        if (it == at12.end()) {
            goneLow += kv.second.y < 0.12f && kv.second.r > ldrop::kRTiny;
            continue;
        }
        const float dy = it->second.y - kv.second.y, dx = it->second.x - kv.second.x;
        if (kv.second.r <= ldrop::kRTiny && it->second.r <= ldrop::kRTiny) {
            ++tinyBoth;
            tinyStill += dx * dx + dy * dy < 1e-8f;
        }
        if (dx * dx + dy * dy > 0.01f * 0.01f) (dy < 0 ? down : up) += 1;
    }
    check(down >= 3 && up * 20 <= down + up, "the drops that moved 1 %% of the height in 2 s went down: %d down, %d up", down, up);
    check(runs >= 5 && stops >= 5, "a big drop slides in jerks (stick-slip): %d steps running, %d held", runs, stops);
    check(tinyBoth >= 30 && tinyStill * 10 >= tinyBoth * 9, "the tiny droplets stay where they landed: %d of %d", tinyStill, tinyBoth);
    check(s.trails > trails0 && s.merges > merges0, "running drops leave trails (%d) and drops merge (%d) in 2 s", s.trails - trails0, s.merges - merges0);
    run(s, in, 8);
    const auto at20 = where(s);
    for (const auto& kv : at12)
        goneLow += kv.second.r > ldrop::kRTiny && kv.second.y < 0.2f && !at20.count(kv.first);
    check(goneLow >= 1, "some ran off the bottom in 10 s (%d)", goneLow);

    // ---- driving: the air only (no gravity), seeded drops at rest ----
    in = ldrop::Input();
    in.aspect = A;
    in.gx = in.gy = 0;
    ldrop::seed(s, 40, 150, A, 60);
    auto rest = where(s);
    in.head = 4;  // 14 km/h
    run(s, in, 2);
    st = ldrop::stats(s, A);
    float mean = 0;
    int cnt = 0;
    const auto held = where(s);
    for (const auto& kv : rest) {
        auto it = held.find(kv.first);
        if (it == held.end() || kv.second.r <= ldrop::kRTiny) continue;
        mean += hypotf(it->second.x - kv.second.x, it->second.y - kv.second.y), ++cnt;
    }
    mean /= cnt ? cnt : 1;
    check(mean < 0.01f && st.wob > 0.01f, "14 km/h: the drops hold (moved %.4f of the height on average) and shake a little (%.3f of their radius)", mean, st.wob);
    in.head = 12;  // 43 km/h
    rest = where(s);
    run(s, in, 2);
    auto now = where(s);
    int out = 0, in_ = 0, bigN = 0, tinyStay = 0, tinyN = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        const float d0 = hypotf(kv.second.x - A / 2, kv.second.y - 0.5f);
        if (kv.second.r <= ldrop::kRTiny) {
            ++tinyN;
            tinyStay += it != now.end() && hypotf(it->second.x - kv.second.x, it->second.y - kv.second.y) < 0.005f;
            continue;
        }
        ++bigN;
        if (it == now.end()) {
            ++out;  // ran off
            continue;
        }
        const float d1 = hypotf(it->second.x - A / 2, it->second.y - 0.5f);
        if (d1 > d0 + 0.02f) ++out;
        if (d1 < d0 - 0.02f) ++in_;
    }
    check(out * 10 >= bigN * 6 && in_ * 10 <= bigN, "43 km/h: the drops spread out: %d of %d ran outward or off, %d inward", out, bigN, in_);
    check(tinyStay * 10 >= tinyN * 7, "43 km/h: the tiny droplets mostly hold: %d of %d", tinyStay, tinyN);
    in.head = 30;  // 108 km/h
    rest = where(s);
    run(s, in, 3);
    now = where(s);
    int bigGone = 0, bigThen = 0, tinyMoved = 0, tinyThen = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        if (kv.second.r > ldrop::kRTiny) {
            ++bigThen;
            bigGone += it == now.end();
        } else {
            ++tinyThen;
            tinyMoved += it == now.end() || hypotf(it->second.x - kv.second.x, it->second.y - kv.second.y) > 0.01f;
        }
    }
    check(bigGone * 10 >= bigThen * 8, "108 km/h: the big drops left the screen in 3 s: %d of %d", bigGone, bigThen);
    check(tinyMoved * 10 >= tinyThen * 3, "108 km/h: the tiny droplets go too: %d of %d moved or left", tinyMoved, tinyThen);

    // ---- accelerating from a stop to 90 km/h in 5 s, gravity on: hold and shake, then spread ----
    in = ldrop::Input();
    in.aspect = A;
    ldrop::seed(s, 40, 0, A, 60);
    rest = where(s);
    float wobEarly = 0, wobLate = 0;
    int movedEarly = -1;
    for (int k = 0; k < 300; ++k) {
        in.head = 25.0f * k / 300.0f;
        ldrop::step(s, in, 1.0f / 60.0f);
        if (k == 59) {  // 5 m/s (18 km/h)
            now = where(s);
            movedEarly = 0;
            for (const auto& kv : rest) {
                auto it = now.find(kv.first);
                if (it == now.end()) continue;
                const float d0 = hypotf(kv.second.x - A / 2, kv.second.y - 0.5f), d1 = hypotf(it->second.x - A / 2, it->second.y - 0.5f);
                movedEarly += d1 > d0 + 0.02f;
            }
            wobEarly = ldrop::stats(s, A).wob;
        }
        if (k == 150) wobLate = ldrop::stats(s, A).wob;
    }
    now = where(s);
    int left = 0, outward = 0, moved = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        if (it == now.end()) {
            ++left;
            continue;
        }
        const float dx = it->second.x - kv.second.x, dy = it->second.y - kv.second.y;
        if (dx * dx + dy * dy < 0.03f * 0.03f) continue;
        ++moved;
        outward += dx * (kv.second.x - A / 2) + dy * (kv.second.y - 0.5f) > 0;
    }
    check(movedEarly >= 0 && movedEarly <= 8, "0-18 km/h: they mostly stay (%d of 40 ran outward 2 %% of the height)", movedEarly);
    check(wobLate > wobEarly && wobLate > 0.05f, "then shake more as the air rises (%.3f at 18 km/h, %.3f at 45 km/h)", wobEarly, wobLate);
    check(left >= 24 && outward * 10 >= moved * 8 - 10, "by 90 km/h they spread off the screen: %d of 40 left, %d of %d still on it moved outward", left, outward, moved);
    // and stopping: what is left slides down again
    in.head = 0;
    ldrop::seed(s, 40, 0, A, 60);
    rest = where(s);
    run(s, in, 3);
    now = where(s);
    down = up = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        const float dy = it == now.end() ? -1 : it->second.y - kv.second.y;
        if (fabsf(dy) > 0.01f) (dy < 0 ? down : up) += 1;
    }
    check(down >= 8 && up * 20 <= down, "stopped again: they slide down (%d down, %d up in 3 s)", down, up);

    // ---- air across the lens (a side wind or a turn), no gravity: they go with it ----
    in = ldrop::Input();
    in.aspect = A;
    in.gx = in.gy = 0;
    in.latx = 18;
    ldrop::seed(s, 40, 0, A, 60);
    rest = where(s);
    run(s, in, 1);
    now = where(s);
    int right = 0, leftward = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        const float dx = it == now.end() ? 1 : it->second.x - kv.second.x;
        if (fabsf(dx) > 0.02f) (dx > 0 ? right : leftward) += 1;
    }
    check(right >= 20 && leftward == 0, "air across the lens to the right: %d ran right, %d left", right, leftward);

    // ---- looking straight down, still: nothing pulls them along the lens ----
    in = ldrop::Input();
    in.aspect = A;
    in.gx = in.gy = 0;
    ldrop::seed(s, 40, 0, A, 60);
    rest = where(s);
    run(s, in, 3);
    now = where(s);
    int still = 0;
    for (const auto& kv : rest) {
        auto it = now.find(kv.first);
        still += it != now.end() && hypotf(it->second.x - kv.second.x, it->second.y - kv.second.y) < 0.002f;
    }
    check(still >= 34, "looking straight down: %d of 40 stay put (the rest merged)", still);

    // ---- under a roof: no new drops ----
    in = ldrop::Input();
    in.aspect = A;
    in.rain = 1;
    in.open = false;
    ldrop::seed(s, 0, 0, A, 0);
    run(s, in, 3);
    check(s.n == 0, "under a roof in heavy rain: no drops land (%d)", s.n);

    // ---- the same each run; the caps ----
    static ldrop::Sim a, b;
    in = ldrop::Input();
    in.aspect = A;
    in.rain = 1;
    in.rate = 2.5f;
    bool same = true;
    int most = 0, mostTiny = 0;
    float biggest = 0;
    for (int k = 0; k < 1800; ++k) {
        in.head = 30.0f * (0.5f + 0.5f * sinf(k * 0.004f));
        in.latx = 6.0f * sinf(k * 0.01f);
        ldrop::step(a, in, 1.0f / 60.0f);
        ldrop::step(b, in, 1.0f / 60.0f);
        same = same && a.n == b.n && !memcmp(a.d, b.d, sizeof(ldrop::Drop) * a.n);
        most = a.n > most ? a.n : most;
        mostTiny = ldrop::tinyCount(a) > mostTiny ? ldrop::tinyCount(a) : mostTiny;
        for (int i = 0; i < a.n; ++i) biggest = fmaxf(biggest, ldrop::radius(a.d[i]));
    }
    check(same, "two runs with the same rain and air: the same drops, bit for bit");
    check(most <= ldrop::kMax && mostTiny <= ldrop::kTinyMax + 20 && biggest <= ldrop::kRMax + 1e-6f,
          "30 s of heavy rain and driving: at most %d drops (%d), %d tiny (%d landed, and drops worn down by their trails), radius %.4f (%.3f)", most, ldrop::kMax, mostTiny, ldrop::kTinyMax,
          biggest, ldrop::kRMax);
    static float buf[8 * ldrop::kMax];
    const int np = ldrop::pack(a, buf);
    bool sane = np == a.n;
    for (int i = 0; i < np; ++i) {
        const float* o = buf + 8 * i;
        const float r = ldrop::radius(a.d[i]);
        sane = sane && o[2] > 0 && o[3] > 0 && o[6] >= 0 && o[6] <= 0.9f && fabsf(o[4] * o[4] + o[5] * o[5] - 1) < 1e-3f &&
               fabsf(o[0] - a.d[i].x) <= 0.4f * r + 1e-6f && fabsf(o[1] - a.d[i].y) <= 0.4f * r + 1e-6f;
    }
    check(sane, "drawn: %d drops with their axes, direction and thickness in range, shaking at most 0.4 of a radius", np);

    // ---- the cost: a full lens ----
    in.rate = 3;
    in.head = 10;
    run(a, in, 2);
    auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < 2000; ++k) ldrop::step(a, in, 1.0f / 60.0f);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 2000;
    check(us < 1000, "a step with %d drops: %.1f us on this CPU", a.n, us);

    printf(fails ? "test_lensdrops: %d FAILED\n" : "test_lensdrops: all checks passed\n", fails);
    return fails ? 1 : 0;
}
