// Time of day: the sun or moon, the light and the sky for an hour, a compass heading and a sun height.
//
// Engine independent (tools/test_daylight.cpp); native/daylight_glue.h writes the result into the
// level's environment and native/daylight_gl.h renders the sky into the engine's sky cubemap.
//
// The sun moves on a great circle: it rises on the left of the heading (facing it), stands
// `height` degrees up on the heading at noon and sets on the right, as at a latitude of 90 - height
// at an equinox. After dusk the moon (opposite the sun, a full moon) lights the level instead.
// The sky is single scattering in a Rayleigh + Mie atmosphere (Nishita), the same function as the
// GLSL in skyGlsl(): the sky, the light's colour (the sun through the air), the ambient light (the
// sky averaged over the upper hemisphere) and the fog colour (the sky at the horizon) all come from
// it, so the sky matches the light.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace dl {

struct V3 { float x, y, z; };
inline V3 v3(float x, float y, float z) { return V3{x, y, z}; }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline V3 mul(V3 a, V3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline float len(V3 a) { return sqrtf(dot(a, a)); }
inline V3 unit(V3 a) { float l = len(a); return l > 1e-12f ? a * (1.0f / l) : v3(0, 1, 0); }
inline V3 vexp(V3 a) { return v3(expf(a.x), expf(a.y), expf(a.z)); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float smooth(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
inline float maxc(V3 a) { return fmaxf(a.x, fmaxf(a.y, a.z)); }

// What the player picks (Pause > Sky).
struct Settings {
    bool on = false;      // false: the level's own sky
    float hours = 10;     // 0-24
    float heading = 0;    // degrees: the compass direction of the noon sun (0 = +Z, 90 = +X)
    float height = 55;    // degrees: the sun's height at noon
    float bright = 1;     // the scene's brightness (exposure target), 1 = the engine's own
    float overcast = 0;   // v95: the weather's grey sky, 0..1 (weather.h)
};

// The atmosphere (metres): the same numbers as skyGlsl().
const float kPlanet = 6371e3f, kAtmos = 6471e3f, kEye = 2.0f;
const float kHR = 8000.0f, kHM = 1200.0f, kG = 0.76f;
const V3 kBetaR = {5.8e-6f, 13.5e-6f, 33.1e-6f};
const float kBetaM = 4e-6f;
// ozone: a layer from 10 to 40 km, densest at 25 (Bruneton's profile). It takes green and red out of
// twilight's long, high light paths, which keeps the sky overhead blue at dusk.
const V3 kBetaO = {0.650e-6f, 1.881e-6f, 0.085e-6f};
const float kOzoneMid = 25000.0f, kOzoneHalf = 15000.0f;
inline float ozone(float h) { return fmaxf(0.0f, 1.0f - fabsf(h - kOzoneMid) / kOzoneHalf); }
const int kViewSteps = 16, kLightSteps = 8;
// Radiance scale: puts the noon sky (sun 55 degrees up) at the brightness of the engine's own day
// sky (data/env/day.dds: zenith 0.21 0.41 0.86). Nights are moonless (v92, the user: "make it look pitch
// black like image 4", BeamNG at night): no moon in the sky (v91 a 1/400 sun, v90 1/16), a faint light
// from above (kNightLight) and the airglow so dim that the land beyond the cars' lamps is black with the
// exposure at its night maximum, while the lamps keep their brightness.
const float kSunI = 42.0f, kMoonI = 0.0f;
// The sun's least depth below the horizon at midnight (degrees, v91): Sun height sets the noon sun, so a
// low one (the slider's 5 degrees) kept the whole night in twilight. sunDir() uses this on the night side
// (cos of the hour angle < 0), where it changes nothing at 06:00 and 18:00 (the horizon) and so never jumps.
const float kNightDepth = 20.0f;
// The sun's light (env 5-7) for a sun in clear air: the engine's day sky gives 0.72 0.69 0.63 at
// noon, the sky light (env 11-13) 0.35 0.47 0.72, its fog 0.62 0.72 0.85; these land near them.
const float kSunLight = 0.77f;
// The night's light (env 5-7) from above, where the moon would be (v92): starlight, 1/80000 of the sun's
// (v91's moonlight 1/80 lit the land a dim grey); it keeps the engine's light pointing up at night.
const float kNightLight = kSunLight / 80000.0f;
const float kSunDisc = 0.0006f;   // 1 - cos(angular radius): 2 degrees, as the engine's own sky draws it
const float kMoonDisc = 0.0009f;  // 2.4 degrees

// Where a ray from p along unit d leaves the sphere of radius r round the planet's centre (> 0), or -1.
inline float sphereFar(V3 p, V3 d, float r) {
    float b = dot(p, d), c = dot(p, p) - r * r, disc = b * b - c;
    if (disc < 0) return -1;
    return -b + sqrtf(disc);
}
// The near hit of the planet's surface (> 0), or -1.
inline float planetNear(V3 p, V3 d) {
    float b = dot(p, d), c = dot(p, p) - kPlanet * kPlanet, disc = b * b - c;
    if (disc < 0) return -1;
    float t = -b - sqrtf(disc);
    return t > 0 ? t : -1;
}

// Optical depth (Rayleigh, Mie, ozone) from p to space along d; false when the ground is in the way.
inline bool depthTo(V3 p, V3 d, float* odR, float* odM, float* odO) {
    float t = sphereFar(p, d, kAtmos), seg = t / kLightSteps;
    float r = 0, m = 0, o = 0;
    for (int j = 0; j < kLightSteps; ++j) {
        V3 q = p + d * (seg * (j + 0.5f));
        float h = len(q) - kPlanet;
        if (h < 0) return false;
        r += expf(-h / kHR) * seg;
        m += expf(-h / kHM) * seg;
        o += ozone(h) * seg;
    }
    *odR = r;
    *odM = m;
    *odO = o;
    return true;
}
// What is left of the light after those optical depths.
inline V3 extinct(float r, float m, float o) { return vexp((kBetaR * r + v3(1, 1, 1) * (kBetaM * 1.1f * m) + kBetaO * o) * -1.0f); }

// Light scattered towards the eye along d by the air, from a light of intensity I in direction l.
inline V3 scatter(V3 d, V3 l, float I) {
    if (I <= 0) return v3(0, 0, 0);
    V3 o = v3(0, kPlanet + kEye, 0);
    float t = sphereFar(o, d, kAtmos);
    float tg = planetNear(o, d);
    if (tg > 0) t = tg;
    float odR = 0, odM = 0, odO = 0;
    V3 sumR = v3(0, 0, 0), sumM = v3(0, 0, 0);
    float mu = dot(d, l);
    float pR = 3.0f / (16.0f * 3.14159265f) * (1 + mu * mu);
    float g2 = kG * kG;
    float pM = 3.0f / (8.0f * 3.14159265f) * ((1 - g2) * (1 + mu * mu)) / ((2 + g2) * powf(1 + g2 - 2 * kG * mu, 1.5f));
    // steps grow with the square of the distance: the dense air near the eye gets the samples (even
    // steps over the 1,100 km of a ray at the horizon stepped over the lowest kilometres)
    const float inv = 1.0f / (float)(kViewSteps * kViewSteps);
    for (int i = 0; i < kViewSteps; ++i) {
        float t0 = t * (float)(i * i) * inv, t1 = t * (float)((i + 1) * (i + 1)) * inv, seg = t1 - t0;
        V3 p = o + d * (0.5f * (t0 + t1));
        float h = len(p) - kPlanet;
        float hr = expf(-h / kHR) * seg, hm = expf(-h / kHM) * seg;
        odR += hr;
        odM += hm;
        odO += ozone(h) * seg;
        float lr, lm, lo;
        if (!depthTo(p, l, &lr, &lm, &lo)) continue;
        V3 att = extinct(odR + lr, odM + lm, odO + lo);
        sumR = sumR + att * hr;
        sumM = sumM + att * hm;
    }
    return (mul(sumR, kBetaR) * pR + sumM * (kBetaM * pM)) * I;
}

// The light reaching the ground from direction l (1 for no air, 0 below the horizon).
inline V3 transmit(V3 l) {
    float r, m, o;
    if (!depthTo(v3(0, kPlanet + kEye, 0), l, &r, &m, &o)) return v3(0, 0, 0);
    return extinct(r, m, o);
}

// Everything the engine needs for one setting (compute()).
struct State {
    V3 sun, moon;          // unit directions towards them
    float sunUp, night;    // the sun's elevation sin; 0 day .. 1 full night
    V3 light;              // the shadow-casting light: towards the sun or the moon
    V3 lightColor;         // its colour (the engine's sun colour, env 5-7)
    V3 ambient;            // the sky light (env 11-13)
    V3 fog;                // fog colour: the sky at the horizon
    float expMin, expMax, brightness, fogScale;  // env 19, 20, 21, 17
    V3 sunDisc, moonDisc;  // the discs' radiance in the sky
    float stars;           // star brightness
    float moonI;           // the moon's scattering intensity (0 by day: it is below the horizon)
    V3 nightSky;           // the sky's floor at night (airglow)
    V3 cloud;              // v95: the overcast's radiance overhead (overcastState)
    float overcast;        // v95: 0 clear .. 1 a grey sky
};

inline float lum(V3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
// v95: the weather's grey sky (o 0..1): the sun mostly hidden and its light spread into the sky's; a cloud deck
// over everything, brightest overhead (the CIE overcast sky, (1 + 2 sin elevation) / 3), on average as bright
// as the sky light it gives; grey fog as its horizon; no god rays. sky() blends the cloud over the discs and
// stars.
inline void overcastState(float o, State* st) {
    o = clampf(o, 0.0f, 1.0f);
    st->overcast = o;
    st->cloud = v3(0, 0, 0);
    if (o <= 0) return;
    const V3 grey = v3(0.94f, 0.97f, 1.0f);
    const float skyL = lum(st->ambient) + 0.3f * lum(st->lightColor) * fmaxf(st->light.y, 0.0f);
    st->ambient = st->ambient * (1 - o) + grey * (skyL * o);
    st->lightColor = st->lightColor * (1 - 0.8f * o);
    st->cloud = grey * (1.5f * skyL);
    st->fog = st->fog * (1 - o) + grey * (0.6f * skyL * o);
    st->fogScale *= 1 - 0.8f * o;
}

// The height of the sun's path for hour angle h: Sun height by day, at least kNightDepth by night.
inline float pathHeight(float height, float h) {
    const float e = clampf(height, 1.0f, 90.0f);
    return cosf(h) < 0 ? fmaxf(e, kNightDepth) : e;
}

inline V3 sunDir(const Settings& s) {
    float h = (s.hours - 12.0f) * (3.14159265f / 12.0f);  // hour angle
    float e = pathHeight(s.height, h) * (3.14159265f / 180.0f), hd = s.heading * (3.14159265f / 180.0f);
    V3 N = v3(sinf(hd), 0, cosf(hd)), up = v3(0, 1, 0), R = cross(N, up);
    return unit(up * (cosf(h) * sinf(e)) + N * (cosf(h) * cosf(e)) + R * sinf(h));
}

// The sky's radiance along unit d (no discs, no stars): what skyGlsl() draws, less the discs.
inline V3 skyAir(const State& st, V3 d) {
    V3 c = scatter(d, st.sun, kSunI) + scatter(d, st.moon, st.moonI) + st.nightSky;
    return c;
}

// Stars: one direction cell (1/180 wide) in 500 holds one, most of them faint. An integer hash, the
// same in skyGlsl(). A star is a texel or two of the cubemap, so magnified on a phone: kept dim.
const float kStarCells = 180.0f;
const uint32_t kStarCut = 16777216u - 16777216u / 500u;
inline uint32_t starHash(int32_t x, int32_t y, int32_t z) {
    uint32_t h = ((uint32_t)x * 73856093u) ^ ((uint32_t)y * 19349663u) ^ ((uint32_t)z * 83492791u);
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}
inline float star(V3 d) {
    uint32_t h = starHash((int32_t)floorf(d.x * kStarCells), (int32_t)floorf(d.y * kStarCells), (int32_t)floorf(d.z * kStarCells)) & 0xffffffu;
    if (h <= kStarCut) return 0;
    float k = (float)(h - kStarCut) / (float)(16777216u - kStarCut);
    return k * k;
}

// v95: the overcast deck's lumps (keep cloudGlsl below alike): value noise on a plane over the eye, two scales,
// 0..1; they fade out towards the horizon (flat there, as far cloud looks, and smooth for the cubemap's texels)
inline uint32_t cloudHash(int32_t x, int32_t y) {
    uint32_t h = (uint32_t)(x + 4096) * 0x8da6b343u ^ (uint32_t)(y + 4096) * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x9e3779b1u;
    h ^= h >> 16;
    return h;
}
inline float cloudNoise(float px, float py) {
    const float fx = floorf(px), fy = floorf(py);
    const int32_t ix = (int32_t)fx, iy = (int32_t)fy;
    float ux = px - fx, uy = py - fy;
    ux = ux * ux * (3 - 2 * ux);
    uy = uy * uy * (3 - 2 * uy);
    auto r = [](int32_t x, int32_t y) { return (float)(cloudHash(x, y) & 0xffffu) * (1.0f / 65535.0f); };
    const float a = r(ix, iy), b = r(ix + 1, iy), c = r(ix, iy + 1), e = r(ix + 1, iy + 1);
    const float ab = a + (b - a) * ux, ce = c + (e - c) * ux;
    return ab + (ce - ab) * uy;
}
inline float cloudLumps(V3 d) {
    if (d.y <= 0) return 0.5f;
    const float k = 1.0f / (d.y + 0.2f);
    const float x = d.x * k, z = d.z * k;
    const float n = 0.6f * cloudNoise(x, z) + 0.4f * cloudNoise(x * 2.2f + 3.1f, z * 2.2f + 7.7f);
    return 0.5f + (n - 0.5f) * smooth(0.03f, 0.3f, d.y);
}

// The sky along d as the cubemap holds it (below the horizon: the ground, lit by the light and
// the sky, faded into the air towards the horizon).
inline V3 sky(const State& st, V3 d) {
    V3 c = skyAir(st, d);
    float cs = dot(d, st.sun), cm = dot(d, st.moon);
    if (d.y > -0.02f) {
        float vis = smooth(-0.02f, 0.01f, d.y);
        c = c + st.sunDisc * (smooth(1 - kSunDisc, 1 - kSunDisc * 0.55f, cs) * vis);
        c = c + st.moonDisc * (smooth(1 - kMoonDisc, 1 - kMoonDisc * 0.7f, cm) * vis);
        if (st.stars > 0) c = c + v3(0.8f, 0.85f, 1.0f) * (st.stars * star(d) * smooth(0.0f, 0.15f, d.y));
    }
    // v95: the overcast's cloud deck, brightest overhead, in lumps (darker and lighter by a third)
    if (st.overcast > 0)
        c = c * (1 - st.overcast) + st.cloud * ((1 + 2 * fmaxf(d.y, 0.0f)) / 3 * (0.67f + 0.66f * cloudLumps(d)) * st.overcast);
    if (d.y < 0) {
        V3 ground = (st.lightColor * fmaxf(st.light.y, 0.0f) + st.ambient) * 0.18f;
        float f = smooth(0.0f, -0.08f, d.y);
        c = c * (1 - f) + ground * f;
    }
    return c;
}

// The direction of a cubemap texel: face 0-5 in GL order (+X -X +Y -Y +Z -Z), u and v from -1 to 1
// along the face's s and t (t = the texture's rows). skyGlsl() maps gl_FragCoord the same way.
inline V3 faceDir(int face, float u, float v) {
    switch (face) {
        case 0: return unit(v3(1, -v, -u));
        case 1: return unit(v3(-1, -v, u));
        case 2: return unit(v3(u, 1, v));
        case 3: return unit(v3(u, -1, -v));
        case 4: return unit(v3(u, -v, 1));
        default: return unit(v3(-u, -v, -1));
    }
}

inline void compute(const Settings& s, State* st) {
    st->sun = sunDir(s);
    st->moon = st->sun * -1.0f;
    st->sunUp = st->sun.y;
    // dusk: the sun from 2 degrees above to 8 below the horizon hands the light to the moon
    st->night = smooth(0.035f, -0.14f, st->sunUp);
    // the airglow: the moonless sky's floor (v92: 1/250 of v91's; a blue-black, about 2 of 255 on screen)
    st->nightSky = v3(0.000002f, 0.000003f, 0.000006f) * st->night;
    V3 ts = transmit(st->sun), tm = transmit(st->moon);
    // the night's light: starlight from above, cool (v92; v91 moonlight 1/80 of the sun's)
    V3 sunLight = ts * kSunLight, moonLight = mul(tm, v3(0.6f, 0.75f, 1.0f)) * kNightLight;
    st->light = st->night < 0.5f ? st->sun : st->moon;
    // the light fades out below the horizon and its partner fades in (no hard switch of shadows:
    // at the hand-over both are dim)
    float fadeSun = smooth(-0.01f, 0.05f, st->sunUp), fadeMoon = smooth(-0.01f, 0.05f, st->moon.y);
    st->lightColor = st->night < 0.5f ? sunLight * (fadeSun * (1 - st->night)) : moonLight * (fadeMoon * st->night);
    st->sunDisc = ts * 9.0f;
    st->moonDisc = v3(0, 0, 0);  // v92: moonless nights
    // stars: faint points (v92: 1/70 of v91's, which a phone showed as big white blobs: a star is a texel
    // or two of the cubemap, magnified); the brightest about 35 of 255 on screen at the night's exposure
    st->stars = 0.003f * st->night;
    st->moonI = kMoonI * st->night;
    // ambient: the upper hemisphere's sky, cosine weighted (a fixed spiral of 48 directions)
    V3 acc = v3(0, 0, 0);
    float wsum = 0;
    for (int i = 0; i < 48; ++i) {
        float z = 1.0f - (i + 0.5f) / 48.0f;  // cos of the angle from up
        float r = sqrtf(fmaxf(0.0f, 1 - z * z)), a = 2.39996323f * i;
        V3 d = v3(r * cosf(a), z, r * sinf(a));
        acc = acc + skyAir(*st, d) * z;
        wsum += z;
    }
    // the engine's ambient has no bounce light: a little of the light's own colour stands for it
    st->ambient = acc * (0.72f / wsum) + st->lightColor * 0.05f;
    // fog: the sky 6 degrees up round the compass. The engine's fog is one colour for every
    // direction: a geometric mean, so dusk's glow on one side does not paint all of it orange; a
    // little under the horizon, so the fog hides the level rather than lights it.
    V3 lf = v3(0, 0, 0);
    for (int i = 0; i < 12; ++i) {
        float a = 6.28318531f * i / 12;
        V3 c = skyAir(*st, unit(v3(cosf(a), 0.105f, sinf(a))));
        lf = lf + v3(logf(c.x + 1e-5f), logf(c.y + 1e-5f), logf(c.z + 1e-5f));
    }
    st->fog = vexp(lf * (1.0f / 12)) * 0.55f;
    // exposure: the engine's auto exposure (target brightness, clamped to min..max). Night may be
    // brightened less than its light falls, so it stays a night.
    st->brightness = 1.0f * s.bright;
    st->expMin = 1.0f;
    st->expMax = (5.0f - st->night) * fmaxf(1.0f, s.bright);  // the Brightness slider lifts night too
    st->fogScale = 1.0f - 0.5f * smooth(0.5f, 0.05f, st->sunUp) - 0.3f * st->night;
    overcastState(s.overcast, st);  // v95: the weather
}

// Settings for the level's own sun: the heading it shines from and the hour it stands at, so the
// custom sky starts where the level's was.
inline Settings fromSun(V3 sun, float height) {
    Settings s;
    s.height = height;
    sun = unit(sun);
    // a sun below the horizon is on the night side, where sunDir() takes the path at least kNightDepth high
    float e = (sun.y < 0 ? fmaxf(clampf(height, 1.0f, 90.0f), kNightDepth) : clampf(height, 1.0f, 90.0f)) * (3.14159265f / 180.0f);
    // the hour whose elevation matches (morning side); heading: rotate the noon direction so the
    // sun's azimuth at that hour is the level's
    float ce = clampf(sun.y / sinf(e), -1.0f, 1.0f);
    float h = -acosf(ce);  // hour angle, morning
    s.hours = 12.0f + h * (12.0f / 3.14159265f);
    Settings z = s;
    z.heading = 0;
    V3 d0 = sunDir(z);
    float az0 = atan2f(d0.x, d0.z), az = atan2f(sun.x, sun.z);
    float hd = (az - az0) * (180.0f / 3.14159265f);
    while (hd < 0) hd += 360;
    while (hd >= 360) hd -= 360;
    s.heading = hd;
    return s;
}

// The cubemap shader (GLSL ES 3.00): the sky() above for the texel at gl_FragCoord on face uFace
// (faceDir()). Uniforms: uFace (0-5, GL order), uSize, uSun, uMoon, uMoonI, uSunDisc, uMoonDisc,
// uStars, uNightSky, uLight, uLightColor, uAmbient.
inline const char* skyGlsl() {
    return R"GLSL(#version 300 es
precision highp float;
precision highp int;
uniform int uFace;
uniform float uSize, uStars, uMoonI;
uniform vec3 uSun, uMoon, uSunDisc, uMoonDisc, uNightSky, uLight, uLightColor, uAmbient;
uniform vec4 uCloud;  // v95: the overcast overhead (rgb), its amount
out vec4 oColor;
const float kPlanet = 6371e3, kAtmos = 6471e3, kEye = 2.0, kHR = 8000.0, kHM = 1200.0, kG = 0.76;
const vec3 kBetaR = vec3(5.8e-6, 13.5e-6, 33.1e-6);
const float kBetaM = 4e-6;
const vec3 kBetaO = vec3(0.650e-6, 1.881e-6, 0.085e-6);
const float kSunI = 42.0, kSunDisc = 0.0006, kMoonDisc = 0.0009;
const uint kStarCut = 16777216u - 16777216u / 500u;
float ozone(float h) { return max(0.0, 1.0 - abs(h - 25000.0) / 15000.0); }
float sphereFar(vec3 p, vec3 d, float r) {
    float b = dot(p, d), c = dot(p, p) - r * r, disc = b * b - c;
    return disc < 0.0 ? -1.0 : -b + sqrt(disc);
}
float planetNear(vec3 p, vec3 d) {
    float b = dot(p, d), c = dot(p, p) - kPlanet * kPlanet, disc = b * b - c;
    if (disc < 0.0) return -1.0;
    float t = -b - sqrt(disc);
    return t > 0.0 ? t : -1.0;
}
bool depthTo(vec3 p, vec3 d, out vec3 od) {
    float t = sphereFar(p, d, kAtmos), seg = t / 8.0;
    od = vec3(0.0);
    for (int j = 0; j < 8; ++j) {
        vec3 q = p + d * (seg * (float(j) + 0.5));
        float h = length(q) - kPlanet;
        if (h < 0.0) return false;
        od += vec3(exp(-h / kHR), exp(-h / kHM), ozone(h)) * seg;
    }
    return true;
}
vec3 extinct(vec3 od) { return exp(-(kBetaR * od.x + vec3(kBetaM * 1.1 * od.y) + kBetaO * od.z)); }
vec3 scatter(vec3 d, vec3 l, float I) {
    if (I <= 0.0) return vec3(0.0);
    vec3 o = vec3(0.0, kPlanet + kEye, 0.0);
    float t = sphereFar(o, d, kAtmos);
    float tg = planetNear(o, d);
    if (tg > 0.0) t = tg;
    vec3 od = vec3(0.0);
    vec3 sumR = vec3(0.0), sumM = vec3(0.0);
    float mu = dot(d, l);
    float pR = 3.0 / (16.0 * 3.14159265) * (1.0 + mu * mu);
    float g2 = kG * kG;
    float pM = 3.0 / (8.0 * 3.14159265) * ((1.0 - g2) * (1.0 + mu * mu)) / ((2.0 + g2) * pow(1.0 + g2 - 2.0 * kG * mu, 1.5));
    for (int i = 0; i < 16; ++i) {
        float t0 = t * float(i * i) / 256.0, t1 = t * float((i + 1) * (i + 1)) / 256.0, seg = t1 - t0;
        vec3 p = o + d * (0.5 * (t0 + t1));
        float h = length(p) - kPlanet;
        float hr = exp(-h / kHR) * seg, hm = exp(-h / kHM) * seg;
        od += vec3(hr, hm, ozone(h) * seg);
        vec3 lo;
        if (!depthTo(p, l, lo)) continue;
        vec3 att = extinct(od + lo);
        sumR += att * hr;
        sumM += att * hm;
    }
    return (sumR * kBetaR * pR + sumM * (kBetaM * pM)) * I;
}
float star(vec3 d) {
    ivec3 c = ivec3(floor(d * 180.0));
    uint h = (uint(c.x) * 73856093u) ^ (uint(c.y) * 19349663u) ^ (uint(c.z) * 83492791u);
    h ^= h >> 13u;
    h *= 0x5bd1e995u;
    h ^= h >> 15u;
    h &= 0xffffffu;
    if (h <= kStarCut) return 0.0;
    float k = float(h - kStarCut) / float(16777216u - kStarCut);
    return k * k;
}
// v95: the overcast deck's lumps (cloudLumps above)
float cloudRand(ivec2 c) {
    uint h = uint(c.x + 4096) * 0x8da6b343u ^ uint(c.y + 4096) * 0xd8163841u;
    h ^= h >> 13u;
    h *= 0x9e3779b1u;
    h ^= h >> 16u;
    return float(h & 0xffffu) * (1.0 / 65535.0);
}
float cloudNoise(vec2 p) {
    vec2 fl = floor(p);
    ivec2 i = ivec2(fl);
    vec2 u = p - fl;
    u = u * u * (3.0 - 2.0 * u);
    float a = cloudRand(i), b = cloudRand(i + ivec2(1, 0)), c = cloudRand(i + ivec2(0, 1)), e = cloudRand(i + ivec2(1, 1));
    float ab = a + (b - a) * u.x, ce = c + (e - c) * u.x;
    return ab + (ce - ab) * u.y;
}
float cloudLumps(vec3 d) {
    if (d.y <= 0.0) return 0.5;
    vec2 p = d.xz / (d.y + 0.2);
    float n = 0.6 * cloudNoise(p) + 0.4 * cloudNoise(p * 2.2 + vec2(3.1, 7.7));
    return 0.5 + (n - 0.5) * smoothstep(0.03, 0.3, d.y);
}
void main() {
    vec2 uv = gl_FragCoord.xy / uSize * 2.0 - 1.0;
    vec3 d;
    if (uFace == 0) d = vec3(1.0, -uv.y, -uv.x);
    else if (uFace == 1) d = vec3(-1.0, -uv.y, uv.x);
    else if (uFace == 2) d = vec3(uv.x, 1.0, uv.y);
    else if (uFace == 3) d = vec3(uv.x, -1.0, -uv.y);
    else if (uFace == 4) d = vec3(uv.x, -uv.y, 1.0);
    else d = vec3(-uv.x, -uv.y, -1.0);
    d = normalize(d);
    vec3 c = scatter(d, uSun, kSunI) + scatter(d, uMoon, uMoonI) + uNightSky;
    if (d.y > -0.02) {
        float vis = smoothstep(-0.02, 0.01, d.y);
        c += uSunDisc * (smoothstep(1.0 - kSunDisc, 1.0 - kSunDisc * 0.55, dot(d, uSun)) * vis);
        c += uMoonDisc * (smoothstep(1.0 - kMoonDisc, 1.0 - kMoonDisc * 0.7, dot(d, uMoon)) * vis);
        if (uStars > 0.0) c += vec3(0.8, 0.85, 1.0) * (uStars * star(d) * smoothstep(0.0, 0.15, d.y));
    }
    if (uCloud.a > 0.0) c = mix(c, uCloud.rgb * ((1.0 + 2.0 * max(d.y, 0.0)) / 3.0 * (0.67 + 0.66 * cloudLumps(d))), uCloud.a);  // v95
    if (d.y < 0.0) {
        vec3 ground = (uLightColor * max(uLight.y, 0.0) + uAmbient) * 0.18;
        c = mix(c, ground, smoothstep(0.0, -0.08, d.y));
    }
    oColor = vec4(c, 1.0);
}
)GLSL";
}

}  // namespace dl
