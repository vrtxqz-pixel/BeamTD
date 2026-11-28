// What a hole wakes. App::carve calls Physics::wakeNear(scene, hole, max(1, r)):
// every sleeping loose body whose shape bounds come within that distance of the
// hole starts moving (awake 60 frames). For a 0.3-0.5 m bullet hole that is a
// 1 m reach around it, and debris carving on landing wakes 1 m around each
// landing too, so one shot in a cluster of props set the whole cluster moving
// (user report on v41). Bullets, the sledge and debris now wake only what the hole
// touches; blasts (holes of 1 m and more) wake as before. Engine independent.
#pragma once

namespace wl {

enum Source { OTHER = 0, SHOT = 1, DEBRIS = 2 };

const float kBlast = 1.0f;   // holes this big or bigger are explosions: engine reach
const float kShare = 0.5f;   // reach = this share of the hole radius
const float kMin = 0.05f;

// engine: the radius App::carve passed; hole: the carve radius; src: who carved.
inline float radius(float engine, float hole, Source src) {
    if (src == OTHER || !(hole > 0.0f) || hole >= kBlast) return engine;
    float r = hole * kShare;
    if (r < kMin) r = kMin;
    return r < engine ? r : engine;
}

// The engine's own test (Physics::wakeNear, x86_64 0x1452a0): a body wakes when
// the point lies inside any of its shapes' world bounds grown by r.
inline bool wakes(const float lo[3], const float hi[3], const float p[3], float r) {
    for (int i = 0; i < 3; ++i)
        if (p[i] < lo[i] - r || p[i] > hi[i] + r) return false;
    return true;
}

}  // namespace wl
