// Weather (v95): rain, fog, wet ground and puddles. The state the HUD's Sky panel sets (FpSetWeather), what the
// rain does to the ground over time, the puddles' noise (the map's shader and the cars' tyres read the same
// puddles: wxPuddle below and puddle() here agree to within float rounding), the tyres' grip on wet ground,
// and the GLSL the BeamNG map's G-buffer pass runs on its surfaces (bmap_gl.h). No GL here: test_softbody
// includes it through softbody.h. The drawing (the cover map, the rain) is rain_gl.h.
#pragma once
#include <math.h>
#include <stdint.h>

namespace wx {

struct State {
    float rain = 0, fog = 0;   // the settings, 0..1
    float wet = 0;             // how wet the ground is, 0..1 (follows the rain: wets in seconds, dries slower)
    float puddles = 0;         // how much of the flat ground stands under water, 0..1
    float overcast = 0;        // 0 clear .. 1 a grey sky (daylight_glue.h)
    float fogAmt = 0;          // the fog the weather lays on (the Fog setting, and some with the rain)
    float drawCap = 0;         // m: past this the fog hides everything (0: no cap); the map draws no farther
    double time = 0;           // s: the rain's clock (the streaks, the rings on puddles)
    bool map = false;          // a BeamNG map is loaded: its puddles are the ones the tyres meet
    // the cover map (rain_gl.h): the highest thing over each point round the eye, from straight above
    unsigned coverTex = 0;
    bool coverOn = false;
    float cover[4] = {0, 0, 32, 0};  // centre x, z, half size (m), the top's y
    float coverRange = 100;          // m from the top down to depth 1
};
State g;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float smooth(float a, float b, float x) {
    float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The overcast and the fog for the settings (daylight_glue.h): rain greys the sky (even light rain mostly), fog
// nearly as much (fog is grey, not the clear sky's blue), and rain thickens the air a little.
inline float overcastFor(float rain, float fog) { return clampf(fmaxf(sqrtf(clampf(rain, 0, 1)), 0.9f * fog), 0.0f, 1.0f); }
inline float fogFor(float rain, float fog) { return clampf(fmaxf(fog, 0.3f * rain), 0.0f, 1.0f); }

// The settings to the state over dt seconds: the ground wets in about 5 s of rain and dries in about 30 s,
// puddles fill in about 10 s and drain in about 50 s. instant: at once (a level loaded in the rain).
inline void step(State& s, float dt, bool instant) {
    const float wetTo = s.rain > 0 ? clampf(0.45f + 0.55f * s.rain, 0, 1) : 0.0f;
    const float pudTo = s.rain > 0 ? clampf(s.rain, 0, 1) : 0.0f;
    if (instant) {
        s.wet = wetTo, s.puddles = pudTo;
    } else {
        dt = clampf(dt, 0.0f, 0.25f);
        s.wet += clampf(wetTo - s.wet, -0.033f * dt, 0.2f * dt);
        s.puddles += clampf(pudTo - s.puddles, -0.02f * dt, 0.1f * dt);
    }
    s.overcast = overcastFor(s.rain, s.fog);
    s.fogAmt = fogFor(s.rain, s.fog);
}

// ---- the puddles' noise (keep wxRand / wxNoise / wxPuddle in kGlsl alike) ----
// Cells offset by 2^20 so the GLSL turns only positive ints into uints.
const int kOff = 1 << 20;
inline uint32_t hash(int32_t x, int32_t y) {
    uint32_t h = (uint32_t)(x + kOff) * 0x8da6b343u ^ (uint32_t)(y + kOff) * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x9e3779b1u;
    h ^= h >> 16;
    return h;
}
inline float rnd(int32_t x, int32_t y) { return (float)(hash(x, y) & 0xffffu) * (1.0f / 65535.0f); }
inline float noise(float px, float py) {
    const float fx = floorf(px), fy = floorf(py);
    const int32_t ix = (int32_t)fx, iy = (int32_t)fy;
    float ux = px - fx, uy = py - fy;
    ux = ux * ux * (3.0f - 2.0f * ux);
    uy = uy * uy * (3.0f - 2.0f * uy);
    const float a = rnd(ix, iy), b = rnd(ix + 1, iy), c = rnd(ix, iy + 1), d = rnd(ix + 1, iy + 1);
    const float ab = a + (b - a) * ux, cd = c + (d - c) * ux;
    return ab + (cd - ab) * uy;
}
// Under water (0..1) at world x, z with the puddle amount: two scales of noise, the lowest values flooded
// (amount 1: about a quarter of the flat ground).
inline float puddle(float x, float z, float amount) {
    if (amount <= 0) return 0;
    const float n = 0.65f * noise(x * 0.23f, z * 0.23f) + 0.35f * noise(x * 0.61f + 17.3f, z * 0.61f + 5.1f);
    const float thr = 0.18f + 0.22f * amount;
    return 1.0f - smooth(thr - 0.05f, thr, n);
}

// A tyre's grip on the ground (a factor on its friction): wet ground 78 % of dry; standing water less, and
// the faster the less (aquaplaning): 70 % of wet at a crawl, 25 % from 90 km/h. ny: the ground's normal's up
// part (puddles lie on flat ground only, as the map draws them); puddles: 0 where none are drawn.
inline float grip(float wet, float puddles, float x, float z, float ny, float speedKmh) {
    if (wet <= 0) return 1.0f;
    float k = 1.0f - 0.22f * clampf(wet, 0, 1);
    if (puddles > 0 && ny > 0.97f) {
        const float m = puddle(x, z, puddles) * smooth(0.97f, 0.99f, ny);
        if (m > 0) k *= 1.0f - m * (0.3f + 0.45f * clampf((speedKmh - 30.0f) / 60.0f, 0, 1));
    }
    return k;
}

// The fog's reach: where it hides everything (the engine's applyDistanceFog: t = ((d - start) / dist)^2,
// capped at amount), or 0 when it never does (amount under 1).
inline float hiddenPast(const float* fogParams) {
    if (fogParams[2] < 0.995f || fogParams[1] <= 0) return 0.0f;
    return fogParams[0] + fogParams[1] * 1.02f;
}

// ---- GLSL for the BeamNG map's G-buffer pass (bmap_gl.h): after surface(), wxWet() on what it wrote ----
// Needs uEye (both of the map's programs declare it).
#define WX_GLSL R"(
uniform vec4 uWet;      // wetness, puddle amount, time (s), rain
uniform vec4 uCoverXf;  // the cover map: centre x, z, half size (m), its top's y
uniform vec2 uCoverZ;   // its depth's range (m), 1 when there is one
uniform highp sampler2D uCover;
uint wxHash(ivec2 c) {
    uint h = uint(c.x + 1048576) * 0x8da6b343u ^ uint(c.y + 1048576) * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x9e3779b1u;
    h ^= h >> 16;
    return h;
}
float wxRand(ivec2 c) { return float(wxHash(c) & 0xffffu) * (1.0 / 65535.0); }
float wxNoise(vec2 p) {
    vec2 fl = floor(p);
    ivec2 i = ivec2(fl);
    vec2 u = p - fl;
    u = u * u * (3.0 - 2.0 * u);
    float a = wxRand(i), b = wxRand(i + ivec2(1, 0)), c = wxRand(i + ivec2(0, 1)), d = wxRand(i + ivec2(1, 1));
    float ab = a + (b - a) * u.x, cd = c + (d - c) * u.x;
    return ab + (cd - ab) * u.y;
}
float wxPuddle(vec2 xz, float amount) {
    float n = 0.65 * wxNoise(xz * 0.23) + 0.35 * wxNoise(xz * 0.61 + vec2(17.3, 5.1));
    float thr = 0.18 + 0.22 * amount;
    return 1.0 - smoothstep(thr - 0.05, thr, n);
}
// Open to the sky: nothing in the cover map 1.8-2.4 m or more over the point (a roof, a canopy, a bridge, a tree);
// a car's roof is lower, so the ground under a car stays as wet as round it (it drove there in the rain)
float wxOpen(vec3 wp) {
    if (uCoverZ.y < 0.5) return 1.0;
    vec2 uv = vec2(uCoverXf.x - wp.x, wp.z - uCoverXf.y) / uCoverXf.z * 0.5 + 0.5;
    if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return 1.0;
    float d = texture(uCover, uv).r;
    if (d >= 0.9999) return 1.0;
    return 1.0 - smoothstep(1.8, 2.4, uCoverXf.w - d * uCoverZ.x - wp.y);
}
// Rain on standing water: rings from drops in two grids, each cell's drop at its own place and time; the
// surface's slope (x, z) where they run. Fewer drops in light rain.
vec2 wxRings(vec2 xz, float t, float rain) {
    vec2 g = vec2(0.0);
    for (int L = 0; L < 2; ++L) {
        vec2 p = xz * (L == 0 ? 2.3 : 1.7) + (L == 0 ? vec2(0.0) : vec2(5.3, 2.9));
        vec2 fl = floor(p), f = p - fl;
        uint h = wxHash(ivec2(fl) + ivec2(L * 7919, 0));
        vec4 r = vec4(float(h & 0xffu), float((h >> 8) & 0xffu), float((h >> 16) & 0xffu), float(h >> 24)) / 255.0;
        if (r.w > rain) continue;
        vec2 d = f - (vec2(0.3) + 0.4 * r.xy);
        float age = fract(t * (0.8 + 0.5 * r.z) + r.w * 7.0);
        float len = length(d);
        float x = (len - 0.28 * age) * 30.0;
        g += (len > 1e-4 ? d / len : vec2(0.0)) * (x * exp(-x * x) * (1.0 - age) * (1.0 - age));
    }
    return g * 0.6;
}
// Wet ground darker with a soft sheen of the sky far off (the engine's reflection pass adds its own Fresnel,
// scaled by 0.1 + 0.9 x the shininess: at 0.3 a glance a few metres off is about a fifth sky, the ground near
// the player hardly any; under the screen-space rays' 0.6: no march on it); puddles dark water, mirror-smooth
// (marched with Ray tracing on) and flat, faint looking down and bright at a glance, rippled by the rain;
// nothing under cover
void wxWet(vec3 wp, inout vec3 albedo, inout vec4 mat, inout vec3 n) {
    if (uWet.x <= 0.002) return;
    float open = wxOpen(wp);
    if (open <= 0.0) return;
    // rain wets what faces up fully, walls a little (wind), and nothing facing down (a canopy's underside)
    float wet = uWet.x * open * smoothstep(-0.3, 0.1, n.y) * (0.3 + 0.7 * smoothstep(0.3, 0.8, n.y));
    albedo *= 1.0 - 0.55 * wet;
    mat.g = max(mat.g, mix(mat.g, 0.3, wet));
    if (uWet.y > 0.002 && n.y > 0.97) {
        float pud = wxPuddle(wp.xz, uWet.y) * open * smoothstep(0.97, 0.99, n.y);
        if (pud > 0.001) {
            albedo *= 1.0 - 0.65 * pud;
            mat.r = mix(mat.r, 0.08, pud);
            mat.g = mix(mat.g, 0.96, pud);
            vec2 s = vec2(0.0);
            if (uWet.w > 0.01) s = wxRings(wp.xz, uWet.z, uWet.w) * (1.0 - smoothstep(10.0, 30.0, distance(wp, uEye)));
            n = normalize(mix(n, normalize(vec3(-s.x, 1.0, -s.y)), pud));
        }
    }
}
)"
const char* kGlsl = WX_GLSL;

}  // namespace wx
