// What the engine drops from a scene while it reads it, read from the same bytes (SceneFile::parse
// -> Content::readCompressed): each shape's Physical flag (0x10 of the shape header's byte +31,
// clear for collide="false"; the engine keeps no shape flags and collides every shape) and the
// mod's vehicle and wheel settings (the engine keeps only the top speeds and each wheel's drive and
// travel). Bodies and shapes are numbered in file order, depth first, as SceneFile::parse numbers
// them (BodyInstance / ShapeInstance index). Layouts: tools/tdmod_scene.py, docs/SCENE-ENTITIES.md.
// Engine independent; no STL (the shim is built without it).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace meta {

const int kMaxVehicles = 255, kMaxWheels = 32, kMaxParts = 32;
const uint8_t kPhysical = 0x10;  // shape flags (header +31): Visible 0x20, Physical 0x10, ..., Static 0x01

struct WheelP {
    int body;    // wheel body index
    int parent;  // the body it hangs on: the chassis, or a trailer's body (the engine's WheelInstance +0x6c)
    float steer, drive, travelMin, travelMax;
};
struct VehicleP {
    int body;  // chassis body index
    float topspeed, reverse, spring, damping, accel, strength, friction, maxSteer, antispin, steerassist, antiroll, difflock;
    int nWheels, nParts;
    WheelP w[kMaxWheels];
    int part[kMaxParts];  // the vehicle's other bodies (refs besides the chassis)
};
struct Scene {
    uint8_t* noCollide = nullptr;  // bit per shape index: collide="false"
    size_t nShapes = 0;
    int nVehicles = 0;
    VehicleP* v = nullptr;  // kMaxVehicles
};

inline void release(Scene& s) {
    free(s.noCollide);
    free(s.v);
    s = Scene();
}
inline bool noCollide(const Scene& s, int shape) {
    return s.noCollide && shape >= 0 && (size_t)shape < s.nShapes && (s.noCollide[shape >> 3] >> (shape & 7) & 1);
}
inline const VehicleP* vehicle(const Scene& s, int chassisBody) {
    for (int i = 0; i < s.nVehicles; ++i)
        if (s.v[i].body == chassisBody) return &s.v[i];
    return nullptr;
}
inline const WheelP* wheel(const VehicleP& v, int body) {
    for (int i = 0; i < v.nWheels; ++i)
        if (v.w[i].body == body) return &v.w[i];
    return nullptr;
}
// The vehicle a wheel body belongs to (a trailer's wheels belong to the vehicle that lists them).
inline const VehicleP* vehicleOfWheel(const Scene& s, int wheelBody) {
    for (int i = 0; i < s.nVehicles; ++i)
        if (wheel(s.v[i], wheelBody)) return &s.v[i];
    return nullptr;
}

