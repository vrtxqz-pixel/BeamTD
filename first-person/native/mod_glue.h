// Spawn mods in the running game (included by fp_shim.cpp inside its namespace, after the
// car code): the Spawn panel's mod items and the scripts' Spawn() build a prefab
// (spawn_prefab.h) and place it through an engine Builder; the script host (script_host.h)
// gets a World over the real engine. Engine recipes: docs/MOD-RUNTIME.md.
#include "spawn_instance.h"
#include "mod_particles.h"

namespace modrt {

using sh::Q4;
using sh::V3;
using sh::Xf;
char gMsg[96];
inline void say(const char* m) {
    snprintf(gMsg, sizeof gMsg, "%s", m);
    drv::gSpawnMsg = gMsg;
    drv::gSpawnMsgAt = nowSec();
}

// ---- engine entry points (dlsym in installHooks) ------------------------------------------------
typedef void (*BuildPalettesFn)(void* es2, const void* scene);
typedef void* (*NewFn)(size_t);
typedef void (*AddAngVelFn)(void* phys, int body, const Vec3* dw);
typedef float (*BodyMassFn)(const void* phys, int body);
typedef void (*FireSpawnFn)(void* scene, const Vec3* pos);
typedef int (*ClosestFn)(const void* scene, const Vec3* p, float maxDist, void* out);
typedef void (*RetireShapeFn)(void* renderer, int shape);
typedef void (*SetLoopFn)(void* audio, const LcxxString* name, float volume);
typedef void (*TocfunctionFn)(void);
BuildPalettesFn e_buildPalettes;
NewFn e_new;
AddAngVelFn e_addAngVel;
BodyMassFn e_bodyMass;
FireSpawnFn e_fireSpawn;
ClosestFn e_closest;
RetireShapeFn e_retireShape;
SetLoopFn e_setLoop;
lua_CFunction (*l_tocfunction)(lua_State*, int);
void (*l_getfield)(lua_State*, int, const char*);
void (*l_settop)(lua_State*, int);

sh::Host gHost;
bool gHostReady;
double gTickMs, gUpdMs, gDrawMs;
long gNRays, gNParticles, gNLoops, gNHoles;
// a script took the camera in the last frame: the player is piloting what it drives
bool gPilot;
int gPilotFrames;
// the keys the running scripts read, for the touch buttons (kKeys indices)
bool gKeyUsed[sh::kNumKeys];
bool gKeyDown[sh::kNumKeys];
double gMouseDx, gMouseDy;

// 64-bit / 32-bit layouts (docs/MOD-RUNTIME.md; 32-bit marked there as static reading)
const size_t kShScale = 0x28, kShPal = 0x2c, kShDensity = car::k64 ? 0x88 : 0x60;
const size_t kShCount = 0xb0;  // int64 voxel count (64-bit)
// ShapeInstance byte that App::carve and damageScene skip a shape by (both ABIs read it right after
// the body index: x86_64 cmpb 0xf8, arm64 ldrb #0xf8, x86 cmpb 0xd0, armv7 ldrb.w #0xd0)
const size_t kShNoCarve = car::k64 ? 0xf8 : 0xd0;
const size_t kBodyShapes = 0x40, kBodyDyn = 0x34;
const size_t kSdJoints = car::k64 ? 0x90 : 0x48, kJointSz = car::k64 ? 0xc8 : 0xb8, kJointConnected = car::k64 ? 0xa8 : 0x9c;
const size_t kPalSz = 0x2000;
const size_t kVoxPalTex = car::k64 ? 0xc8 : 0x94, kVoxParTex = car::k64 ? 0xcc : 0x98, kVoxPalCount = car::k64 ? 0xd8 : 0xa4;

struct EVec { char* b; char* e; char* cap; };
inline EVec* evec(void* base, size_t off) { return (EVec*)((char*)base + off); }
// push_back of n bytes onto an engine std::vector (allocated with the engine's operator new)
inline char* evecGrow(EVec* v, size_t n) {
    size_t used = (size_t)(v->e - v->b), cap = (size_t)(v->cap - v->b);
    if (used + n > cap) {
        if (!e_new || !drv::gW.api.freeMem) return nullptr;
        size_t nc = cap ? cap * 2 : 64 * n;
        while (nc < used + n) nc *= 2;
        char* nb = (char*)e_new(nc);
        if (!nb) return nullptr;
        if (used) memcpy(nb, v->b, used);
        if (v->b) drv::gW.api.freeMem(v->b);
        v->b = nb;
        v->e = nb + used;
        v->cap = nb + nc;
    }
    char* at = v->e;
    memset(at, 0, n);
    v->e += n;
    return at;
}

inline Vec3 vf(V3 v) { return Vec3{(float)v.x, (float)v.y, (float)v.z}; }
inline V3 vd(Vec3 v) { return sh::v3(v.x, v.y, v.z); }
inline V3 vdc(car::V3 v) { return sh::v3(v.x, v.y, v.z); }
inline void* scene() { return gPhysScene; }

// ---- palettes ------------------------------------------------------------------------------------
// The engine's Palette (0x2000 B): 256 materials of 24 B (type, RGBA bytes, then reflectivity,
// shininess, metalness, emissive floats) and 8 identity tables; from the scene file's 34-byte entries.
struct PalKey { uint64_t hash; int idx; };
PalKey gPals[256];
int gNPals;
const void* gPalScene;
bool gPalDirty;
inline uint64_t fnv(const uint8_t* d, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= d[i]; h *= 1099511628211ull; }
    return h;
}
inline int palette(const uint8_t* file) {
    void* sc = scene();
    if (!sc) return -1;
    if (gPalScene != sc) { gNPals = 0; gPalScene = sc; }
    uint64_t h = fnv(file, 256 * 34);
    for (int i = 0; i < gNPals; ++i)
        if (gPals[i].hash == h) return gPals[i].idx;
    EVec* v = evec(sc, 0);
    int idx = (int)((v->e - v->b) / (ptrdiff_t)kPalSz);
    if (idx >= 8191) return -1;
    char* p = evecGrow(v, kPalSz);
    if (!p) return -1;
    for (int i = 0; i < 256; ++i) {
        const uint8_t* f = file + i * 34;
        char* m = p + i * 24;
        float rgba[4], tail[4];
        memcpy(rgba, f + 1, 16);
        memcpy(tail, f + 17, 16);
        m[0] = (char)f[0];
        for (int k = 0; k < 4; ++k) m[1 + k] = (char)(uint8_t)fmaxf(0.0f, fminf(255.0f, rgba[k] * 255.0f + 0.5f));
        memcpy(m + 8, tail, 16);
    }
    for (int t = 0; t < 8; ++t)
        for (int i = 0; i < 256; ++i) p[0x1800 + t * 256 + i] = (char)i;
    if (gNPals < 256) gPals[gNPals++] = PalKey{h, idx};
    gPalDirty = true;
    return idx;
}
// Re-uploads every palette to the renderer in use (before new shapes are handed to it).
inline void uploadPalettes() {
    if (!gPalDirty || !gApp || !scene()) return;
    gPalDirty = false;
    bool es2 = *((unsigned char*)gApp + drv::kAppUseEs2) != 0;
    if (es2) {
        if (e_buildPalettes) e_buildPalettes((char*)gApp + drv::kAppEs2, scene());
        return;
    }
    char* vr = (char*)gApp + drv::kAppVoxR;
    EVec* v = evec(scene(), 0);
    int n = (int)((v->e - v->b) / (ptrdiff_t)kPalSz);
    unsigned char* rgba = (unsigned char*)malloc((size_t)n * 256 * 4);
    float* par = (float*)malloc((size_t)n * 256 * 4 * sizeof(float));
    if (rgba && par) {
        for (int p = 0; p < n; ++p)
            for (int i = 0; i < 256; ++i) {
                const char* m = v->b + (size_t)p * kPalSz + i * 24;
                memcpy(rgba + ((size_t)p * 256 + i) * 4, m + 1, 4);
                memcpy(par + ((size_t)p * 256 + i) * 4, m + 8, 16);
            }
        GLuint tc = *(GLuint*)(vr + kVoxPalTex), tp = *(GLuint*)(vr + kVoxParTex);
        GLint was = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
        glBindTexture(GL_TEXTURE_2D, tc);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, n, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glBindTexture(GL_TEXTURE_2D, tp);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 256, n, 0, GL_RGBA, GL_FLOAT, par);
        glBindTexture(GL_TEXTURE_2D, (GLuint)was);
        *(int*)(vr + kVoxPalCount) = n;
    }
    free(rgba);
    free(par);
}

// ---- what does not collide (h_collidePair asks skipPair) ------------------------------------------
// Joints with collide="false" (Teardown's default): the engine builds its jointed-pair filter only
// when a level loads, so the bodies of runtime joints are kept apart here; and shapes with
// collide="false" touch nothing, as on PC.
struct NoPair { int a, b; };
NoPair gNoPairs[1024];
int gNNoPairs;
uint8_t gNoColShape[1 << 16];
inline void noColReset() {
    gNNoPairs = 0;
    memset(gNoColShape, 0, sizeof gNoColShape);
}
inline bool skipPair(int sa, int sb) {
    if (sa < 0 || sb < 0) return false;
    if ((sa < (1 << 16) && gNoColShape[sa]) || (sb < (1 << 16) && gNoColShape[sb])) return true;
    if (!gNNoPairs) return false;
    void* sc = gPhysScene;
    char* pa = sc ? car::shape(sc, sa) : nullptr;
    char* pb = sc ? car::shape(sc, sb) : nullptr;
    if (!pa || !pb) return false;
    int ba = *(int*)(pa + car::kShBody), bb = *(int*)(pb + car::kShBody);
    for (int i = 0; i < gNNoPairs; ++i)
        if ((gNoPairs[i].a == ba && gNoPairs[i].b == bb) || (gNoPairs[i].a == bb && gNoPairs[i].b == ba)) return true;
    return false;
}

// ---- making bodies, shapes and joints ------------------------------------------------------------
int gMadeShapes[2048];
int gNMade;
bool gMadeVisible[2048];
bool gHidden[1 << 16];  // engine shapes deleted by a script (index < 65536)

inline int makeBody(void*, Xf t, bool dynamic, int n, const sh::ShapeIn* in, int* outShapes) {
    void* sc = scene();
    void* phys = drv::gPhys ? drv::gPhys : gPhysLast;
    const car::Api& a = drv::gW.api;
    for (int i = 0; i < n; ++i) outShapes[i] = -1;
    if (!sc || !phys || !a.spawnDebris || !a.addBody || !a.freeMem || !car::shape(sc, 0)) return -1;
    int mainBody = -1;
    for (int i = 0; i < n; ++i) {
        const sh::ShapeIn& s = in[i];
        int pal = palette(s.palette);
        if (pal < 0) continue;
        size_t cells = (size_t)s.dims[0] * s.dims[1] * s.dims[2];
        if (!cells || cells > (64u << 20)) continue;
        unsigned char* vox = (unsigned char*)malloc(cells);
        if (!vox) continue;
        obey::rleDecode(s.rle, s.rleLen, vox);
        int64_t count = 0;
        for (size_t k = 0; k < cells; ++k) count += vox[k] != 0;
        if (!count) { free(vox); continue; }
        // the piece is built at its source shape's pose, scale and palette: lend shape 0 for the call
        Xf world = sh::compose(t, s.local);
        char* src = car::shape(sc, 0);
        unsigned char saved[0x30];
        memcpy(saved, src, 0x30);
        Vec3 wp = vf(world.p);
        float wq[4] = {(float)world.q.x, (float)world.q.y, (float)world.q.z, (float)world.q.w};
        float sc32 = (float)s.scale;
        memcpy(src, &wp, 12);
        memcpy(src + 0xc, wq, 16);
        memcpy(src + kShScale, &sc32, 4);
        memcpy(src + kShPal, &pal, 4);
        alignas(16) unsigned char piece[0x40] = {};
        *(int*)piece = 0;
        memcpy(piece + car::kPcDims, s.dims, 12);
        unsigned char* vv[3] = {vox, vox + cells, vox + cells};
        memcpy(piece + car::kPcVox, vv, sizeof vv);
        memcpy(piece + car::kPcCount, &count, 8);
        unsigned char* pv[3] = {piece, piece + car::kPieceSz, piece + car::kPieceSz};
        car::IntVec outS, outB;
        a.spawnDebris(sc, pv, &outS, &outB);
        memcpy(car::shape(sc, 0), saved, 0x30);
        free(vox);
        if (outS.n() != 1 || outB.n() != 1) {
            if (outS.b) a.freeMem(outS.b);
            if (outB.b) a.freeMem(outB.b);
            continue;
        }
        int si = outS.b[0], bi = outB.b[0];
        a.freeMem(outS.b);
        a.freeMem(outB.b);
        char* shp = car::shape(sc, si);
        float dens = (float)(s.density > 0 ? s.density : 1.0);
        memcpy(shp + kShDensity, &dens, 4);
        if (mainBody < 0) {
            mainBody = bi;
            char* b = car::body(sc, bi);
            Vec3 bp = vf(t.p);
            float bq[4] = {(float)t.q.x, (float)t.q.y, (float)t.q.z, (float)t.q.w};
            memcpy(b, &bp, 12);
            memcpy(b + 0xc, bq, 16);
            b[kBodyDyn] = dynamic ? 1 : 0;
        } else {
            // onto the main body: its shape list, this shape's body; the piece's own body emptied
            char* b = car::body(sc, mainBody);
            int* slot = (int*)evecGrow(evec(b, kBodyShapes), sizeof(int));
            if (slot) *slot = si;
            *(int*)(shp + car::kShBody) = mainBody;
            EVec* ov = evec(car::body(sc, bi), kBodyShapes);
            ov->e = ov->b;
            car::body(sc, bi)[kBodyDyn] = 0;
        }
        shp = car::shape(sc, si);
        Vec3 lp = vf(s.local.p);
        float lq[4] = {(float)s.local.q.x, (float)s.local.q.y, (float)s.local.q.z, (float)s.local.q.w};
        memcpy(shp + car::kShLPos, &lp, 12);
        memcpy(shp + car::kShLQ, lq, 16);
        outShapes[i] = si;
        if (!s.collide && si < (1 << 16)) gNoColShape[si] = 1;
        if (gNMade < 2048) { gMadeVisible[gNMade] = s.visible; gMadeShapes[gNMade++] = si; }
    }
    if (mainBody >= 0) {
        a.addBody(phys, sc, mainBody);
        if (a.wake) a.wake(phys, mainBody);
        splitf::own(mainBody);
    }
    return mainBody;
}

