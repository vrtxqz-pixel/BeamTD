// Drivable vehicles on the engine's own physics.
//
// The engine loads vehicles (a dynamic chassis body plus one static body per
// wheel) but cannot drive them: Physics::prepareWheels only pins the chassis to
// its wheels. Here the chassis stays a real dynamic voxel body - it collides,
// shoves debris and takes collision damage like anything else - and is carried
// by a ray-cast suspension: every physics substep a ray under each wheel gives
// the spring compression, and spring, damper, tyre grip, engine and brakes act
// on the chassis as impulses before the engine's solver runs. The wheel bodies
// become display only (taken out of the collision grid) and are posed every
// frame: suspension travel, steering, and spin from the distance rolled.
//
// Engine independent apart from the layouts below and the function pointers in
// Api; tools/harness runs it against the real engine library on the desktop.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "scene_meta.h"

namespace car {

struct V3 { float x, y, z; };
struct Q { float x, y, z, w; };
inline V3 v3(float x, float y, float z) { return {x, y, z}; }
inline V3 add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 scl(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return sqrtf(dot(a, a)); }
inline V3 unit(V3 a) { float l = length(a); return l > 1e-6f ? scl(a, 1.0f / l) : v3(0, 0, 0); }
inline Q qmul(Q a, Q b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q qconj(Q a) { return {-a.x, -a.y, -a.z, a.w}; }
inline Q qnorm(Q a) {
    float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
    return l > 1e-9f ? Q{a.x / l, a.y / l, a.z / l, a.w / l} : Q{0, 0, 0, 1};
}
inline Q qaxis(V3 axis, float angle) { float s = sinf(angle * 0.5f); return {axis.x * s, axis.y * s, axis.z * s, cosf(angle * 0.5f)}; }
inline V3 rot(Q q, V3 v) {
    V3 u = {q.x, q.y, q.z};
    V3 t = scl(cross(u, v), 2.0f);
    return add(add(v, scl(t, q.w)), cross(u, t));
}
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline V3 flat(V3 a) { V3 f = unit(v3(a.x, 0, a.z)); return f.x == 0 && f.z == 0 ? a : f; }

// ---- engine layouts (v4.2; 64-bit / 32-bit) --------------------------------------
const bool k64 = sizeof(void*) == 8;
const size_t kSdBodies = k64 ? 0x18 : 0x0c, kSdShapes = k64 ? 0x30 : 0x18, kSdWheels = k64 ? 0xc0 : 0x60;
const size_t kSdGrid = k64 ? 0x1c0 : 0x120;  // SceneFile::parse: ShapeGrid::build(scene + this, scene, 8)
const size_t kBodySz = k64 ? 88 : 76, kShapeSz = k64 ? 256 : 216, kWheelSz = 0x80, kPbSz = 0xe0;
const size_t kBodyShapes = 0x40;
const size_t kShAabb = k64 ? 0xb8 : 0x90, kShBody = k64 ? 0xd0 : 0xa8, kShLPos = k64 ? 0xd4 : 0xac, kShLQ = k64 ? 0xe0 : 0xb8;
const size_t kShDims = 0x1c;  // ShapeInstance voxel dims (3 x int32), both ABIs
const size_t kPhSlots = k64 ? 0x18 : 0x0c;
const size_t kPbPos = 0x04, kPbQ = 0x10, kPbVel = 0x3c, kPbAng = 0x48, kPbInvMass = 0x70, kPbAwake = 0x84;

struct Span { char* b; char* e; size_t n(size_t sz) const { return b && e > b ? (size_t)(e - b) / sz : 0; } };
inline Span span(const void* base, size_t off) { char* const* p = (char* const*)((const char*)base + off); return {p[0], p[1]}; }

struct Api {
    int (*ray)(const void* scene, const V3* o, const V3* d, float maxDist, void* hit);
    V3 (*velAt)(const void* phys, int body, const V3* point);
    void (*impulse)(void* phys, const void* scene, int body, const V3* point, const V3* j, float maxDv);
    void (*wake)(void* phys, int body);
    void (*gridBuild)(void* grid, const void* scene, float cell);
    // Spawning (spawn.h): new bodies the way App::carve makes debris.
    void (*spawnDebris)(void* scene, const void* pieces, void* outShapes, void* outBodies);
    void (*addBody)(void* phys, const void* scene, int body);
    void (*voxScope)(void* scope, const void* shape);   // makes a shape's voxels resident
    void (*voxScopeEnd)(void* scope);
    void (*freeMem)(void* p);                            // the engine's operator delete
};

// mp.h syncs car indices below 16 only; map mods (single player) may list more.
const int kMaxCars = 255, kMaxWheels = 32, kMaxShapes = 4;  // obey_scene.h kMaxVehicles; wheels: tdmod_scene.py MAX_WHEELS (Workshop vehicles have up to 22)
const int kMaxParts = 32;  // bodies of a vehicle besides its chassis and wheels
const int kMaxSpawned = 16;  // spawning stops at this many cars in all (mp.h car indices)
const float kGravity = 9.8f;

struct Wheel {
    int body, rec;
    int shape[kMaxShapes], nShapes;
    V3 shapeLPos[kMaxShapes]; Q shapeLQ[kMaxShapes];
    V3 boxMid[kMaxShapes]; float boxR[kMaxShapes];  // shape box centre (wheel frame) and its bounding radius
    V3 local;      // wheel centre at rest, chassis frame
    Q rel;         // wheel orientation relative to the chassis
    float radius;
    bool steer, drive;
    float steerF, driveF;  // the mod's steer and drive factors (signed steer: a tank's rear wheels turn the other way)
    float spin, spinRate;  // rolled angle (rad) and its rate
    float ext;             // suspension: wheel centre below its rest point (m, + = drooped)
    bool contact;
};

struct Car {
    int chassis = -1;
    int n = 0;
    Wheel w[kMaxWheels];
    int part[kMaxParts], nParts = 0;  // the vehicle's other bodies (turret, tracks, arms): its suspension rays pass them
    bool drivable = false;
    bool spawned = false;  // a copy made by spawn.h (not one of the level's cars)
    float mass = 1, travel = 0.3f, k = 0, c = 0;
    float lift = 0;      // wheels work this far below where the mod puts them (init: chassis as low as its wheels)
    float top = 15, accel = 6;
    float reverse = 0;     // reverse top speed (m/s); 0: 40% of top
    float maxSteer = 0.6f; // full lock (rad) at a standstill
    float grip = 1;        // tyre friction against Teardown's default 1.3
    float steer = 0;     // current front wheel angle
    float speed = 0;     // along the chassis forward, m/s
    bool grounded = false;
    V3 boxLo = {0, 0, 0}, boxHi = {0, 0, 0};  // chassis box, chassis frame
    V3 lastVel = {0, 0, 0};
    float impactT = -1, impactDv = 0, impactQuiet = 0;  // an impact being measured (crashes)
    V3 impactVel = {0, 0, 0};
    float crashCool = 0;
    float still = 0;  // how long it has rested parked (s); put to sleep after a while
    int seats = 0;        // 1 or 2 (driver, passenger); 0 for a trailer
    float health = 100;   // 0: the engine is dead (dmg::carWear)
    float burning = -1;   // seconds the hood has been on fire, -1 if not
    bool fireMine = false;  // this phone set it on fire and blows it up
    // Driven on another phone: follow its reported pose (already extrapolated
    // to now by the caller) by velocity, so the car still collides here.
    bool remote = false;
    V3 rPos = {0, 0, 0}, rVel = {0, 0, 0};
    Q rQ = {0, 0, 0, 1};
    float rSteer = 0;
    // Driver input (local player or a remote one).
    float throttle = 0, steerIn = 0;
    bool brake = false, handbrake = true;
};

struct World {
    Car cars[kMaxCars];
    int n = 0;
    const void* builtFor = nullptr;  // wheels vector the cars were built from
    int nMod = 0;                     // cars a map mod lists: chassis, then wheel bodies
    int mod[kMaxCars][1 + kMaxWheels] = {};
    int modWheels[kMaxCars] = {};
    Api api = {};
    const meta::Scene* meta = nullptr;  // what the engine dropped from the level (scene_meta.h): collide="false", vehicle settings
};

inline char* body(const void* scene, int i) { Span s = span(scene, kSdBodies); return i >= 0 && (size_t)i < s.n(kBodySz) ? s.b + (size_t)i * kBodySz : nullptr; }
inline char* shape(const void* scene, int i) { Span s = span(scene, kSdShapes); return i >= 0 && (size_t)i < s.n(kShapeSz) ? s.b + (size_t)i * kShapeSz : nullptr; }
inline char* physBody(void* phys, int b) {
    if (!phys) return nullptr;
    Span slots = span(phys, kPhSlots);
    if (b < 0 || (size_t)b >= slots.n(4)) return nullptr;
    int slot = ((int*)slots.b)[b];
    Span pb = span(phys, 0);
    return slot >= 0 && (size_t)slot < pb.n(kPbSz) ? pb.b + (size_t)slot * kPbSz : nullptr;
}
inline V3 rd3(const char* p) { V3 v; memcpy(&v, p, 12); return v; }
inline Q rdq(const char* p) { Q q; memcpy(&q, p, 16); return q; }

// Ray against the world, passing through car c's own bodies (a ray starting
// inside its voxels hits them at 0, so step on at least half a voxel). Distance or -1.
inline float castRay(const World& wd, const Car& c, const void* scene, V3 o, V3 d, float maxDist) {
    float went = 0;
    for (int k = 0; k < 32 && went < maxDist; ++k) {
        alignas(16) unsigned char hit[256];
        memset(hit, 0, sizeof hit);
        *(int*)hit = -1;
        V3 from = add(o, scl(d, went));
        float left = maxDist - went;
        if (!wd.api.ray(scene, &from, &d, left, hit)) return -1;
        float dist;
        memcpy(&dist, hit + 4, 4);
        if (!(dist >= 0) || dist > left) return -1;
        const char* s = shape(scene, *(int*)hit);
        // A collide="false" shape carries no wheel (on PC it touches nothing).
        if (wd.meta && meta::noCollide(*wd.meta, *(int*)hit)) { went += fmaxf(dist + 0.03f, 0.05f); continue; }
        int b = s ? *(const int*)(s + kShBody) : -1;
        bool own = b == c.chassis;
        for (int i = 0; i < c.nParts && !own; ++i) own = b == c.part[i];
        for (int i = 0; i < c.n && !own; ++i) own = b == c.w[i].body;
        if (!own) return went + dist;
        went += fmaxf(dist + 0.03f, 0.05f);
    }
    return -1;
}

// Mass the body offers to an impulse at `at` along unit `t` (linear and
// rotational response together), measured with a probe impulse taken back at once.
inline float pointMass(const World& wd, void* phys, const void* scene, int b, V3 at, V3 t, float fallback) {
    V3 v0 = wd.api.velAt(phys, b, &at);
    V3 j = scl(t, fallback);
    wd.api.impulse(phys, scene, b, &at, &j, 1e9f);
    V3 v1 = wd.api.velAt(phys, b, &at);
    j = scl(j, -1.0f);
    wd.api.impulse(phys, scene, b, &at, &j, 1e9f);
    float dv = dot(sub(v1, v0), t);
    return dv > 1e-6f ? fminf(fallback / dv, fallback * 4.0f) : fallback;
}

inline void placeShapes(void* scene, const Wheel& w, V3 p, Q q) {
    for (int s = 0; s < w.nShapes; ++s) {
        char* sh = shape(scene, w.shape[s]);
        if (!sh) continue;
        V3 wp = add(p, rot(q, w.shapeLPos[s]));
        Q wq = qnorm(qmul(q, w.shapeLQ[s]));
        memcpy(sh, &wp, 12);
        memcpy(sh + 0xc, &wq, 16);
        // World box for the renderer's culling (a cube around the wheel).
        float* box = (float*)(sh + kShAabb);
        V3 centre = add(p, rot(q, w.boxMid[s]));
        float r = w.boxR[s];
        V3 nlo = sub(centre, v3(r, r, r)), nhi = add(centre, v3(r, r, r));
        memcpy(box, &nlo, 12);
        memcpy(box + 3, &nhi, 12);
    }
}

// Find the cars, take their wheels out of collisions and off their pins.
// Call after the level's physics is built; again when the scene changes.
inline bool init(World& wd, void* scene, void* phys) {
    Span wv = span(scene, kSdWheels);
    if (wv.b == wd.builtFor && wd.n) return false;
    wd.builtFor = wv.b;
    wd.n = 0;
    size_t nrec = wv.n(kWheelSz);
    // The level's wheel records first, then the cars a map mod lists (mod.json
    // map.vehicles: chassis and wheel bodies, no wheel records).
    for (size_t i = 0; i < nrec + (size_t)wd.nMod && wd.n < kMaxCars; ++i) {
        int recs[kMaxWheels], wbodies[kMaxWheels], cnt = 0, chassis;
        bool ok = true;
        if (i < nrec) {
            chassis = *(int*)(wv.b + i * kWheelSz + 0x6c);
            if (chassis < 0) continue;
            for (size_t j = i; j < nrec; ++j) {
                const char* r = wv.b + j * kWheelSz;
                if (*(const int*)(r + 0x6c) != chassis) continue;
                if (cnt == kMaxWheels) { ok = false; break; }
                recs[cnt] = (int)j;
                wbodies[cnt++] = *(const int*)(r + 0x68);
            }
        } else {
            const int* m = wd.mod[i - nrec];
            chassis = m[0];
            for (int k = 0; k < wd.modWheels[i - nrec] && k < kMaxWheels; ++k) { recs[cnt] = -1; wbodies[cnt++] = m[1 + k]; }
            const char* cb0 = body(scene, chassis);
            if (!cb0 || !cb0[0x34]) continue;  // a mod's chassis must be a loose (dynamic) body
        }
        if (!ok) continue;
        bool seen = false;
        for (int c = 0; c < wd.n; ++c) seen |= wd.cars[c].chassis == chassis;
        if (seen) continue;
        Car c;
        c.chassis = chassis;
        const char* cb = body(scene, chassis);
        char* cp = physBody(phys, chassis);
        if (!cb || !cp) continue;
        V3 cpos = rd3(cb);
        Q cq = rdq(cb + 0xc), inv = qconj(cq);
        for (int k = 0; k < cnt; ++k) {
            Wheel& w = c.w[c.n];
            memset(&w, 0, sizeof w);
            w.rec = recs[k];
            w.body = wbodies[k];
            const char* wb = body(scene, w.body);
            if (!wb) { ok = false; break; }
            w.local = rot(inv, sub(rd3(wb), cpos));
            w.rel = qnorm(qmul(inv, rdq(wb + 0xc)));
            Span sh = span(wb, kBodyShapes);
            float diameter = 0.2f;
            for (size_t s = 0; s < sh.n(4) && w.nShapes < kMaxShapes; ++s) {
                int si = ((int*)sh.b)[s];
                const char* sp = shape(scene, si);
                if (!sp) continue;
                w.shape[w.nShapes] = si;
                w.shapeLPos[w.nShapes] = rd3(sp + kShLPos);
                w.shapeLQ[w.nShapes] = rdq(sp + kShLQ);
                ++w.nShapes;
                const float* box = (const float*)(sp + kShAabb);
                for (int a = 0; a < 3; ++a) diameter = fmaxf(diameter, box[3 + a] - box[a]);
                V3 lo = rd3((const char*)box), hi = rd3((const char*)box + 12);
                V3 mid = scl(add(lo, hi), 0.5f);
                w.boxMid[w.nShapes - 1] = rot(qconj(rdq(wb + 0xc)), sub(mid, rd3(wb)));
                w.boxR[w.nShapes - 1] = 0.5f * length(sub(hi, lo)) + 0.05f;
            }
            w.radius = clampf(diameter * 0.5f, 0.2f, 1.5f);
            ++c.n;
        }
        if (!ok || c.n < 3) continue;
        {   // Chassis box in its own frame, from its shapes' world boxes.
            V3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
            Span sh = span(cb, kBodyShapes);
            for (size_t s = 0; s < sh.n(4); ++s) {
                const char* sp = shape(scene, ((int*)sh.b)[s]);
                if (!sp) continue;
                const float* bx = (const float*)(sp + kShAabb);
                for (int corner = 0; corner < 8; ++corner) {
                    V3 wpt = v3(bx[(corner & 1) ? 3 : 0], bx[(corner & 2) ? 4 : 1], bx[(corner & 4) ? 5 : 2]);
                    V3 l = rot(inv, sub(wpt, cpos));
                    lo = v3(fminf(lo.x, l.x), fminf(lo.y, l.y), fminf(lo.z, l.z));
                    hi = v3(fmaxf(hi.x, l.x), fmaxf(hi.y, l.y), fmaxf(hi.z, l.z));
                }
            }
            if (lo.x < hi.x) { c.boxLo = lo; c.boxHi = hi; }
        }
        {   // A chassis that reaches as low as its wheels (tracks, a hull or skirts round the road
            // wheels) would rest on the ground with no wheel touching it, and never move. The
            // wheels then work lower, so the lowest chassis shape clears the ground by kClear
            // (at most a wheel radius); they are still drawn where the mod puts them. Exact shape
            // boxes from their voxel dims (0.1 m) and local poses; world boxes of turned shapes
            // reach far lower than their voxels.
            const float kVoxel = 0.1f, kClear = 0.05f;
            float hullLo = 1e9f, wheelLo = 1e9f, rMax = 0;
            Span sh = span(cb, kBodyShapes);
            for (size_t s = 0; s < sh.n(4); ++s) {
                const int si = ((int*)sh.b)[s];
                const char* sp = shape(scene, si);
                if (!sp || (wd.meta && meta::noCollide(*wd.meta, si))) continue;  // collide="false" (a tank's tracks) touches nothing
                const int* dm = (const int*)(sp + kShDims);
                V3 lp = rd3(sp + kShLPos);
                Q lq = rdq(sp + kShLQ);
                for (int corner = 0; corner < 8; ++corner) {
                    V3 l = v3((corner & 1) ? dm[0] * kVoxel : 0, (corner & 2) ? dm[1] * kVoxel : 0, (corner & 4) ? dm[2] * kVoxel : 0);
                    hullLo = fminf(hullLo, add(lp, rot(lq, l)).y);
                }
            }
            for (int k = 0; k < c.n; ++k) {
                wheelLo = fminf(wheelLo, c.w[k].local.y - c.w[k].radius);
                rMax = fmaxf(rMax, c.w[k].radius);
            }
            // Both boxes hold every voxel: the higher of the two lows is the tighter bound (a
            // shape's local pose and the engine's collision box disagree on some turned parts).
            if (c.boxLo.x < c.boxHi.x) hullLo = fmaxf(hullLo, c.boxLo.y);
            c.lift = hullLo < 1e8f ? clampf(wheelLo - hullLo + kClear, 0.0f, rMax) : 0.0f;
        }
        float minZ = 1e9f, maxZ = -1e9f, sumR = 0;
        for (int k = 0; k < c.n; ++k) { minZ = fminf(minZ, c.w[k].local.z); maxZ = fmaxf(maxZ, c.w[k].local.z); sumR += c.w[k].radius; }
        // The mod's own settings when the scene has them (its <vehicle> and <wheel> attributes, as PC
        // drives it): which wheels steer and how far (signed), which drive, top speeds, steering
        // lock, tyre friction, and its other bodies (turret, tracks), which the suspension rays
        // pass. Without them (classic converted maps): front wheels steer, all drive.
        const meta::VehicleP* vp = wd.meta ? meta::vehicle(*wd.meta, chassis) : nullptr;
        if (!vp && wd.meta) vp = meta::vehicleOfWheel(*wd.meta, c.w[0].body);  // a trailer's body: the vehicle listing its wheels
        bool anyDrive = false;
        for (int k = 0; k < c.n; ++k) {
            Wheel& w = c.w[k];
            const meta::WheelP* wp = vp ? meta::wheel(*vp, w.body) : nullptr;
            w.steerF = wp ? clampf(wp->steer, -1.0f, 1.0f)
                          : (w.local.z < minZ + 0.3f * (maxZ - minZ) && maxZ - minZ > 0.5f ? 1.0f : 0.0f);
            w.driveF = wp ? fmaxf(0.0f, wp->drive) : 1.0f;
            w.steer = w.steerF != 0;
            w.drive = w.driveF > 0;
            anyDrive |= w.drive;
        }
        if (vp) {
            for (int k = 0; k < vp->nParts && c.nParts < kMaxParts; ++k) c.part[c.nParts++] = vp->part[k];
            if (vp->maxSteer > 0.01f && vp->maxSteer < 1.5f) c.maxSteer = vp->maxSteer;
            if (vp->friction > 0.05f && vp->friction < 20.0f) c.grip = vp->friction / 1.3f;
        }
        // A trailer has all its wheels behind its origin (the front hangs on a hitch); a mod's
        // vehicle drives when one of its wheels does.
        c.drivable = vp ? anyDrive : minZ < 0.0f;
        c.handbrake = c.drivable;  // a trailer rolls with whatever pulls it
        float inv_m = *(float*)(cp + kPbInvMass);
        c.mass = inv_m > 0 ? 1.0f / inv_m : 1000.0f;
        float r = sumR / c.n;
        bool big = r > 0.6f;
        c.seats = !c.drivable ? 0 : (big ? 1 : 2);  // the loader has one seat
        c.travel = big ? 0.35f : 0.28f;
        c.top = big ? 8.0f : 22.0f;
        c.accel = big ? 3.0f : 7.0f;
        if (vp && vp->topspeed > 0.1f && vp->topspeed < 200.0f) {
            c.top = vp->topspeed;
            c.reverse = vp->reverse > 0.1f ? fminf(vp->reverse, vp->topspeed) : 0.0f;
        }
        // Spring holds the car at its parked height with half the travel used;
        // damping a little under critical.
        float perWheel = c.mass / c.n;
        c.k = perWheel * kGravity / (0.5f * c.travel);
        c.c = 2.0f * 0.55f * sqrtf(c.k * perWheel);
        for (int k = 0; k < c.n; ++k) c.w[k].ext = 0;
        wd.cars[wd.n++] = c;
    }
    // Wheels: off their pins, and out of the collision grid (bodies and shapes
    // moved far away while it is rebuilt: the grid places shapes from their
    // body poses); from now on they are only drawn.
    V3 far = v3(0, -20000, 0);
    for (int ci = 0; ci < wd.n; ++ci) {
        Car& c = wd.cars[ci];
        for (int k = 0; k < c.n; ++k) {
            if (c.w[k].rec >= 0) *(int*)(wv.b + (size_t)c.w[k].rec * kWheelSz + 0x68) = -1;
            if (char* wb = body(scene, c.w[k].body)) memcpy(wb, &far, 12);
            if (char* wp = physBody(phys, c.w[k].body)) memcpy(wp + kPbPos, &far, 12);
            for (int s = 0; s < c.w[k].nShapes; ++s) {
                char* sh = shape(scene, c.w[k].shape[s]);
                if (!sh) continue;
                float* box = (float*)(sh + kShAabb);
                for (int a = 0; a < 6; ++a) box[a] = (a % 3 == 1) ? far.y + (a < 3 ? 0.0f : 1.0f) : 0.0f;
                memcpy(sh, &far, 12);
            }
        }
    }
    if (wd.n && wd.api.gridBuild) wd.api.gridBuild((char*)scene + kSdGrid, scene, 8.0f);
    // Parked cars stay asleep where the map put them, as every other body: waking them
    // here also woke every jointed part (doors, hoods) and kept hundreds of bodies awake.
    // Driving a car or hitting it wakes it, and the suspension takes over from there.
    return true;
}

inline void follow(World& wd, Car& c, void* scene, void* phys, char* pb, float dt) {
    (void)scene;
    if (wd.api.wake) wd.api.wake(phys, c.chassis);
    V3 pos = rd3(pb + kPbPos);
    Q q = rdq(pb + kPbQ);
    V3 err = sub(c.rPos, pos);
    if (length(err) > 6.0f) {  // too far behind (joined late, lag spike): jump there
        memcpy(pb + kPbPos, &c.rPos, 12);
        memcpy(pb + kPbQ, &c.rQ, 16);
        if (char* b = body(scene, c.chassis)) { memcpy(b, &c.rPos, 12); memcpy(b + 0xc, &c.rQ, 16); }
        pos = c.rPos; q = c.rQ; err = v3(0, 0, 0);
    }
    V3 fix = scl(err, 6.0f);
    float fl = length(fix);
    if (fl > 12.0f) fix = scl(fix, 12.0f / fl);
    V3 vel = add(c.rVel, fix);
    memcpy(pb + kPbVel, &vel, 12);
    Q dq = qnorm(qmul(c.rQ, qconj(q)));
    if (dq.w < 0) dq = Q{-dq.x, -dq.y, -dq.z, -dq.w};
    float s = sqrtf(dq.x * dq.x + dq.y * dq.y + dq.z * dq.z);
    float angle = 2.0f * atan2f(s, dq.w);
    V3 ang = s > 1e-6f ? scl(v3(dq.x / s, dq.y / s, dq.z / s), clampf(angle * 6.0f, -8.0f, 8.0f)) : v3(0, 0, 0);
    memcpy(pb + kPbAng, &ang, 12);
    V3 fwd = rot(q, v3(0, 0, -1));
    c.speed = dot(c.rVel, fwd);
    c.steer += (c.rSteer - c.steer) * fminf(1.0f, dt * 12.0f);
    c.grounded = true;
    for (int k = 0; k < c.n; ++k) {
        Wheel& w = c.w[k];
        w.ext += (0 - w.ext) * fminf(1.0f, dt * 8.0f);
        w.spinRate = c.speed / w.radius;
        w.spin += w.spinRate * dt;
        w.contact = true;
    }
}

// Before the engine's solver, every substep. dt is the substep length.
inline void substep(World& wd, void* scene, void* phys, float dt) {
    if (!(dt > 0)) return;
    for (int ci = 0; ci < wd.n; ++ci) {
        Car& c = wd.cars[ci];
        char* pb = physBody(phys, c.chassis);
        if (!pb) continue;
        if (c.remote) { follow(wd, c, scene, phys, pb, dt); continue; }
        if (c.health <= 0) c.throttle = 0;  // wrecked: the engine is dead, it only rolls and steers
        bool driven = fabsf(c.throttle) > 0.01f || fabsf(c.steerIn) > 0.01f || c.brake || (c.drivable && !c.handbrake);
        if (driven && wd.api.wake) wd.api.wake(phys, c.chassis);
        if (*(int*)(pb + kPbAwake) <= 0) {  // parked and asleep: resting on its wheels (as a remote car is drawn)
            c.grounded = true;
            for (int k = 0; k < c.n; ++k) c.w[k].contact = true;
            continue;
        }
        V3 pos = rd3(pb + kPbPos);
        Q q = rdq(pb + kPbQ);
        V3 up = rot(q, v3(0, 1, 0)), fwd = rot(q, v3(0, 0, -1)), right = rot(q, v3(1, 0, 0));
        V3 vel = rd3(pb + kPbVel), angVel = rd3(pb + kPbAng);
        c.speed = dot(vel, fwd);
        bool parked = !driven && (c.handbrake || !c.drivable);
        // Parked, nobody at the wheel, barely moving: the parking brake holds it
        // where it stands (no sideways creep, no slow turning), before and after
        // the tyre forces, which on uneven ground turn the springs' rocking into a
        // slow walk. The springs still settle it; a real knock is faster than this
        // and moves it. Not a trailer: its truck must pull it away from rest.
        bool hold = parked && c.drivable && hypotf(vel.x, vel.z) < 0.3f && fabsf(angVel.y) < 0.3f;
        auto holdStill = [&]() {
            V3 v = rd3(pb + kPbVel), a = rd3(pb + kPbAng);
            v.x = v.z = 0;
            a.y = 0;
            memcpy(pb + kPbVel, &v, 12);
            memcpy(pb + kPbAng, &a, 12);
        };
        if (hold) { holdStill(); c.speed = 0; }
        // Steering: less lock at speed, eased toward the input.
        float lock = c.maxSteer / (1.0f + fabsf(c.speed) * 0.08f);
        c.steer += (-c.steerIn * lock - c.steer) * fminf(1.0f, dt * 10.0f);
        float sumDrive = 0;
        for (int k = 0; k < c.n; ++k) sumDrive += c.w[k].drive ? c.w[k].driveF : 0.0f;
        float perWheel = c.mass / c.n;
        int contacts = 0;
        struct Tyre { int k; V3 at, tf, ts; float maxJ, cap, drive, lat, lon, mS, mF; bool braking; } ty[kMaxWheels];
        int nt = 0;
        for (int k = 0; k < c.n; ++k) {
            Wheel& w = c.w[k];
            float half = 0.5f * c.travel;
            V3 top = add(pos, rot(q, add(w.local, v3(0, half - c.lift, 0))));  // wheel centre at full bump
            float span = c.travel + w.radius;
            float d = castRay(wd, c, scene, top, scl(up, -1.0f), span);
            w.contact = d >= 0;
            if (!w.contact) {
                w.ext += (half - w.ext) * fminf(1.0f, dt * 8.0f);  // droop
                w.spinRate *= 1.0f - fminf(1.0f, dt * 0.5f);
                if (w.drive && fabsf(c.throttle) > 0.01f) w.spinRate += c.throttle * 30.0f * dt;
                w.spin += w.spinRate * dt;
                continue;
            }
            ++contacts;
            float extNow = d - w.radius - half;                   // + below rest
            float compression = c.travel - (d - w.radius);        // 0 fully drooped .. travel fully bumped
            w.ext = extNow;
            V3 centre = add(top, scl(up, -(d - w.radius)));
            V3 contact = add(centre, scl(up, -w.radius));
            V3 vc = wd.api.velAt(phys, c.chassis, &centre);
            float vUp = dot(vc, up);
            float force = c.k * compression - c.c * vUp;
            if (force < 0) force = 0;
            float normalJ = force * dt;
            // Tyre directions (front wheels turned by the steering).
            Q sq = w.steer ? qaxis(up, c.steer * w.steerF) : Q{0, 0, 0, 1};
            Tyre& t = ty[nt++];
            t.k = k;
            // Spring straight up, tyre forces level: a tilted car (a step under one
            // wheel) would otherwise turn part of its weight into a sideways shove.
            t.tf = flat(rot(sq, fwd));
            t.ts = flat(rot(sq, right));
            t.at = add(contact, scl(up, w.radius));  // grip acts at axle height: less body roll
            float vf = dot(vc, t.tf);
            t.maxJ = c.grip * (1.1f * normalJ + 0.25f * perWheel * kGravity * dt);  // friction circle
            t.braking = c.handbrake || c.brake || (c.throttle * vf < -0.05f && fabsf(vf) > 0.5f);
            t.cap = t.braking ? (c.handbrake ? 1.2f : 0.9f) * perWheel * kGravity * dt : 0;
            // A trailer only rolls when pulled: a light hold at a crawl keeps it
            // from rolling down a slight slope and dragging its truck along.
            if (!c.drivable && !t.braking && fabsf(vf) < 0.5f) { t.braking = true; t.cap = 0.15f * perWheel * kGravity * dt; }
            // Driver off the pedals at a crawl: hold it, as an automatic would,
            // instead of rolling away.
            if (c.drivable && !t.braking && fabsf(c.throttle) < 0.01f && fabsf(vf) < 1.0f) { t.braking = true; t.cap = 0.9f * perWheel * kGravity * dt; }
            // Engine or rolling resistance; brakes and sideways grip are solved below.
            t.drive = 0;
            if (!t.braking && w.drive && fabsf(c.throttle) > 0.01f) {
                float topNow = c.throttle > 0 ? c.top : (c.reverse > 0 ? c.reverse : c.top * 0.4f);
                float room = fmaxf(0.0f, 1.0f - fabsf(c.speed) / topNow);
                if (c.throttle * c.speed < 0) room = 1.0f;
                t.drive = c.throttle * c.accel * room * c.mass * (w.driveF / sumDrive) * dt;  // split by drive factor
            } else if (!t.braking) {
                t.drive = -vf * perWheel * 0.02f;
            }
            t.drive = clampf(t.drive, -t.maxJ, t.maxJ);
            t.lat = t.lon = 0;
            V3 j = add(v3(0, normalJ, 0), scl(t.tf, t.drive));
            wd.api.impulse(phys, scene, c.chassis, &t.at, &j, 50.0f);
            w.spinRate = vf / w.radius;
            if (w.drive && !t.braking && fabsf(c.throttle) > 0.01f && fabsf(t.drive) > t.maxJ * 0.98f) w.spinRate += c.throttle * 8.0f;
            w.spin += w.spinRate * dt;
        }
        // Grip and brakes, after every spring has pushed: a spring's push tips
        // the body, and grip solved against that passing wobble instead of the
        // real slide cancels out over the four wheels, so a parked car crept
        // away. A few passes, each wheel against the velocity the others left,
        // each stopping the slip with the mass the body shows at that wheel.
        for (int i = 0; i < nt; ++i) {
            ty[i].mS = pointMass(wd, phys, scene, c.chassis, ty[i].at, ty[i].ts, perWheel);
            ty[i].mF = ty[i].braking ? pointMass(wd, phys, scene, c.chassis, ty[i].at, ty[i].tf, perWheel) : 0;
        }
        for (int pass = 0; pass < 4; ++pass) {
            for (int i = 0; i < nt; ++i) {
                Tyre& t = ty[i];
                V3 vc = wd.api.velAt(phys, c.chassis, &t.at);
                float lat = t.lat - dot(vc, t.ts) * t.mS;
                float lon = t.braking ? clampf(t.lon - dot(vc, t.tf) * t.mF, -t.cap, t.cap) : 0;
                float lim = fmaxf(0.0f, t.maxJ - fabsf(t.drive)), f = sqrtf(lat * lat + lon * lon);
                if (f > lim) { lat *= lim / f; lon *= lim / f; }
                V3 j = add(scl(t.ts, lat - t.lat), scl(t.tf, lon - t.lon));
                t.lat = lat;
                t.lon = lon;
                wd.api.impulse(phys, scene, c.chassis, &t.at, &j, 50.0f);
            }
        }
        if (hold) holdStill();
        c.grounded = contacts > 0;
        // Parked and settled: let it sleep like any resting body, so nothing
        // (a joint, a voxel touching the ground) nudges it along forever. A hit
        // or the engine's joints wake it again.
        if (parked && contacts == nt && nt == c.n && hypotf(vel.x, vel.z) < 0.15f && length(angVel) < 0.15f) c.still += dt;
        else c.still = 0;
        if (c.still > 0.5f) {
            memset(pb + kPbVel, 0, 24);
            *(int*)(pb + kPbAwake) = 0;
            c.still = 0;
        }
        for (int k = 0; k < c.n; ++k) {
            float& s = c.w[k].spin;
            while (s > 6.2831853f) s -= 6.2831853f;
            while (s < -6.2831853f) s += 6.2831853f;
        }
    }
}

// After the physics step: wheels follow the chassis.
inline void visuals(World& wd, void* scene) {
    for (int ci = 0; ci < wd.n; ++ci) {
        Car& c = wd.cars[ci];
        const char* cb = body(scene, c.chassis);
        if (!cb) continue;
        V3 cpos = rd3(cb);
        Q cq = rdq(cb + 0xc);
        for (int k = 0; k < c.n; ++k) {
            Wheel& w = c.w[k];
            float ext = clampf(w.ext, -0.5f * c.travel, 0.5f * c.travel);
            V3 p = add(cpos, rot(cq, add(w.local, v3(0, -ext, 0))));
            Q local = w.steer ? qaxis(v3(0, 1, 0), c.steer * w.steerF) : Q{0, 0, 0, 1};
            local = qmul(local, qaxis(v3(1, 0, 0), w.spin));
            Q q = qnorm(qmul(cq, qmul(local, w.rel)));
            char* wb = body(scene, w.body);
            if (wb) { memcpy(wb, &p, 12); memcpy(wb + 0xc, &q, 16); }
            placeShapes(scene, w, p, q);
        }
    }
}

// A hard hit: where (on the chassis surface, toward the motion it lost) and how
// hard (horizontal speed lost in one step, m/s).
struct Crash { int car; V3 point; V3 dir; float strength; };

// After the physics step: detect crashes. Returns how many were written.
inline int crashes(World& wd, void* scene, void* phys, float dt, Crash* out, int max) {
    int n = 0;
    for (int ci = 0; ci < wd.n; ++ci) {
        Car& c = wd.cars[ci];
        char* pb = physBody(phys, c.chassis);
        if (!pb) continue;
        V3 v = rd3(pb + kPbVel);
        V3 hv = v3(v.x, 0, v.z), hvPrev = v3(c.lastVel.x, 0, c.lastVel.z);
        c.lastVel = v;
        c.crashCool -= dt;
        // A voxel wall stops a car over a few steps, in bursts. An impact is a
        // step losing speed faster than 40 m/s² (any braking is gentler); it lasts
        // until 0.1 s pass without one, and its strength is the largest change
        // from the velocity just before it (a rebound counts too).
        float stepDv = length(sub(hv, hvPrev));
        bool hard = dt > 0 && stepDv > 40.0f * dt;
        if (c.impactT < 0) {
            if (!hard || c.crashCool > 0) continue;
            c.impactT = 0;
            c.impactQuiet = 0;
            c.impactVel = hvPrev;
            c.impactDv = stepDv;
            continue;
        }
        c.impactT += dt;
        c.impactDv = fmaxf(c.impactDv, length(sub(hv, c.impactVel)));
        c.impactQuiet = hard ? 0 : c.impactQuiet + dt;
        if ((c.impactQuiet < 0.1f && c.impactT < 0.4f) || n >= max) continue;
        float lost = c.impactDv;
        V3 before = c.impactVel;
        c.impactT = -1;
        if (lost < 5.0f || length(before) < 4.0f) continue;
        c.crashCool = 0.35f;
        const char* cb = body(scene, c.chassis);
        V3 cpos = rd3(cb);
        Q q = rdq(cb + 0xc);
        V3 dirW = unit(v3(before.x, 0, before.z));
        V3 dl = rot(qconj(q), dirW);
        V3 mid = scl(add(c.boxLo, c.boxHi), 0.5f), half = scl(sub(c.boxHi, c.boxLo), 0.5f);
        float t = 1e9f;
        if (fabsf(dl.x) > 1e-3f) t = fminf(t, half.x / fabsf(dl.x));
        if (fabsf(dl.z) > 1e-3f) t = fminf(t, half.z / fabsf(dl.z));
        if (t > 1e8f) t = 0;
        V3 local = add(mid, scl(dl, t));
        local.y = c.boxLo.y + 0.45f * (c.boxHi.y - c.boxLo.y);
        out[n++] = {ci, add(cpos, rot(q, local)), dirW, lost};
    }
    return n;
}

// Nearest drivable car within reach, -1 if none (whether a seat is free is up to the caller).
inline int nearest(const World& wd, const void* scene, V3 at, float reach) {
    int best = -1;
    float bestD = reach;
    for (int i = 0; i < wd.n; ++i) {
        const Car& c = wd.cars[i];
        if (!c.drivable) continue;
        const char* cb = body(scene, c.chassis);
        if (!cb) continue;
        // Distance to the chassis box (in its frame, flattened), not its origin.
        V3 l = rot(qconj(rdq(cb + 0xc)), sub(at, rd3(cb)));
        float dx = fmaxf(0.0f, fmaxf(c.boxLo.x - l.x, l.x - c.boxHi.x));
        float dz = fmaxf(0.0f, fmaxf(c.boxLo.z - l.z, l.z - c.boxHi.z));
        float dy = fmaxf(0.0f, fmaxf(c.boxLo.y - 2.0f - l.y, l.y - c.boxHi.y - 0.5f));
        float d = sqrtf(dx * dx + dz * dz);
        if (dy < 0.01f && d < bestD) { bestD = d; best = i; }
    }
    return best;
}

inline V3 chassisPos(const void* scene, const Car& c) { const char* b = body(scene, c.chassis); return b ? rd3(b) : v3(0, 0, 0); }
inline Q chassisQ(const void* scene, const Car& c) { const char* b = body(scene, c.chassis); return b ? rdq(b + 0xc) : Q{0, 0, 0, 1}; }

}  // namespace car