namespace detail {

struct R {
    const uint8_t* p;
    size_t n, at;
    bool ok;
    bool need(size_t k) { ok = ok && k <= n - at; return ok; }
    void skip(size_t k) { if (need(k)) at += k; }
    uint8_t u8() { uint8_t v = 0; if (need(1)) v = p[at++]; return v; }
    uint32_t u32() { uint32_t v = 0; if (need(4)) { memcpy(&v, p + at, 4); at += 4; } return v; }
    float f32() { float v = 0; if (need(4)) { memcpy(&v, p + at, 4); at += 4; } return v; }
    void cstr() {
        const void* e = ok && at < n ? memchr(p + at, 0, n - at) : nullptr;
        if (!e) { ok = false; return; }
        at = (size_t)((const uint8_t*)e - p) + 1;
    }
    void list(size_t item) {  // u32 count, then that many items of a fixed size
        uint32_t k = u32();
        if (k > 100000) ok = false;
        skip((size_t)k * item);
    }
};

struct Id { uint32_t id; int index; };
struct Grow {  // body ids in file order, shape flags, vehicles and wheels with entity ids
    Id* body = nullptr;
    size_t nBody = 0, capBody = 0;
    uint8_t* bits = nullptr;
    size_t nShape = 0, capBits = 0;
    struct Veh { uint32_t vid, body; uint32_t refs[kMaxParts + 1]; int nRefs; float f[12]; };
    struct Whl { uint32_t vehicle, parent, body; float steer, drive, tmin, tmax; };
    Veh* veh = nullptr;
    int nVeh = 0;
    Whl* whl = nullptr;
    int nWhl = 0, capWhl = 0;
    bool fail = false;
};

inline bool addBody(Grow& g, uint32_t id) {
    if (g.nBody == g.capBody) {
        size_t c = g.capBody ? g.capBody * 2 : 1024;
        Id* nb = (Id*)realloc(g.body, c * sizeof(Id));
        if (!nb) return false;
        g.body = nb;
        g.capBody = c;
    }
    g.body[g.nBody] = {id, (int)g.nBody};
    ++g.nBody;
    return true;
}
inline bool addShape(Grow& g, bool collide) {
    if ((g.nShape >> 3) >= g.capBits) {
        size_t c = g.capBits ? g.capBits * 2 : 1024;
        uint8_t* nb = (uint8_t*)realloc(g.bits, c);
        if (!nb) return false;
        memset(nb + g.capBits, 0, c - g.capBits);
        g.bits = nb;
        g.capBits = c;
    }
    if (!collide) g.bits[g.nShape >> 3] |= (uint8_t)(1u << (g.nShape & 7));
    ++g.nShape;
    return true;
}

inline void entity(R& r, Grow& g, int depth) {
    if (depth > 64) { r.ok = false; return; }
    const uint8_t type = r.u8();
    const uint32_t id = r.u32();
    const uint8_t ntags = r.u8();
    for (int t = 0; t < ntags && r.ok; ++t) { r.cstr(); r.cstr(); }
    r.cstr();  // name
    if (!r.ok) return;
    switch (type) {
    case 1:  // body
        r.skip(56);
        if (r.ok && !addBody(g, id)) g.fail = true;
        break;
    case 2: {  // shape: 66-byte header (+31 flags), RLE voxels, palette, scale, tail
        if (!r.need(66)) return;
        const bool collide = (r.p[r.at + 31] & kPhysical) != 0;
        r.skip(66);
        if (r.u8() != 1) { r.ok = false; return; }
        const uint32_t dx = r.u32(), dy = r.u32(), dz = r.u32();
        const uint32_t ln = r.u32();
        r.skip(ln);
        if (ln) r.skip(4);
        r.skip(4 + 8);
        // An empty shape (0 x 0 x 0, no voxels) gets no ShapeInstance: it takes no index.
        if (r.ok && dx && dy && dz && !addShape(g, collide)) g.fail = true;
        break;
    }
    case 3:  // light
        r.skip(99);
        r.cstr();
        r.skip(8);
        break;
    case 4:  // location
        r.skip(29);
        break;
    case 5:  // water
        r.skip(29 + 20);
        r.list(8);
        break;
    case 7: {  // joint, ropes with their knots
        const uint32_t jt = r.u32();
        r.skip(102);
        if (jt == 4) {
            r.skip(37);  // colour, five floats, active
            r.list(24);
        }
        break;
    }
    case 8: {  // vehicle
        Grow::Veh v;
        memset(&v, 0, sizeof v);
        v.vid = id;
        r.skip(1);
        v.body = r.u32();
        r.skip(28 + 28);
        r.list(4);  // wheels (the wheel entities name their vehicle)
        for (int k = 0; k < 8; ++k) v.f[k] = r.f32();  // topspeed .. max_steer
        r.skip(1);                                      // handbrake
        v.f[8] = r.f32();                               // antispin
        v.f[9] = r.f32();                               // steerassist
        r.skip(4);                                      // assist multiplier
        v.f[10] = r.f32();                              // antiroll
        r.cstr();                                       // sound
        r.skip(4 + 48);                                 // pitch, camera, player, exit, propeller
        v.f[11] = r.f32();                              // difflock
        r.skip(4 + 4);                                  // health, voxel count
        uint32_t nref = r.u32();
        if (nref > 100000) { r.ok = false; return; }
        for (uint32_t k = 0; k < nref && r.ok; ++k) {
            uint32_t ref = r.u32();
            if (v.nRefs < kMaxParts + 1) v.refs[v.nRefs++] = ref;
        }
        r.list(28);  // exhausts
        r.list(24);  // vitals
        r.skip(4);   // bounds
        if (r.ok && g.nVeh < kMaxVehicles) {
            if (!g.veh && !(g.veh = (Grow::Veh*)malloc(sizeof(Grow::Veh) * kMaxVehicles))) { g.fail = true; break; }
            g.veh[g.nVeh++] = v;
        }
        break;
    }
    case 9: {  // wheel
        Grow::Whl w;
        r.skip(1);
        w.vehicle = r.u32();
        w.parent = r.u32();
        w.body = r.u32();
        r.skip(4 + 28 + 28);
        w.steer = r.f32();
        w.drive = r.f32();
        w.tmin = r.f32();
        w.tmax = r.f32();
        r.skip(20);
        if (!r.ok) return;
        if (g.nWhl == g.capWhl) {
            int c = g.capWhl ? g.capWhl * 2 : 256;
            Grow::Whl* nw = (Grow::Whl*)realloc(g.whl, sizeof(Grow::Whl) * (size_t)c);
            if (!nw) { g.fail = true; break; }
            g.whl = nw;
            g.capWhl = c;
        }
        g.whl[g.nWhl++] = w;
        break;
    }
    case 11:  // trigger
        r.skip(29 + 4 + 4 + 12 + 4);
        r.list(8);
        r.cstr();
        r.skip(9);
        break;
    default:  // a type whose layout is not decoded (scripts, screens): stop
        r.ok = false;
        return;
    }
    if (!r.ok || g.fail) return;
    const uint32_t nch = r.u32();
    if (nch > 100000) { r.ok = false; return; }
    for (uint32_t k = 0; k < nch && r.ok && !g.fail; ++k) entity(r, g, depth + 1);
    if (r.u32() != 0xBEEFBEEFu) r.ok = false;
}

inline int cmpId(const void* a, const void* b) {
    uint32_t x = ((const Id*)a)->id, y = ((const Id*)b)->id;
    return x < y ? -1 : x > y;
}
inline int bodyIndex(const Grow& g, uint32_t id) {
    size_t lo = 0, hi = g.nBody;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (g.body[m].id < id) lo = m + 1;
        else hi = m;
    }
    return lo < g.nBody && g.body[lo].id == id ? g.body[lo].index : -1;
}

}  // namespace detail

