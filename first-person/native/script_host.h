// Mod scripts (format: Teardown's own Lua API), run unchanged: "make the system obey the mod".
// Each <script file=...> of a spawned prefab gets its own Lua 5.1 state (the engine's Lua,
// called through LuaApi), with only base/string/table/math, a memory cap and an instruction
// budget per callback; no files, network, game commands or Fp* bindings exist there. The
// Teardown functions it calls are implemented here over a World (function table): the
// shim's real engine (fp_shim.cpp) or a desktop fake (tools/test_script_host.cpp).
//
// Callbacks as PC Teardown: init() once, tick(dt) every frame, update(dt) at 60 Hz before
// each physics step, draw() in the HUD's draw (Ui* calls are the engine's own, copied in).
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "script_prelude.h"

#ifndef SH_LUA_TYPES
struct lua_State;
typedef int (*lua_CFunction)(lua_State*);
typedef double lua_Number;
typedef void* (*lua_Alloc)(void* ud, void* ptr, size_t osize, size_t nsize);
struct lua_Debug;
typedef void (*lua_Hook)(lua_State*, lua_Debug*);
#endif

namespace sh {

// ---- the engine's Lua 5.1 C API ------------------------------------------------------------------
struct LuaApi {
    lua_State* (*newstate)(lua_Alloc, void*);
    void (*close)(lua_State*);
    int (*gettop)(lua_State*);
    void (*settop)(lua_State*, int);
    void (*pushvalue)(lua_State*, int);
    int (*type)(lua_State*, int);
    lua_Number (*tonumber)(lua_State*, int);
    int (*toboolean)(lua_State*, int);
    const char* (*tolstring)(lua_State*, int, size_t*);
    size_t (*objlen)(lua_State*, int);
    void (*pushnil)(lua_State*);
    void (*pushnumber)(lua_State*, lua_Number);
    void (*pushboolean)(lua_State*, int);
    void (*pushstring)(lua_State*, const char*);
    void (*pushlstring)(lua_State*, const char*, size_t);
    void (*pushcclosure)(lua_State*, lua_CFunction, int);
    void (*createtable)(lua_State*, int, int);
    void (*getfield)(lua_State*, int, const char*);
    void (*setfield)(lua_State*, int, const char*);
    // engine only (mod_glue.h): the HUD's Ui ("TD_Ui" in the registry) for the scripts' draw()
    void* (*touserdata)(lua_State*, int);
    void (*pushlightuserdata)(lua_State*, void*);
    void (*rawgeti)(lua_State*, int, int);
    void (*rawseti)(lua_State*, int, int);
    int (*pcall)(lua_State*, int, int, int);
    void (*call)(lua_State*, int, int);
    int (*loadbuffer)(lua_State*, const char*, size_t, const char*);
    int (*error)(lua_State*);
    int (*sethook)(lua_State*, lua_Hook, int, int);
    int (*gc)(lua_State*, int, int);
    int (*openbase)(lua_State*);
    int (*openstring)(lua_State*);
    int (*opentable)(lua_State*);
    int (*openmath)(lua_State*);
    bool ok() const {
        return newstate && close && gettop && settop && pushvalue && type && tonumber && toboolean && tolstring && objlen && pushnil && pushnumber &&
               pushboolean && pushstring && pushlstring && pushcclosure && createtable && getfield && setfield && rawgeti && rawseti && pcall && call &&
               loadbuffer && error && sethook && gc && openbase && openstring && opentable && openmath;
    }
};
const int kGlobals = -10002;  // LUA_GLOBALSINDEX
const int kTNil = 0, kTBoolean = 1, kTNumber = 3, kTString = 4, kTTable = 5, kTFunction = 6;
const int kMaskCount = 1 << 3;  // LUA_MASKCOUNT

// ---- math ------------------------------------------------------------------------------------------
struct V3 { double x, y, z; };
struct Q4 { double x, y, z, w; };
struct Xf { V3 p; Q4 q; };
inline V3 v3(double x, double y, double z) { return V3{x, y, z}; }
inline V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 scale(V3 a, double s) { return v3(a.x * s, a.y * s, a.z * s); }
inline double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline double length(V3 a) { return sqrt(dot(a, a)); }
inline V3 rotate(Q4 q, V3 v) {
    V3 u = v3(q.x, q.y, q.z);
    V3 t = scale(cross(u, v), 2);
    return add(add(v, scale(t, q.w)), cross(u, t));
}
inline Q4 qmul(Q4 a, Q4 b) {
    return Q4{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
              a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q4 conj(Q4 q) { return Q4{-q.x, -q.y, -q.z, q.w}; }
inline Xf compose(const Xf& a, const Xf& b) { return Xf{add(a.p, rotate(a.q, b.p)), qmul(a.q, b.q)}; }
inline Xf relative(const Xf& parent, const Xf& child) {
    Q4 ci = conj(parent.q);
    return Xf{rotate(ci, sub(child.p, parent.p)), qmul(ci, child.q)};
}
const Xf kIdentity = {{0, 0, 0}, {0, 0, 0, 1}};

// ---- the world the scripts act on (filled in by the shim or a desktop fake) ----------------------
// Bodies and shapes are the engine's indices; lights, joints and locations live in this host.
struct Hit { bool hit; double dist; V3 point, normal; int shape; };
struct QueryFilter {
    int reject[16];  // engine bodies to ignore
    int nreject;
    int rejectShape[16];
    int nrejectShape;
    bool physicalOnly;
    bool dynamicOnly, staticOnly;
};
struct Particle {
    int type;  // 0 smoke, 1 plain
    // start/end pairs: one argument is constant, two interpolate over the lifetime (Teardown)
    double radius[2], alpha[2], color[6], gravity[2], drag[2], emissive[2], rotation[2], collide[2], sticky, stretch;
    int tile;
};
struct World {
    void* ud;
    // bodies
    bool (*bodyValid)(void* ud, int b);
    Xf (*bodyTransform)(void* ud, int b);
    void (*setBodyTransform)(void* ud, int b, Xf t);
    V3 (*bodyVelocity)(void* ud, int b);
    void (*setBodyVelocity)(void* ud, int b, V3 v);
    V3 (*bodyAngVelocity)(void* ud, int b);
    void (*setBodyAngVelocity)(void* ud, int b, V3 w);
    void (*applyImpulse)(void* ud, int b, V3 pos, V3 imp);
    double (*bodyMass)(void* ud, int b);
    V3 (*bodyCom)(void* ud, int b);  // local
    bool (*bodyDynamic)(void* ud, int b);
    void (*wakeBody)(void* ud, int b);
    int (*bodyShapes)(void* ud, int b, int* out, int max);
    // shapes
    bool (*shapeValid)(void* ud, int s);
    int (*shapeBody)(void* ud, int s);
    Xf (*shapeLocal)(void* ud, int s);
    void (*setShapeLocal)(void* ud, int s, Xf t);
    void (*shapeBounds)(void* ud, int s, V3* lo, V3* hi);
    int64_t (*shapeVoxels)(void* ud, int s);
    bool (*shapePhysical)(void* ud, int s);
    // queries
    Hit (*raycast)(void* ud, V3 o, V3 d, double maxDist, double radius, const QueryFilter& f);
    Hit (*closestPoint)(void* ud, V3 p, double maxDist, const QueryFilter& f);
    int (*aabbShapes)(void* ud, V3 lo, V3 hi, const QueryFilter& f, int* out, int max);
    // player and camera
    Xf (*playerTransform)(void* ud);
    void (*setPlayerTransform)(void* ud, Xf t);
    void (*setPlayerVelocity)(void* ud, V3 v);
    V3 (*playerVelocity)(void* ud);
    Xf (*playerCamera)(void* ud);
    double (*playerHealth)(void* ud);
    int (*playerVehicle)(void* ud);  // engine car index + 1, 0 = on foot
    // effects
    int64_t (*makeHole)(void* ud, V3 p, double soft, double medium, double hard, bool silent);
    void (*explosion)(void* ud, V3 p, double size);
    void (*spawnFire)(void* ud, V3 p);
    void (*spawnParticle)(void* ud, const Particle& pt, V3 p, V3 v, double life);
    // DrawLine: hidden behind the world (depthTest); DebugLine: drawn on top
    void (*drawLine)(void* ud, V3 a, V3 b, double r, double g, double bl, double al, bool depthTest);
    int (*loadSound)(void* ud, const char* modPath, bool loop);
    void (*playSound)(void* ud, int id, V3 p, double volume, double pitch);
    void (*playLoop)(void* ud, int id, V3 p, double volume, double pitch);
    // spawning: builds and places `path` (a MOD/ file) of the script's mod; registers it
    // through Host::add*, returns how many handles it wrote to out
    int (*spawn)(void* ud, int script, const char* path, Xf t, int* out, int max);
    void (*deleteBody)(void* ud, int b);
    void (*deleteShape)(void* ud, int s);
    // joints made by Builder::makeJoint (engine joint index)
    void (*jointMotor)(void* ud, int j, double velocity, double strength);
    void (*deleteJoint)(void* ud, int j);
    // the engine's registry, read only (nullptr: none)
    bool (*regRead)(void* ud, const char* key, char* out, size_t n);
    void (*log)(void* ud, const char* text);
    // file text of the script's mod (MOD/... or relative); malloc'd, nullptr if missing
    char* (*readModFile)(void* ud, int script, const char* path, size_t* n);
};

// ---- entities --------------------------------------------------------------------------------------
enum EType : uint8_t { kNoEnt, kBody, kShape, kLight, kJoint, kLocation, kVehicle };
const char* const kTypeNames[] = {"", "body", "shape", "light", "joint", "location", "vehicle"};
const int kMaxTags = 10;
struct Tag { char k[48]; char v[80]; };
struct Ent {
    EType type;
    bool alive;
    int idx;        // body / shape: the engine index; joint: the jointed body handle pair below
    int script;     // the script instance whose hierarchy holds it (1-based, 0 = none)
    int parent;     // light / location: the shape (or body) handle it hangs on
    Xf local;       // light / location: relative to the parent's transform
    int a, b;       // joint: shape handles
    int jtype;      // joint: 1 ball, 2 hinge, 3 prismatic
    Tag tags[kMaxTags];
    int ntags;
};

inline void tagsParse(Ent& e, const char* s) {
    e.ntags = 0;
    if (!s) return;
    const char* p = s;
    while (*p && e.ntags < kMaxTags) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
        if (!*p) break;
        const char* q = p;
        while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') ++q;
        Tag& t = e.tags[e.ntags++];
        const char* eq = (const char*)memchr(p, '=', (size_t)(q - p));
        size_t kl = (size_t)((eq ? eq : q) - p);
        if (kl >= sizeof t.k) kl = sizeof t.k - 1;
        memcpy(t.k, p, kl);
        t.k[kl] = 0;
        t.v[0] = 0;
        if (eq) {
            size_t vl = (size_t)(q - eq - 1);
            if (vl >= sizeof t.v) vl = sizeof t.v - 1;
            memcpy(t.v, eq + 1, vl);
            t.v[vl] = 0;
        }
        p = q;
    }
}
inline const Tag* tagFind(const Ent& e, const char* k) {
    for (int i = 0; i < e.ntags; ++i)
        if (!strcmp(e.tags[i].k, k)) return &e.tags[i];
    return nullptr;
}

// ---- script instances --------------------------------------------------------------------------
struct Reg { char key[96]; char val[128]; };
struct Sound { int id; bool loop; };
struct Script {
    lua_State* L;
    bool alive;
    int parent;  // the enclosing script instance (0 = none)
    char mod[48];  // the spawn mod it belongs to
    char file[160];
    size_t mem, memCap;
    int64_t steps;  // instructions this callback (in hook units)
    int overruns;
    QueryFilter filter;
    Particle particle;
    double time;
    bool hasTick, hasUpdate, hasDraw;
    char err[256];
};

const int kMaxScripts = 32, kMaxEnts = 4096, kMaxReg = 256;
const size_t kScriptMemCap = 64u << 20;
const int64_t kHookEvery = 1000;           // instructions per hook call
const int64_t kBudget = 200000;            // hook calls per callback: 200 M instructions
const char* const kKeys[] = {"w", "a", "s", "d", "e", "f", "u", "r", "q", "space", "shift", "ctrl", "lmb", "rmb", "mmb",
                             "1", "2", "3", "4", "5", "c", "x", "z", "g", "h", "t", "v", "b", "esc", "return", "tab", "alt",
                             "up", "down", "left", "right", "jump", "crouch", "usetool", "grab", "interact", "flashlight", "map", "pause"};
const int kNumKeys = (int)(sizeof kKeys / sizeof kKeys[0]);

struct Host {
    LuaApi api;
    World w;
    Script scripts[kMaxScripts];
    int nscripts = 0;
    Ent* ents = nullptr;  // handle = index + 1
    int nents = 0;
    Reg reg[kMaxReg];
    int nreg = 0;
    // input this frame
    bool down[kNumKeys], prev[kNumKeys], cleared;
    double mousedx, mousedy, cameraDx, cameraDy;
    bool mouseRead;  // a script reads mousedx / mousedy (the HUD's how-to-fly hint)
    // what the scripts asked of the game this frame (read by the shim after tick)
    bool camSet;
    Xf cam;
    double camFov;
    int camFrame, frame;
    bool camAttached;
    int camBody;
    Xf camOffset;
    bool playerFrozen;  // a script moved the player this frame
    bool hideHud, hideTools;
    bool disableInput;
    // player params a script set (SetPlayerParam): restored by the script itself
    bool noInteract, noFlashlight, noSprint, noJump, noCrouch;
    double time = 0;
    double updateAcc = 0;
    int cur = 0;  // the script instance running now (1-based)
    lua_CFunction ui[64];
    char uiName[64][24];
    int nui = 0;
    char lastError[256] = "";
};

inline Host*& host() {
    static Host* h = nullptr;
    return h;
}
inline void logf(Host& h, const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (h.w.log) h.w.log(h.w.ud, b);
}

// ---- entity table --------------------------------------------------------------------------------
inline int addEnt(Host& h, EType t, int idx, int script, const char* tags) {
    if (!h.ents) {
        h.ents = (Ent*)calloc(kMaxEnts, sizeof(Ent));
        if (!h.ents) return 0;
    }
    // reuse a dead slot of the same engine index, else append
    if (h.nents >= kMaxEnts) {
        for (int i = 0; i < h.nents; ++i)
            if (!h.ents[i].alive) {
                memset(&h.ents[i], 0, sizeof(Ent));
                h.ents[i].type = t;
                h.ents[i].alive = true;
                h.ents[i].idx = idx;
                h.ents[i].script = script;
                h.ents[i].local = kIdentity;
                tagsParse(h.ents[i], tags);
                return i + 1;
            }
        return 0;
    }
    Ent& e = h.ents[h.nents++];
    memset(&e, 0, sizeof e);
    e.type = t;
    e.alive = true;
    e.idx = idx;
    e.script = script;
    e.local = kIdentity;
    tagsParse(e, tags);
    return h.nents;
}
inline Ent* ent(Host& h, int handle, EType t = kNoEnt) {
    if (handle <= 0 || handle > h.nents) return nullptr;
    Ent& e = h.ents[handle - 1];
    if (!e.alive || (t != kNoEnt && e.type != t)) return nullptr;
    if (e.type == kBody && h.w.bodyValid && !h.w.bodyValid(h.w.ud, e.idx)) { e.alive = false; return nullptr; }
    if (e.type == kShape && h.w.shapeValid && !h.w.shapeValid(h.w.ud, e.idx)) { e.alive = false; return nullptr; }
    return &e;
}
// The handle of an engine body or shape (the level's own ones get one the first time a script sees them).
inline int handleOf(Host& h, EType t, int idx) {
    if (idx < 0) return 0;
    for (int i = 0; i < h.nents; ++i)
        if (h.ents[i].alive && h.ents[i].type == t && h.ents[i].idx == idx) return i + 1;
    return addEnt(h, t, idx, 0, nullptr);
}
inline Xf entTransform(Host& h, const Ent& e);
inline Xf parentTransform(Host& h, int parent) {
    Ent* p = ent(h, parent);
    if (!p) return kIdentity;
    return entTransform(h, *p);
}
inline Xf entTransform(Host& h, const Ent& e) {
    switch (e.type) {
        case kBody: return h.w.bodyTransform(h.w.ud, e.idx);
        case kShape: {
            Xf b = h.w.bodyTransform(h.w.ud, h.w.shapeBody(h.w.ud, e.idx));
            return compose(b, h.w.shapeLocal(h.w.ud, e.idx));
        }
        case kLight:
        case kLocation: return e.parent ? compose(parentTransform(h, e.parent), e.local) : e.local;
        default: return kIdentity;
    }
}
inline bool inScope(Host& h, const Ent& e, int script) {
    for (int s = e.script; s > 0 && s <= h.nscripts; s = h.scripts[s - 1].parent)
        if (s == script) return true;
    return false;
}

// ---- registry --------------------------------------------------------------------------------------
inline Reg* regFind(Host& h, const char* k, bool make) {
    for (int i = 0; i < h.nreg; ++i)
        if (!strcmp(h.reg[i].key, k)) return &h.reg[i];
    if (!make || h.nreg >= kMaxReg || strlen(k) >= sizeof h.reg[0].key) return nullptr;
    Reg& r = h.reg[h.nreg++];
    snprintf(r.key, sizeof r.key, "%s", k);
    r.val[0] = 0;
    return &r;
}
inline bool regGet(Host& h, const char* k, char* out, size_t n) {
    Reg* r = regFind(h, k, false);
    if (r) { snprintf(out, n, "%s", r->val); return true; }
    if (h.w.regRead && h.w.regRead(h.w.ud, k, out, n)) return true;
    out[0] = 0;
    return false;
}
inline void regSet(Host& h, const char* k, const char* v) {
    Reg* r = regFind(h, k, true);
    if (r) snprintf(r->val, sizeof r->val, "%s", v);
}
inline bool regBool(Host& h, const char* k) {
    char b[128];
    regGet(h, k, b, sizeof b);
    return !strcmp(b, "1") || !strcmp(b, "true");
}

// ---- Lua helpers ----------------------------------------------------------------------------------
#define LA (host()->api)
inline Host& H() { return *host(); }
inline Script& cur() { return H().scripts[H().cur - 1]; }
inline double num(lua_State* L, int i, double def = 0) { return LA.type(L, i) == kTNumber ? LA.tonumber(L, i) : def; }
inline int integer(lua_State* L, int i) { return (int)num(L, i); }
inline const char* str(lua_State* L, int i, const char* def = "") {
    int t = LA.type(L, i);
    if (t != kTString && t != kTNumber) return def;
    const char* s = LA.tolstring(L, i, nullptr);
    return s ? s : def;
}
inline bool boolean(lua_State* L, int i, bool def = false) { return LA.type(L, i) <= 0 ? def : LA.toboolean(L, i) != 0; }
inline double field(lua_State* L, int t, int k) {
    LA.rawgeti(L, t, k);
    double v = LA.type(L, -1) == kTNumber ? LA.tonumber(L, -1) : 0;
    LA.settop(L, -2);
    return v;
}
inline V3 vec(lua_State* L, int i) {
    if (LA.type(L, i) != kTTable) return v3(0, 0, 0);
    int t = i < 0 ? LA.gettop(L) + i + 1 : i;
    return v3(field(L, t, 1), field(L, t, 2), field(L, t, 3));
}
inline Q4 quat(lua_State* L, int i) {
    if (LA.type(L, i) != kTTable) return Q4{0, 0, 0, 1};
    int t = i < 0 ? LA.gettop(L) + i + 1 : i;
    Q4 q = {field(L, t, 1), field(L, t, 2), field(L, t, 3), field(L, t, 4)};
    double l = sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-9) return Q4{0, 0, 0, 1};
    return Q4{q.x / l, q.y / l, q.z / l, q.w / l};
}
inline Xf xform(lua_State* L, int i) {
    Xf t = kIdentity;
    if (LA.type(L, i) != kTTable) return t;
    int a = i < 0 ? LA.gettop(L) + i + 1 : i;
    LA.getfield(L, a, "pos");
    t.p = vec(L, -1);
    LA.settop(L, -2);
    LA.getfield(L, a, "rot");
    t.q = quat(L, -1);
    LA.settop(L, -2);
    return t;
}
inline void pushVec(lua_State* L, V3 v) {
    LA.createtable(L, 3, 0);
    LA.pushnumber(L, v.x); LA.rawseti(L, -2, 1);
    LA.pushnumber(L, v.y); LA.rawseti(L, -2, 2);
    LA.pushnumber(L, v.z); LA.rawseti(L, -2, 3);
}
inline void pushQuat(lua_State* L, Q4 q) {
    LA.createtable(L, 4, 0);
    LA.pushnumber(L, q.x); LA.rawseti(L, -2, 1);
    LA.pushnumber(L, q.y); LA.rawseti(L, -2, 2);
    LA.pushnumber(L, q.z); LA.rawseti(L, -2, 3);
    LA.pushnumber(L, q.w); LA.rawseti(L, -2, 4);
}
inline void pushXf(lua_State* L, const Xf& t) {
    LA.createtable(L, 0, 2);
    pushVec(L, t.p);
    LA.setfield(L, -2, "pos");
    pushQuat(L, t.q);
    LA.setfield(L, -2, "rot");
}
inline void pushList(lua_State* L, const int* h, int n) {
    LA.createtable(L, n, 0);
    for (int i = 0; i < n; ++i) { LA.pushnumber(L, h[i]); LA.rawseti(L, -2, i + 1); }
}
inline int bodyIdx(lua_State* L, int i) { Ent* e = ent(H(), integer(L, i), kBody); return e ? e->idx : -1; }
inline int shapeIdx(lua_State* L, int i) { Ent* e = ent(H(), integer(L, i), kShape); return e ? e->idx : -1; }
inline int keyIndex(const char* k) {
    char low[24];
    size_t n = strlen(k);
    if (n >= sizeof low) return -1;
    for (size_t i = 0; i <= n; ++i) low[i] = (char)((k[i] >= 'A' && k[i] <= 'Z') ? k[i] - 'A' + 'a' : k[i]);
    for (int i = 0; i < kNumKeys; ++i)
        if (!strcmp(kKeys[i], low)) return i;
    return -1;
}
inline void resetFilter(Script& s) { memset(&s.filter, 0, sizeof s.filter); }

// ---- the API ----------------------------------------------------------------------------------------
// Entities and tags
inline int findImpl(lua_State* L, EType t, bool many) {
    const char* tag = str(L, 1);
    bool global = boolean(L, 2);
    Host& h = H();
    int out[512], n = 0;
    for (int i = 0; i < h.nents && n < 512; ++i) {
        Ent& e = h.ents[i];
        if (!e.alive || e.type != t || !ent(h, i + 1)) continue;
        if (!global && !inScope(h, e, h.cur)) continue;
        if (tag[0] && !tagFind(e, tag)) continue;
        out[n++] = i + 1;
        if (!many) break;
    }
    if (many) pushList(L, out, n);
    else LA.pushnumber(L, n ? out[0] : 0);
    return 1;
}
inline int f_FindBody(lua_State* L) { return findImpl(L, kBody, false); }
inline int f_FindBodies(lua_State* L) { return findImpl(L, kBody, true); }
inline int f_FindShape(lua_State* L) { return findImpl(L, kShape, false); }
inline int f_FindShapes(lua_State* L) { return findImpl(L, kShape, true); }
inline int f_FindLight(lua_State* L) { return findImpl(L, kLight, false); }
inline int f_FindLights(lua_State* L) { return findImpl(L, kLight, true); }
inline int f_FindJoint(lua_State* L) { return findImpl(L, kJoint, false); }
inline int f_FindJoints(lua_State* L) { return findImpl(L, kJoint, true); }
inline int f_FindLocation(lua_State* L) { return findImpl(L, kLocation, false); }
inline int f_FindLocations(lua_State* L) { return findImpl(L, kLocation, true); }
inline int f_FindVehicle(lua_State* L) { return findImpl(L, kVehicle, false); }
inline int f_FindVehicles(lua_State* L) { return findImpl(L, kVehicle, true); }
inline int f_HasTag(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    LA.pushboolean(L, e && tagFind(*e, str(L, 2)));
    return 1;
}
inline int f_GetTagValue(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    const Tag* t = e ? tagFind(*e, str(L, 2)) : nullptr;
    LA.pushstring(L, t ? t->v : "");
    return 1;
}
inline int f_SetTag(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    if (!e) return 0;
    const char* k = str(L, 2);
    if (!k[0] || strlen(k) >= sizeof e->tags[0].k) return 0;
    Tag* t = (Tag*)tagFind(*e, k);
    if (!t) {
        if (e->ntags >= kMaxTags) return 0;
        t = &e->tags[e->ntags++];
        snprintf(t->k, sizeof t->k, "%s", k);
    }
    snprintf(t->v, sizeof t->v, "%s", str(L, 3));
    return 0;
}
inline int f_RemoveTag(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    if (!e) return 0;
    const char* k = str(L, 2);
    for (int i = 0; i < e->ntags; ++i)
        if (!strcmp(e->tags[i].k, k)) {
            e->tags[i] = e->tags[--e->ntags];
            break;
        }
    return 0;
}
inline int f_ListTags(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    LA.createtable(L, e ? e->ntags : 0, 0);
    for (int i = 0; e && i < e->ntags; ++i) { LA.pushstring(L, e->tags[i].k); LA.rawseti(L, -2, i + 1); }
    return 1;
}
inline int f_GetEntityType(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1));
    LA.pushstring(L, e ? kTypeNames[e->type] : "");
    return 1;
}
inline int f_IsHandleValid(lua_State* L) {
    LA.pushboolean(L, ent(H(), integer(L, 1)) != nullptr);
    return 1;
}
inline void deleteEnt(Host& h, int handle);
inline int f_Delete(lua_State* L) {
    deleteEnt(H(), integer(L, 1));
    return 0;
}