inline int makeJoint(void*, int type, int sa, int sb, V3 p, V3 axis, bool collide, double size, const double lim[2], double rotStrength, double rotSpring) {
    void* sc = scene();
    if (!sc || type < 1 || type > 4) return -1;
    char* shA = car::shape(sc, sa);
    if (!shA) return -1;
    EVec* v = evec(sc, kSdJoints);
    int idx = (int)((v->e - v->b) / (ptrdiff_t)kJointSz);
    char* j = evecGrow(v, kJointSz);
    if (!j) return -1;
    *(int*)j = type;
    *(int*)(j + 0xc) = sa;
    *(int*)(j + 0x10) = sb;
    // anchors and axes in each shape's body frame
    auto bodyXf = [&](int s) -> Xf {
        char* sp = car::shape(sc, s);
        char* b = sp ? car::body(sc, *(int*)(sp + car::kShBody)) : nullptr;
        if (!b) return sh::kIdentity;
        car::V3 bp = car::rd3(b);
        car::Q bq = car::rdq(b + 0xc);
        return Xf{vdc(bp), Q4{bq.x, bq.y, bq.z, bq.w}};
    };
    Xf ta = bodyXf(sa), tb = sb >= 0 ? bodyXf(sb) : sh::kIdentity;
    V3 pa = sh::rotate(sh::conj(ta.q), sh::sub(p, ta.p)), pb = sh::rotate(sh::conj(tb.q), sh::sub(p, tb.p));
    V3 aa = sh::rotate(sh::conj(ta.q), axis), ab = sh::rotate(sh::conj(tb.q), axis);
    Vec3 f[4] = {vf(pa), vf(pb), vf(aa), vf(ab)};
    memcpy(j + 0x14, &f[0], 12);
    memcpy(j + 0x20, &f[1], 12);
    memcpy(j + 0x2c, &f[2], 12);
    memcpy(j + 0x38, &f[3], 12);
    float l[2] = {(float)(lim ? lim[0] : 0), (float)(lim ? lim[1] : 0)};
    memcpy(j + 0x44, l, 8);
    // hinge_rot: the two bodies' relative rotation at rest (conj(A) * B), as the scene file holds it
    Q4 hr = sh::qmul(sh::conj(ta.q), tb.q);
    float qi[4] = {(float)hr.x, (float)hr.y, (float)hr.z, (float)hr.w};
    memcpy(j + 0x4c, qi, 16);
    float rs[2] = {(float)rotStrength, (float)rotSpring};  // angular friction (rotstrength, rotspring)
    memcpy(j + 0x5c, rs, 8);
    float sz = (float)(size > 0 ? size : 0.1);
    memcpy(j + 0x6c, &sz, 4);
    j[kJointConnected] = 1;
    if (!collide && sb >= 0 && gNNoPairs < 1024) {
        char* spB = car::shape(sc, sb);
        if (spB) gNoPairs[gNNoPairs++] = NoPair{*(int*)(shA + car::kShBody), *(int*)(spB + car::kShBody)};
    }
    return idx;
}

inline void finish(void*) {
    uploadPalettes();
    void* sc = scene();
    if (!sc || !gApp || !gNMade) { gNMade = 0; return; }
    int vis[2048], nv = 0;
    for (int i = 0; i < gNMade; ++i)
        if (gMadeVisible[i]) vis[nv++] = gMadeShapes[i];
    const int* sv[3] = {vis, vis + nv, vis + nv};
    bool es2 = *((unsigned char*)gApp + drv::kAppUseEs2) != 0;
    if (es2 && drv::e_es2AddShapes) drv::e_es2AddShapes((char*)gApp + drv::kAppEs2, sc, sv);
    if (!es2 && drv::e_voxAddShapes) drv::e_voxAddShapes((char*)gApp + drv::kAppVoxR, sc, sv);
    gNMade = 0;
}
const sh::Builder kBuilder = {nullptr, makeBody, makeJoint, finish};

