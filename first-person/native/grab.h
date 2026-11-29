// Grabbing like PC Teardown (skill references/grabbing.md): hold a finger still on a
// loose object to grab it; it stays where it was grabbed on screen and follows the view;
// lift the finger to let go; FIRE throws it. Every move goes through the engine's physics:
// before each Physics::step a force-limited pull at the grab point (Physics::applyImpulse),
// so light things lift, heavy ones drag along the ground and doors swing on the mod's own
// joints. Lifted free objects also keep their angle to the view, as on PC.
// Engine independent apart from the layouts in car.h; tools/test_grab.cpp tests the touch
// and the maths, tools/harness/shim_run.cpp the grab on the real engine.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "car.h"

namespace gb {

using car::Q;
using car::V3;

// This engine's masses (test.bin): a 1 m crate 345 kg, door-sized slabs 250-530 kg,
// chairs and boxes 8-100 kg, cars 9-160 t. PC's numbers are not public; these are ours.
const float kReach = 3.0f;        // m from the eye: farthest grab (the hand shows within it)
const float kHoldMin = 0.8f;      // m: nearest hold distance
const float kLiftMass = 400.0f;   // heavier things are dragged, not lifted, and turn freely
const float kMaxMass = 6000.0f;   // heavier: no grab at all (PC: "large objects such as vehicles")
const float kForce = 1.6f * kLiftMass * car::kGravity;  // the grab's pull, N
const float kTorqueArm = 0.6f;    // its turning strength: kForce at this lever, N m
const float kFollow = 12.0f;      // 1/s: how fast the grab point closes on where it is held
const float kMaxSpeed = 15.0f;    // m/s
const float kTurn = 10.0f;        // 1/s: how fast a lifted object turns back to its held angle
const float kMaxSpin = 10.0f;     // rad/s
const float kBreak = 2.5f;        // m: stuck this far from where it is held, the grab lets go
const float kThrowSpeed = 12.0f;  // m/s for light things
const float kThrowImpulse = 1600.0f;  // N s: heavy things go slower (400 kg: 4 m/s)
const float kPressTime = 0.35f;   // s: a finger held this still grabs
const float kPressSlop = 0.03f;   // of the screen's shorter side: further makes it a look drag
const float kGain = 0.8f;         // share of the velocity error met each step

// Engine layouts (Physics::wakeJointPartners, all four ABIs): the joints vector in SceneData,
// each joint's two resolved shape indices (-1: attached to nothing), PhysicsBody's
// "simulated" byte.
const size_t kSdJoints = car::k64 ? 0x90 : 0x48, kJointSz = car::k64 ? 0xc8 : 0xb8;
const size_t kJShapeA = 0x0c, kJShapeB = 0x10;
const size_t kPbDynamic = 0x80;

inline int bodyOfShape(const void* scene, int sh) {
    const char* s = car::shape(scene, sh);
    return s ? *(const int*)(s + car::kShBody) : -1;
}

// Mass of a body the physics moves; 0 for fixed or unknown bodies.
inline float dynMass(void* phys, int b) {
    const char* pb = car::physBody(phys, b);
    if (!pb || !pb[kPbDynamic]) return 0;
    float inv;
    memcpy(&inv, pb + car::kPbInvMass, 4);
    return inv > 0 ? 1.0f / inv : 0;
}

// Held by a joint to another body: a door in its frame, a lid, a lamp on a rope.
inline bool jointed(const void* scene, int b) {
    car::Span js = car::span(scene, kSdJoints);
    for (size_t i = 0, n = js.n(kJointSz); i < n; ++i) {
        const char* j = js.b + i * kJointSz;
        int sa, sb;
        memcpy(&sa, j + kJShapeA, 4);
        memcpy(&sb, j + kJShapeB, 4);
        if (sa < 0 || sb < 0) continue;  // an end on nothing holds nothing
        int ba = bodyOfShape(scene, sa), bb = bodyOfShape(scene, sb);
        if (ba >= 0 && bb >= 0 && ba != bb && (ba == b || bb == b)) return true;
    }
    return false;
}

inline bool vehicleBody(const car::World& w, int b) {
    for (int i = 0; i < w.n; ++i) {
        const car::Car& c = w.cars[i];
        if (c.chassis == b) return true;
        for (int k = 0; k < c.n; ++k) if (c.w[k].body == b) return true;
        for (int k = 0; k < c.nParts; ++k) if (c.part[k] == b) return true;
    }
    return false;
}

enum Why { OK = 0, NOTHING, FIXED, VEHICLE, TOO_HEAVY };
inline Why canGrab(const car::World& w, void* phys, int b, float* mass) {
    if (b < 0) return NOTHING;
    float m = dynMass(phys, b);
    if (!(m > 0)) return FIXED;
    if (vehicleBody(w, b)) return VEHICLE;
    if (m > kMaxMass) return TOO_HEAVY;
    if (mass) *mass = m;
    return OK;
}

// The first body along a ray; collide="false" shapes let it through (on PC they touch
// nothing). -1 if none within maxDist.
inline int pick(const car::Api& api, const void* scene, const meta::Scene* m, V3 o, V3 d, float maxDist, float* dist) {
    float went = 0;
    for (int k = 0; k < 8 && went < maxDist; ++k) {
        alignas(16) unsigned char hit[256];
        memset(hit, 0, sizeof hit);
        *(int*)hit = -1;
        V3 from = car::add(o, car::scl(d, went));
        float left = maxDist - went;
        if (!api.ray(scene, &from, &d, left, hit)) return -1;
        float dd;
        memcpy(&dd, hit + 4, 4);
        if (!(dd >= 0) || dd > left) return -1;
        int sh = *(const int*)hit;
        if (m && meta::noCollide(*m, sh)) { went += fmaxf(dd + 0.03f, 0.05f); continue; }
        *dist = went + dd;
        return bodyOfShape(scene, sh);
    }
    return -1;
}

// ---- the view -------------------------------------------------------------------
struct View { V3 eye, right, up, fwd; float hfovDeg, aspect; };
inline V3 toWorld(const View& v, V3 c) { return car::add(car::add(car::scl(v.right, c.x), car::scl(v.up, c.y)), car::scl(v.fwd, c.z)); }
inline V3 toCam(const View& v, V3 w) { return car::v3(car::dot(w, v.right), car::dot(w, v.up), car::dot(w, v.fwd)); }
inline float yawOf(V3 fwd) { return atan2f(-fwd.x, -fwd.z); }  // about +y, 0 looking down -z

// Screen point (0..1 from the top left) -> unit direction in the camera frame, and back.
// The engine's FOV is horizontal (weapon_gl.h worldToNdc).
inline V3 screenToCam(float sx, float sy, float hfovDeg, float aspect) {
    float t = tanf(hfovDeg * 3.14159265f / 360.0f);
    return car::unit(car::v3((sx * 2.0f - 1.0f) * t, (1.0f - sy * 2.0f) * t / aspect, 1.0f));
}
inline bool camToScreen(V3 c, float hfovDeg, float aspect, float* sx, float* sy) {
    if (c.z < 1e-3f) return false;
    float t = tanf(hfovDeg * 3.14159265f / 360.0f);
    *sx = 0.5f + 0.5f * (c.x / c.z / t);
    *sy = 0.5f - 0.5f * (c.y / c.z / t * aspect);
    return true;
}

// ---- holding ----------------------------------------------------------------------
struct Grab {
    int body = -1;
    V3 local = {0, 0, 0};   // grab point, body frame
    V3 dirCam = {0, 0, 1};  // where it is held: unit direction in the camera frame
    float dist = 0;         // hold distance from the eye
    float mass = 0;
    bool joint = false;     // on a joint: the joint decides how it turns
    Q rel = {0, 0, 0, 1};   // lifted free objects: their angle to the view's yaw
    V3 lastTarget = {0, 0, 0};
    bool haveLast = false;
    float lag = 0;          // m from where it is held (the HUD's drag line)
    bool throwReq = false;
    int32_t pointer = -1;   // the finger holding it
    const void* scene = nullptr;  // the level it was grabbed in
    bool lifts() const { return mass <= kLiftMass; }
};

inline V3 grabPoint(const Grab& g, const void* scene) {
    const char* bi = car::body(scene, g.body);
    return bi ? car::add(car::rd3(bi), car::rot(car::rdq(bi + 0xc), g.local)) : car::v3(0, 0, 0);
}
inline V3 holdPoint(const Grab& g, const View& v) { return car::add(v.eye, car::scl(toWorld(v, g.dirCam), g.dist)); }

inline void start(Grab& g, const void* scene, int b, float mass, bool joint, V3 at, const View& v, int32_t pointer) {
    const char* bi = car::body(scene, b);
    Q q = car::rdq(bi + 0xc);
    g = Grab();
    g.body = b;
    g.local = car::rot(car::qconj(q), car::sub(at, car::rd3(bi)));
    V3 off = car::sub(at, v.eye);
    g.dist = car::clampf(car::length(off), kHoldMin, kReach);
    g.dirCam = car::unit(toCam(v, off));
    if (g.dirCam.z < 0.2f) g.dirCam = car::v3(0, 0, 1);
    g.mass = mass;
    g.joint = joint;
    g.rel = car::qmul(car::qaxis(car::v3(0, 1, 0), -yawOf(v.fwd)), q);
    g.pointer = pointer;
    g.scene = scene;
}

// Mass the body offers to a push at `at` along unit t, measured with a probe push taken
// back at once (car::pointMass with the Api alone).
inline float pointMass(const car::Api& api, void* phys, const void* scene, int b, V3 at, V3 t, float fallback) {
    V3 v0 = api.velAt(phys, b, &at);
    V3 j = car::scl(t, fallback);
    api.impulse(phys, scene, b, &at, &j, 1e9f);
    V3 v1 = api.velAt(phys, b, &at);
    j = car::scl(j, -1.0f);
    api.impulse(phys, scene, b, &at, &j, 1e9f);
    float dv = car::dot(car::sub(v1, v0), t);
    return dv > 1e-6f ? fminf(fallback / dv, fallback * 4.0f) : fallback;
}

// A pure turn of angular impulse L: equal and opposite pushes either side of c.
inline void couple(const car::Api& api, void* phys, const void* scene, int b, V3 c, V3 L) {
    float l = car::length(L);
    if (!(l > 1e-9f)) return;
    V3 n = car::scl(L, 1.0f / l);
    V3 r = car::scl(car::unit(car::cross(n, fabsf(n.y) < 0.9f ? car::v3(0, 1, 0) : car::v3(1, 0, 0))), 0.5f);
    V3 j = car::scl(car::cross(L, r), 1.0f / (2.0f * 0.25f));  // 2 r x j = L for r perpendicular to L, |r|^2 = 0.25
    V3 pa = car::add(c, r), pm = car::sub(c, r), nj = car::scl(j, -1.0f);
    api.impulse(phys, scene, b, &pa, &j, 1e9f);
    api.impulse(phys, scene, b, &pm, &nj, 1e9f);
}

// Lifted free objects turn with the view's yaw and keep their angle to it.
inline void turn(const Grab& g, const car::Api& api, void* phys, const void* scene, float dt, const View& v, Q q) {
    char* pb = car::physBody(phys, g.body);
    Q want = car::qmul(car::qaxis(car::v3(0, 1, 0), yawOf(v.fwd)), g.rel);
    Q e = car::qmul(want, car::qconj(q));
    if (e.w < 0) e = Q{-e.x, -e.y, -e.z, -e.w};
    V3 axis = car::v3(e.x, e.y, e.z);
    float s = car::length(axis);
    V3 wantW = car::v3(0, 0, 0);
    if (s > 1e-6f) {
        wantW = car::scl(axis, 2.0f * atan2f(s, e.w) * kTurn / s);
        float wl = car::length(wantW);
        if (wl > kMaxSpin) wantW = car::scl(wantW, kMaxSpin / wl);
    }
    V3 w0 = car::rd3(pb + car::kPbAng);
    V3 dw = car::sub(wantW, w0);
    float dwl = car::length(dw);
    if (dwl < 1e-4f) return;
    V3 u = car::scl(dw, 1.0f / dwl);
    V3 c = car::rd3(pb + car::kPbPos);  // centre of mass
    float probe = g.mass * 0.25f;
    couple(api, phys, scene, g.body, c, car::scl(u, probe));
    V3 w1 = car::rd3(pb + car::kPbAng);
    couple(api, phys, scene, g.body, c, car::scl(u, -probe));
    float resp = car::dot(car::sub(w1, w0), u);
    if (!(resp > 1e-6f)) return;
    float L = fminf(dwl * probe / resp * kGain, kForce * kTorqueArm * dt);
    couple(api, phys, scene, g.body, c, car::scl(u, L));
}

// Before each Physics::step while holding. False when the grab lets go: the body is gone
// or fixed now, or it is stuck too far from where it is held.
inline bool step(Grab& g, const car::Api& api, void* phys, const void* scene, float dt, const View& v) {
    char* pb = car::physBody(phys, g.body);
    const char* bi = car::body(scene, g.body);
    if (scene != g.scene || !pb || !bi || !pb[kPbDynamic]) return false;
    if (!(dt > 0)) return true;
    Q q = car::rdq(bi + 0xc);
    V3 at = car::add(car::rd3(bi), car::rot(q, g.local));
    V3 target = holdPoint(g, v);
    V3 err = car::sub(target, at);
    g.lag = car::length(err);
    if (g.lag > kBreak) return false;
    // Follow the hold point's own motion (walking, turning) and close the gap.
    V3 follow = g.haveLast ? car::scl(car::sub(target, g.lastTarget), 1.0f / dt) : car::v3(0, 0, 0);
    g.lastTarget = target;
    g.haveLast = true;
    V3 want = car::add(follow, car::scl(err, kFollow));
    float ws = car::length(want);
    if (ws > kMaxSpeed) want = car::scl(want, kMaxSpeed / ws);
    api.wake(phys, g.body);
    V3 dv = car::sub(want, api.velAt(phys, g.body, &at));
    float dvl = car::length(dv);
    if (dvl > 1e-5f) {
        float me = pointMass(api, phys, scene, g.body, at, car::scl(dv, 1.0f / dvl), g.mass);
        V3 j = car::scl(dv, me * kGain);
        float jl = car::length(j), cap = kForce * dt;
        if (jl > cap) j = car::scl(j, cap / jl);
        api.impulse(phys, scene, g.body, &at, &j, 1e9f);
    }
    if (!g.joint && g.lifts()) turn(g, api, phys, scene, dt, v, q);
    return true;
}

// FIRE while holding: out along the line from the eye through where it is held.
inline void throwIt(const Grab& g, const car::Api& api, void* phys, const void* scene, const View& v) {
    if (!car::physBody(phys, g.body) || !car::body(scene, g.body)) return;
    V3 at = grabPoint(g, scene);
    V3 dir = car::unit(toWorld(v, g.dirCam));
    float me = pointMass(api, phys, scene, g.body, at, dir, g.mass);
    V3 j = car::scl(dir, fminf(me * kThrowSpeed, kThrowImpulse));
    api.wake(phys, g.body);
    api.impulse(phys, scene, g.body, &at, &j, 1e9f);
}

// Walking slows down with the load: 40% slower at the lift limit and when dragging.
inline float walkScale(const Grab& g) {
    return g.body < 0 ? 1.0f : 1.0f - 0.4f * car::clampf(g.mass / kLiftMass, 0.0f, 1.0f);
}

// ---- touch and hold -------------------------------------------------------------------
// Fingers that went down where a grab may start (not on a button or the move stick), until
// they lift. One that stays within the slop for kPressTime tries a grab once.
struct Press { int32_t id; float x, y; float t0; bool moved, tried; };
struct Presses {
    Press p[10];
    int n = 0;
    void clear() { n = 0; }
    int find(int32_t id) const {
        for (int i = 0; i < n; ++i) if (p[i].id == id) return i;
        return -1;
    }
    void down(int32_t id, float x, float y, float now) {
        if (find(id) >= 0 || n >= 10) return;
        p[n++] = Press{id, x, y, now, false, false};
    }
    void move(int32_t id, float x, float y, float slop) {
        int i = find(id);
        if (i >= 0 && (x - p[i].x) * (x - p[i].x) + (y - p[i].y) * (y - p[i].y) > slop * slop) p[i].moved = true;
    }
    void up(int32_t id) {
        int i = find(id);
        if (i >= 0) p[i] = p[--n];
    }
    int due(float now) const {
        for (int i = 0; i < n; ++i)
            if (!p[i].moved && !p[i].tried && now - p[i].t0 >= kPressTime) return i;
        return -1;
    }
};

}  // namespace gb