// Bodies
inline int f_GetBodyTransform(lua_State* L) {
    int b = bodyIdx(L, 1);
    pushXf(L, b >= 0 ? H().w.bodyTransform(H().w.ud, b) : kIdentity);
    return 1;
}
inline int f_SetBodyTransform(lua_State* L) {
    int b = bodyIdx(L, 1);
    if (b >= 0) H().w.setBodyTransform(H().w.ud, b, xform(L, 2));
    return 0;
}
inline int f_GetBodyVelocity(lua_State* L) {
    int b = bodyIdx(L, 1);
    pushVec(L, b >= 0 ? H().w.bodyVelocity(H().w.ud, b) : v3(0, 0, 0));
    return 1;
}
inline int f_SetBodyVelocity(lua_State* L) {
    int b = bodyIdx(L, 1);
    if (b >= 0) H().w.setBodyVelocity(H().w.ud, b, vec(L, 2));
    return 0;
}
inline int f_GetBodyAngularVelocity(lua_State* L) {
    int b = bodyIdx(L, 1);
    pushVec(L, b >= 0 ? H().w.bodyAngVelocity(H().w.ud, b) : v3(0, 0, 0));
    return 1;
}
inline int f_SetBodyAngularVelocity(lua_State* L) {
    int b = bodyIdx(L, 1);
    if (b >= 0) H().w.setBodyAngVelocity(H().w.ud, b, vec(L, 2));
    return 0;
}
inline int f_ApplyBodyImpulse(lua_State* L) {
    int b = bodyIdx(L, 1);
    if (b >= 0) H().w.applyImpulse(H().w.ud, b, vec(L, 2), vec(L, 3));
    return 0;
}
inline int f_GetBodyMass(lua_State* L) {
    int b = bodyIdx(L, 1);
    LA.pushnumber(L, b >= 0 ? H().w.bodyMass(H().w.ud, b) : 0);
    return 1;
}
inline int f_GetBodyCenterOfMass(lua_State* L) {
    int b = bodyIdx(L, 1);
    pushVec(L, b >= 0 ? H().w.bodyCom(H().w.ud, b) : v3(0, 0, 0));
    return 1;
}
inline int f_IsBodyDynamic(lua_State* L) {
    int b = bodyIdx(L, 1);
    LA.pushboolean(L, b >= 0 && H().w.bodyDynamic(H().w.ud, b));
    return 1;
}
inline int f_SetBodyActive(lua_State* L) {
    int b = bodyIdx(L, 1);
    if (b >= 0 && boolean(L, 2, true)) H().w.wakeBody(H().w.ud, b);
    return 0;
}
inline int f_IsBodyActive(lua_State* L) {
    LA.pushboolean(L, bodyIdx(L, 1) >= 0);
    return 1;
}
inline void boundsOf(Host& h, int b, V3* lo, V3* hi) {
    int sh[256];
    int n = h.w.bodyShapes(h.w.ud, b, sh, 256);
    *lo = v3(INFINITY, INFINITY, INFINITY);
    *hi = v3(-INFINITY, -INFINITY, -INFINITY);
    for (int i = 0; i < n; ++i) {
        V3 a, c;
        h.w.shapeBounds(h.w.ud, sh[i], &a, &c);
        lo->x = fmin(lo->x, a.x); lo->y = fmin(lo->y, a.y); lo->z = fmin(lo->z, a.z);
        hi->x = fmax(hi->x, c.x); hi->y = fmax(hi->y, c.y); hi->z = fmax(hi->z, c.z);
    }
    if (!n) { Xf t = h.w.bodyTransform(h.w.ud, b); *lo = *hi = t.p; }
}
inline int f_GetBodyBounds(lua_State* L) {
    int b = bodyIdx(L, 1);
    V3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    if (b >= 0) boundsOf(H(), b, &lo, &hi);
    pushVec(L, lo);
    pushVec(L, hi);
    return 2;
}
inline int f_GetBodyShapes(lua_State* L) {
    int b = bodyIdx(L, 1);
    int sh[256], out[256], n = 0;
    int k = b >= 0 ? H().w.bodyShapes(H().w.ud, b, sh, 256) : 0;
    for (int i = 0; i < k; ++i) out[n++] = handleOf(H(), kShape, sh[i]);
    pushList(L, out, n);
    return 1;
}
inline int f_GetBodyVehicle(lua_State* L) {
    LA.pushnumber(L, 0);
    return 1;
}
// Joints: hinges between the shapes of one mod's prefab; GetJointedBodies lists the bodies its
// joints connect to b.
inline int f_GetJointedBodies(lua_State* L) {
    Host& h = H();
    int b = integer(L, 1), out[64], n = 0;
    for (int i = 0; i < h.nents && n < 64; ++i) {
        Ent& j = h.ents[i];
        if (!j.alive || j.type != kJoint) continue;
        Ent* sa = ent(h, j.a, kShape);
        Ent* sb = ent(h, j.b, kShape);
        if (!sa || !sb) continue;
        int ba = handleOf(h, kBody, h.w.shapeBody(h.w.ud, sa->idx)), bb = handleOf(h, kBody, h.w.shapeBody(h.w.ud, sb->idx));
        if (ba == b && bb != b) out[n++] = bb;
        else if (bb == b && ba != b) out[n++] = ba;
    }
    pushList(L, out, n);
    return 1;
}
inline int f_GetJointShapes(lua_State* L) {
    Ent* j = ent(H(), integer(L, 1), kJoint);
    int out[2], n = 0;
    if (j && ent(H(), j->a)) out[n++] = j->a;
    if (j && ent(H(), j->b)) out[n++] = j->b;
    pushList(L, out, n);
    return 1;
}
inline int f_GetJointType(lua_State* L) {
    Ent* j = ent(H(), integer(L, 1), kJoint);
    static const char* const names[] = {"", "ball", "hinge", "prismatic", "rope"};
    LA.pushstring(L, j && j->jtype >= 1 && j->jtype <= 4 ? names[j->jtype] : "");
    return 1;
}
inline int f_noop(lua_State*) { return 0; }
inline int f_SetJointMotor(lua_State* L) {
    Ent* j = ent(H(), integer(L, 1), kJoint);
    if (j && H().w.jointMotor) H().w.jointMotor(H().w.ud, j->idx, num(L, 2), num(L, 3, 1e9));
    return 0;
}