// ---- the World over the engine -------------------------------------------------------------------
inline void* physics() { return drv::gPhys ? drv::gPhys : gPhysLast; }
inline bool wBodyValid(void*, int b) {
    char* bp = scene() ? car::body(scene(), b) : nullptr;
    return bp && b >= 0;
}
inline Xf wBodyT(void*, int b) {
    char* bp = car::body(scene(), b);
    if (!bp) return sh::kIdentity;
    car::V3 p = car::rd3(bp);
    car::Q q = car::rdq(bp + 0xc);
    return Xf{vdc(p), Q4{q.x, q.y, q.z, q.w}};
}
inline bool finite3(V3 v) { return __builtin_isfinite(v.x) && __builtin_isfinite(v.y) && __builtin_isfinite(v.z); }
inline bool finiteXf(const Xf& t) { return finite3(t.p) && __builtin_isfinite(t.q.x) && __builtin_isfinite(t.q.y) && __builtin_isfinite(t.q.z) && __builtin_isfinite(t.q.w); }
inline Xf wBodyT(void*, int b);
// The physics pose is the body pose (the centre of mass is an offset inside it, kPbCom); any
// difference between the two is kept.
inline void wSetBodyT(void*, int b, Xf t) {
    char* bp = car::body(scene(), b);
    if (!bp || !finiteXf(t)) return;
    Xf old = wBodyT(nullptr, b);
    if (char* pb = car::physBody(physics(), b)) {
        car::Q pq = car::rdq(pb + car::kPbQ);
        V3 com = sh::rotate(sh::conj(old.q), sh::sub(vdc(car::rd3(pb + car::kPbPos)), old.p));
        Q4 rel = sh::qmul(sh::conj(old.q), Q4{pq.x, pq.y, pq.z, pq.w});
        Vec3 np = vf(sh::add(t.p, sh::rotate(t.q, com)));
        Q4 nq = sh::qmul(t.q, rel);
        float fq[4] = {(float)nq.x, (float)nq.y, (float)nq.z, (float)nq.w};
        memcpy(pb + car::kPbPos, &np, 12);
        memcpy(pb + car::kPbQ, fq, 16);
    }
    Vec3 p = vf(t.p);
    float q[4] = {(float)t.q.x, (float)t.q.y, (float)t.q.z, (float)t.q.w};
    memcpy(bp, &p, 12);
    memcpy(bp + 0xc, q, 16);
}
inline V3 wBodyV(void*, int b) {
    char* pb = car::physBody(physics(), b);
    return pb ? vdc(car::rd3(pb + car::kPbVel)) : sh::v3(0, 0, 0);
}
inline void wSetBodyV(void*, int b, V3 v) {
    if (!finite3(v)) return;
    if (char* pb = car::physBody(physics(), b)) { Vec3 f = vf(v); memcpy(pb + car::kPbVel, &f, 12); }
}
inline V3 wBodyW(void*, int b) {
    char* pb = car::physBody(physics(), b);
    return pb ? vdc(car::rd3(pb + car::kPbAng)) : sh::v3(0, 0, 0);
}
inline void wSetBodyW(void*, int b, V3 w) {
    if (!finite3(w)) return;
    if (char* pb = car::physBody(physics(), b)) { Vec3 f = vf(w); memcpy(pb + car::kPbAng, &f, 12); }
}
const size_t kPbCom = 0x54;  // PhysicsBody: centre of mass in the body frame (wCom)
// harness: impulses scripts apply, summed per body ("torque <tag>")
int gTqBody = -1;
V3 gTqSum, gJSum, gTqWorst;
int gTqN;
inline void wImpulse(void*, int b, V3 p, V3 j) {
    const car::Api& a = drv::gW.api;
    if (!a.impulse || !physics() || !finite3(p) || !finite3(j)) return;
    if (b == gTqBody) {
        if (char* pb = car::physBody(physics(), b)) {
            car::Q pq = car::rdq(pb + car::kPbQ);
            V3 c = sh::add(vdc(car::rd3(pb + car::kPbPos)), sh::rotate(Q4{pq.x, pq.y, pq.z, pq.w}, vdc(car::rd3(pb + kPbCom))));
            V3 r = sh::sub(p, c);
            V3 tq = sh::cross(r, j);
            gTqSum = sh::add(gTqSum, tq);
            gJSum = sh::add(gJSum, j);
            if (sh::length(tq) > sh::length(gTqWorst)) gTqWorst = tq;
            ++gTqN;
        }
    }
    car::V3 cp = {(float)p.x, (float)p.y, (float)p.z}, cj = {(float)j.x, (float)j.y, (float)j.z};
    a.impulse(physics(), scene(), b, &cp, &cj, 1e9f);
}
inline double wMass(void*, int b) { return e_bodyMass && physics() ? e_bodyMass(physics(), b) : 1.0; }
// centre of mass in the body frame: the physics body's local centre (+0x54; Physics::applyImpulse
// takes its lever arm from pos + rot * this), else (a body not in physics) the volume-weighted
// centre of its shapes
inline V3 wCom(void*, int b) {
    void* sc = scene();
    char* bp = car::body(sc, b);
    if (!bp) return sh::v3(0, 0, 0);
    if (char* pb = car::physBody(physics(), b)) return vdc(car::rd3(pb + kPbCom));
    EVec* v = evec(bp, kBodyShapes);
    V3 sum = sh::v3(0, 0, 0);
    double w = 0;
    for (int* s = (int*)v->b; s < (int*)v->e; ++s) {
        char* sp = car::shape(sc, *s);
        if (!sp) continue;
        int dims[3];
        memcpy(dims, sp + 0x1c, 12);
        float scl;
        memcpy(&scl, sp + kShScale, 4);
        car::V3 lp = car::rd3(sp + car::kShLPos);
        car::Q lq = car::rdq(sp + car::kShLQ);
        V3 c = sh::add(vdc(lp), sh::rotate(Q4{lq.x, lq.y, lq.z, lq.w}, sh::v3(dims[0] * scl * 0.5, dims[1] * scl * 0.5, dims[2] * scl * 0.5)));
        double m = (double)dims[0] * dims[1] * dims[2];
        sum = sh::add(sum, sh::scale(c, m));
        w += m;
    }
    return w > 0 ? sh::scale(sum, 1 / w) : sh::v3(0, 0, 0);
}
inline bool wDynamic(void*, int b) { char* bp = car::body(scene(), b); return bp && bp[kBodyDyn]; }
inline void wWake(void*, int b) { if (drv::gW.api.wake && physics()) drv::gW.api.wake(physics(), b); }
inline int wBodyShapes(void*, int b, int* out, int max) {
    char* bp = car::body(scene(), b);
    if (!bp) return 0;
    EVec* v = evec(bp, kBodyShapes);
    int n = 0;
    for (int* s = (int*)v->b; s < (int*)v->e && n < max; ++s)
        if (!(*s >= 0 && *s < (1 << 16) && gHidden[*s])) out[n++] = *s;
    return n;
}
inline bool wShapeValid(void*, int s) { return car::shape(scene(), s) && !(s >= 0 && s < (1 << 16) && gHidden[s]); }
inline int wShapeBody(void*, int s) { char* sp = car::shape(scene(), s); return sp ? *(int*)(sp + car::kShBody) : -1; }
inline Xf wShapeLocal(void*, int s) {
    char* sp = car::shape(scene(), s);
    if (!sp) return sh::kIdentity;
    car::V3 p = car::rd3(sp + car::kShLPos);
    car::Q q = car::rdq(sp + car::kShLQ);
    return Xf{vdc(p), Q4{q.x, q.y, q.z, q.w}};
}
inline void wSetShapeLocal(void*, int s, Xf t) {
    char* sp = car::shape(scene(), s);
    if (!sp || !finiteXf(t)) return;
    Vec3 p = vf(t.p);
    float q[4] = {(float)t.q.x, (float)t.q.y, (float)t.q.z, (float)t.q.w};
    memcpy(sp + car::kShLPos, &p, 12);
    memcpy(sp + car::kShLQ, q, 16);
}
inline void wShapeBounds(void*, int s, V3* lo, V3* hi) {
    char* sp = car::shape(scene(), s);
    if (!sp) { *lo = *hi = sh::v3(0, 0, 0); return; }
    const float* box = (const float*)(sp + car::kShAabb);
    *lo = sh::v3(box[0], box[1], box[2]);
    *hi = sh::v3(box[3], box[4], box[5]);
}
inline int64_t wShapeVox(void*, int s) {
    char* sp = car::shape(scene(), s);
    if (!sp || (s < (1 << 16) && gHidden[s])) return 0;
    if (car::k64) { int64_t n; memcpy(&n, sp + kShCount, 8); return n; }
    // 32-bit: count the resident voxels
    EVec* v = evec(sp, car::kShVox);
    int64_t n = 0;
    for (char* c = v->b; c && c < v->e; ++c) n += *c != 0;
    return n;
}
inline bool wShapePhysical(void*, int s) {
    return !(drv::gW.meta && meta::noCollide(*drv::gW.meta, s));
}
// Shapes a query must not see are moved out of the way for it (their box parked far below)
// and put back: the engine's queries have no ignore list.
struct Parked { int s; float box[6]; };
inline int parkRejected(const sh::QueryFilter& f, Parked* out) {
    void* sc = scene();
    int n = 0;
    auto park = [&](int s) {
        char* sp = car::shape(sc, s);
        if (!sp || n >= 256) return;
        float* box = (float*)(sp + car::kShAabb);
        out[n].s = s;
        memcpy(out[n].box, box, 24);
        float far[6] = {0, -30000, 0, 0.1f, -29999.9f, 0.1f};
        memcpy(box, far, 24);
        ++n;
    };
    for (int i = 0; i < f.nreject; ++i) {
        int sh[256];
        int k = wBodyShapes(nullptr, f.reject[i], sh, 256);
        for (int j = 0; j < k; ++j) park(sh[j]);
    }
    for (int i = 0; i < f.nrejectShape; ++i) park(f.rejectShape[i]);
    return n;
}
inline void unpark(const Parked* p, int n) {
    for (int i = 0; i < n; ++i)
        if (char* sp = car::shape(scene(), p[i].s)) memcpy(sp + car::kShAabb, p[i].box, 24);
}
inline bool skipHit(const sh::QueryFilter& f, int s) {
    if (s < 0) return false;
    if (s < (1 << 16) && gHidden[s]) return true;
    int b = wShapeBody(nullptr, s);
    for (int i = 0; i < f.nreject; ++i) if (f.reject[i] == b) return true;
    for (int i = 0; i < f.nrejectShape; ++i) if (f.rejectShape[i] == s) return true;
    if (f.physicalOnly && !wShapePhysical(nullptr, s)) return true;
    if (f.dynamicOnly && !wDynamic(nullptr, b)) return true;
    if (f.staticOnly && wDynamic(nullptr, b)) return true;
    return false;
}
inline sh::Hit wRay(void*, V3 o, V3 d, double maxDist, double, const sh::QueryFilter& f) {
    ++gNRays;
    sh::Hit h = {false, 0, {0, 0, 0}, {0, 1, 0}, -1};
    const car::Api& a = drv::gW.api;
    if (!a.ray || !scene()) return h;
    Parked parked[256];
    int np = parkRejected(f, parked);
    double went = 0;
    for (int k = 0; k < 16 && went < maxDist; ++k) {
        alignas(16) unsigned char hit[256];
        memset(hit, 0, sizeof hit);
        *(int*)hit = -1;
        car::V3 from = {(float)(o.x + d.x * went), (float)(o.y + d.y * went), (float)(o.z + d.z * went)};
        car::V3 dir = {(float)d.x, (float)d.y, (float)d.z};
        float left = (float)(maxDist - went);
        if (!a.ray(scene(), &from, &dir, left, hit)) break;
        float dist;
        memcpy(&dist, hit + 4, 4);
        if (!(dist >= 0) || dist > left) break;
        int s = *(int*)hit;
        if (skipHit(f, s)) { went += fmax(dist + 0.03, 0.05); continue; }
        h.hit = true;
        h.dist = went + dist;
        h.shape = s;
        float pn[6];
        memcpy(pn, hit + 8, 24);
        h.point = sh::v3(pn[0], pn[1], pn[2]);
        h.normal = sh::v3(pn[3], pn[4], pn[5]);
        break;
    }
    unpark(parked, np);
    return h;
}
inline sh::Hit wClosest(void*, V3 p, double maxDist, const sh::QueryFilter& f) {
    sh::Hit h = {false, 0, {0, 0, 0}, {0, 1, 0}, -1};
    if (!e_closest || !scene()) return h;
    Parked parked[256];
    int np = parkRejected(f, parked);
    alignas(16) unsigned char cp[128];
    memset(cp, 0, sizeof cp);
    *(int*)(cp + 0x1c) = -1;
    Vec3 q = vf(p);
    int r = e_closest(scene(), &q, (float)maxDist, cp);
    unpark(parked, np);
    int s = *(int*)(cp + 0x1c);
    if (!r || s < 0 || skipHit(f, s)) return h;
    float v[7];
    memcpy(v, cp, 28);
    h.hit = true;
    h.point = sh::v3(v[0], v[1], v[2]);
    h.normal = sh::v3(v[3], v[4], v[5]);
    h.dist = v[6];
    h.shape = s;
    return h;
}
inline int wAabb(void*, V3 lo, V3 hi, const sh::QueryFilter& f, int* out, int max) {
    void* sc = scene();
    car::Span sp = car::span(sc, car::kSdShapes);
    int n = 0, total = (int)sp.n(car::kShapeSz);
    for (int s = 0; s < total && n < max; ++s) {
        const float* b = (const float*)(sp.b + (size_t)s * car::kShapeSz + car::kShAabb);
        if (b[0] > hi.x || b[3] < lo.x || b[1] > hi.y || b[4] < lo.y || b[2] > hi.z || b[5] < lo.z) continue;
        if (skipHit(f, s) || wShapeVox(nullptr, s) <= 0) continue;
        out[n++] = s;
    }
    return n;
}
inline Xf playerXf() {
    Vec3 feet = bodyFeet();
    float yaw = 0;
    if (gCam && e_basis) { Vec3 fw = camFwd(gCam); yaw = atan2f(-fw.x, -fw.z); }
    return Xf{vd(feet), Q4{0, sinf(yaw / 2), 0, cosf(yaw / 2)}};
}
inline Xf wPlayer(void*) { return playerXf(); }
inline void wSetPlayer(void*, Xf t) {
    gBody = Vec3{(float)t.p.x, (float)t.p.y + gEye, (float)t.p.z};
    gVelY = 0;
}
inline void wSetPlayerV(void*, V3 v) { gVelY = (float)v.y; }
inline V3 wPlayerV(void*) { return sh::v3(0, gVelY, 0); }
bool gDebugCamSet;
Xf gDebugCam;
inline Xf wPlayerCam(void*) {
    if (gDebugCamSet) return gDebugCam;
    if (!gCam || !e_basis) return playerXf();
    Vec3 r, u, f;
    e_basis(gCam, &r, &u, &f);
    double m[9] = {r.x, u.x, -f.x, r.y, u.y, -f.y, r.z, u.z, -f.z}, q[4];
    obey::quatFromMatrix(m, q);
    return Xf{vd(camPos(gCam)), Q4{q[0], q[1], q[2], q[3]}};
}
inline double wHealth(void*) { return gDead ? 0 : currentHealth() / dmg::kMaxHealth; }
inline int wVehicle(void*) { return gDriving() ? drv::gDrive + 1 : 0; }
// MakeHole: App::carve does all the work at once (damage, debris, renderer and shadows), so a
// burst of holes (the KVN's shaped charge makes ~400 in one tick) is spread over frames: holes are
// cut at once while this frame's carving stays under kHoleBudgetMs (the count is then the real one),
// the rest queue for the next frames (count 0; PC returns the voxels cut). Small holes make no
// debris pieces, big ones (0.5 m and more) do.
// A big hole asked for by a script waits until the script tick is over (count 0): the engine
// splits loose pieces into new bodies inside carve, while Teardown splits them later in the
// frame, so a body the script deletes in the same tick (the KVN: MakeHole at the drone, then
// Delete(drone)) left its pieces behind as hundreds of debris bodies.
struct HoleReq { V3 p; float r[3]; };
HoleReq gHoleQ[4096];
int gNHoleQ;
double gHoleMsFrame;  // carving time spent this frame
bool gInScript;       // inside the scripts' tick or update
const double kHoleBudgetMs = 6.0;
inline void hideLate();
inline int64_t carve(const HoleReq& h) {
    Vec3 q = vf(h.p);
    int out = 0;
    float big = fmaxf(h.r[0], fmaxf(h.r[1], h.r[2]));
    double t0 = nowSec();
    e_carve(gApp, &q, h.r[0], h.r[1], h.r[2], -1, big >= 0.5f, &out);
    hideLate();
    gHoleMsFrame += (nowSec() - t0) * 1000;
    return out;
}
inline int64_t wHole(void*, V3 p, double soft, double medium, double hard, bool) {
    ++gNHoles;
    if (!gApp || !e_carve || !finite3(p)) return 0;
    HoleReq h = {p, {(float)fmax(0, soft), (float)fmax(0, medium), (float)fmax(0, hard)}};
    bool debris = fmaxf(h.r[0], fmaxf(h.r[1], h.r[2])) >= 0.5f;
    if (!gNHoleQ && gHoleMsFrame < kHoleBudgetMs && !(debris && gInScript)) return carve(h);
    for (int i = gNHoleQ - 1; i >= 0 && i >= gNHoleQ - 64; --i) {  // the same spot again: one hole, the larger radii
        HoleReq& o = gHoleQ[i];
        if (sh::length(sh::sub(o.p, p)) < 0.03) {
            for (int k = 0; k < 3; ++k) o.r[k] = fmaxf(o.r[k], h.r[k]);
            return 0;
        }
    }
    if (gNHoleQ < 4096) gHoleQ[gNHoleQ++] = h;
    else carve(h);
    return 0;
}
// newFrame: a new frame's budget; else (right after the scripts' tick) what is left of this one's,
// and at least the first hole
inline void flushHoles(bool newFrame = true) {
    if (newFrame) gHoleMsFrame = 0;
    int i = 0;
    while (i < gNHoleQ && (i == 0 || gHoleMsFrame < kHoleBudgetMs)) carve(gHoleQ[i++]);
    if (i) {
        memmove(gHoleQ, gHoleQ + i, (size_t)(gNHoleQ - i) * sizeof gHoleQ[0]);
        gNHoleQ -= i;
    }
}
inline void wExplosion(void*, V3 p, double size) { if (gApp) explosionAt(gApp, vf(p), (float)size, true, 0); }
bool gNoFire;  // harness: SpawnFire off ("nofire")
inline void wFire(void*, V3 p) { if (e_fireSpawn && scene() && !gNoFire) { Vec3 q = vf(p); e_fireSpawn(scene(), &q); } }
// Teardown particles as the engine's own: mod_particles.h picks the system and keeps the tile.
float gFrameDt = 1.0f / 60;  // this frame's step (frame()): the engine moves particles by it
unsigned gNoSystem;          // harness "pmask": mod particles for these engine systems are not spawned
inline void spawnParticle(const modfx::Spawn& s, Vec3 p, Vec3 v, float life) {
    if (s.system == modfx::kQuietSmoke) modfx::smokeTwin((uint8_t*)gParticles);
    e_particleSpawn(gParticles, s.system, &s.prm, &p, &v, life, s.tile);
}
// Smoke puffs a script spawns in its tick or update wait for its end, then a burst is thinned
// (modfx::burstKeep). Past the queue a burst keeps no more.
struct PuffReq { modfx::Spawn s; Vec3 p, v; float life; };
PuffReq gPuffQ[4096];
int gNPuffQ, gNPuffBurst;
long gNPuffsDropped;  // harness "perf"
inline void wParticle(void*, const sh::Particle& t, V3 p, V3 v, double life) {
    ++gNParticles;
    if (!gParticles || !e_particleSpawn || !finite3(p) || !finite3(v) || !(life > 0)) return;
    modfx::Spawn s = modfx::map(t, gFrameDt, (uint32_t)gNParticles);
    if (gNoSystem >> s.system & 1) return;
    float l = (float)fmin(life, 1e4);
    if (s.puff && gInScript) {
        if (gNPuffQ < 4096) gPuffQ[gNPuffQ++] = PuffReq{s, vf(p), vf(v), l};
        else ++gNPuffsDropped;
        return;
    }
    spawnParticle(s, vf(p), vf(v), l);
}
inline void flushPuffs() {
    int n = gNPuffQ;
    gNPuffQ = 0;
    if (!n || !gParticles || !e_particleSpawn) return;
    for (int i = 0; i < n; ++i) {
        if (modfx::burstKeep(i, n)) spawnParticle(gPuffQ[i].s, gPuffQ[i].p, gPuffQ[i].v, gPuffQ[i].life);
        else ++gNPuffsDropped;
    }
    gNPuffBurst = n;
}
// DrawLine / DebugLine: queued during the frame's script tick, drawn in the engine's own line
// pass (fp_shim.cpp h_lineRender -> line_gl.h) with its view and depth buffer.
lines::Line gLines[lines::kMax];
int gNLines;
long gNLineDraws, gNLinesDrawn, gNTicks;
bool gLinesOff;  // harness: "nolines"
// harness ("spawnui"): the Spawn panel's catalog reads (it reads every frame while open) and its
// last FpSpawnItem
long gCatalogCalls;
char gLastSpawn[200];
inline void wLine(void*, V3 a, V3 b, double r, double g, double bl, double al, bool depthTest) {
    if (gNLines >= lines::kMax || !finite3(a) || !finite3(b)) return;
    lines::Line& l = gLines[gNLines++];
    const double p[6] = {a.x, a.y, a.z, b.x, b.y, b.z}, c[4] = {r, g, bl, al};
    for (int k = 0; k < 3; ++k) { l.a[k] = (float)p[k]; l.b[k] = (float)p[k + 3]; }
    for (int k = 0; k < 4; ++k) l.c[k] = __builtin_isfinite(c[k]) ? (float)fmin(1.0, fmax(0.0, c[k])) : 1.0f;
    l.depthTest = depthTest;
}
inline void drawLines(const float* viewProj) {
    if (!gNLines || gLinesOff) return;
    lines::draw(viewProj, gLines, gNLines);
    ++gNLineDraws;
    gNLinesDrawn += gNLines;
}

