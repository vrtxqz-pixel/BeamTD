// Drops on the lens (v96), after raindrop-fx (github.com/SardineFish/raindrop-fx, MIT License, Copyright (c) 2021
// SardineFish; its idea, not its code): a drop lands spread out and draws together; it sticks, and slides down in
// stick-slip jerks once heavy enough (its grip drawn afresh every 0.1-0.4 s), leaving a trail of small drops; drops
// that touch merge; tiny droplets stay where they land until a running drop sweeps them up.
// Ours: the air. Driving into where the lens looks, the air meets it head-on and flows out from its centre, faster
// further out: the drops hold and shake, then run outward off the screen, the big ones first (the push grows with
// a drop's face, its grip with its edge), the tiny ones only fast. Air across the lens (turning, a side wind)
// pushes them sideways. Stopping, gravity has them again.
// Lens units: the picture's height is 1, x from 0 to its aspect, y up from its bottom. No GL here
// (tools/test_lensdrops.cpp); rain_gl.h draws them.
#pragma once
#include <math.h>  // the C headers: the shim includes this deep in its own file (as weather.h)
#include <stdint.h>
#include <string.h>

namespace ldrop {

const int kMax = 400;           // drops of every size
const int kTinyMax = 320;       // tiny droplets at most (room kept for the big ones)
const float kG = 1.6f;          // gravity along a level lens, heights/s^2
const float kRRef = 0.012f;     // a big new drop's radius at most
const float kHold = 4.0f;       // the grip at most, in g, of a kRRef drop (raindrop-fx's maxResistance); r^-2 for others
const float kHoldMin = 0.1f;    // and at least this share of it: a small drop never slides by itself, a tiny one only blown
const float kAir = kG / 36.0f;  // the air's push per (m/s of flow over the lens)^2: gravity's at 6 m/s (22 km/h)
const float kAirLat = kAir * 0.5f;  // the same for air across the lens
const float kLensR = 0.6f;      // the flow over the lens d from its centre: the head-on air times d / kLensR, then all of it
const float kRTiny = 0.0045f;   // tiny droplets: this radius at most
const float kRMin = 0.0018f;    // gone below this (dried up)
const float kRMax = 0.035f;     // merged drops no bigger
const float kEvap = 3e-7f;      // mass (heights^2) a drop loses a second
const float kPeak = 42.0f;      // its thickness drawn: kPeak times its radius (a drop's cap is as high as it is wide)
const float kSprite = 1.33f;    // the bump it draws reaches this times its radius (cut at rain_gl.h's threshold)
const float kCell = 0.07f;      // the merge grid's cell (more than twice kRMax times the merge reach)
const int kCells = 1024;

struct Drop {
    float x, y, m;          // centre, mass (its radius squared)
    float s, dx, dy;        // speed along (dx, dy), heights/s
    float grip, shift;      // this spell's grip (heights/s^2) and meander (a share of its speed across its motion)
    float next;             // when the grip is drawn afresh (the sim's time)
    float spread;           // the landing's spread (wider than its mass), shrinking
    float tx, ty, trail;    // where it last left a trail drop, and after how far the next one
    float wob, ph, hz;      // shaking: amplitude (a share of its radius), phase, frequency
    float air;              // the air's push on it at the last step (heights/s^2)
    float age;
    uint32_t id, parent;    // parent: the drop that left it (0: none); the two never merge
};

struct Input {
    float aspect = 2400.0f / 1080.0f;  // the picture's width / height
    float rain = 0;                    // 0..1
    float rate = 1;                    // how much of the rain reaches the lens (facing it, speed): times the spawn rate
    bool open = true;                  // new drops land (not under a roof)
    float gx = 0, gy = -1;             // the world's down along the lens (its right, its up; length: the tilt's cos)
    float head = 0;                    // m/s of air meeting the lens head-on
    float latx = 0, laty = 0;          // m/s of air across it (right, up)
};

struct Stats {
    int big = 0, tiny = 0, moving = 0;
    float meanY = 0, meanRad = 0, wob = 0;  // the big drops': height, distance from the centre, shaking (of its radius)
    double down = 0, up = 0, out = 0, in = 0;  // Sim's, so far
};

struct Sim {
    Drop d[kMax];
    int n = 0;
    uint32_t seed = 12345u, ids = 0;
    double t = 0;
    float carryBig = 0, carryTiny = 0;
    float quiet = 0;              // no new drops for this long (s): the harness's own drops
    int merges = 0, trails = 0;   // so far
    double down = 0, up = 0, out = 0, in = 0;  // so far: how far the drops (not the tiny ones) ran down, up, outward, in
    int cell[kCells], link[kMax];
};

inline float rnd(Sim& s) {
    s.seed = s.seed * 1664525u + 1013904223u;
    return (float)(s.seed >> 8) * (1.0f / 16777216.0f);
}
inline float urange(Sim& s, float a, float b) { return a + (b - a) * rnd(s); }
inline float radius(const Drop& d) { return sqrtf(fmaxf(d.m, 0.0f)); }
inline float smooth01(float a, float b, float x) {
    float t = (x - a) / (b - a);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}
// the most a drop of radius r can be held by (heights/s^2)
inline float gripMax(float r) { return kHold * kG * (kRRef * kRRef) / fmaxf(r * r, 1e-8f); }

inline Drop* add(Sim& s, float x, float y, float r, uint32_t parent) {
    if (s.n >= kMax) return nullptr;
    Drop& d = s.d[s.n++];
    memset(&d, 0, sizeof d);
    d.x = x, d.y = y, d.m = r * r;
    d.dy = -1;
    d.next = (float)s.t;                // its grip drawn at its first step
    d.spread = parent ? 0.1f : 0.5f;    // raindrop-fx's initialSpread; a trail drop barely
    d.tx = x, d.ty = y;
    d.trail = urange(s, 0.015f, 0.028f);
    d.ph = urange(s, 0.0f, 6.2832f);
    d.hz = urange(s, 11.0f, 19.0f);
    d.id = ++s.ids ? s.ids : ++s.ids;   // 0 is "none"
    d.parent = parent;
    return &d;
}

inline int tinyCount(const Sim& s) {
    int k = 0;
    for (int i = 0; i < s.n; ++i) k += radius(s.d[i]) <= kRTiny;
    return k;
}

// The harness: the lens holds just these drops (big ones of the spawn's sizes, tiny ones) for `quiet` seconds
inline void seed(Sim& s, int big, int tiny, float aspect, float quiet) {
    s.n = 0;
    s.seed = 12345u;
    s.carryBig = s.carryTiny = 0;
    s.quiet = quiet;
    for (int i = 0; i < big; ++i) {
        const float x = rnd(s) * aspect, y = 0.08f + 0.84f * rnd(s), u = rnd(s);
        add(s, x, y, 0.007f + 0.009f * u, 0);
    }
    for (int i = 0; i < tiny && s.n < kMax; ++i) {
        const float x = rnd(s) * aspect, y = rnd(s), r = urange(s, 0.0022f, kRTiny);
        add(s, x, y, r, 0);
    }
    for (int i = 0; i < s.n; ++i) s.d[i].spread = 0, s.d[i].age = 1;
}

inline void spawn(Sim& s, const Input& in, float dt) {
    if (in.rain <= 0 || !in.open || s.quiet > 0) return;
    const float k = in.rain * in.rate;
    s.carryBig += 9.0f * k * dt;    // raindrop-fx: one every 0.1 s
    s.carryTiny += 45.0f * k * dt;
    while (s.carryBig >= 1) {
        s.carryBig -= 1;
        const float x = rnd(s) * in.aspect, y = rnd(s), u = rnd(s);
        add(s, x, y, 0.006f + 0.008f * u, 0);
    }
    int tiny = -1;
    while (s.carryTiny >= 1) {
        s.carryTiny -= 1;
        if (tiny < 0) tiny = tinyCount(s);
        if (tiny >= kTinyMax || s.n >= kMax - 24) continue;
        const float x = rnd(s) * in.aspect, y = rnd(s), r = urange(s, 0.0022f, kRTiny);
        add(s, x, y, r, 0);
        ++tiny;
    }
}

inline void merge(Drop& big, Drop& small) {
    const float m = big.m + small.m;
    const float vx = (big.m * big.s * big.dx + small.m * small.s * small.dx) / m;
    const float vy = (big.m * big.s * big.dy + small.m * small.s * small.dy) / m;
    big.x = (big.m * big.x + small.m * small.x) / m;
    big.y = (big.m * big.y + small.m * small.y) / m;
    big.m = fminf(m, kRMax * kRMax);
    big.s = sqrtf(vx * vx + vy * vy);
    if (big.s > 1e-6f) big.dx = vx / big.s, big.dy = vy / big.s;
    big.spread = fmaxf(big.spread, 0.12f);  // it wobbles into its new shape
    big.wob = fmaxf(big.wob, small.wob);
    small.m = 0;
}

inline void step(Sim& s, const Input& in, float dt) {
    dt = dt < 0 ? 0 : (dt > 0.1f ? 0.1f : dt);
    s.t += dt;
    if (s.quiet > 0) s.quiet -= dt;
    const float aspect = fminf(fmaxf(in.aspect, 0.5f), 4.0f);
    Input inA = in;
    inA.aspect = aspect;
    spawn(s, inA, dt);
    const float cx = aspect * 0.5f, cy = 0.5f;
    const float lat = sqrtf(in.latx * in.latx + in.laty * in.laty);
    const float head = fmaxf(in.head, 0.0f);
    const float shrink = powf(0.01f, dt);  // raindrop-fx's shrinkRate, a second
    const float shake = 0.08f * smooth01(1.5f, 12.0f, head + lat);  // the car's own
    const int n0 = s.n;
    for (int i = 0; i < n0; ++i) {
        Drop& d = s.d[i];
        d.age += dt;
        const float r = radius(d);
        // the air on it: the head-on flow out from the lens's centre, faster further out, and the flow across it
        const float ox = d.x - cx, oy = d.y - cy, od = sqrtf(ox * ox + oy * oy);
        const float vs = head * fminf(od / kLensR, 1.0f);
        float ax = 0, ay = 0;
        if (od > 1e-5f) ax = kAir * vs * vs * ox / od, ay = kAir * vs * vs * oy / od;
        ax += kAirLat * lat * in.latx, ay += kAirLat * lat * in.laty;
        d.air = sqrtf(ax * ax + ay * ay);
        const float fx = kG * in.gx + ax, fy = kG * in.gy + ay, f = sqrtf(fx * fx + fy * fy);
        const float gm = gripMax(r);
        if (s.t >= d.next) {  // raindrop-fx's randomMotion
            d.next = (float)s.t + urange(s, 0.1f, 0.4f);
            d.grip = (kHoldMin + (1.0f - kHoldMin) * rnd(s)) * gm;
            d.shift = urange(s, -0.1f, 0.1f);
        }
        // stick-slip along the push: it runs while the push beats this spell's grip, else slows to a stop
        d.s += (f - d.grip) * dt;
        if (d.s < 0) d.s = 0;
        d.s = fminf(d.s, 0.6f + 0.1f * f);
        if (f > 1e-6f) d.dx = fx / f, d.dy = fy / f;
        const float x0 = d.x, y0 = d.y;
        d.x += (d.dx - d.dy * d.shift) * d.s * dt;
        d.y += (d.dy + d.dx * d.shift) * d.s * dt;
        if (r > kRTiny) {
            const float mx = d.x - x0, my = d.y - y0, rad = od > 1e-4f ? (mx * ox + my * oy) / od : 0.0f;
            (my < 0 ? s.down : s.up) += fabsf(my);
            (rad > 0 ? s.out : s.in) += fabsf(rad);
        }
        // shaking: the air's push against the most it could be held by, and the car's own shake
        const float want = 0.3f * smooth01(0.02f, 0.35f, d.air / gm) + shake;
        d.wob += (want - d.wob) * fminf(1.0f, dt * 5.0f);
        d.spread *= shrink;
        // a trail drop left behind every 1.5-2.8 % of the height it runs (raindrop-fx's split)
        if (r > 0.0065f) {
            const float mx = d.x - d.tx, my = d.y - d.ty;
            if (mx * mx + my * my > d.trail * d.trail) {
                const float cr = r * urange(s, 0.22f, 0.4f), side = urange(s, -0.3f, 0.3f) * r;
                const float px = d.x - d.dx * r * 0.7f - d.dy * side, py = d.y - d.dy * r * 0.7f + d.dx * side;
                if (cr >= 0.0022f && (cr > kRTiny || tinyCount(s) < kTinyMax) && add(s, px, py, cr, d.id)) {  // d stays s.d[i]
                    d.m -= cr * cr;
                    ++s.trails;
                }
                d.tx = d.x, d.ty = d.y;
                d.trail = urange(s, 0.015f, 0.028f);
            }
        }
        d.m -= kEvap * dt;
    }
    // drops that touch merge: the bigger takes the smaller (raindrop-fx's collisionUpdate), on a grid
    const int cols = (int)(aspect / kCell) + 3, rows = (int)(1.0f / kCell) + 3;
    for (int c = 0; c < cols * rows; ++c) s.cell[c] = -1;
    auto cellOf = [&](const Drop& d, int* ci, int* cj) {
        int a = (int)floorf(d.x / kCell) + 1, b = (int)floorf(d.y / kCell) + 1;
        *ci = a < 0 ? 0 : (a >= cols ? cols - 1 : a);
        *cj = b < 0 ? 0 : (b >= rows ? rows - 1 : b);
    };
    for (int i = 0; i < s.n; ++i) {
        int ci, cj;
        cellOf(s.d[i], &ci, &cj);
        s.link[i] = s.cell[cj * cols + ci];
        s.cell[cj * cols + ci] = i;
    }
    for (int i = 0; i < s.n; ++i) {
        if (s.d[i].m <= 0) continue;
        int ci, cj;
        cellOf(s.d[i], &ci, &cj);
        for (int dj = -1; dj <= 1 && s.d[i].m > 0; ++dj)
            for (int di = -1; di <= 1 && s.d[i].m > 0; ++di) {
                const int a = ci + di, b = cj + dj;
                if (a < 0 || b < 0 || a >= cols || b >= rows) continue;
                for (int j = s.cell[b * cols + a]; j >= 0 && s.d[i].m > 0; j = s.link[j]) {
                    Drop &p = s.d[i], &q = s.d[j];
                    if (j == i || q.m <= 0) continue;
                    if (p.id == q.parent || q.id == p.parent || (p.parent && p.parent == q.parent)) continue;
                    const float reach = (radius(p) + radius(q)) * 0.9f, ex = p.x - q.x, ey = p.y - q.y;
                    if (ex * ex + ey * ey >= reach * reach) continue;
                    if (p.m >= q.m) merge(p, q);
                    else merge(q, p);
                    ++s.merges;
                }
            }
    }
    // gone: dried up, merged, or off the lens
    int k = 0;
    for (int i = 0; i < s.n; ++i) {
        const Drop& d = s.d[i];
        const float r = radius(d), e = 2 * r;
        if (d.m < kRMin * kRMin || d.x < -e || d.x > aspect + e || d.y < -e || d.y > 1 + e) continue;
        s.d[k++] = d;
    }
    s.n = k;
}

inline Stats stats(const Sim& s, float aspect) {
    Stats st;
    for (int i = 0; i < s.n; ++i) {
        const Drop& d = s.d[i];
        if (d.s > 0.02f) ++st.moving;
        if (radius(d) <= kRTiny) {
            ++st.tiny;
            continue;
        }
        ++st.big;
        st.meanY += d.y;
        st.meanRad += sqrtf((d.x - aspect * 0.5f) * (d.x - aspect * 0.5f) + (d.y - 0.5f) * (d.y - 0.5f));
        st.wob += d.wob;
    }
    if (st.big) st.meanY /= st.big, st.meanRad /= st.big, st.wob /= st.big;
    st.down = s.down, st.up = s.up, st.out = s.out, st.in = s.in;
    return st;
}

// Each drop as drawn, 8 floats: its centre (with its shaking), its sprite's half axes along and across its major
// axis, that axis (unit), its peak thickness (kPeak r, faded in as it lands), its radius
inline int pack(const Sim& s, float* out) {
    for (int i = 0; i < s.n; ++i) {
        const Drop& d = s.d[i];
        const float r = radius(d);
        const float ph = (float)fmod(s.t * 6.2831853 * d.hz, 6.2831853) + d.ph;
        const float w = d.wob * r;
        // longer along its run (raindrop-fx's velocitySpread), or along the push while it is held
        const float run = 0.29f * atanf(d.s * 6.0f) + 0.2f * smooth01(0.05f, 0.6f, d.air / gripMax(r));
        const float quiver = 1.0f + 0.4f * d.wob * sinf(ph * 2.1f);
        const float sp = kSprite * r * (1.0f + d.spread);
        float* o = out + 8 * i;
        o[0] = d.x + w * sinf(ph);
        o[1] = d.y + 0.7f * w * sinf(ph * 1.37f + 1.0f);
        o[2] = sp * (1.0f + run) * quiver;
        o[3] = sp / ((1.0f + 0.5f * run) * quiver);
        o[4] = d.dx, o[5] = d.dy;
        o[6] = fminf(0.9f, kPeak * r) * smooth01(0.0f, 0.06f, d.age) / ((1.0f + d.spread) * (1.0f + d.spread));
        o[7] = r;
    }
    return s.n;
}

}  // namespace ldrop