// Shapes
inline int f_GetShapeBody(lua_State* L) {
    int s = shapeIdx(L, 1);
    LA.pushnumber(L, s >= 0 ? handleOf(H(), kBody, H().w.shapeBody(H().w.ud, s)) : 0);
    return 1;
}
inline int f_GetShapeLocalTransform(lua_State* L) {
    int s = shapeIdx(L, 1);
    pushXf(L, s >= 0 ? H().w.shapeLocal(H().w.ud, s) : kIdentity);
    return 1;
}
inline int f_SetShapeLocalTransform(lua_State* L) {
    int s = shapeIdx(L, 1);
    if (s >= 0) H().w.setShapeLocal(H().w.ud, s, xform(L, 2));
    return 0;
}
inline int f_GetShapeWorldTransform(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1), kShape);
    pushXf(L, e ? entTransform(H(), *e) : kIdentity);
    return 1;
}
inline int f_GetShapeBounds(lua_State* L) {
    int s = shapeIdx(L, 1);
    V3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    if (s >= 0) H().w.shapeBounds(H().w.ud, s, &lo, &hi);
    pushVec(L, lo);
    pushVec(L, hi);
    return 2;
}
inline int f_GetShapeVoxelCount(lua_State* L) {
    int s = shapeIdx(L, 1);
    LA.pushnumber(L, s >= 0 ? (double)H().w.shapeVoxels(H().w.ud, s) : 0);
    return 1;
}
inline int f_IsShapeBroken(lua_State* L) {
    int s = shapeIdx(L, 1);
    LA.pushboolean(L, s < 0 || H().w.shapeVoxels(H().w.ud, s) == 0);
    return 1;
}
inline int f_GetShapeLights(lua_State* L) {
    Host& h = H();
    int s = integer(L, 1), out[64], n = 0;
    for (int i = 0; i < h.nents && n < 64; ++i)
        if (h.ents[i].alive && h.ents[i].type == kLight && h.ents[i].parent == s) out[n++] = i + 1;
    pushList(L, out, n);
    return 1;
}

