// A Teardown particle (script_host.h's state at SpawnParticle) as the engine's own
// (ParticleSystems::spawn, snow_particles.h's ParticleParams). The engine draws tile N of
// gfx/particles.png, Teardown's atlas (0 smoke, 4 disc, 5 fire wisp, ...), so the mod's tile is
// passed as it is (but smoke puffs: map()). Its systems are drawn in one pass and differ in how particles move and fade:
// 0 smoke (soft fade in/out, collides), 2 flames (no collision), 7 embers (collide, bounce,
// stretched along their motion), so a particle goes where the engine puts its own of that kind:
// glowing discs are embers, other glowing particles flames, the rest smoke. kQuietSmoke is
// system 0's twin without collision, for smoke the mod does not let collide (an unused system
// given system 0's flags: smokeTwin). Engine independent; tested in tools/test_script_host.cpp.
#pragma once
#include "snow_particles.h"

namespace modfx {

const int kSmoke = 0, kFlames = 2, kQuietSmoke = 6, kEmbers = 7;
const int kSystems = 8, kHeader = 48, kFlags = 0x18, kNumFlags = 8, kCollideFlag = 0x1c;
// The engine lights a particle like a sunlit wall: albedo x (light + emissive) in its deferred pass,
// in linear colour (gamma at the end), with no shade of the cloud on itself. A mod's colours are
// Teardown's, as seen on screen (sRGB): passed as they were, the KVN's orange fire and sparks came out
// pale white and its 0.8 grey smoke cream white in sunlight. So colours go to linear, a smoke puff
// keeps kPuffShade (less kPuffVary at random: the shade Teardown's smoke gives itself), and a glowing
// particle, which Teardown draws unlit, moves its brightness from what light touches (albedo) to its
// glow, at kGlowGain: the engine's tone curve turned full glows white (the KVN's yellow-orange sparks,
// its orange fire). Judged against the user's Teardown reference (logs/first-person/v70-wip).
const float kPuffShade = 0.55f, kPuffRadius = 0.25f, kPuffVary = 0.5f;
const float kGlowLit = 0.25f, kGlowGain = 0.5f;
const int kSoftSprite = -1, kSmokeTile = 0, kWispTile = 5;
// Teardown blends a particle by its tile's red channel times its alpha; the engine dithers by
// sqrt(red * alpha), so the same quad covers more. A smoke puff drawn with the soft sprite (atlas
// tile 3: -1 wraps there) gets the radius at which it covers as much as the mod's tile does in
// Teardown (gfx/particles.png, mean red: tile 0 0.219, tile 5 0.134; mean sqrt(red), tile 3 0.384;
// logs/first-person/v71/atlas_cover.py): radius x sqrt(0.219 / 0.384) and x sqrt(0.134 / 0.384).
// That is also its GPU cost: the engine shades every layer of a dithered puff's quad, and v70 drew
// the KVN's 500 smoke spikes (radius up to 3.6 m) full size, so its blast seen from 9 m stacked up to
// 77 screens of smoke quads a frame (harness "pfill") while the sparks were still flying.
const float kSmokeTileScale = 0.755f, kWispTileScale = 0.590f;
// A burst: one script tick or update spawning more than kBurstPuffs smoke puffs (the KVN's blast:
// 650 from one point) makes kBurstPuffs of them, evenly over the spawn order. With the radii above
// that is 11 screens at most from 9 m (v70: 77); the cloud keeps its size and shape, a little airier.
// Puffs spawned one at a time (chimneys, fires, trails) are never thinned.
const int kBurstPuffs = 256;
// Whether the i-th of a burst of n puffs is made: all of them up to max, else exactly max, evenly.
inline bool burstKeep(int i, int n, int max = kBurstPuffs) {
    return n <= max || (long long)(i + 1) * max / n > (long long)i * max / n;
}

struct Spawn {
    snowp::Params prm;
    int system;
    int tile;
    bool puff;  // a smoke puff (soft sprite): thinned in bursts
};

inline float clampf(double v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : (float)v; }
// sRGB to linear; above 1 (an over-bright colour) it goes on as a power
inline float linear(double c) {
    float v = clampf(c, 0, 1e3f);
    return v <= 0.04045f ? v / 12.92f : v <= 1 ? powf((v + 0.055f) / 1.055f, 2.4f) : powf(v, 2.2f);
}

// Teardown moves particles 60 times a second and drags them each step; the engine drags once a
// frame (ParticleSystems::integrate: v *= 1 - drag; gravity and motion use the frame's time), so at
// 30 fps a mod's smoke flew twice as far as in Teardown: a frame of dt gets dt * 60 steps' drag.
inline float frameDrag(double drag, double dt) {
    float d = clampf(drag, 0, 1);
    return dt > 0 && dt <= 0.1 ? 1.0f - powf(1.0f - d, (float)(dt * 60)) : d;
}

// dt: the frame the particle is spawned in (the engine's step for it from then on); n: a count
// (each puff a little of its own shade)
// A big smoke puff (Teardown's smoke type, or its smoke or wisp tile not glowing: the KVN's smoke
// and its grey wisps) is drawn with the engine's soft smoke sprite (tile -1, as its own smoke), not
// the mod's tile: Teardown turns its particles (ParticleRotation) and blends them, the engine turns
// none, so the tiles' edges and wisps lined up (a box of vertical fibres). Other tiles stay.
inline Spawn map(const sh::Particle& t, double dt = 1.0 / 60, uint32_t n = 0) {
    Spawn s;
    memset(s.prm.b, 0, sizeof s.prm.b);
    s.tile = t.tile < 0 || t.tile > 15 ? 0 : t.tile;
    bool glows = t.emissive[0] > 0 || t.emissive[1] > 0;
    bool collides = t.collide[0] > 0 || t.collide[1] > 0;
    s.system = glows ? (s.tile == 4 ? kEmbers : kFlames) : collides ? kSmoke : kQuietSmoke;
    // "Max radius for smoke particles is 1.0" (ParticleRadius)
    float rmax = t.type == 0 ? 1.0f : 1e4f;
    float r0 = clampf(t.radius[0], 0, rmax), r1 = clampf(t.radius[1], 0, rmax);
    bool puff = !glows && (t.type == 0 || s.tile == kSmokeTile || s.tile == kWispTile) && fmaxf(r0, r1) >= kPuffRadius;
    s.puff = puff;
    if (puff) {
        float k = t.type != 0 && s.tile == kWispTile ? kWispTileScale : kSmokeTileScale;
        r0 *= k;
        r1 *= k;
        s.tile = kSoftSprite;
    }
    float vary = (float)((n * 2654435761u) >> 8) / 16777216.0f;
    float lit = glows ? kGlowLit : puff ? kPuffShade * (1 - kPuffVary * vary) : 1.0f, glow = glows ? kGlowGain / kGlowLit : 1.0f;
    auto c = [&](int i) { return linear(t.color[i]) * lit; };
    snowp::put4(s.prm, 0x00, c(0), c(1), c(2), clampf(t.alpha[0], 0, 1));
    snowp::put4(s.prm, 0x10, c(3), c(4), c(5), clampf(t.alpha[1], 0, 1));
    snowp::put4(s.prm, 0x20, clampf(t.emissive[0], 0, 1e3f) * glow, clampf(t.emissive[1], 0, 1e3f) * glow, r0, r1);
    snowp::put4(s.prm, 0x30, clampf(t.gravity[0], -1e3f, 1e3f), clampf(t.gravity[1], -1e3f, 1e3f), frameDrag(t.drag[0], dt), frameDrag(t.drag[1], dt));
    s.prm.b[0x40] = 1;  // as in every one of the engine's own spawns
    s.prm.b[0x41] = 1;
    return s;
}

// kQuietSmoke made system 0's twin: its flags (smoke's fade, and the rest) without collision.
// Engine headers: 48 bytes per system, flags at 0x18-0x1f (collision at 0x1c), floats after.
inline void smokeTwin(uint8_t* systems) {
    uint8_t* twin = systems + kQuietSmoke * kHeader;
    memcpy(twin + kFlags, systems + kSmoke * kHeader + kFlags, kNumFlags + 16);
    twin[kCollideFlag] = 0;
}

}  // namespace modfx