// Sounds: a mod's .ogg is played by name "data/fpmod/<mod>/<path>"; the engine asks
// PlatformFile::readAsset for "fpmod/<mod>/<path>", which h_readAsset serves from the mod ZIP.
struct SoundRec { char name[200]; bool loop; float vol; int touched; };
SoundRec gSounds[64];
int gNSounds;
inline int wLoadSound(void*, const char* path, bool loop) {
    sh::Host& h = gHost;
    const char* mod = h.cur ? h.scripts[h.cur - 1].mod : "";
    const char* rest = !strncmp(path, "MOD/", 4) ? path + 4 : path;
    char name[200];
    snprintf(name, sizeof name, "data/fpmod/%s/%s", mod, rest);
    for (int i = 0; i < gNSounds; ++i)
        if (!strcmp(gSounds[i].name, name)) return i + 1;
    if (gNSounds >= 64) return 0;
    SoundRec& s = gSounds[gNSounds++];
    memset(&s, 0, sizeof s);
    snprintf(s.name, sizeof s.name, "%s", name);
    s.loop = loop;
    return gNSounds;
}
inline float distVolume(V3 p, double vol) {
    if (!gCam) return (float)vol;
    Vec3 e = camPos(gCam);
    double d = sh::length(sh::sub(p, vd(e)));
    return (float)(vol / (1.0 + d * d * 0.02));
}
inline void lstr(const char* p, LcxxString* s) {
    size_t n = strlen(p);
    *s = LcxxString{((n + 16) & ~(size_t)15) | 1, n, p};
}
inline void wPlaySound(void*, int id, V3 p, double vol, double) {
    if (id < 1 || id > gNSounds || !gAudio || !o_playSound) return;
    LcxxString s;
    lstr(gSounds[id - 1].name, &s);
    o_playSound(gAudio, &s, fminf(1.0f, distVolume(p, vol)));
}
inline void wPlayLoop(void*, int id, V3 p, double vol, double) {
    ++gNLoops;
    if (id < 1 || id > gNSounds || !gAudio || !e_setLoop) return;
    SoundRec& r = gSounds[id - 1];
    r.vol = fminf(1.0f, distVolume(p, vol));
    r.touched = gHost.frame;
    LcxxString s;
    lstr(r.name, &s);
    e_setLoop(gAudio, &s, r.vol);
}
// Teardown's PlayLoop plays only while called each frame: loops not touched this frame stop.
inline void endLoops() {
    if (!gAudio || !e_setLoop) return;
    for (int i = 0; i < gNSounds; ++i) {
        SoundRec& r = gSounds[i];
        if (r.vol > 0 && r.touched != gHost.frame) {
            LcxxString s;
            lstr(r.name, &s);
            e_setLoop(gAudio, &s, 0.0f);
            r.vol = 0;
        }
    }
}

inline void wDeleteShape(void*, int s) {
    void* sc = scene();
    char* sp = car::shape(sc, s);
    if (!sp || s < 0 || s >= (1 << 16)) return;
    bool was = gHidden[s];
    gHidden[s] = true;
    if (!was && gApp && e_retireShape) e_retireShape((char*)gApp + drv::kAppVoxR, s);
    // never carved again: its voxels stay in the scene, and a later hole there (the KVN's own, cut
    // after its Delete) made hundreds of new visible shapes and bodies of them
    sp[kShNoCarve] = 1;
    float* box = (float*)(sp + car::kShAabb);
    float far[6] = {0, -30000, 0, 0.1f, -29999.9f, 0.1f};
    memcpy(box, far, 24);
}
inline void hideBody(void* sc, int b) {
    char* bp = car::body(sc, b);
    if (!bp) return;
    // all its shapes: a carved shape's parts become new shapes of the body (splitShapeIntoComponents),
    // so a blown-up drone has hundreds
    EVec* v = evec(bp, kBodyShapes);
    for (int* s = (int*)v->b; s < (int*)v->e; ++s) wDeleteShape(nullptr, *s);
    // parked far below, asleep: the engine has no way to remove a body
    Vec3 far = {0, -30000, 0};
    bp = car::body(sc, b);
    memcpy(bp, &far, 12);
    if (char* pb = car::physBody(physics(), b)) {
        memcpy(pb + car::kPbPos, &far, 12);
        memset(pb + car::kPbVel, 0, 24);
        *(int*)(pb + car::kPbAwake) = 0;
    }
}
// Delete(body) takes along what broke off the body before (split_from.h): a mod deleting its
// object means all of it, also the pieces the engine has given bodies of their own.
int gNPiecesDeleted;
inline void wDeleteBody(void*, int b) {
    void* sc = scene();
    if (!car::body(sc, b)) return;
    int o = splitf::object(b);
    hideBody(sc, b);
    if (o != b) hideBody(sc, o);
    gNPiecesDeleted += splitf::pieces(o, (int)car::span(sc, car::kSdBodies).n(car::kBodySz), [sc](int i) { hideBody(sc, i); });
}
// Pieces that broke off a deleted body after its Delete (a hole cut there later): hidden once the
// engine has made them, after our carves and at the start of a frame (outside the physics step).
inline void hideLate() {
    void* sc = scene();
    if (sc && splitf::gLateMin < splitf::kMax)
        gNPiecesDeleted += splitf::late((int)car::span(sc, car::kSdBodies).n(car::kBodySz), [sc](int i) { hideBody(sc, i); });
}
// Teardown's SetJointMotor (the engine has no joint motor): each update the lighter of the two
// bodies gets the angular velocity that makes their relative turn about the hinge axis `vel`
// rad/s (strength caps the change); A turns against B, as the engine measures hinge angles.
bool gNoMotor;  // harness: SetJointMotor off ("nomotor")
inline void wJointMotor(void*, int j, double vel, double strength) {
    if (gNoMotor) return;
    void* sc = scene();
    void* ph = physics();
    EVec* v = sc ? evec(sc, kSdJoints) : nullptr;
    if (!v || !ph || !e_addAngVel || !__builtin_isfinite(vel) || j < 0 || (size_t)j >= (size_t)(v->e - v->b) / kJointSz) return;
    char* jp = v->b + (size_t)j * kJointSz;
    if (*(int*)jp != 2) return;  // hinges only (a deleted joint has type 0)
    int sa = *(int*)(jp + 0xc), sb = *(int*)(jp + 0x10);
    int bodyA = wShapeBody(nullptr, sa), bodyB = wShapeBody(nullptr, sb);
    if (bodyA < 0) return;
    Xf ta = wBodyT(nullptr, bodyA);
    V3 axis = sh::rotate(ta.q, vdc(car::rd3(jp + 0x2c)));
    double l = sh::length(axis);
    if (!(l > 1e-9)) return;
    axis = sh::scale(axis, 1 / l);
    V3 wa = wBodyW(nullptr, bodyA), wb = bodyB >= 0 ? wBodyW(nullptr, bodyB) : sh::v3(0, 0, 0);
    double rel = sh::dot(sh::sub(wa, wb), axis);
    double dv = vel - rel;
    double cap = strength > 0 && __builtin_isfinite(strength) ? strength : 1e9;
    if (dv > cap) dv = cap;
    if (dv < -cap) dv = -cap;
    bool driveA = bodyB < 0 || !wDynamic(nullptr, bodyB) || wMass(nullptr, bodyA) <= wMass(nullptr, bodyB);
    int body = driveA ? bodyA : bodyB;
    if (!wDynamic(nullptr, body)) return;
    Vec3 d = vf(sh::scale(axis, driveA ? dv : -dv));
    e_addAngVel(ph, body, &d);
    if (drv::gW.api.wake) drv::gW.api.wake(ph, body);
}
inline void wDeleteJoint(void*, int j) {
    void* sc = scene();
    EVec* v = sc ? evec(sc, kSdJoints) : nullptr;
    if (!v || j < 0 || (size_t)j >= (size_t)(v->e - v->b) / kJointSz) return;
    *(int*)(v->b + (size_t)j * kJointSz) = 0;  // type 0: Physics::prepareJoints skips it
}
inline void wLog(void*, const char* t) { LOG("mod: %s", t); }

// The spawn mod's files, read from its kept ZIP.
inline bool modZip(const char* mod, char* out, size_t n) {
    char files[400];
    if (!modFilesDir(files, sizeof files)) return false;
    snprintf(out, n, "%s/spawnmods/%s/mod.zip", files, mod);
    return true;
}
inline char* readZipFile(const char* mod, const char* path, size_t* n) {
    char zip[600];
    if (!modZip(mod, zip, sizeof zip)) return nullptr;
    obey::Source s;
    obey::Err e = {};
    // a prefab may be alive (its scripts load while it is placed): keep its allocation count
    obey::MemState saved = obey::mem();
    obey::memReset(64u << 20, nullptr);
    char* out = nullptr;
    if (obey::sourceOpen(s, zip, e)) {
        const char* name = !strncmp(path, "MOD/", 4) ? path + 4 : path;
        obey::Bytes b;
        if (obey::sourceFind(s, name) >= 0 && obey::sourceReadName(s, name, b, e)) {
            out = (char*)malloc(b.n + 1);
            if (out) { memcpy(out, b.p, b.n); out[b.n] = 0; *n = b.n; }
        }
        b.release();
    }
    obey::sourceClose(s);
    obey::mem() = saved;
    return out;
}
inline char* wReadFile(void*, int script, const char* path, size_t* n) {
    if (script < 1 || script > gHost.nscripts) return nullptr;
    char* src = readZipFile(gHost.scripts[script - 1].mod, path, n);
    // the keys this script reads, for the touch buttons
    if (src) {
        static const char* const calls[] = {"InputPressed(\"", "InputDown(\"", "InputReleased(\"", "InputValue(\""};
        for (const char* c : calls) {
            size_t cl = strlen(c);
            for (const char* p = strstr(src, c); p; p = strstr(p + 1, c)) {
                const char* k = p + cl;
                const char* q = strchr(k, '"');
                if (!q || q - k > 20) continue;
                char key[24];
                memcpy(key, k, (size_t)(q - k));
                key[q - k] = 0;
                int ki = sh::keyIndex(key);
                if (ki >= 0) gKeyUsed[ki] = true;
            }
        }
    }
    return src;
}
inline int wSpawn(void*, int script, const char* path, Xf t, int* out, int max);
inline bool wRegRead(void*, const char*, char*, size_t) { return false; }