// Lights and locations
inline int f_GetLightTransform(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1), kLight);
    pushXf(L, e ? entTransform(H(), *e) : kIdentity);
    return 1;
}
inline int f_GetLocationTransform(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1), kLocation);
    pushXf(L, e ? entTransform(H(), *e) : kIdentity);
    return 1;
}
inline int f_GetLightShape(lua_State* L) {
    Ent* e = ent(H(), integer(L, 1), kLight);
    LA.pushnumber(L, e && ent(H(), e->parent, kShape) ? e->parent : 0);
    return 1;
}

// Queries (the filter set before a query applies to that one query only)
inline int f_QueryRejectBody(lua_State* L) {
    Script& s = cur();
    int b = bodyIdx(L, 1);
    if (b >= 0 && s.filter.nreject < 16) s.filter.reject[s.filter.nreject++] = b;
    return 0;
}
inline int f_QueryRejectShape(lua_State* L) {
    Script& s = cur();
    int sh = shapeIdx(L, 1);
    if (sh >= 0 && s.filter.nrejectShape < 16) s.filter.rejectShape[s.filter.nrejectShape++] = sh;
    return 0;
}
inline int f_QueryRequire(lua_State* L) {
    Script& s = cur();
    const char* r = str(L, 1);
    if (strstr(r, "physical")) s.filter.physicalOnly = true;
    if (strstr(r, "dynamic")) s.filter.dynamicOnly = true;
    if (strstr(r, "static")) s.filter.staticOnly = true;
    return 0;
}
inline int f_QueryRaycast(lua_State* L) {
    Script& s = cur();
    V3 d = vec(L, 2);
    double l = length(d);
    if (l > 1e-9) d = scale(d, 1 / l);
    Hit r = H().w.raycast(H().w.ud, vec(L, 1), d, num(L, 3, 100), num(L, 4, 0), s.filter);
    resetFilter(s);
    LA.pushboolean(L, r.hit);
    LA.pushnumber(L, r.hit ? r.dist : 0);
    pushVec(L, r.hit ? r.normal : v3(0, 0, 0));
    LA.pushnumber(L, r.hit ? handleOf(H(), kShape, r.shape) : 0);
    return 4;
}
inline int f_QueryClosestPoint(lua_State* L) {
    Script& s = cur();
    Hit r = H().w.closestPoint(H().w.ud, vec(L, 1), num(L, 2, 1), s.filter);
    resetFilter(s);
    LA.pushboolean(L, r.hit);
    pushVec(L, r.hit ? r.point : v3(0, 0, 0));
    pushVec(L, r.hit ? r.normal : v3(0, 0, 0));
    LA.pushnumber(L, r.hit ? handleOf(H(), kShape, r.shape) : 0);
    return 4;
}
inline int f_QueryAabbShapes(lua_State* L) {
    Script& s = cur();
    int idx[512];
    int n = H().w.aabbShapes(H().w.ud, vec(L, 1), vec(L, 2), s.filter, idx, 512);
    resetFilter(s);
    for (int i = 0; i < n; ++i) idx[i] = handleOf(H(), kShape, idx[i]);
    pushList(L, idx, n);
    return 1;
}
inline int f_QueryAabbBodies(lua_State* L) {
    Script& s = cur();
    int idx[512], out[512], n = 0;
    int k = H().w.aabbShapes(H().w.ud, vec(L, 1), vec(L, 2), s.filter, idx, 512);
    resetFilter(s);
    for (int i = 0; i < k; ++i) {
        int b = handleOf(H(), kBody, H().w.shapeBody(H().w.ud, idx[i]));
        bool seen = false;
        for (int j = 0; j < n && !seen; ++j) seen = out[j] == b;
        if (!seen && b) out[n++] = b;
    }
    pushList(L, out, n);
    return 1;
}

