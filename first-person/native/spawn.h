// Spawning more cars: a copy of one of the level's own cars, made of new
// engine bodies the way App::carve makes debris (spawnDebrisBodies, then
// Physics::addBody; the caller adds the shapes to the renderer). The chassis is
// a new dynamic body; each wheel a static one, taken out of the collision grid
// like the level's wheels (car::init), and drawn by car::visuals.
//
// Templates are snapshotted when the level's cars are found, so a copy is
// always the undamaged car, even after the original was crushed or blown up.
#pragma once
#include <stdlib.h>
#include "car.h"

namespace car {

// DebrisPiece (spawnDebrisBodies' input; v4.2, 64-bit / 32-bit):
// source shape +0, dims +8/+4, offset in the source +0x14/+0x10,
// vector<uint8_t> voxels +0x20/+0x1c, int64 voxel count +0x38/+0x28.
const size_t kPieceSz = k64 ? 0x40 : 0x30;
const size_t kPcDims = k64 ? 0x08 : 0x04, kPcOff = k64 ? 0x14 : 0x10, kPcVox = k64 ? 0x20 : 0x1c, kPcCount = k64 ? 0x38 : 0x28;
// ShapeInstance: voxel dims +0x1c (both), resident voxels vector<uint8_t> +0x48/+0x3c.
const size_t kShVox = k64 ? 0x48 : 0x3c;  // kShDims: car.h
const size_t kBodyDynamic = 0x34;  // BodyInstance, same below the shape vector on both

struct TplShape {
    int src = -1;          // shape it was copied from (palette, scale)
    int dims[3] = {};
    unsigned char* vox = nullptr;
    int64_t count = 0;
    V3 lpos = {0, 0, 0};   // pose relative to the chassis body
    Q lq = {0, 0, 0, 1};
};
struct Template {
    int car = -1;          // the level's car it copies (index in World::cars)
    TplShape chassis;
    TplShape wheel[kMaxWheels];
};
const int kMaxTemplates = 4;
struct Spawner {
    Template t[kMaxTemplates];
    int n = 0;
    const void* builtFor = nullptr;  // the World::builtFor it was taken for
};

inline bool snapShape(const World& wd, const void* scene, int si, V3 bpos, Q bq, TplShape& out) {
    const char* sh = shape(scene, si);
    if (!sh || !wd.api.voxScope || !wd.api.voxScopeEnd) return false;
    alignas(16) unsigned char scope[64] = {};
    wd.api.voxScope(scope, sh);
    const int* dims = (const int*)(sh + kShDims);
    size_t n = (size_t)dims[0] * dims[1] * dims[2];
    Span v = span(sh, kShVox);
    bool ok = n > 0 && v.n(1) == n;
    if (ok) {
        out.vox = (unsigned char*)malloc(n);
        ok = out.vox != nullptr;
    }
    if (ok) {
        memcpy(out.vox, v.b, n);
        out.count = 0;
        for (size_t i = 0; i < n; ++i) out.count += out.vox[i] != 0;
        memcpy(out.dims, dims, sizeof out.dims);
        out.src = si;
        Q inv = qconj(bq);
        out.lpos = rot(inv, sub(rd3(sh), bpos));
        out.lq = qnorm(qmul(inv, rdq(sh + 0xc)));
    }
    wd.api.voxScopeEnd(scope);
    return ok && out.count > 0;
}

inline void freeTemplates(Spawner& sp) {
    for (int i = 0; i < sp.n; ++i) {
        free(sp.t[i].chassis.vox);
        for (TplShape& w : sp.t[i].wheel) free(w.vox);
    }
    sp = Spawner{};
}

// After car::init found the level's cars (call every step; cheap when done).
// Needs the wheels at their drawn place: run after car::visuals has posed them once.
inline void snapTemplates(Spawner& sp, const World& wd, const void* scene) {
    if (sp.builtFor == wd.builtFor && sp.builtFor) return;
    freeTemplates(sp);
    sp.builtFor = wd.builtFor;
    for (int ci = 0; ci < wd.n && sp.n < kMaxTemplates; ++ci) {
        const Car& c = wd.cars[ci];
        if (!c.drivable || c.spawned) continue;
        const char* cb = body(scene, c.chassis);
        if (!cb) continue;
        Span shs = span(cb, kBodyShapes);
        if (shs.n(4) != 1) continue;  // the level's cars are one shape each; keep to that
        V3 bpos = rd3(cb);
        Q bq = rdq(cb + 0xc);
        Template& t = sp.t[sp.n];
        t = Template{};
        t.car = ci;
        bool ok = snapShape(wd, scene, ((int*)shs.b)[0], bpos, bq, t.chassis);
        for (int k = 0; k < c.n && ok; ++k) ok = c.w[k].nShapes == 1 && snapShape(wd, scene, c.w[k].shape[0], bpos, bq, t.wheel[k]);
        if (ok) ++sp.n;
        else { free(t.chassis.vox); for (TplShape& w : t.wheel) free(w.vox); t = Template{}; }
    }
}

// libc++ vector<int> as spawnDebrisBodies fills it (allocated by the engine).
struct IntVec { int* b = nullptr; int* e = nullptr; int* cap = nullptr; size_t n() const { return b ? (size_t)(e - b) : 0; } };

// A copy of template ti with its chassis at pos, turned yaw about up. Outside
// Physics::step only. Returns the new car's index in wd.cars or -1; newShapes
// gets the shapes for the renderer (at most kMaxWheels + 1).
inline int spawnCar(Spawner& sp, World& wd, void* scene, void* phys, int ti, V3 pos, float yaw, int* newShapes, int* nNew) {
    *nNew = 0;
    const Api& a = wd.api;
    if (ti < 0 || ti >= sp.n || wd.n >= kMaxSpawned || !a.spawnDebris || !a.addBody || !a.freeMem || !a.gridBuild) return -1;
    const Template& t = sp.t[ti];
    const Car& src = wd.cars[t.car];
    Q q = qaxis(v3(0, 1, 0), yaw);
    // Pieces: the chassis, then each wheel, each placed where it goes by moving
    // its source shape there for the call (the piece is built at the source's pose).
    const TplShape* parts[1 + kMaxWheels];
    int np = 0;
    parts[np++] = &t.chassis;
    for (int k = 0; k < src.n; ++k) parts[np++] = &t.wheel[k];
    alignas(16) unsigned char pieces[(1 + kMaxWheels) * 0x40] = {};
    struct Saved { V3 p; Q q; } saved[1 + kMaxWheels];
    for (int i = 0; i < np; ++i) {
        const TplShape& s = *parts[i];
        unsigned char* pc = pieces + (size_t)i * kPieceSz;
        *(int*)pc = s.src;
        memcpy(pc + kPcDims, s.dims, 12);
        memset(pc + kPcOff, 0, 12);
        size_t n = (size_t)s.dims[0] * s.dims[1] * s.dims[2];
        unsigned char* vec[3] = {s.vox, s.vox + n, s.vox + n};
        memcpy(pc + kPcVox, vec, sizeof vec);
        memcpy(pc + kPcCount, &s.count, 8);
        char* sh = shape(scene, s.src);
        saved[i] = {rd3(sh), rdq(sh + 0xc)};
        V3 wp = add(pos, rot(q, s.lpos));
        Q wq = qnorm(qmul(q, s.lq));
        memcpy(sh, &wp, 12);
        memcpy(sh + 0xc, &wq, 16);
    }
    unsigned char* pv[3] = {pieces, pieces + (size_t)np * kPieceSz, pieces + (size_t)np * kPieceSz};
    IntVec outS, outB;
    a.spawnDebris(scene, pv, &outS, &outB);
    for (int i = 0; i < np; ++i) {  // sources back (the scene's shapes may have moved in memory)
        char* sh = shape(scene, parts[i]->src);
        memcpy(sh, &saved[i].p, 12);
        memcpy(sh + 0xc, &saved[i].q, 16);
    }
    bool ok = outS.n() == (size_t)np && outB.n() == (size_t)np;
    int ci = -1;
    if (ok) {
        // A debris body starts at its shape; the car's geometry is measured from
        // the level car's body origin, so put the body there, the shape at its offset.
        if (char* b = body(scene, outB.b[0])) { memcpy(b, &pos, 12); memcpy(b + 0xc, &q, 16); }
        if (char* sh = shape(scene, outS.b[0])) { memcpy(sh + kShLPos, &t.chassis.lpos, 12); memcpy(sh + kShLQ, &t.chassis.lq, 16); }
        // Wheels are static bodies, like the level's; then into physics.
        for (int i = 1; i < np; ++i) if (char* b = body(scene, outB.b[i])) b[kBodyDynamic] = 0;
        for (int i = 0; i < np; ++i) a.addBody(phys, scene, outB.b[i]);
        ci = wd.n++;
        Car& c = wd.cars[ci];
        c = src;
        c.spawned = true;
        c.chassis = outB.b[0];
        c.remote = false;
        c.throttle = c.steerIn = 0;
        c.brake = false;
        c.handbrake = true;
        c.speed = c.steer = 0;
        c.health = 100;
        c.burning = -1;
        c.fireMine = false;
        c.still = 0;
        c.lastVel = v3(0, 0, 0);
        c.impactT = -1;
        c.crashCool = 0;
        for (int k = 0; k < c.n; ++k) {
            Wheel& w = c.w[k];
            w.body = outB.b[1 + k];
            w.rec = -1;
            w.shape[0] = outS.b[1 + k];
            w.nShapes = 1;
            w.spin = w.spinRate = w.ext = 0;
        }
        // Wheels out of the collision grid, as car::init does for the level's.
        V3 far = v3(0, -20000, 0);
        for (int k = 0; k < c.n; ++k) {
            if (char* wb = body(scene, c.w[k].body)) memcpy(wb, &far, 12);
            if (char* wp = physBody(phys, c.w[k].body)) memcpy(wp + kPbPos, &far, 12);
            if (char* sh = shape(scene, c.w[k].shape[0])) {
                float* box = (float*)(sh + kShAabb);
                for (int b = 0; b < 6; ++b) box[b] = (b % 3 == 1) ? far.y + (b < 3 ? 0.0f : 1.0f) : 0.0f;
                memcpy(sh, &far, 12);
            }
        }
        a.gridBuild((char*)scene + kSdGrid, scene, 8.0f);
        if (a.wake) a.wake(phys, c.chassis);
        for (int i = 0; i < np; ++i) newShapes[(*nNew)++] = outS.b[i];
    }
    if (outS.b) a.freeMem(outS.b);
    if (outB.b) a.freeMem(outB.b);
    return ci;
}

}  // namespace car