inline void initHost() {
    if (gHostReady) return;
    sh::Host& h = gHost;
    sh::host() = &h;
    sh::World& w = h.w;
    memset(&w, 0, sizeof w);
    w.bodyValid = wBodyValid; w.bodyTransform = wBodyT; w.setBodyTransform = wSetBodyT; w.bodyVelocity = wBodyV;
    w.setBodyVelocity = wSetBodyV; w.bodyAngVelocity = wBodyW; w.setBodyAngVelocity = wSetBodyW; w.applyImpulse = wImpulse;
    w.bodyMass = wMass; w.bodyCom = wCom; w.bodyDynamic = wDynamic; w.wakeBody = wWake; w.bodyShapes = wBodyShapes;
    w.shapeValid = wShapeValid; w.shapeBody = wShapeBody; w.shapeLocal = wShapeLocal; w.setShapeLocal = wSetShapeLocal;
    w.shapeBounds = wShapeBounds; w.shapeVoxels = wShapeVox; w.shapePhysical = wShapePhysical; w.raycast = wRay;
    w.closestPoint = wClosest; w.aabbShapes = wAabb; w.playerTransform = wPlayer; w.setPlayerTransform = wSetPlayer;
    w.setPlayerVelocity = wSetPlayerV; w.playerVelocity = wPlayerV; w.playerCamera = wPlayerCam; w.playerHealth = wHealth;
    w.playerVehicle = wVehicle; w.makeHole = wHole; w.explosion = wExplosion; w.spawnFire = wFire; w.spawnParticle = wParticle;
    w.drawLine = wLine; w.loadSound = wLoadSound; w.playSound = wPlaySound; w.playLoop = wPlayLoop; w.spawn = wSpawn;
    w.deleteBody = wDeleteBody; w.deleteShape = wDeleteShape; w.jointMotor = wJointMotor; w.deleteJoint = wDeleteJoint;
    w.regRead = wRegRead; w.log = wLog; w.readModFile = wReadFile;
    gHostReady = true;
}

// ---- spawning ---------------------------------------------------------------------------------------
struct Req { char mod[48]; char file[200]; };
Req gReq[4];
int gNReq;
const void* gHostScene;  // the level the host's entities belong to

const V3* gPlaceGround;  // harness: put the next menu spawn on this point instead
inline bool placePrefab(const char* mod, const char* file, bool menu, Xf at, int parentScript, sh::Placed* out) {
    char zip[600];
    if (!modZip(mod, zip, sizeof zip)) return false;
    static obey::Prefab p;
    p = obey::Prefab();
    bool ok = obey::prefabBuild(zip, file, p);
    if (!ok) {
        LOG("spawn %s %s: %s", mod, file, p.err.msg);
        char m[96];
        snprintf(m, sizeof m, "%.80s", p.err.msg);
        say(m);
    } else {
        if (menu && gPlaceGround) {
            at = sh::spawnFrame(p, *gPlaceGround, 0);
        } else if (menu) {
            // on the surface in front of the player, facing them
            Vec3 feet = bodyFeet();
            Vec3 f = gCam && e_basis ? camFwd(gCam) : Vec3{0, 0, 1};
            float hl = sqrtf(f.x * f.x + f.z * f.z);
            Vec3 dir = hl > 0.1f ? Vec3{f.x / hl, 0, f.z / hl} : Vec3{0, 0, 1};
            Vec3 eye = {feet.x, feet.y + 1.2f, feet.z};
            float clear = ray(eye, dir, 6.0f);
            float d = fminf(2.5f, clear - 0.6f);
            if (d < 0.8f) {
                say("No room in front of you");
                obey::prefabFree(p);
                return false;
            }
            Vec3 top = {feet.x + dir.x * d, feet.y + 2.0f, feet.z + dir.z * d};
            float down = ray(top, Vec3{0, -1, 0}, 8.0f);
            if (down >= 8.0f) down = 2.0f;
            V3 ground = sh::v3(top.x, top.y - down, top.z);
            at = sh::spawnFrame(p, ground, atan2f(dir.x, dir.z));
        }
        initHost();
        if (gHostScene != scene()) { sh::reset(gHost); gHostScene = scene(); memset(gHidden, 0, sizeof gHidden); noColReset(); }
        static sh::Placed pl;
        ok = sh::place(gHost, kBuilder, p, mod, at, parentScript, pl);
        if (out) *out = pl;
        LOG("spawned %s %s: %d entities, %d scripts", mod, file, pl.n, pl.nscripts);
    }
    obey::prefabFree(p);
    return ok;
}
inline int wSpawn(void*, int script, const char* path, Xf t, int* out, int max) {
    if (script < 1 || script > gHost.nscripts) return 0;
    char mod[48];
    snprintf(mod, sizeof mod, "%s", gHost.scripts[script - 1].mod);
    static sh::Placed pl;
    if (!placePrefab(mod, path, false, t, script, &pl)) return 0;
    int n = 0;
    for (int i = 0; i < pl.n && n < max; ++i) out[n++] = pl.handles[i];
    return n;
}

// The Spawn panel's item "<mod>:<file>", queued for the next frame update.
inline bool request(const char* item) {
    const char* colon = strchr(item, ':');
    if (!colon || colon - item >= 48 || gNReq >= 4) return false;
    if (!gActive || !gCam || !scene()) {
        say("Not in a level");
        return false;
    }
    if (gDriving()) {
        say("Get out of the car first");
        return false;
    }
    Req& r = gReq[gNReq++];
    memcpy(r.mod, item, (size_t)(colon - item));
    r.mod[colon - item] = 0;
    snprintf(r.file, sizeof r.file, "%s", colon + 1);
    return true;
}

// ---- the frame ----------------------------------------------------------------------------------------
// From the engine's frame update (h_updateShooting), outside the physics step.
inline void frame(float dt) {
    if (dt > 0) gFrameDt = dt;
    hideLate();
    if (gApp && e_carve) flushHoles();
    for (int i = 0; i < gNReq; ++i) placePrefab(gReq[i].mod, gReq[i].file, true, sh::kIdentity, 0, nullptr);
    gNReq = 0;
    if (!gHostReady) return;
    gNLines = 0;  // each tick draws its lines anew (Teardown's DrawLine lasts one frame)
    ++gNTicks;
    sh::Host& h = gHost;
    if (gHostScene != scene()) {  // the level changed: its entities are gone
        sh::reset(h);
        gHostScene = scene();
        memset(gHidden, 0, sizeof gHidden);
        memset(gKeyUsed, 0, sizeof gKeyUsed);
        noColReset();
        gNHoleQ = 0;
        gNPuffQ = 0;
        gPilot = false;
    }
    if (!h.nscripts) {
        gPilot = false;
        ::gModWantInput = false;
        memset(::gModKeys, 0, sizeof ::gModKeys);
        ::gModLookX = ::gModLookY = 0;
        return;
    }
    // the harness's keys and the touch controls (fp_shim.cpp: modStick, the HUD's key buttons)
    bool keys[sh::kNumKeys];
    for (int i = 0; i < sh::kNumKeys; ++i) keys[i] = gKeyDown[i] || ::gModKeys[i];
    sh::frameInput(h, keys, gMouseDx + ::gModLookX, gMouseDy + ::gModLookY);
    memset(::gModKeys, 0, sizeof ::gModKeys);
    gMouseDx = gMouseDy = 0;
    ::gModLookX = ::gModLookY = 0;
    ::gModWantInput = true;
    double t0 = nowSec();
    gInScript = true;
    sh::tick(h, dt > 0 ? dt : 1.0f / 60.0f);
    gInScript = false;
    gTickMs += (nowSec() - t0) * 1000;
    flushPuffs();
    // the tick's big holes, now that what it deleted is gone (wHole)
    if (gApp && e_carve && gNHoleQ) flushHoles(false);
    endLoops();
    gPilot = sh::cameraTaken(h) || h.disableInput;
    if (gPilot) { gFireHeld = false; gFirePending = false; }
}
// Right before each Physics::step.
inline void beforeStep(float dt) {
    if (gHostReady && gHost.nscripts && gHostScene == scene()) {
        double t0 = nowSec();
        gInScript = true;
        sh::update(gHost, dt);
        gInScript = false;
        gUpdMs += (nowSec() - t0) * 1000;
        flushPuffs();
    }
}
// The view while a script holds the camera: its transform exactly (roll included).
inline bool view(float* m) {
    if (!gHostReady || !sh::cameraTaken(gHost)) return false;
    Xf c = sh::camera(gHost);
    // rows of the inverse rotation: the camera's x, y, z axes
    V3 x = sh::rotate(c.q, sh::v3(1, 0, 0)), y = sh::rotate(c.q, sh::v3(0, 1, 0)), z = sh::rotate(c.q, sh::v3(0, 0, 1));
    float r[16] = {(float)x.x, (float)y.x, (float)z.x, 0, (float)x.y, (float)y.y, (float)z.y, 0, (float)x.z, (float)y.z, (float)z.z, 0,
                   (float)-sh::dot(x, c.p), (float)-sh::dot(y, c.p), (float)-sh::dot(z, c.p), 1};
    memcpy(m, r, sizeof r);
    return true;
}
// Keeps the engine camera's own position and look in step with the script camera (aim,
// sound and culling use them).
inline void syncCamera() {
    if (!gHostReady || !gCam || !e_basis || !sh::cameraTaken(gHost)) return;
    Xf c = sh::camera(gHost);
    camPos(gCam) = vf(c.p);
    gLastWritten = vf(c.p);
    learnCamSigns(gCam);
    V3 f = sh::rotate(c.q, sh::v3(0, 0, -1));
    for (int it = 0; it < 3 && drv::gCamYawSign != 0 && drv::gCamPitchSign != 0; ++it) {
        Vec3 cf = camFwd(gCam);
        float dy = drv::wrapPi((float)atan2(f.x, f.z) - atan2f(cf.x, cf.z));
        float dp = (float)asin(fmax(-1.0, fmin(1.0, f.y))) - asinf(fmaxf(-1.0f, fminf(1.0f, cf.y)));
        *camYawP(gCam) += dy * drv::gCamYawSign;
        *((float*)((char*)gCam + 0x10)) += dp * drv::gCamPitchSign;
    }
}
inline float fov(float engineFov) {
    if (!gHostReady || !sh::cameraTaken(gHost) || !(gHost.camFov > 10 && gHost.camFov < 170)) return engineFov;
    return (float)gHost.camFov;
}