// Player and camera
inline int f_GetPlayerTransform(lua_State* L) {
    pushXf(L, H().w.playerTransform(H().w.ud));
    return 1;
}
inline int f_SetPlayerTransform(lua_State* L) {
    H().w.setPlayerTransform(H().w.ud, xform(L, 1));
    H().playerFrozen = true;
    return 0;
}
inline int f_SetPlayerVelocity(lua_State* L) {
    H().w.setPlayerVelocity(H().w.ud, vec(L, 1));
    return 0;
}
inline int f_GetPlayerVelocity(lua_State* L) {
    pushVec(L, H().w.playerVelocity(H().w.ud));
    return 1;
}
inline int f_GetPlayerCameraTransform(lua_State* L) {
    pushXf(L, H().w.playerCamera(H().w.ud));
    return 1;
}
inline int f_GetCameraTransform(lua_State* L) {
    Host& h = H();
    pushXf(L, h.camSet && h.camFrame == h.frame ? h.cam : h.w.playerCamera(h.w.ud));
    return 1;
}
inline int f_GetPlayerHealth(lua_State* L) {
    LA.pushnumber(L, H().w.playerHealth(H().w.ud));
    return 1;
}
inline int f_GetPlayerVehicle(lua_State* L) {
    LA.pushnumber(L, H().w.playerVehicle(H().w.ud));
    return 1;
}
inline int f_SetPlayerParam(lua_State* L) {
    Host& h = H();
    const char* k = str(L, 1);
    bool v = boolean(L, 2);
    if (!strcmp(k, "disableinteract")) h.noInteract = v;
    else if (!strcmp(k, "disableflashlight") || !strcmp(k, "flashlightAllowed")) h.noFlashlight = !strcmp(k, "flashlightAllowed") ? !v : v;
    else if (!strcmp(k, "disablesprint")) h.noSprint = v;
    else if (!strcmp(k, "disablejump")) h.noJump = v;
    else if (!strcmp(k, "disablecrouch")) h.noCrouch = v;
    return 0;
}
inline int f_SetCameraTransform(lua_State* L) {
    Host& h = H();
    h.cam = xform(L, 1);
    h.camFov = num(L, 2, h.camFov > 0 ? h.camFov : 90);
    h.camSet = true;
    h.camAttached = false;
    h.camFrame = h.frame;
    return 0;
}
inline int f_SetCameraFov(lua_State* L) {
    H().camFov = num(L, 1, 90);
    return 0;
}
inline int f_SetCameraOffsetTransform(lua_State* L) {
    H().camOffset = xform(L, 1);
    return 0;
}
inline int f_AttachCameraTo(lua_State* L) {
    Host& h = H();
    int b = bodyIdx(L, 1);
    if (b < 0) return 0;
    h.camAttached = true;
    h.camBody = b;
    h.camSet = true;
    h.camFrame = h.frame;
    h.cam = h.w.bodyTransform(h.w.ud, b);
    return 0;
}

// Input
inline int f_InputPressed(lua_State* L) {
    Host& h = H();
    int k = keyIndex(str(L, 1));
    LA.pushboolean(L, !h.cleared && k >= 0 && h.down[k] && !h.prev[k]);
    return 1;
}
inline int f_InputReleased(lua_State* L) {
    Host& h = H();
    int k = keyIndex(str(L, 1));
    LA.pushboolean(L, !h.cleared && k >= 0 && !h.down[k] && h.prev[k]);
    return 1;
}
inline int f_InputDown(lua_State* L) {
    Host& h = H();
    int k = keyIndex(str(L, 1));
    LA.pushboolean(L, !h.cleared && k >= 0 && h.down[k]);
    return 1;
}
inline int f_InputValue(lua_State* L) {
    Host& h = H();
    const char* k = str(L, 1);
    double v = 0;
    if (!strcmp(k, "mousedx") || !strcmp(k, "mousedy")) h.mouseRead = true;
    if (!h.cleared) {
        if (!strcmp(k, "mousedx")) v = h.mousedx;
        else if (!strcmp(k, "mousedy")) v = h.mousedy;
        else if (!strcmp(k, "camerax")) v = h.cameraDx;
        else if (!strcmp(k, "cameray")) v = h.cameraDy;
        else {
            int i = keyIndex(k);
            v = i >= 0 && h.down[i] ? 1 : 0;
        }
    }
    LA.pushnumber(L, v);
    return 1;
}
// InputClear: the game itself takes no input this frame (the shim reads Host::disableInput);
// the scripts still read it (PC Teardown clears only what the game would have used).
inline int f_InputClear(lua_State*) {
    H().disableInput = true;
    return 0;
}

