// Obey builder: the engine's compiled scene as tools/tdmod_scene.py writes it
// (Scene.pack, Header, Entity / Shape / Record payloads, dump at zlib level 6).
#pragma once
#include "obey_vox.h"
#include "obey_tpl.h"

namespace obey {

// The .tdmod limits (native/mods.h kMaxScene / kMaxSceneExpanded): sized for maps at the
// mod's own 0.1 m voxels.
const int64_t kMaxCompressed = 256 * kMib;
const int64_t kMaxRaw = 512 * kMib;
// Shapes: the engine reads a list (an entity's children too) of at most kMaxList; palettes: it loads
// 8,194 (tested), each shape stores a u32 index.
const int kMaxShapes = 100000, kMaxPalettes = 8192, kMaxLights = 128;
const uint32_t kSentinel = 0xBEEFBEEFu;
const int kMaxList = 100000, kMaxJoints = 20000, kMaxKnots = 1024, kMaxVehicles = 255, kMaxWheels = 32, kMaxWaters = 64,
          kMaxWaterVertices = 4096, kMaxLocations = 10000;
enum { kTBody = 1, kTShape = 2, kTLight = 3, kTLocation = 4, kTWater = 5, kTJoint = 7, kTVehicle = 8, kTWheel = 9 };
enum { kBall = 1, kHinge = 2, kPrismatic = 3, kRope = 4 };
inline const char* typeName(int t) {
    switch (t) {
        case kTBody: return "body";
        case kTShape: return "shape";
        case kTLight: return "light";
        case kTLocation: return "location";
        case kTWater: return "water";
        case kTJoint: return "joint";
        case kTVehicle: return "vehicle";
        case kTWheel: return "wheel";
    }
    return "unknown";
}

// struct.pack("<f", x): OverflowError when a finite x rounds to infinity.
inline bool packF32(double x, uint8_t* out, Err& e) {
    float y = (float)x;
    if (isinf(y) && !isinf(x)) return fatal(e, "float too large to pack with f format");
    memcpy(out, &y, 4);
    return true;
}
inline bool packF32s(const double* v, int n, uint8_t* out, Err& e) {
    for (int i = 0; i < n; ++i)
        if (!packF32(v[i], out + 4 * i, e)) return false;
    return true;
}
inline double f32At(const uint8_t* p) {
    float y;
    memcpy(&y, p, 4);
    return y;
}
inline void putU32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

// make_material(rgb, alpha, emissive, mtype): 34 bytes
inline bool makeMaterial(const double* rgb, double alpha, double em, int mtype, uint8_t* m, Err& e) {
    memset(m, 0, 34);
    m[0] = (uint8_t)mtype;
    return packF32s(rgb, 3, m + 1, e) && packF32(alpha, m + 13, e) && packF32(em, m + 29, e);
}

// quat_from_matrix (row-major 3x3 -> x y z w)
inline void quatFromMatrix(const double* m, double* q) {
    double t = m[0] + m[4] + m[8];
    if (t > 0) {
        double s = sqrt(t + 1) * 2;
        q[0] = (m[7] - m[5]) / s; q[1] = (m[2] - m[6]) / s; q[2] = (m[3] - m[1]) / s; q[3] = s / 4;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        double s = sqrt(1 + m[0] - m[4] - m[8]) * 2;
        q[0] = s / 4; q[1] = (m[1] + m[3]) / s; q[2] = (m[2] + m[6]) / s; q[3] = (m[7] - m[5]) / s;
    } else if (m[4] > m[8]) {
        double s = sqrt(1 + m[4] - m[0] - m[8]) * 2;
        q[0] = (m[1] + m[3]) / s; q[1] = s / 4; q[2] = (m[5] + m[7]) / s; q[3] = (m[2] - m[6]) / s;
    } else {
        double s = sqrt(1 + m[8] - m[0] - m[4]) * 2;
        q[0] = (m[2] + m[6]) / s; q[1] = (m[5] + m[7]) / s; q[2] = s / 4; q[3] = (m[3] - m[1]) / s;
    }
}

// ---- 3x3 row-major math in Python's operation order ------------------------------------
inline void mul3(const double* a, const double* b, double* o) {
    double r[9];
    for (int i = 0; i < 9; ++i)
        r[i] = a[(i / 3) * 3] * b[i % 3] + a[(i / 3) * 3 + 1] * b[i % 3 + 3] + a[(i / 3) * 3 + 2] * b[i % 3 + 6];
    memcpy(o, r, sizeof r);
}
inline void mv3(const double* a, const double* v, double* o) {
    double r[3];
    for (int i = 0; i < 3; ++i) r[i] = a[i * 3] * v[0] + a[i * 3 + 1] * v[1] + a[i * 3 + 2] * v[2];
    memcpy(o, r, sizeof r);
}
inline void add3(const double* a, const double* b, double* o) {
    for (int i = 0; i < 3; ++i) o[i] = a[i] + b[i];
}
inline void tr3(const double* m, double* o) {
    double r[9] = {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
    memcpy(o, r, sizeof r);
}
// tdmod_obey.to_local(t, R, p)
inline void toLocal(const double* t, const double* R, const double* p, double* o) {
    double rt[9], d[3] = {p[0] - t[0], p[1] - t[1], p[2] - t[2]};
    tr3(R, rt);
    mv3(rt, d, o);
}
const double kI3d[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

// ---- payload templates --------------------------------------------------------------------
const int kShapeHdrSize = 66, kBodySize = 56, kLightSize = 108;

// density: the float at +33, which the engine multiplies into the body's mass
// noCollide: Teardown's collide="false", Physical (0x10) cleared in the shape flags at +31
inline bool shapeHeader(const double* pos, const double* quat, uint32_t palette, double density, bool noCollide, uint8_t* h, Err& e) {
    memcpy(h, tpl::kShapeHdr, kShapeHdrSize);
    if (noCollide) h[31] &= (uint8_t)~0x10;
    if (!packF32s(pos, 3, h + 1, e) || !packF32s(quat, 4, h + 13, e) || !packF32(density, h + 33, e)) return false;
    putU32(h + 41, palette);
    return packF32s(pos, 3, h + 45, e);
}
inline bool dynamicBody(const double* pos, const double* quat, bool wheel, uint8_t* b, Err& e) {
    memcpy(b, tpl::kBody, kBodySize);
    if (!packF32s(pos, 3, b + 1, e) || !packF32s(quat, 4, b + 13, e)) return false;
    b[53] = wheel ? 0 : 1;
    b[54] = 0;
    return true;
}
inline bool lightPayload(const double* pos, const double* quat, const double* color, uint8_t* b, Err& e) {
    memcpy(b, tpl::kLight, kLightSize);
    double c[3];
    for (int i = 0; i < 3; ++i) c[i] = pyMax(0.0, pyMin(12.0, color[i]));
    return packF32s(pos, 3, b + 2, e) && packF32s(quat, 4, b + 14, e) && packF32s(c, 3, b + 30, e) && packF32(7.6, b + 46, e) &&
           packF32(0.2, b + 50, e);
}

// ---- the byte stream: counts, or feeds zlib level 6 ---------------------------------------------
struct Out {
    bool sizing = true;
    uint64_t size = 0;
    z_stream* z = nullptr;
    Bytes* dst = nullptr;
    uint8_t buf[1 << 14];  // zlib is fed in small steps: cancel is checked between them
    size_t fill = 0;
    bool ok = true;
    Progress* prog = nullptr;
    bool cancel = false;
    bool flush(int mode) {
        z->next_in = buf;
        z->avail_in = (uInt)fill;
        for (;;) {
            if (!dst->reserve(dst->n + (1 << 16) + 1)) return ok = false;
            z->next_out = dst->p + dst->n;
            z->avail_out = (uInt)(dst->cap - dst->n - 1);
            int r = deflate(z, mode);
            dst->n = (size_t)(z->next_out - dst->p);
            if (r == Z_STREAM_ERROR) return ok = false;
            if (mode == Z_FINISH ? r == Z_STREAM_END : z->avail_in == 0) break;
        }
        fill = 0;
        setDone(prog, (int64_t)size);
        if (cancelled(prog)) cancel = true;
        return ok;
    }
    void add(const void* d, size_t n) {
        size += n;
        if (sizing || !ok || cancel) return;
        const uint8_t* p = (const uint8_t*)d;
        while (n && ok && !cancel) {
            size_t k = sizeof buf - fill < n ? sizeof buf - fill : n;
            memcpy(buf + fill, p, k);
            fill += k;
            p += k;
            n -= k;
            if (fill == sizeof buf) flush(Z_NO_FLUSH);
        }
    }
    void u8(uint8_t v) { add(&v, 1); }
    void u32(uint32_t v) { uint8_t b[4]; putU32(b, v); add(b, 4); }
    void cstr(const char* s) { add(s, strlen(s) + 1); }
};

}  // namespace obey