// ---- the HUD's side (assets/ui/hud.lua) ------------------------------------------------------------
// FpScriptState() -> piloting, { used key names }, the last script error ("" none), live scripts,
// a script hides the game's HUD (hud.hide), a script reads the mouse (mousedx / mousedy).
inline int lua_FpScriptState(lua_State* L) {
    l_pushboolean(L, gPilot);
    l_createtable(L, 8, 0);
    int n = 0;
    for (int i = 0; i < sh::kNumKeys; ++i)
        if (gKeyUsed[i] && gHostReady && gHost.nscripts) { l_pushstring(L, sh::kKeys[i]); l_rawseti(L, -2, ++n); }
    l_pushstring(L, gHostReady ? gHost.lastError : "");
    l_pushnumber(L, gHostReady ? sh::liveScripts(gHost) : 0);
    l_pushboolean(L, gHostReady && gHost.nscripts && gHost.hideHud);
    l_pushboolean(L, gHostReady && gHost.nscripts && gHost.mouseRead);
    return 6;
}
// FpScriptInput({key = true, ...}, mousedx, mousedy): the touch controls for the scripts.
inline int lua_FpScriptInput(lua_State* L) {
    memset(gKeyDown, 0, sizeof gKeyDown);
    if (l_getfield) {
        for (int i = 0; i < sh::kNumKeys; ++i) {
            if (!gKeyUsed[i]) continue;
            l_getfield(L, 1, sh::kKeys[i]);
            gKeyDown[i] = l_toboolean(L, -1) != 0;
            if (l_settop) l_settop(L, -2);
        }
    }
    gMouseDx += l_tonumber(L, 2);
    gMouseDy += l_tonumber(L, 3);
    return 0;
}
// FpScriptDraw(): the scripts' draw() inside the HUD's frame (their Ui* calls are the engine's).
// The engine's Ui* functions find their Ui in the calling state's registry ("TD_Ui", stored by
// UiApi::bind): the HUD's goes into each script's state first. Each draw() gets its own UiPush
// level, and pushes it leaves open (a Lua error midway) are popped, so the HUD's Ui stack is
// never left unbalanced (a leak each frame would overflow it).
long gNDraws;
lua_CFunction gUiPush, gUiPop;
int gUiDepth;
inline int uiPush(lua_State* L) {
    ++gUiDepth;
    return gUiPush ? gUiPush(L) : 0;
}
inline int uiPop(lua_State* L) {
    if (gUiDepth <= 0) return 0;  // never below the level this script started at
    --gUiDepth;
    return gUiPop ? gUiPop(L) : 0;
}
inline int lua_FpScriptDraw(lua_State* L) {
    sh::Host& h = gHost;
    if (!gHostReady || !h.nscripts || gHostScene != scene()) return 0;
    sh::LuaApi& a = h.api;
    if (!a.getfield || !a.touserdata || !a.settop || !a.pushlightuserdata || !a.setfield || !gUiPush || !gUiPop) return 0;
    a.getfield(L, -10000, "TD_Ui");
    void* ui = a.touserdata(L, -1);
    a.settop(L, -2);
    if (!ui) return 0;  // without it the engine's Ui* functions would crash
    for (int i = 1; i <= h.nscripts; ++i) {
        sh::Script& s = h.scripts[i - 1];
        if (!s.alive || !s.L) continue;
        a.pushlightuserdata(s.L, ui);
        a.setfield(s.L, -10000, "TD_Ui");
        gUiPush(L);
        gUiDepth = 0;
        sh::callback(h, i, "draw", 0, false);
        for (; gUiDepth > 0; --gUiDepth) gUiPop(L);
        gUiPop(L);
    }
    ++gNDraws;
    return 0;
}
// Ui* functions of the game's Lua state, copied into each mod script's state (draw only).
// Fonts and images inside a mod ZIP: the engine opens Ui files as "ui/<path>" through
// PlatformFile::readAsset (FontCache; TextureCache via Content::readImage), and h_readAsset
// serves "ui/fpmod/<mod>/<path>" from the mod's kept ZIP. So a script's "MOD/<path>" becomes
// "fpmod/<mod>/<path>" when its ZIP has that file; otherwise the fallback stays (the game's
// regular font, no image): the engine is never handed a file it cannot open.
lua_CFunction gUiFont, gUiImage, gUiImageBox, gUiImageSize;
void (*l_replace)(lua_State*, int);
struct UiFile { char name[200]; bool ok; };
UiFile gUiFiles[64];
int gNUiFiles;
inline bool modUiPath(const char* path, char* out, size_t n) {
    sh::Host& h = gHost;
    if (!path || strncmp(path, "MOD/", 4) || h.cur < 1 || h.cur > h.nscripts) return false;
    const char* mod = h.scripts[h.cur - 1].mod;
    int w = snprintf(out, n, "fpmod/%s/%s", mod, path + 4);
    if (w <= 0 || (size_t)w >= n) return false;
    for (int i = 0; i < gNUiFiles; ++i)
        if (!strcmp(gUiFiles[i].name, out)) return gUiFiles[i].ok;
    size_t len = 0;
    char* bytes = readZipFile(mod, path + 4, &len);
    bool ok = bytes && len > 0;
    free(bytes);
    if (gNUiFiles < 64) {
        snprintf(gUiFiles[gNUiFiles].name, sizeof gUiFiles[0].name, "%s", out);
        gUiFiles[gNUiFiles++].ok = ok;
    }
    return ok;
}
// Teardown's names for the game's own fonts
inline bool gameFont(const char* f) { return !strcmp(f, "regular.ttf") || !strcmp(f, "bold.ttf"); }
inline int uiFont(lua_State* L) {
    const char* f = l_tolstring(L, 1, nullptr);
    sh::LuaApi& a = gHost.api;
    if (f && strncmp(f, "font/", 5) && a.settop) {
        char p[220];
        if (!modUiPath(f, p, sizeof p)) snprintf(p, sizeof p, "font/%s", gameFont(f) ? f : "regular.ttf");
        double size = l_tonumber(L, 2);
        a.settop(L, 0);
        l_pushstring(L, p);
        l_pushnumber(L, size > 0 ? size : 24);
    }
    return gUiFont ? gUiFont(L) : 0;
}
// The path argument of UiImage / UiImageBox / UiGetImageSize made the engine's; false: skip it.
inline bool imagePath(lua_State* L) {
    const char* f = l_tolstring(L, 1, nullptr);
    if (!f || strncmp(f, "MOD/", 4)) return true;  // the game's own images
    char p[220];
    if (!modUiPath(f, p, sizeof p) || !l_replace) return false;
    l_pushstring(L, p);
    l_replace(L, 1);
    return true;
}
inline int uiImage(lua_State* L) { return imagePath(L) && gUiImage ? gUiImage(L) : 0; }
inline int uiImageBox(lua_State* L) { return imagePath(L) && gUiImageBox ? gUiImageBox(L) : 0; }
inline int uiImageSize(lua_State* L) {
    if (imagePath(L) && gUiImageSize) return gUiImageSize(L);
    l_pushnumber(L, 0);
    l_pushnumber(L, 0);
    return 2;
}
inline void copyUi(lua_State* L) {
    if (!l_getfield || !l_tocfunction || !l_settop) return;
    initHost();
    static const char* const names[] = {"UiPush", "UiPop", "UiTranslate", "UiRotate", "UiScale", "UiAlign", "UiColor", "UiColorFilter",
                                        "UiFont", "UiFontHeight", "UiText", "UiTextOutline", "UiTextShadow", "UiGetTextSize", "UiRect",
                                        "UiImage", "UiImageBox", "UiWidth", "UiHeight", "UiCenter", "UiMiddle", "UiWindow", "UiWordWrap",
                                        "UiGetImageSize", "UiBlur"};
    sh::Host& h = gHost;
    h.nui = 0;
    for (const char* n : names) {
        l_getfield(L, -10002, n);
        lua_CFunction f = l_tocfunction(L, -1);
        l_settop(L, -2);
        if (!f || h.nui >= 64) continue;
        if (!strcmp(n, "UiFont")) { gUiFont = f; f = uiFont; }
        else if (!strcmp(n, "UiImage")) { gUiImage = f; f = uiImage; }
        else if (!strcmp(n, "UiImageBox")) { gUiImageBox = f; f = uiImageBox; }
        else if (!strcmp(n, "UiGetImageSize")) { gUiImageSize = f; f = uiImageSize; }
        else if (!strcmp(n, "UiPush")) { gUiPush = f; f = uiPush; }
        else if (!strcmp(n, "UiPop")) { gUiPop = f; f = uiPop; }
        h.ui[h.nui] = f;
        snprintf(h.uiName[h.nui], sizeof h.uiName[0], "%s", n);
        h.nui++;
    }
}
inline void bindLua(void* core) {
    sh::LuaApi& a = gHost.api;
    a.newstate = (lua_State * (*)(lua_Alloc, void*)) dlsym(core, "lua_newstate");
    a.close = (void (*)(lua_State*))dlsym(core, "lua_close");
    a.gettop = (int (*)(lua_State*))dlsym(core, "lua_gettop");
    a.settop = (void (*)(lua_State*, int))dlsym(core, "lua_settop");
    a.pushvalue = (void (*)(lua_State*, int))dlsym(core, "lua_pushvalue");
    a.type = (int (*)(lua_State*, int))dlsym(core, "lua_type");
    a.tonumber = (lua_Number(*)(lua_State*, int))dlsym(core, "lua_tonumber");
    a.toboolean = (int (*)(lua_State*, int))dlsym(core, "lua_toboolean");
    a.tolstring = (const char* (*)(lua_State*, int, size_t*))dlsym(core, "lua_tolstring");
    a.objlen = (size_t(*)(lua_State*, int))dlsym(core, "lua_objlen");
    a.pushnil = (void (*)(lua_State*))dlsym(core, "lua_pushnil");
    a.pushnumber = (void (*)(lua_State*, lua_Number))dlsym(core, "lua_pushnumber");
    a.pushboolean = (void (*)(lua_State*, int))dlsym(core, "lua_pushboolean");
    a.pushstring = (void (*)(lua_State*, const char*))dlsym(core, "lua_pushstring");
    a.pushlstring = (void (*)(lua_State*, const char*, size_t))dlsym(core, "lua_pushlstring");
    a.pushcclosure = (void (*)(lua_State*, lua_CFunction, int))dlsym(core, "lua_pushcclosure");
    a.createtable = (void (*)(lua_State*, int, int))dlsym(core, "lua_createtable");
    a.getfield = (void (*)(lua_State*, int, const char*))dlsym(core, "lua_getfield");
    a.setfield = (void (*)(lua_State*, int, const char*))dlsym(core, "lua_setfield");
    a.touserdata = (void* (*)(lua_State*, int))dlsym(core, "lua_touserdata");
    a.pushlightuserdata = (void (*)(lua_State*, void*))dlsym(core, "lua_pushlightuserdata");
    a.rawgeti = (void (*)(lua_State*, int, int))dlsym(core, "lua_rawgeti");
    a.rawseti = (void (*)(lua_State*, int, int))dlsym(core, "lua_rawseti");
    a.pcall = (int (*)(lua_State*, int, int, int))dlsym(core, "lua_pcall");
    a.call = (void (*)(lua_State*, int, int))dlsym(core, "lua_call");
    a.loadbuffer = (int (*)(lua_State*, const char*, size_t, const char*))dlsym(core, "luaL_loadbuffer");
    a.error = (int (*)(lua_State*))dlsym(core, "lua_error");
    a.sethook = (int (*)(lua_State*, lua_Hook, int, int))dlsym(core, "lua_sethook");
    a.gc = (int (*)(lua_State*, int, int))dlsym(core, "lua_gc");
    a.openbase = (int (*)(lua_State*))dlsym(core, "luaopen_base");
    a.openstring = (int (*)(lua_State*))dlsym(core, "luaopen_string");
    a.opentable = (int (*)(lua_State*))dlsym(core, "luaopen_table");
    a.openmath = (int (*)(lua_State*))dlsym(core, "luaopen_math");
    l_tocfunction = (lua_CFunction(*)(lua_State*, int))dlsym(core, "lua_tocfunction");
    l_replace = (void (*)(lua_State*, int))dlsym(core, "lua_replace");
    l_getfield = a.getfield;
    l_settop = a.settop;
    e_buildPalettes = (BuildPalettesFn)dlsym(core, "_ZN8Es2Scene13buildPalettesERK9SceneData");
    e_new = (NewFn)dlsym(core, car::k64 ? "_Znwm" : "_Znwj");
    e_addAngVel = (AddAngVelFn)dlsym(core, "_ZN7Physics18addAngularVelocityEiRK4Vec3");
    e_bodyMass = (BodyMassFn)dlsym(core, "_ZNK7Physics8bodyMassEi");
    e_fireSpawn = (FireSpawnFn)dlsym(core, "_ZN10FireSystem5spawnER9SceneDataRK4Vec3");
    e_closest = (ClosestFn)dlsym(core, "_Z17closestScenePointRK9SceneDataRK4Vec3fR12ClosestPoint");
    e_retireShape = (RetireShapeFn)dlsym(core, "_ZN13VoxelRenderer11retireShapeEi");
    e_setLoop = (SetLoopFn)dlsym(core, "_ZN5Audio7setLoopERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEf");
}

}  // namespace modrt