// Effects
inline int f_MakeHole(lua_State* L) {
    int64_t n = H().w.makeHole(H().w.ud, vec(L, 1), num(L, 2), num(L, 3), num(L, 4), boolean(L, 5));
    LA.pushnumber(L, (double)n);
    return 1;
}
inline int f_Explosion(lua_State* L) {
    H().w.explosion(H().w.ud, vec(L, 1), num(L, 2, 1));
    return 0;
}
inline int f_SpawnFire(lua_State* L) {
    H().w.spawnFire(H().w.ud, vec(L, 1));
    return 0;
}
// Teardown's default state: "a plain, white particle of radius 0.5. Collision is enabled and it
// alpha animates from 1 to 0" (API docs, ParticleReset).
inline int f_ParticleReset(lua_State*) {
    Particle& p = cur().particle;
    memset(&p, 0, sizeof p);
    p.type = 1;
    p.radius[0] = p.radius[1] = 0.5;
    p.alpha[0] = 1;
    p.alpha[1] = 0;
    for (int i = 0; i < 6; ++i) p.color[i] = 1;
    p.collide[0] = p.collide[1] = 1;
    return 0;
}
// a start value and an optional end value (else the start: constant)
inline void startEnd(lua_State* L, double* v, double dflt) {
    v[0] = num(L, 1, dflt);
    v[1] = LA.type(L, 2) == kTNumber ? num(L, 2) : v[0];
}
inline int f_ParticleType(lua_State* L) { cur().particle.type = !strcmp(str(L, 1), "smoke") ? 0 : 1; return 0; }
inline int f_ParticleTile(lua_State* L) { cur().particle.tile = integer(L, 1); return 0; }
inline int f_ParticleColor(lua_State* L) {
    Particle& p = cur().particle;
    for (int i = 0; i < 3; ++i) p.color[i] = num(L, i + 1, 1);
    for (int i = 0; i < 3; ++i) p.color[3 + i] = LA.type(L, 4 + i) == kTNumber ? num(L, 4 + i) : p.color[i];
    return 0;
}
inline int f_ParticleRadius(lua_State* L) { startEnd(L, cur().particle.radius, 0.5); return 0; }
inline int f_ParticleAlpha(lua_State* L) { startEnd(L, cur().particle.alpha, 1); return 0; }
inline int f_ParticleGravity(lua_State* L) { startEnd(L, cur().particle.gravity, 0); return 0; }
inline int f_ParticleDrag(lua_State* L) { startEnd(L, cur().particle.drag, 0); return 0; }
inline int f_ParticleEmissive(lua_State* L) { startEnd(L, cur().particle.emissive, 0); return 0; }
inline int f_ParticleRotation(lua_State* L) { startEnd(L, cur().particle.rotation, 0); return 0; }
inline int f_ParticleStretch(lua_State* L) { cur().particle.stretch = num(L, 1); return 0; }
inline int f_ParticleSticky(lua_State* L) { cur().particle.sticky = num(L, 1); return 0; }
inline int f_ParticleCollide(lua_State* L) { startEnd(L, cur().particle.collide, 1); return 0; }
inline int f_SpawnParticle(lua_State* L) {
    H().w.spawnParticle(H().w.ud, cur().particle, vec(L, 1), vec(L, 2), num(L, 3, 1));
    return 0;
}
inline int f_DrawLine(lua_State* L) {
    H().w.drawLine(H().w.ud, vec(L, 1), vec(L, 2), num(L, 3, 1), num(L, 4, 1), num(L, 5, 1), num(L, 6, 1), true);
    return 0;
}
inline int f_DebugLine(lua_State* L) {
    H().w.drawLine(H().w.ud, vec(L, 1), vec(L, 2), num(L, 3, 1), num(L, 4, 1), num(L, 5, 1), num(L, 6, 1), false);
    return 0;
}
inline int f_LoadSound(lua_State* L) {
    LA.pushnumber(L, H().w.loadSound(H().w.ud, str(L, 1), false));
    return 1;
}
inline int f_LoadLoop(lua_State* L) {
    LA.pushnumber(L, H().w.loadSound(H().w.ud, str(L, 1), true));
    return 1;
}
inline int f_PlaySound(lua_State* L) {
    Host& h = H();
    V3 p = LA.type(L, 2) == kTTable ? vec(L, 2) : h.w.playerCamera(h.w.ud).p;
    h.w.playSound(h.w.ud, integer(L, 1), p, num(L, 3, 1), num(L, 4, 1));
    return 0;
}
inline int f_PlayLoop(lua_State* L) {
    Host& h = H();
    V3 p = LA.type(L, 2) == kTTable ? vec(L, 2) : h.w.playerCamera(h.w.ud).p;
    h.w.playLoop(h.w.ud, integer(L, 1), p, num(L, 3, 1), num(L, 4, 1));
    return 0;
}

// Registry (the game's own keys are read only; what scripts write stays in this host)
inline int f_GetBool(lua_State* L) {
    LA.pushboolean(L, regBool(H(), str(L, 1)));
    return 1;
}
inline int f_GetInt(lua_State* L) {
    char b[128];
    regGet(H(), str(L, 1), b, sizeof b);
    LA.pushnumber(L, (double)(int)atof(b));
    return 1;
}
inline int f_GetFloat(lua_State* L) {
    char b[128];
    regGet(H(), str(L, 1), b, sizeof b);
    LA.pushnumber(L, atof(b));
    return 1;
}
inline int f_GetString(lua_State* L) {
    char b[128];
    regGet(H(), str(L, 1), b, sizeof b);
    LA.pushstring(L, b);
    return 1;
}
inline int f_SetBool(lua_State* L) {
    regSet(H(), str(L, 1), boolean(L, 2) ? "1" : "0");
    return 0;
}
inline int f_SetInt(lua_State* L) {
    char b[32];
    snprintf(b, sizeof b, "%d", integer(L, 2));
    regSet(H(), str(L, 1), b);
    return 0;
}
inline int f_SetFloat(lua_State* L) {
    char b[48];
    snprintf(b, sizeof b, "%.9g", num(L, 2));
    regSet(H(), str(L, 1), b);
    return 0;
}
inline int f_SetString(lua_State* L) {
    regSet(H(), str(L, 1), str(L, 2));
    return 0;
}
inline int f_HasKey(lua_State* L) {
    char b[128];
    LA.pushboolean(L, regGet(H(), str(L, 1), b, sizeof b));
    return 1;
}
inline int f_ClearKey(lua_State* L) {
    Reg* r = regFind(H(), str(L, 1), false);
    if (r) { Host& h = H(); *r = h.reg[--h.nreg]; }
    return 0;
}
inline int f_ListKeys(lua_State* L) {
    Host& h = H();
    const char* parent = str(L, 1);
    size_t pl = strlen(parent);
    char names[64][96];
    int n = 0;
    for (int i = 0; i < h.nreg && n < 64; ++i) {
        const char* k = h.reg[i].key;
        if (strncmp(k, parent, pl) || k[pl] != '.') continue;
        const char* rest = k + pl + 1;
        const char* dot = strchr(rest, '.');
        size_t l = dot ? (size_t)(dot - rest) : strlen(rest);
        if (!l || l >= 96) continue;
        bool seen = false;
        for (int j = 0; j < n && !seen; ++j) seen = strlen(names[j]) == l && !strncmp(names[j], rest, l);
        if (seen) continue;
        memcpy(names[n], rest, l);
        names[n++][l] = 0;
    }
    LA.createtable(L, n, 0);
    for (int i = 0; i < n; ++i) { LA.pushstring(L, names[i]); LA.rawseti(L, -2, i + 1); }
    return 1;
}

// Time and misc
inline int f_GetTime(lua_State* L) { LA.pushnumber(L, H().time); return 1; }
inline int f_GetTimeStep(lua_State* L) { LA.pushnumber(L, 1.0 / 60.0); return 1; }
inline int f_DebugPrint(lua_State* L) {
    logf(H(), "%s: %s", cur().file, str(L, 1, LA.type(L, 1) == kTBoolean ? (LA.toboolean(L, 1) ? "true" : "false") : "nil"));
    return 0;
}
inline int f_print(lua_State* L) {
    char b[400] = "";
    size_t w = 0;
    for (int i = 1; i <= LA.gettop(L) && w < sizeof b - 2; ++i) w += (size_t)snprintf(b + w, sizeof b - w, "%s%s", i > 1 ? "\t" : "", str(L, i, "?"));
    logf(H(), "%s: %s", cur().file, b);
    return 0;
}
inline int f_Spawn(lua_State* L);