// The decompressed scene (what SceneFile::parse reads). False if it is not understood: `out` is
// then empty and the engine's own behaviour stays (every shape collides, vehicles from their shapes).
inline bool read(const uint8_t* p, size_t n, Scene& out) {
    release(out);
    detail::R r{p, n, 0, true};
    detail::Grow g;
    r.skip(104);
    r.cstr();
    r.skip(130);
    r.cstr();
    r.skip(4);
    const uint32_t poly = r.u32();
    if (poly > 4096) r.ok = false;
    r.skip((size_t)poly * 8 + 34);
    const uint32_t pals = r.u32();
    if (pals < 1 || pals > 8192) r.ok = false;
    r.skip((size_t)pals * 10753);
    const uint32_t reg = r.u32();
    if (reg > 10000) r.ok = false;
    for (uint32_t k = 0; k < reg && r.ok; ++k) { r.cstr(); r.cstr(); }
    const uint32_t roots = r.u32();
    if (roots > 100000) r.ok = false;
    for (uint32_t k = 0; k < roots && r.ok && !g.fail; ++k) detail::entity(r, g, 0);
    bool good = r.ok && !g.fail;
    if (good && g.nVeh && !(out.v = (VehicleP*)calloc(kMaxVehicles, sizeof(VehicleP)))) good = false;
    if (good) {
        qsort(g.body, g.nBody, sizeof(detail::Id), detail::cmpId);
        int at[kMaxVehicles];  // g.veh -> out.v (-1: its chassis did not resolve)
        for (int i = 0; i < g.nVeh; ++i) {
            const detail::Grow::Veh& s = g.veh[i];
            VehicleP& v = out.v[out.nVehicles];
            at[i] = -1;
            v.body = detail::bodyIndex(g, s.body);
            if (v.body < 0) continue;
            float* f[12] = {&v.topspeed, &v.reverse, &v.spring, &v.damping, &v.accel, &v.strength, &v.friction, &v.maxSteer,
                            &v.antispin, &v.steerassist, &v.antiroll, &v.difflock};
            for (int k = 0; k < 12; ++k) *f[k] = s.f[k];
            for (int k = 0; k < s.nRefs && v.nParts < kMaxParts; ++k) {
                int b = detail::bodyIndex(g, s.refs[k]);
                if (b >= 0 && b != v.body) v.part[v.nParts++] = b;
            }
            at[i] = out.nVehicles++;
        }
        // Wheels name their vehicle by its entity id.
        for (int i = 0; i < g.nWhl; ++i) {
            const detail::Grow::Whl& s = g.whl[i];
            for (int k = 0; k < g.nVeh; ++k) {
                if (g.veh[k].vid != s.vehicle || at[k] < 0) continue;
                VehicleP& v = out.v[at[k]];
                const int b = detail::bodyIndex(g, s.body), pb = detail::bodyIndex(g, s.parent);
                if (b >= 0 && v.nWheels < kMaxWheels) v.w[v.nWheels++] = {b, pb, s.steer, s.drive, s.tmin, s.tmax};
                break;
            }
        }
        out.noCollide = g.bits;
        out.nShapes = g.nShape;
        g.bits = nullptr;
    }
    free(g.body);
    free(g.bits);
    free(g.veh);
    free(g.whl);
    if (!good) release(out);
    return good;
}

}  // namespace meta