namespace modrt {
// Desktop harness commands (render_run RH_MOD_SCRIPT): install <zip> | place <mod>:<file> x y z |
// key <name> 0|1 | stick <dx> <dy> | look ex ey ez tx ty tz | state | reg <key> | body <tag>
inline const char* debugCommand(const char* cmd) {
    static char out[1024];
    out[0] = 0;
    char files[400];
    if (!strncmp(cmd, "install ", 8)) {
        static spawnmods::Mod m;
        obey::Err e = {};
        bool ok = modFilesDir(files, sizeof files) && spawnmods::install(cmd + 8, files, m, e);
        snprintf(out, sizeof out, "%s", ok ? m.id : e.msg);
    } else if (!strncmp(cmd, "place ", 6)) {
        char item[300];
        float x, y, z;
        if (sscanf(cmd + 6, "%299s %f %f %f", item, &x, &y, &z) == 4) {
            char* colon = strchr(item, ':');
            if (colon) {
                *colon = 0;
                V3 g = sh::v3(x, y, z);
                gPlaceGround = &g;
                static sh::Placed pl;
                bool ok = placePrefab(item, colon + 1, true, sh::kIdentity, 0, &pl);
                gPlaceGround = nullptr;
                snprintf(out, sizeof out, "%s: %d entities, %d scripts", ok ? "placed" : "failed", pl.n, pl.nscripts);
            }
        }
    } else if (!strncmp(cmd, "key ", 4)) {
        char k[24];
        int on = 0;
        if (sscanf(cmd + 4, "%23s %d", k, &on) == 2) {
            int i = sh::keyIndex(k);
            if (i >= 0) { gKeyDown[i] = on != 0; gKeyUsed[i] = true; }
            snprintf(out, sizeof out, "%s=%d", k, on);
        }
    } else if (!strncmp(cmd, "stick ", 6)) {
        float dx = 0, dy = 0;
        sscanf(cmd + 6, "%f %f", &dx, &dy);
        gMouseDx += dx;
        gMouseDy += dy;
    } else if (!strncmp(cmd, "touch ", 6)) {  // the phone's controls each frame until changed: stick x, y, look drag x, y
        float v[4] = {0, 0, 0, 0};
        sscanf(cmd + 6, "%f %f %f %f", v, v + 1, v + 2, v + 3);
        memcpy(::gTestTouch, v, sizeof v);
        ::gTestTouchOn = v[0] != 0 || v[1] != 0 || v[2] != 0 || v[3] != 0;
        snprintf(out, sizeof out, "touch %g %g %g %g", v[0], v[1], v[2], v[3]);
    } else if (!strncmp(cmd, "tapkey ", 7)) {  // a tap on the HUD's button for a key, if the HUD shows one
        char k[24] = "";
        sscanf(cmd + 7, "%23s", k);
        int ki = sh::keyIndex(k), slot = -1;
        for (int i = 0; i < ::kKeyBtns; ++i)
            if (ki >= 0 && ::gKeyBtn[i].key == ki && ::gKeyBtn[i].at >= 0 && nowSec() - ::gKeyBtn[i].at < 0.3) slot = i;
        if (slot >= 0) ::gKeyBtn[slot].tap = true;
        snprintf(out, sizeof out, "tapkey %s: %s", k, slot >= 0 ? "button" : "no button");
    } else if (!strcmp(cmd, "keybtns")) {  // the key buttons the HUD shows now (window pixels)
        int n = snprintf(out, sizeof out, "keybtns");
        for (int i = 0; i < ::kKeyBtns && n < (int)sizeof out - 48; ++i) {
            const ::KeyBtn& b = ::gKeyBtn[i];
            if (b.key >= 0 && b.at >= 0 && nowSec() - b.at < 0.3)
                n += snprintf(out + n, sizeof out - n, " %s@%.0f,%.0f,%.0f,%.0f", sh::kKeys[b.key], b.r[0], b.r[1], b.r[2] - b.r[0], b.r[3] - b.r[1]);
        }
    } else if (!strcmp(cmd, "hudctl")) {  // the driving HUD's controls shown now (window pixels)
        int n = snprintf(out, sizeof out, "hudctl");
        for (int i = 0; i < ::kHudCtls && n < (int)sizeof out - 48; ++i) {
            const ::HudCtl& c = ::gHudCtl[i];
            if (::hudShown(i)) n += snprintf(out + n, sizeof out - n, " %s@%.0f,%.0f,%.0f,%.0f", ::kHudCtlNames[i], c.r[0], c.r[1], c.r[2] - c.r[0], c.r[3] - c.r[1]);
        }
    } else if (!strcmp(cmd, "hudstate")) {  // the driving HUD's lights and indicators (0 off, 1 left, 2 right, 3 hazard)
        snprintf(out, sizeof out, "hudstate lights %d signal %d blink %d", ::gLights, ::gSignal, ::blinkOn() ? 1 : 0);
    } else if (!strncmp(cmd, "hudpress ", 9)) {  // a finger down (1) or up (0) on a driving HUD control's middle,
        char k[24] = "";                           // found by the touch classifier as a real finger's would be
        int down = 1, i = 0, b = 0;
        sscanf(cmd + 9, "%23s %d", k, &down);
        while (i < ::kHudCtls && strcmp(k, ::kHudCtlNames[i])) ++i;
        if (i < ::kHudCtls && ::hudShown(i)) {
            const ::HudCtl& c = ::gHudCtl[i];
            b = ::classifyTouch((c.r[0] + c.r[2]) * 0.5f, (c.r[1] + c.r[3]) * 0.5f);
            int at = ::gRouter.find(900 + i);
            if (down && b > 0 && at < 0 && ::gRouter.n < tr::kMaxCaptured) {
                ::gRouter.id[::gRouter.n] = 900 + i;
                ::gRouter.button[::gRouter.n++] = b;
                if (b >= ::BTN_HUD0 && b < ::BTN_HUD0 + ::kHudCtls) ::gHudTap[b - ::BTN_HUD0] = true;
            }
            if (!down && at >= 0) ::gRouter.drop(at);
        }
        snprintf(out, sizeof out, "hudpress %s %d: %s", k, down, b >= ::BTN_HUD0 && b < ::BTN_HUD0 + ::kHudCtls ? ::kHudCtlNames[b - ::BTN_HUD0] : "nothing there");
    } else if (!strncmp(cmd, "look ", 5)) {
        float e[3], t[3];
        if (sscanf(cmd + 5, "%f %f %f %f %f %f", e, e + 1, e + 2, t, t + 1, t + 2) == 6) {
            V3 f = sh::v3(t[0] - e[0], t[1] - e[1], t[2] - e[2]);
            f = sh::scale(f, 1 / sh::length(f));
            V3 z = sh::scale(f, -1), x = sh::cross(sh::v3(0, 1, 0), z);
            x = sh::scale(x, 1 / sh::length(x));
            V3 y = sh::cross(z, x);
            double mm[9] = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z}, q[4];
            obey::quatFromMatrix(mm, q);
            gDebugCam = Xf{sh::v3(e[0], e[1], e[2]), Q4{q[0], q[1], q[2], q[3]}};
            gDebugCamSet = true;
        } else {
            gDebugCamSet = false;
        }
    } else if (!strcmp(cmd, "spawnui")) {
        snprintf(out, sizeof out, "catalog %ld last '%s'", gCatalogCalls, gLastSpawn);
    } else if (!strcmp(cmd, "overlay")) {  // the touch buttons drawn last frame (engine's and ours)
        snprintf(out, sizeof out, "overlay '%s' pilot %d", gOverlayDrawn, gScriptPilot ? 1 : 0);
    } else if (!strcmp(cmd, "lines")) {  // DrawLine: queued this tick, drawn in total; mod Ui files
        int w = snprintf(out, sizeof out, "lines queued %d draws %ld drawn %ld ticks %ld uifiles", gNLines, gNLineDraws, gNLinesDrawn, gNTicks);
        for (int i = 0; i < gNUiFiles && w > 0 && (size_t)w < sizeof out; ++i)
            w += snprintf(out + w, sizeof out - w, " %s:%d", gUiFiles[i].name, gUiFiles[i].ok ? 1 : 0);
    } else if (!strcmp(cmd, "state")) {
        snprintf(out, sizeof out, "scripts %d live %d pilot %d camera %d draws %ld err '%s'", gHostReady ? gHost.nscripts : 0, gHostReady ? sh::liveScripts(gHost) : 0,
                 gPilot ? 1 : 0, gHostReady && sh::cameraTaken(gHost) ? 1 : 0, gNDraws, gHostReady ? gHost.lastError : "");
    } else if (!strncmp(cmd, "ground ", 7)) {
        float x = 0, z = 0;
        sscanf(cmd + 7, "%f %f", &x, &z);
        float d = ray(Vec3{x, 80.0f, z}, Vec3{0, -1, 0}, 200.0f);
        float gy = d < 200.0f ? 80.0f - d : -999.0f;
        float up = 40.0f;
        for (int gx = -2; gx <= 2; ++gx)
            for (int gz = -2; gz <= 2; ++gz) up = fminf(up, ray(Vec3{x + gx, gy + 0.5f, z + gz}, Vec3{0, 1, 0}, 40.0f));
        snprintf(out, sizeof out, "ground %.2f %.2f %.2f sky %.1f", x, gy, z, up);
    } else if (!strcmp(cmd, "fp")) {
        if (!gEnabled) { gHaveSpawn = false; gVelY = 0.0f; gGrounded = false; gEye = kStand; gShake = cs::Shake(); resetHealth(); }
        gEnabled = true;
        snprintf(out, sizeof out, "first person on");
    } else if (!strcmp(cmd, "shake")) {  // the view's shake now (radians) and whether the player is in a car
        snprintf(out, sizeof out, "shake pitch %.5f yaw %.5f roll %.5f idle %d driving %d", gShake.outPitch, gShake.outYaw, gShake.outRoll,
                 cs::idle(gShake) ? 1 : 0, gDriving() ? 1 : 0);
    } else if (!strcmp(cmd, "player")) {
        Vec3 f = bodyFeet();
        Vec3 c = gCam ? camPos(gCam) : Vec3{0, 0, 0};
        Vec3 br = {0, 0, 0}, bu = {0, 0, 0}, bf = {0, 0, -1};  // the rendering camera's look
        if (gCam && e_basis) e_basis(gCam, &br, &bu, &bf);
        float down = ray(Vec3{f.x, f.y + 1.0f, f.z + 2.5f}, Vec3{0, -1, 0}, 10.0f);
        snprintf(out, sizeof out, "feet %.2f %.2f %.2f cam %.2f %.2f %.2f active %d ground+2.5z %.2f fwd %.3f %.3f %.3f", f.x, f.y, f.z, c.x, c.y, c.z,
                 gActive ? 1 : 0, f.y + 1.0f - down, bf.x, bf.y, bf.z);
    } else if (!strncmp(cmd, "torque ", 7)) {
        for (int i = 0; gHostReady && i < gHost.nents; ++i) {
            sh::Ent& e = gHost.ents[i];
            if (e.alive && e.type == sh::kBody && sh::tagFind(e, cmd + 7)) { gTqBody = e.idx; break; }
        }
        Xf t = gTqBody >= 0 ? wBodyT(nullptr, gTqBody) : sh::kIdentity;
        V3 tl = sh::rotate(sh::conj(t.q), gTqSum), wl = sh::rotate(sh::conj(t.q), gTqBody >= 0 ? wBodyW(nullptr, gTqBody) : sh::v3(0, 0, 0));
        snprintf(out, sizeof out, "body %d: %d impulses, torque local %.3f %.3f %.3f (worst %.3f %.3f %.3f) J %.2f %.2f %.2f; w local %.2f %.2f %.2f",
                 gTqBody, gTqN, tl.x, tl.y, tl.z, gTqWorst.x, gTqWorst.y, gTqWorst.z, gJSum.x, gJSum.y, gJSum.z, wl.x, wl.y, wl.z);
        gTqSum = gJSum = gTqWorst = sh::v3(0, 0, 0);
        gTqN = 0;
    } else if (!strncmp(cmd, "hole ", 5)) {
        char tag[48];
        float r = 0.1f;
        if (sscanf(cmd + 5, "%47s %f", tag, &r) >= 1) {
            for (int i = 0; gHostReady && i < gHost.nents; ++i) {
                sh::Ent& e = gHost.ents[i];
                if (!e.alive || e.type != sh::kBody || !sh::tagFind(e, tag)) continue;
                Xf t = wBodyT(nullptr, e.idx);
                V3 c = sh::add(t.p, sh::rotate(t.q, wCom(nullptr, e.idx)));
                int64_t n = wHole(nullptr, c, r, r, r, false);
                snprintf(out, sizeof out, "hole at %.2f %.2f %.2f r %.2f: %lld", c.x, c.y, c.z, r, (long long)n);
                break;
            }
        }
    } else if (!strncmp(cmd, "tags ", 5)) {
        size_t w = 0;
        for (int i = 0; gHostReady && i < gHost.nents && !w; ++i) {
            sh::Ent& e = gHost.ents[i];
            if (!e.alive || e.type != sh::kBody || !sh::tagFind(e, cmd + 5)) continue;
            for (int k = 0; k < e.ntags && w + 60 < sizeof out; ++k) w += (size_t)snprintf(out + w, sizeof out - w, "%s=%s ", e.tags[k].k, e.tags[k].v);
        }
    } else if (!strcmp(cmd, "nomotor")) {
        gNoMotor = true;
    } else if (!strcmp(cmd, "nofire")) {
        gNoFire = true;
    } else if (!strncmp(cmd, "nolines", 7)) {  // "nolines": stop drawing mod lines, "nolines 0": draw again
        gLinesOff = strcmp(cmd + 7, " 0") != 0;
        snprintf(out, sizeof out, "nolines %d", gLinesOff ? 1 : 0);
    } else if (!strncmp(cmd, "angvel ", 7)) {
        size_t w = 0;
        for (int i = 0; gHostReady && i < gHost.nents && w + 90 < sizeof out; ++i) {
            sh::Ent& e = gHost.ents[i];
            if (!e.alive || e.type != sh::kBody || !sh::tagFind(e, cmd + 7)) continue;
            V3 a = wBodyW(nullptr, e.idx);
            Xf t = wBodyT(nullptr, e.idx);
            V3 up = sh::rotate(t.q, sh::v3(0, 1, 0));
            w += (size_t)snprintf(out + w, sizeof out - w, "%d w %.1f %.1f %.1f up %.2f %.2f %.2f m %.3f; ", e.idx, a.x, a.y, a.z, up.x, up.y, up.z,
                                  wMass(nullptr, e.idx));
        }
    } else if (!strcmp(cmd, "perf")) {
        snprintf(out, sizeof out, "t %.2f s tick %.1f ms update %.1f ms rays %ld particles %ld loops %ld holes %ld queued %d pieces deleted %d puffs dropped %ld of a burst of %d",
                 nowSec(), gTickMs, gUpdMs, gNRays, gNParticles, gNLoops, gNHoles, gNHoleQ, gNPiecesDeleted, gNPuffsDropped, gNPuffBurst);
        gTickMs = gUpdMs = gDrawMs = 0;
        gNRays = gNParticles = gNLoops = gNHoles = 0;
    } else if (!strncmp(cmd, "reg ", 4)) {
        char v[128] = "";
        if (gHostReady) sh::regGet(gHost, cmd + 4, v, sizeof v);
        snprintf(out, sizeof out, "%s = '%s'", cmd + 4, v);
    } else if (!strncmp(cmd, "body ", 5)) {
        int n = 0;
        size_t w = 0;
        for (int i = 0; gHostReady && i < gHost.nents && w + 80 < sizeof out; ++i) {
            sh::Ent& e = gHost.ents[i];
            if (!e.alive || e.type != sh::kBody || !sh::tagFind(e, cmd + 5)) continue;
            Xf t = wBodyT(nullptr, e.idx);
            V3 v = wBodyV(nullptr, e.idx);
            V3 c = wCom(nullptr, e.idx);
            V3 up = sh::rotate(t.q, sh::v3(0, 1, 0));
            w += (size_t)snprintf(out + w, sizeof out - w, "%sbody %d at %.3f %.3f %.3f v %.2f %.2f %.2f up %.2f %.2f %.2f com %.3f %.3f %.3f mass %.2f",
                                  n ? "; " : "", e.idx, t.p.x, t.p.y, t.p.z, v.x, v.y, v.z, up.x, up.y, up.z, c.x, c.y, c.z, wMass(nullptr, e.idx));
            ++n;
        }
        if (!n) snprintf(out, sizeof out, "no live body tagged %s", cmd + 5);
    } else if (!strncmp(cmd, "tp ", 3)) {  // "tp x y z": the player's feet there, looking the same way
        float x = 0, y = 0, z = 0;
        if (sscanf(cmd + 3, "%f %f %f", &x, &y, &z) == 3) wSetPlayer(nullptr, Xf{sh::v3(x, y, z), sh::kIdentity.q});
        snprintf(out, sizeof out, "tp %.2f %.2f %.2f", x, y, z);
    } else if (!strcmp(cmd, "psys")) {  // live engine particles per system (0 smoke, 2 flames, 6 quiet smoke, 7 embers), last frame's ms
        int w = snprintf(out, sizeof out, "psys");
        for (int s = 0; s < pp::kSystems; ++s) {
            const uint8_t* h = gParticles ? (const uint8_t*)gParticles + s * pp::kHeader : nullptr;
            size_t n = h && pp::vecEnd(h) > pp::vecBegin(h) ? (size_t)(pp::vecEnd(h) - pp::vecBegin(h)) / pp::kParticle : 0;
            w += snprintf(out + w, sizeof out - w, " %zu", n);
        }
        snprintf(out + w, sizeof out - w, " | collide+age %.2f ms draw %.2f ms", ::gPerf.last[Perf::PARTICLES], ::gPerf.last[Perf::PARTICLE_DRAW]);
    } else if (!strcmp(cmd, "pfill")) {  // the last particle draw: screens of quads per system (discs at their radius), total, drawn (budget)
        int w = snprintf(out, sizeof out, "pfill |");
        for (int s = 0; s < pp::kSystems; ++s) w += snprintf(out + w, sizeof out - w, " %.3f", ::gFillTotal > 0 ? ::gFillCover[s] : 0.0);
        snprintf(out + w, sizeof out - w, " | total %.2f drawn %.2f budget %.0f", ::gFillTotal, ::gFillTotal > 0 ? ::gFillDrawn : 0.0, ::gFillBudget);
    } else if (!strncmp(cmd, "fillbudget ", 11)) {  // "fillbudget <screens>": the particles' overdraw budget (0: off)
        ::gFillBudget = (float)atof(cmd + 11);
        snprintf(out, sizeof out, "fillbudget %.1f", ::gFillBudget);
    } else if (!strncmp(cmd, "near ", 5)) {  // "near x y z r": visible shapes within r, by body
        float x, y, z, r;
        if (sscanf(cmd + 5, "%f %f %f %f", &x, &y, &z, &r) == 4) {
            void* sc = scene();
            car::Span sp = car::span(sc, car::kSdShapes);
            int total = (int)sp.n(car::kShapeSz), nb = (int)car::span(sc, car::kSdBodies).n(car::kBodySz);
            int bodies[64], shapes[64];
            int64_t vox[64];
            float scl[64];
            int nbod = 0, nsh = 0;
            for (int s = 0; s < total; ++s) {
                const float* b = (const float*)(sp.b + (size_t)s * car::kShapeSz + car::kShAabb);
                if (b[0] > x + r || b[3] < x - r || b[1] > y + r || b[4] < y - r || b[2] > z + r || b[5] < z - r) continue;
                int64_t v = wShapeVox(nullptr, s);
                if (v <= 0 || (s < (1 << 16) && gHidden[s])) continue;
                ++nsh;
                int bi = wShapeBody(nullptr, s), k = 0;
                while (k < nbod && bodies[k] != bi) ++k;
                if (k == nbod && nbod < 64) {
                    bodies[nbod] = bi; shapes[nbod] = 0; vox[nbod] = 0;
                    memcpy(&scl[nbod], sp.b + (size_t)s * car::kShapeSz + kShScale, 4);  // voxel size of its first shape
                    ++nbod;
                }
                if (k < nbod) { ++shapes[k]; vox[k] += v; }
            }
            int w = snprintf(out, sizeof out, "bodies %d near: %d shapes in %d bodies:", nb, nsh, nbod);
            for (int k = 0; k < nbod && w < (int)sizeof out - 48; ++k)
                w += snprintf(out + w, sizeof out - w, " %d%s/%d/%lld/%.3f", bodies[k], wDynamic(nullptr, bodies[k]) ? "d" : "s", shapes[k], (long long)vox[k],
                              scl[k]);
        }
    } else if (!strncmp(cmd, "from ", 5)) {  // "from a b": live bodies a..b-1 with visible shapes, and the body each broke off (- none)
        int a = 0, b = 0;
        if (sscanf(cmd + 5, "%d %d", &a, &b) == 2) {
            int w = snprintf(out, sizeof out, "from");
            for (int i = a; i < b && w < (int)sizeof out - 24; ++i) {
                int shs[1];
                if (!car::body(scene(), i) || splitf::gGone[i] == 2 || !wBodyShapes(nullptr, i, shs, 1)) continue;
                if (splitf::from(i) >= 0) w += snprintf(out + w, sizeof out - w, " %d<%d", i, splitf::from(i));
                else w += snprintf(out + w, sizeof out - w, " %d<-", i);
            }
        }
    } else if (!strcmp(cmd, "leftover")) {  // live pieces of something a script deleted: what Delete left behind
        int nb = (int)car::span(scene(), car::kSdBodies).n(car::kBodySz), n = 0, w = 0;
        char list[512] = "";
        for (int i = 0; i < nb && i < splitf::kMax; ++i) {
            int top = i, shs[1];
            for (int f = splitf::from(top); f >= 0; f = splitf::from(top)) top = f;
            if (top == i || splitf::gGone[top] != 2 || splitf::gGone[i] == 2 || !wBodyShapes(nullptr, i, shs, 1)) continue;
            ++n;
            if (w < (int)sizeof list - 24) w += snprintf(list + w, sizeof list - w, " %d<%d", i, top);
        }
        snprintf(out, sizeof out, "leftover %d of %d bodies:%s", n, nb, list);
    } else if (!strncmp(cmd, "boom ", 5)) {  // "boom x y z size": the engine's own explosion, to compare a mod's with
        float x = 0, y = 0, z = 0, s = 1;
        if (sscanf(cmd + 5, "%f %f %f %f", &x, &y, &z, &s) >= 3) wExplosion(nullptr, sh::v3(x, y, z), s);
        snprintf(out, sizeof out, "boom %.2f %.2f %.2f size %.2f", x, y, z, s);
    } else if (!strncmp(cmd, "pmask ", 6)) {  // "pmask <bits>": mod particles for those engine systems are dropped (bit 7: embers)
        gNoSystem = (unsigned)strtoul(cmd + 6, nullptr, 0);
        snprintf(out, sizeof out, "pmask 0x%x", gNoSystem);
    } else if (!strcmp(cmd, "slots")) {  // the FPS overlay's slots for the last drawn frame (ms)
        const Perf& p = ::gPerf;
        // shapes the voxel store unpacked / packed again since the last "slots" (mode 1: compressed)
        static long lastUnpacked, lastPacked;
        long unpacked = ::e_storeExpansions ? ::e_storeExpansions() : 0, packed = ::e_storeEvictions ? ::e_storeEvictions() : 0;
        snprintf(out, sizeof out, "slots frame %.1f phys %.1f break %.1f particles %.1f pdraw %.1f world %.1f shadows %.1f tick %.1f update %.1f contacts %d kept %d impacts %d store %d unpacked %ld packed %ld",
                 p.frameMs, p.last[Perf::PHYS], p.last[Perf::BREAK], p.last[Perf::PARTICLES], p.last[Perf::PARTICLE_DRAW], p.last[Perf::WORLD_DRAW],
                 p.last[Perf::SHADOWS], gTickMs, gUpdMs, p.rawShown, p.keptShown, p.hitsShown, ::e_storeModeNow ? ::e_storeModeNow() : -1,
                 unpacked - lastUnpacked, packed - lastPacked);
        lastUnpacked = unpacked;
        lastPacked = packed;
        gTickMs = gUpdMs = 0;
    } else if (!strncmp(cmd, "debris ", 7)) {  // "debris <first body>": live dynamic bodies from there by voxels, (awake)
        int first = atoi(cmd + 7), nb = (int)car::span(scene(), car::kSdBodies).n(car::kBodySz);
        const int64_t edge[5] = {10, 100, 1000, 10000, INT64_MAX};
        int n[5] = {}, awake[5] = {};
        for (int b = first < 0 ? 0 : first; b < nb; ++b) {
            if (!wDynamic(nullptr, b)) continue;
            int shs[256], k = wBodyShapes(nullptr, b, shs, 256);
            int64_t v = 0;
            for (int i = 0; i < k; ++i) v += wShapeVox(nullptr, shs[i]);
            if (v <= 0) continue;
            int c = 0;
            while (v >= edge[c]) ++c;
            ++n[c];
            char* pb = car::physBody(physics(), b);
            if (pb && *(int*)(pb + car::kPbAwake)) ++awake[c];
        }
        snprintf(out, sizeof out, "debris of %d bodies: <10 vox %d (%d) <100 %d (%d) <1000 %d (%d) <10000 %d (%d) more %d (%d)", nb - first, n[0], awake[0], n[1],
                 awake[1], n[2], awake[2], n[3], awake[3], n[4], awake[4]);
    }
    return out;
}
}  // namespace modrt