struct Fn { const char* name; lua_CFunction f; };
const Fn kApi[] = {
    {"FindBody", f_FindBody}, {"FindBodies", f_FindBodies}, {"FindShape", f_FindShape}, {"FindShapes", f_FindShapes},
    {"FindLight", f_FindLight}, {"FindLights", f_FindLights}, {"FindJoint", f_FindJoint}, {"FindJoints", f_FindJoints},
    {"FindLocation", f_FindLocation}, {"FindLocations", f_FindLocations}, {"FindVehicle", f_FindVehicle}, {"FindVehicles", f_FindVehicles},
    {"HasTag", f_HasTag}, {"GetTagValue", f_GetTagValue}, {"SetTag", f_SetTag}, {"RemoveTag", f_RemoveTag}, {"ListTags", f_ListTags},
    {"GetEntityType", f_GetEntityType}, {"IsHandleValid", f_IsHandleValid}, {"Delete", f_Delete},
    {"GetBodyTransform", f_GetBodyTransform}, {"SetBodyTransform", f_SetBodyTransform}, {"GetBodyVelocity", f_GetBodyVelocity},
    {"SetBodyVelocity", f_SetBodyVelocity}, {"GetBodyAngularVelocity", f_GetBodyAngularVelocity}, {"SetBodyAngularVelocity", f_SetBodyAngularVelocity},
    {"ApplyBodyImpulse", f_ApplyBodyImpulse}, {"GetBodyMass", f_GetBodyMass}, {"GetBodyCenterOfMass", f_GetBodyCenterOfMass},
    {"IsBodyDynamic", f_IsBodyDynamic}, {"SetBodyActive", f_SetBodyActive}, {"IsBodyActive", f_IsBodyActive}, {"GetBodyBounds", f_GetBodyBounds},
    {"GetBodyShapes", f_GetBodyShapes}, {"GetBodyVehicle", f_GetBodyVehicle}, {"GetJointedBodies", f_GetJointedBodies},
    {"GetJointShapes", f_GetJointShapes}, {"GetJointType", f_GetJointType}, {"SetJointMotor", f_SetJointMotor}, {"SetJointMotorTarget", f_noop},
    {"GetShapeBody", f_GetShapeBody}, {"GetShapeLocalTransform", f_GetShapeLocalTransform}, {"SetShapeLocalTransform", f_SetShapeLocalTransform},
    {"GetShapeWorldTransform", f_GetShapeWorldTransform}, {"GetShapeBounds", f_GetShapeBounds}, {"GetShapeVoxelCount", f_GetShapeVoxelCount},
    {"IsShapeBroken", f_IsShapeBroken}, {"GetShapeLights", f_GetShapeLights},
    {"GetLightTransform", f_GetLightTransform}, {"GetLightShape", f_GetLightShape}, {"GetLocationTransform", f_GetLocationTransform},
    {"SetLightEnabled", f_noop}, {"SetLightColor", f_noop}, {"SetLightIntensity", f_noop},
    {"QueryRejectBody", f_QueryRejectBody}, {"QueryRejectShape", f_QueryRejectShape}, {"QueryRequire", f_QueryRequire},
    {"QueryRejectVehicle", f_noop}, {"QueryRaycast", f_QueryRaycast}, {"QueryClosestPoint", f_QueryClosestPoint},
    {"QueryAabbShapes", f_QueryAabbShapes}, {"QueryAabbBodies", f_QueryAabbBodies},
    {"GetPlayerTransform", f_GetPlayerTransform}, {"SetPlayerTransform", f_SetPlayerTransform}, {"SetPlayerVelocity", f_SetPlayerVelocity},
    {"GetPlayerVelocity", f_GetPlayerVelocity}, {"GetPlayerCameraTransform", f_GetPlayerCameraTransform}, {"GetCameraTransform", f_GetCameraTransform},
    {"GetPlayerHealth", f_GetPlayerHealth}, {"GetPlayerVehicle", f_GetPlayerVehicle}, {"SetPlayerParam", f_SetPlayerParam},
    {"SetCameraTransform", f_SetCameraTransform}, {"SetCameraFov", f_SetCameraFov}, {"SetCameraOffsetTransform", f_SetCameraOffsetTransform},
    {"AttachCameraTo", f_AttachCameraTo},
    {"InputPressed", f_InputPressed}, {"InputReleased", f_InputReleased}, {"InputDown", f_InputDown}, {"InputValue", f_InputValue},
    {"InputClear", f_InputClear},
    {"MakeHole", f_MakeHole}, {"Explosion", f_Explosion}, {"SpawnFire", f_SpawnFire},
    {"ParticleReset", f_ParticleReset}, {"ParticleType", f_ParticleType}, {"ParticleTile", f_ParticleTile}, {"ParticleColor", f_ParticleColor},
    {"ParticleRadius", f_ParticleRadius}, {"ParticleAlpha", f_ParticleAlpha}, {"ParticleGravity", f_ParticleGravity}, {"ParticleDrag", f_ParticleDrag},
    {"ParticleEmissive", f_ParticleEmissive}, {"ParticleRotation", f_ParticleRotation}, {"ParticleStretch", f_ParticleStretch},
    {"ParticleSticky", f_ParticleSticky}, {"ParticleCollide", f_ParticleCollide}, {"ParticleFlags", f_noop}, {"SpawnParticle", f_SpawnParticle},
    {"DrawLine", f_DrawLine}, {"DebugLine", f_DebugLine}, {"DebugCross", f_noop}, {"DebugWatch", f_noop},
    {"LoadSound", f_LoadSound}, {"LoadLoop", f_LoadLoop}, {"PlaySound", f_PlaySound}, {"PlayLoop", f_PlayLoop},
    {"GetBool", f_GetBool}, {"GetInt", f_GetInt}, {"GetFloat", f_GetFloat}, {"GetString", f_GetString},
    {"SetBool", f_SetBool}, {"SetInt", f_SetInt}, {"SetFloat", f_SetFloat}, {"SetString", f_SetString},
    {"HasKey", f_HasKey}, {"ClearKey", f_ClearKey}, {"ListKeys", f_ListKeys},
    {"GetTime", f_GetTime}, {"GetTimeStep", f_GetTimeStep}, {"DebugPrint", f_DebugPrint}, {"print", f_print},
    {"Spawn", f_Spawn},
};

// ---- deletion and spawning -----------------------------------------------------------------------
inline void deleteEnt(Host& h, int handle) {
    Ent* e = ent(h, handle);
    if (!e) return;
    if (e->type == kBody) {
        int b = e->idx;
        // its shapes, their lights and joints go with it
        for (int i = 0; i < h.nents; ++i) {
            Ent& o = h.ents[i];
            if (!o.alive) continue;
            if (o.type == kShape && h.w.shapeValid(h.w.ud, o.idx) && h.w.shapeBody(h.w.ud, o.idx) == b) o.alive = false;
        }
        e->alive = false;
        h.w.deleteBody(h.w.ud, b);
    } else if (e->type == kShape) {
        e->alive = false;
        h.w.deleteShape(h.w.ud, e->idx);
    } else {
        e->alive = false;
        if (e->type == kJoint && h.w.deleteJoint) h.w.deleteJoint(h.w.ud, e->idx);
    }
    for (int i = 0; i < h.nents; ++i) {
        Ent& o = h.ents[i];
        if (!o.alive) continue;
        if ((o.type == kLight || o.type == kLocation) && o.parent && !ent(h, o.parent)) o.alive = false;
        if (o.type == kJoint && (!ent(h, o.a) || (o.b && !ent(h, o.b)))) {
            o.alive = false;
            if (h.w.deleteJoint) h.w.deleteJoint(h.w.ud, o.idx);
        }
    }
}
inline int f_Spawn(lua_State* L) {
    Host& h = H();
    int out[512];
    const char* path = str(L, 1);
    int n = 0;
    if (h.w.spawn && path[0] && path[0] != '<') n = h.w.spawn(h.w.ud, h.cur, path, xform(L, 2), out, 512);
    else if (path[0] == '<') logf(h, "%s: Spawn of inline XML is not supported yet", cur().file);
    pushList(L, out, n);
    return 1;
}

// ---- the sandbox -------------------------------------------------------------------------------------
inline void* alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    Script* s = (Script*)ud;
    if (nsize == 0) {
        free(ptr);
        s->mem -= osize;
        return nullptr;
    }
    if (nsize > osize && s->mem + (nsize - osize) > s->memCap) return nullptr;
    void* p = realloc(ptr, nsize);
    if (p) s->mem = s->mem - osize + nsize;
    return p;
}
inline void hook(lua_State* L, lua_Debug*) {
    Host& h = H();
    if (!h.cur) return;
    Script& s = cur();
    if (++s.steps > kBudget) {
        LA.pushstring(L, "script ran too long (instruction budget)");
        LA.error(L);
    }
}

// #include "file" (Teardown's textual include, relative to the including file) and
// #version lines; included files at most 8 deep. Returns malloc'd text.
inline char* preprocess(Host& h, int script, const char* path, int depth) {
    if (depth > 8) return nullptr;
    size_t n = 0;
    char* src = h.w.readModFile(h.w.ud, script, path, &n);
    if (!src) return nullptr;
    size_t cap = n + 1024, w = 0;
    char* out = (char*)malloc(cap);
    if (!out) { free(src); return nullptr; }
    char dir[200] = "";
    const char* slash = strrchr(path, '/');
    if (slash && (size_t)(slash - path) < sizeof dir - 1) { memcpy(dir, path, (size_t)(slash - path) + 1); dir[slash - path + 1] = 0; }
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && src[j] != '\n') ++j;
        const char* line = src + i;
        size_t ll = j - i;
        size_t k = 0;
        while (k < ll && (line[k] == ' ' || line[k] == '\t')) ++k;
        const char* ins = nullptr;
        char* inc = nullptr;
        size_t insN = 0;
        if (ll - k > 8 && !strncmp(line + k, "#include", 8)) {
            const char* q1 = (const char*)memchr(line + k, '"', ll - k);
            const char* q2 = q1 ? (const char*)memchr(q1 + 1, '"', (size_t)(line + ll - q1 - 1)) : nullptr;
            if (q1 && q2 && q2 - q1 - 1 < 160) {
                char name[200], full[400];
                memcpy(name, q1 + 1, (size_t)(q2 - q1 - 1));
                name[q2 - q1 - 1] = 0;
                if (!strncmp(name, "MOD/", 4) || !strncmp(name, "script/", 7)) snprintf(full, sizeof full, "%s", name);
                else snprintf(full, sizeof full, "%s%s", dir, name);
                inc = preprocess(h, script, full, depth + 1);
                if (!inc) logf(h, "%s: #include \"%s\" not found", path, name);
                ins = inc ? inc : "";
                insN = inc ? strlen(inc) : 0;
            }
        } else if (ll - k >= 8 && !strncmp(line + k, "#version", 8)) {
            ins = "";
        }
        if (!ins) { ins = line; insN = ll; }
        if (w + insN + 2 > cap) {
            cap = (w + insN + 2) * 2;
            char* o2 = (char*)realloc(out, cap);
            if (!o2) { free(inc); free(out); free(src); return nullptr; }
            out = o2;
        }
        memcpy(out + w, ins, insN);
        w += insN;
        out[w++] = '\n';
        free(inc);
        i = j + 1;
    }
    out[w] = 0;
    free(src);
    return out;
}

// A call to a Teardown function this host does not implement reaches Lua as "attempt to call
// global 'Name' (a nil value)"; the on-screen error names it plainly instead (location kept).
inline void describeError(const char* m, char* out, size_t n) {
    if (!m) m = "error";
    const char* k = strstr(m, "attempt to call global '");
    const char* name = k ? k + 24 : nullptr;
    const char* end = name ? strchr(name, '\'') : nullptr;
    if (end && name[0] >= 'A' && name[0] <= 'Z' && end - name < 64)
        snprintf(out, n, "%.*s%.*s() is not in this game's mod API yet", (int)(k - m), m, (int)(end - name), name);
    else
        snprintf(out, n, "%s", m);
}

// Calls global `fn` of script s with an optional number argument; errors are logged, and a
// script that keeps failing (or runs over its budget three times) is stopped.
inline bool callback(Host& h, int si, const char* fn, double arg, bool hasArg) {
    Script& s = h.scripts[si - 1];
    if (!s.alive || !s.L) return false;
    lua_State* L = s.L;
    LA.getfield(L, kGlobals, fn);
    if (LA.type(L, -1) != kTFunction) { LA.settop(L, -2); return false; }
    if (hasArg) LA.pushnumber(L, arg);
    int was = h.cur;
    h.cur = si;
    s.steps = 0;
    int r = LA.pcall(L, hasArg ? 1 : 0, 0, 0);
    h.cur = was;
    if (r != 0) {
        describeError(LA.tolstring(L, -1, nullptr), s.err, sizeof s.err);
        snprintf(h.lastError, sizeof h.lastError, "%s: %s", s.file, s.err);
        logf(h, "script error in %s %s(): %s", s.file, fn, s.err);
        LA.settop(L, -2);
        if (++s.overruns >= 3) {
            logf(h, "script %s stopped after repeated errors", s.file);
            s.alive = false;
        }
        return false;
    }
    return true;
}

// Starts a script instance: file (MOD/...) of mod, inside parent's hierarchy. Returns its
// 1-based index (entities made for it carry it), 0 if it cannot start.
inline int scriptCreate(Host& h, const char* mod, const char* file, int parent) {
    if (h.nscripts >= kMaxScripts || !h.api.ok()) return 0;
    int si = h.nscripts + 1;
    Script& s = h.scripts[h.nscripts];
    memset(&s, 0, sizeof s);
    s.parent = parent;
    snprintf(s.mod, sizeof s.mod, "%s", mod);
    snprintf(s.file, sizeof s.file, "%s", file ? file : "");
    s.memCap = kScriptMemCap;
    h.nscripts++;
    if (!file || !file[0]) return si;  // a <script> without a file only groups entities
    s.L = h.api.newstate(alloc, &s);
    if (!s.L) { logf(h, "%s: no memory for a script", file); return si; }
    lua_State* L = s.L;
    lua_CFunction libs[] = {h.api.openbase, h.api.openstring, h.api.opentable, h.api.openmath};
    for (lua_CFunction lib : libs) {
        h.api.pushcclosure(L, lib, 0);
        h.api.call(L, 0, 0);
    }
    h.api.settop(L, 0);
    // nothing that loads code or reaches outside: no files, bytecode, environments or GC control
    static const char* const removed[] = {"dofile", "loadfile", "load", "loadstring", "getfenv", "setfenv", "collectgarbage",
                                          "require", "module", "newproxy", "gcinfo", "rawequal_unsafe"};
    for (const char* r : removed) { h.api.pushnil(L); h.api.setfield(L, kGlobals, r); }
    h.api.getfield(L, kGlobals, "string");
    h.api.pushnil(L);
    h.api.setfield(L, -2, "dump");
    h.api.settop(L, 0);
    h.api.pushnil(L); h.api.setfield(L, kGlobals, "package");
    h.api.pushnil(L); h.api.setfield(L, kGlobals, "debug");
    h.api.pushnil(L); h.api.setfield(L, kGlobals, "io");
    h.api.pushnil(L); h.api.setfield(L, kGlobals, "os");
    for (const Fn& f : kApi) { h.api.pushcclosure(L, f.f, 0); h.api.setfield(L, kGlobals, f.name); }
    for (int i = 0; i < h.nui; ++i) { h.api.pushcclosure(L, h.ui[i], 0); h.api.setfield(L, kGlobals, h.uiName[i]); }
    // math.atan2 exists in 5.1; the PC game's Lua is 5.1 too
    h.api.sethook(L, hook, kMaskCount, (int)kHookEvery);
    int was = h.cur;
    h.cur = si;
    bool ok = h.api.loadbuffer(L, kPrelude, strlen(kPrelude), "=prelude") == 0 && h.api.pcall(L, 0, 0, 0) == 0;
    if (!ok) { logf(h, "prelude: %s", h.api.tolstring(L, -1, nullptr)); h.api.settop(L, 0); }
    char* src = ok ? preprocess(h, si, file, 0) : nullptr;
    if (!src) {
        if (ok) logf(h, "%s: script file not found in the mod", file);
        ok = false;
    } else {
        char chunk[200];
        snprintf(chunk, sizeof chunk, "@%s", file);
        // bytecode is refused: Lua 5.1 bytecode can break memory safety
        if (src[0] == 27) { logf(h, "%s: precompiled Lua is not allowed", file); ok = false; }
        else if (h.api.loadbuffer(L, src, strlen(src), chunk) != 0 || (s.steps = 0, h.api.pcall(L, 0, 0, 0) != 0)) {
            describeError(h.api.tolstring(L, -1, nullptr), s.err, sizeof s.err);
            logf(h, "%s: %s", file, s.err);
            ok = false;
        }
        free(src);
    }
    h.cur = was;
    if (!ok) {
        h.api.close(L);
        s.L = nullptr;
        return si;
    }
    s.alive = true;
    h.api.settop(L, 0);
    return si;
}
inline void scriptStart(Host& h, int si) {
    Script& s = h.scripts[si - 1];
    if (!s.alive) return;
    // PC Teardown resets the particle state for every script
    int was = h.cur;
    h.cur = si;
    f_ParticleReset(s.L);
    resetFilter(s);
    h.cur = was;
    callback(h, si, "init", 0, false);
}

// ---- the frame ---------------------------------------------------------------------------------------
// Before tick: the game's input (key names as kKeys) and look deltas.
inline void frameInput(Host& h, const bool* keysDown, double mdx, double mdy) {
    memcpy(h.prev, h.down, sizeof h.down);
    memcpy(h.down, keysDown, sizeof h.down);
    h.mousedx = mdx;
    h.mousedy = mdy;
}
inline void tick(Host& h, double dt) {
    h.frame++;
    h.cleared = false;
    h.disableInput = false;
    h.playerFrozen = false;
    h.time += dt;
    // per-frame requests the PC game resets each frame; draw() makes them too (the KVN hides the
    // game's HUD there while flying), so what the last draw() asked for also counts for this frame
    bool drawHide = regBool(h, "hud.hide");
    regSet(h, "hud.hide", "0");
    regSet(h, "hud.aimdot", "0");
    for (int i = 1; i <= h.nscripts; ++i)
        if (h.scripts[i - 1].alive) callback(h, i, "tick", dt, true);
    h.hideHud = drawHide || regBool(h, "hud.hide");
}
// Fixed 60 Hz updates for the frame's dt (called right before the physics steps).
inline void update(Host& h, double dt) {
    h.updateAcc += dt;
    int n = 0;
    while (h.updateAcc >= 1.0 / 60.0 - 1e-6 && n < 4) {
        h.updateAcc -= 1.0 / 60.0;
        ++n;
        for (int i = 1; i <= h.nscripts; ++i)
            if (h.scripts[i - 1].alive) callback(h, i, "update", 1.0 / 60.0, true);
    }
    if (h.updateAcc > 1.0 / 30.0) h.updateAcc = 0;
}
inline void draw(Host& h) {
    for (int i = 1; i <= h.nscripts; ++i)
        if (h.scripts[i - 1].alive) callback(h, i, "draw", 0, false);
}
// True while a script drives the camera this frame (the player is piloting something).
inline bool cameraTaken(const Host& h) { return h.camSet && h.camFrame == h.frame; }
// The camera transform a script set this frame (attached: the body's transform with the offset).
inline Xf camera(Host& h) {
    if (h.camAttached && h.w.bodyValid(h.w.ud, h.camBody)) return compose(h.w.bodyTransform(h.w.ud, h.camBody), h.camOffset);
    return h.cam;
}
inline int liveScripts(const Host& h) {
    int n = 0;
    for (int i = 0; i < h.nscripts; ++i) n += h.scripts[i].alive;
    return n;
}
// Keys the running scripts read (InputPressed/Down literals in their source), for the touch
// buttons; filled by the shim from the script text.
inline void reset(Host& h) {
    for (int i = 0; i < h.nscripts; ++i)
        if (h.scripts[i].L) h.api.close(h.scripts[i].L);
    h.nscripts = 0;
    h.nents = 0;
    h.nreg = 0;
    h.time = 0;
    h.updateAcc = 0;
    h.camSet = false;
    memset(h.down, 0, sizeof h.down);
    memset(h.prev, 0, sizeof h.prev);
    h.noInteract = h.noFlashlight = h.noSprint = h.noJump = h.noCrouch = false;
    h.mouseRead = false;
    h.lastError[0] = 0;
}

#undef LA
}  // namespace sh
