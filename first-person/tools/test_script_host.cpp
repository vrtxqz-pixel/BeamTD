// Desktop check of the script host (native/script_host.h, spawn_instance.h) with a real spawn
// mod: its prefab is built (spawn_prefab.h) and placed in a small fake world (rigid bodies,
// gravity, a ground plane at y = 0, ray and box queries against shape boxes), then its own
// Lua runs unchanged on desktop Lua 5.1 through the same LuaApi the shim fills from the engine.
// With the KVN drone (argv[1]): look at it, E enters, F starts the motors, W climbs, damage
// sets it off (holes, the body deleted). Also the sandbox: no io/os/load, budget, bytecode.
// Run: build/test/test_script_host [kvn mod zip]
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#define SH_LUA_TYPES
#include "../native/spawn_instance.h"
#include "../native/mod_particles.h"

using namespace sh;

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); ++fails; } } while (0)

// ---- the fake world -------------------------------------------------------------------------------
struct FBody { Xf t; V3 v, w; double mass; bool dynamic, alive; };
struct FShape { int body; Xf local; int dims[3]; double scale; int64_t vox; bool alive, collide; };
struct Fake {
    FBody bodies[256];
    int nb = 0;
    FShape shapes[1024];
    int ns = 0;
    Xf player = {{0, 0, -1.6}, {0, 0, 0, 1}};
    Xf cam;
    int64_t holes = 0;
    int explosions = 0, particles = 0, lines = 0, topLines = 0, sounds = 0, loops = 0;
    Particle part[8];  // the first particles' states as spawned
    char zip[400];
    char log[64][200];
    int nlog = 0;
} F;

static Xf lookAt(V3 eye, V3 target) {
    V3 f = sub(target, eye);
    f = scale(f, 1 / length(f));
    V3 z = scale(f, -1);
    V3 x = cross(v3(0, 1, 0), z);
    x = scale(x, 1 / length(x));
    V3 y = cross(z, x);
    double m[9] = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z}, q[4];
    obey::quatFromMatrix(m, q);
    return Xf{eye, Q4{q[0], q[1], q[2], q[3]}};
}
static void shapeBox(int s, V3* lo, V3* hi) {
    const FShape& sh = F.shapes[s];
    Xf w = compose(F.bodies[sh.body].t, sh.local);
    *lo = v3(1e9, 1e9, 1e9);
    *hi = v3(-1e9, -1e9, -1e9);
    for (int c = 0; c < 8; ++c) {
        V3 l = v3((c & 1) ? sh.dims[0] * sh.scale : 0, (c & 2) ? sh.dims[1] * sh.scale : 0, (c & 4) ? sh.dims[2] * sh.scale : 0);
        V3 p = add(w.p, rotate(w.q, l));
        lo->x = fmin(lo->x, p.x); lo->y = fmin(lo->y, p.y); lo->z = fmin(lo->z, p.z);
        hi->x = fmax(hi->x, p.x); hi->y = fmax(hi->y, p.y); hi->z = fmax(hi->z, p.z);
    }
}
static bool rejected(const QueryFilter& f, int s) {
    for (int i = 0; i < f.nreject; ++i) if (f.reject[i] == F.shapes[s].body) return true;
    for (int i = 0; i < f.nrejectShape; ++i) if (f.rejectShape[i] == s) return true;
    return false;
}
static bool rayBox(V3 o, V3 d, V3 lo, V3 hi, double* t) {
    double t0 = 0, t1 = 1e9;
    double oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z}, l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
    for (int k = 0; k < 3; ++k) {
        if (fabs(dd[k]) < 1e-12) { if (oo[k] < l[k] || oo[k] > h[k]) return false; continue; }
        double a = (l[k] - oo[k]) / dd[k], b = (h[k] - oo[k]) / dd[k];
        if (a > b) { double x = a; a = b; b = x; }
        t0 = fmax(t0, a);
        t1 = fmin(t1, b);
        if (t0 > t1) return false;
    }
    *t = t0;
    return true;
}
static bool wBodyValid(void*, int b) { return b >= 0 && b < F.nb && F.bodies[b].alive; }
static Xf wBodyT(void*, int b) { return F.bodies[b].t; }
static void wSetBodyT(void*, int b, Xf t) { F.bodies[b].t = t; }
static V3 wBodyV(void*, int b) { return F.bodies[b].v; }
static void wSetBodyV(void*, int b, V3 v) { F.bodies[b].v = v; }
static V3 wBodyW(void*, int b) { return F.bodies[b].w; }
static void wSetBodyW(void*, int b, V3 w) { F.bodies[b].w = w; }
static void wImpulse(void*, int b, V3, V3 imp) { if (F.bodies[b].dynamic) F.bodies[b].v = add(F.bodies[b].v, scale(imp, 1 / F.bodies[b].mass)); }
static double wMass(void*, int b) { return F.bodies[b].mass; }
static V3 wCom(void*, int) { return v3(0, 0.1, 0); }
static bool wDynamic(void*, int b) { return F.bodies[b].dynamic; }
static void wWake(void*, int) {}
static int wBodyShapes(void*, int b, int* out, int max) {
    int n = 0;
    for (int i = 0; i < F.ns && n < max; ++i) if (F.shapes[i].alive && F.shapes[i].body == b) out[n++] = i;
    return n;
}
static bool wShapeValid(void*, int s) { return s >= 0 && s < F.ns && F.shapes[s].alive; }
static int wShapeBody(void*, int s) { return F.shapes[s].body; }
static Xf wShapeLocal(void*, int s) { return F.shapes[s].local; }
static void wSetShapeLocal(void*, int s, Xf t) { F.shapes[s].local = t; }
static void wShapeBounds(void*, int s, V3* lo, V3* hi) { shapeBox(s, lo, hi); }
static int64_t wShapeVox(void*, int s) { return F.shapes[s].vox; }
static bool wShapePhys(void*, int s) { return F.shapes[s].collide; }
static Hit wRay(void*, V3 o, V3 d, double maxDist, double, const QueryFilter& f) {
    Hit h = {false, 0, {0, 0, 0}, {0, 1, 0}, -1};
    double best = maxDist;
    if (d.y < -1e-9) {
        double t = -o.y / d.y;
        if (t >= 0 && t < best) { best = t; h.hit = true; h.normal = v3(0, 1, 0); h.shape = -1; }
    }
    for (int s = 0; s < F.ns; ++s) {
        if (!F.shapes[s].alive || !F.bodies[F.shapes[s].body].alive || rejected(f, s)) continue;
        V3 lo, hi;
        shapeBox(s, &lo, &hi);
        double t;
        if (rayBox(o, d, lo, hi, &t) && t < best) { best = t; h.hit = true; h.shape = s; h.normal = scale(d, -1); }
    }
    h.dist = best;
    h.point = add(o, scale(d, best));
    if (h.hit && h.shape < 0) h.shape = 0;  // the ground: shape 0 stands in (a static level shape)
    return h;
}
static Hit wClosest(void*, V3 p, double maxDist, const QueryFilter& f) {
    Hit h = {false, 0, {0, 0, 0}, {0, 1, 0}, -1};
    if (p.y >= 0 && p.y < maxDist) { h.hit = true; h.dist = p.y; h.point = v3(p.x, 0, p.z); h.shape = 0; }
    (void)f;
    return h;
}
static int wAabb(void*, V3 lo, V3 hi, const QueryFilter& f, int* out, int max) {
    int n = 0;
    for (int s = 0; s < F.ns && n < max; ++s) {
        if (!F.shapes[s].alive || rejected(f, s)) continue;
        V3 a, b;
        shapeBox(s, &a, &b);
        if (a.x <= hi.x && b.x >= lo.x && a.y <= hi.y && b.y >= lo.y && a.z <= hi.z && b.z >= lo.z) out[n++] = s;
    }
    return n;
}
static Xf wPlayer(void*) { return F.player; }
static void wSetPlayer(void*, Xf t) { F.player = t; }
static void wSetPlayerV(void*, V3) {}
static V3 wPlayerV(void*) { return v3(0, 0, 0); }
static Xf wPlayerCam(void*) { return F.cam; }
static double wHealth(void*) { return 1; }
static int wVehicle(void*) { return 0; }
static int64_t wHole(void*, V3 p, double r0, double r1, double r2, bool) {
    double r = fmax(r0, fmax(r1, r2));
    int64_t n = 0;
    for (int s = 0; s < F.ns; ++s) {
        if (!F.shapes[s].alive) continue;
        V3 lo, hi;
        shapeBox(s, &lo, &hi);
        V3 c = v3(fmax(lo.x, fmin(p.x, hi.x)), fmax(lo.y, fmin(p.y, hi.y)), fmax(lo.z, fmin(p.z, hi.z)));
        if (length(sub(c, p)) <= r && F.shapes[s].vox > 0) { int64_t k = F.shapes[s].vox / 4 + 1; F.shapes[s].vox -= k; n += k; }
    }
    F.holes += n;
    return n;
}
static void wExplosion(void*, V3, double) { F.explosions++; }
static void wFire(void*, V3) {}
static void wParticle(void*, const Particle& t, V3, V3, double) {
    if (F.particles < 8) F.part[F.particles] = t;
    F.particles++;
}
static void wLine(void*, V3, V3, double, double, double, double, bool depthTest) { ++(depthTest ? F.lines : F.topLines); }
static int wLoadSound(void*, const char*, bool) { return ++F.sounds; }
static void wPlaySound(void*, int, V3, double, double) {}
static void wPlayLoop(void*, int, V3, double, double) { F.loops++; }
static void wDeleteBody(void*, int b) {
    F.bodies[b].alive = false;
    for (int s = 0; s < F.ns; ++s) if (F.shapes[s].body == b) F.shapes[s].alive = false;
}
static void wDeleteShape(void*, int s) { F.shapes[s].alive = false; }
static void wLog(void*, const char* t) {
    printf("  [log] %s\n", t);
    if (F.nlog < 64) snprintf(F.log[F.nlog++], 200, "%s", t);
}
static char* wReadFile(void*, int, const char* path, size_t* n) {
    obey::Source s;
    obey::Err e = {};
    obey::memReset(64u << 20, nullptr);
    if (!obey::sourceOpen(s, F.zip, e)) { obey::sourceClose(s); return nullptr; }
    const char* name = !strncmp(path, "MOD/", 4) ? path + 4 : path;
    obey::Bytes b;
    char* out = nullptr;
    if (obey::sourceFind(s, name) >= 0 && obey::sourceReadName(s, name, b, e)) {
        out = (char*)malloc(b.n + 1);
        memcpy(out, b.p, b.n);
        out[b.n] = 0;
        *n = b.n;
    }
    b.release();
    obey::sourceClose(s);
    return out;
}
// builder
static int bMakeBody(void*, Xf t, bool dynamic, int n, const ShapeIn* in, int* out) {
    if (F.nb >= 256) return -1;
    int b = F.nb++;
    F.bodies[b] = FBody{t, {0, 0, 0}, {0, 0, 0}, 0, dynamic, true};
    for (int k = 0; k < n; ++k) {
        out[k] = -1;
        if (F.ns >= 1024) continue;
        int64_t vox = 0;
        for (size_t i = 0; i + 1 < in[k].rleLen; i += 2) if (in[k].rle[i + 1]) vox += in[k].rle[i] + 1;
        double sc = in[k].scale;
        F.shapes[F.ns] = FShape{b, in[k].local, {in[k].dims[0], in[k].dims[1], in[k].dims[2]}, sc, vox, true, in[k].collide};
        F.bodies[b].mass += (double)vox * sc * sc * sc * 1000.0 * (in[k].density > 0 ? in[k].density : 1);
        out[k] = F.ns++;
    }
    return b;
}
static int gJoints = 0, gMotorCalls = 0;
static int bMakeJoint(void*, int, int, int, V3, V3, bool, double, const double*, double, double) { return gJoints++; }
static void wJointMotor(void*, int, double, double) { gMotorCalls++; }
static void wDeleteJoint(void*, int) {}
static void bFinish(void*) {
    for (int i = 0; i < F.nb; ++i) if (F.bodies[i].mass <= 0) F.bodies[i].mass = 1;
}
static const Builder kBuilder = {nullptr, bMakeBody, bMakeJoint, bFinish};
static int wSpawn(void*, int script, const char* path, Xf t, int* out, int max) {
    obey::Prefab p;
    int n = 0;
    if (obey::prefabBuild(F.zip, path, p)) {
        Placed pl;
        place(*host(), kBuilder, p, "kvn", t, script, pl);
        for (int i = 0; i < pl.n && n < max; ++i) out[n++] = pl.handles[i];
    } else {
        printf("  spawn %s failed: %s\n", path, p.err.msg);
    }
    obey::prefabFree(p);
    return n;
}

static void physics(double dt) {
    for (int i = 0; i < F.nb; ++i) {
        FBody& b = F.bodies[i];
        if (!b.alive || !b.dynamic) continue;
        b.v.y -= 10 * dt;
        b.t.p = add(b.t.p, scale(b.v, dt));
        double wl = length(b.w);
        if (wl > 1e-9) {
            double a = wl * dt;
            V3 ax = scale(b.w, 1 / wl);
            Q4 dq = {ax.x * sin(a / 2), ax.y * sin(a / 2), ax.z * sin(a / 2), cos(a / 2)};
            b.t.q = qmul(dq, b.t.q);
        }
        int sh[64];
        int n = wBodyShapes(nullptr, i, sh, 64);
        double low = 1e9;
        for (int k = 0; k < n; ++k) { V3 lo, hi; shapeBox(sh[k], &lo, &hi); low = fmin(low, lo.y); }
        if (n && low < 0) {
            b.t.p.y -= low;
            if (b.v.y < 0) b.v.y = 0;
            b.v.x *= 0.9; b.v.z *= 0.9;
            b.w = scale(b.w, 0.8);
        }
    }
}

static void fillApi(LuaApi& a) {
    a.newstate = lua_newstate; a.close = lua_close; a.gettop = lua_gettop; a.settop = lua_settop; a.pushvalue = lua_pushvalue;
    a.type = lua_type; a.tonumber = lua_tonumber; a.toboolean = lua_toboolean; a.tolstring = lua_tolstring; a.objlen = lua_objlen;
    a.pushnil = lua_pushnil; a.pushnumber = lua_pushnumber; a.pushboolean = lua_pushboolean; a.pushstring = lua_pushstring;
    a.pushlstring = lua_pushlstring; a.pushcclosure = lua_pushcclosure; a.createtable = lua_createtable; a.getfield = lua_getfield;
    a.setfield = lua_setfield; a.rawgeti = lua_rawgeti; a.rawseti = lua_rawseti; a.pcall = lua_pcall; a.call = lua_call;
    a.loadbuffer = luaL_loadbuffer; a.error = lua_error; a.sethook = lua_sethook; a.gc = lua_gc;
    a.openbase = luaopen_base; a.openstring = luaopen_string; a.opentable = luaopen_table; a.openmath = luaopen_math;
}
static void fillWorld(World& w) {
    memset(&w, 0, sizeof w);
    w.bodyValid = wBodyValid; w.bodyTransform = wBodyT; w.setBodyTransform = wSetBodyT; w.bodyVelocity = wBodyV; w.setBodyVelocity = wSetBodyV;
    w.bodyAngVelocity = wBodyW; w.setBodyAngVelocity = wSetBodyW; w.applyImpulse = wImpulse; w.bodyMass = wMass; w.bodyCom = wCom;
    w.bodyDynamic = wDynamic; w.wakeBody = wWake; w.bodyShapes = wBodyShapes; w.shapeValid = wShapeValid; w.shapeBody = wShapeBody;
    w.shapeLocal = wShapeLocal; w.setShapeLocal = wSetShapeLocal; w.shapeBounds = wShapeBounds; w.shapeVoxels = wShapeVox;
    w.shapePhysical = wShapePhys; w.raycast = wRay; w.closestPoint = wClosest; w.aabbShapes = wAabb; w.playerTransform = wPlayer;
    w.setPlayerTransform = wSetPlayer; w.setPlayerVelocity = wSetPlayerV; w.playerVelocity = wPlayerV; w.playerCamera = wPlayerCam;
    w.playerHealth = wHealth; w.playerVehicle = wVehicle; w.makeHole = wHole; w.explosion = wExplosion; w.spawnFire = wFire;
    w.spawnParticle = wParticle; w.drawLine = wLine; w.loadSound = wLoadSound; w.playSound = wPlaySound; w.playLoop = wPlayLoop;
    w.jointMotor = wJointMotor; w.deleteJoint = wDeleteJoint;
    w.spawn = wSpawn; w.deleteBody = wDeleteBody; w.deleteShape = wDeleteShape; w.log = wLog; w.readModFile = wReadFile;
}

static bool keys[kNumKeys];
static void press(const char* k, bool on) { keys[keyIndex(k)] = on; }
static void frames(Host& h, int n, double dt = 1.0 / 60.0) {
    for (int i = 0; i < n; ++i) {
        frameInput(h, keys, 0, 0);
        tick(h, dt);
        update(h, dt);
        physics(dt);
    }
}

// a tiny mod for the sandbox checks: scripts read through readModFile
static const char* gSandboxSrc = nullptr;
static char* sandboxRead(void*, int, const char* path, size_t* n) {
    if (strcmp(path, "MOD/t.lua")) return nullptr;
    *n = strlen(gSandboxSrc);
    char* o = (char*)malloc(*n + 1);
    memcpy(o, gSandboxSrc, *n + 1);
    return o;
}

int main(int argc, char** argv) {
    static Host h;
    host() = &h;
    fillApi(h.api);
    fillWorld(h.w);
    CHECK(h.api.ok(), "Lua API complete");

    // ---- the sandbox ----
    h.w.readModFile = sandboxRead;
    gSandboxSrc =
        "ok = (io == nil and os == nil and load == nil and loadstring == nil and dofile == nil and require == nil and getfenv == nil\n"
        "  and string.dump == nil and debug == nil and package == nil and FpSpawnItem == nil and Command == nil)\n"
        "SetBool('t.ok', ok)\n"
        "local q = QuatEuler(0, 90, 0) local v = QuatRotateVec(q, Vec(0, 0, -1))\n"
        "SetBool('t.math', math.abs(v[1] + 1) < 1e-9 and math.abs(v[3]) < 1e-9)\n"
        "local t = Transform(Vec(1, 2, 3), QuatEuler(10, 20, 30)) local p = TransformToLocalPoint(t, TransformToParentPoint(t, Vec(4, 5, 6)))\n"
        "SetBool('t.xf', math.abs(p[1] - 4) + math.abs(p[2] - 5) + math.abs(p[3] - 6) < 1e-9)\n"
        "local la = QuatLookAt(Vec(0, 0, 0), Vec(1, 0, 0)) local f = QuatRotateVec(la, Vec(0, 0, -1))\n"
        "SetBool('t.look', math.abs(f[1] - 1) < 1e-9)\n"
        "function tick() while true do end end\n";
    int s1 = scriptCreate(h, "t", "MOD/t.lua", 0);
    scriptStart(h, s1);
    CHECK(regBool(h, "t.ok"), "no io/os/load/Fp*/Command in a mod script");
    CHECK(regBool(h, "t.math") && regBool(h, "t.xf") && regBool(h, "t.look"), "vector/quaternion/transform helpers");
    frames(h, 3);
    CHECK(!h.scripts[s1 - 1].alive && strstr(h.scripts[s1 - 1].err, "budget"), "an endless loop is stopped after three overruns");
    gSandboxSrc = "\x1bLua";
    int s2 = scriptCreate(h, "t", "MOD/t.lua", 0);
    CHECK(!h.scripts[s2 - 1].alive, "bytecode refused");
    gSandboxSrc = "local t = {} for i = 1, 1e9 do t[i] = string.rep('x', 1000) end";
    int s3 = scriptCreate(h, "t", "MOD/t.lua", 0);
    CHECK(!h.scripts[s3 - 1].alive, "a memory bomb fails inside its cap");
    gSandboxSrc = "error('boom')";
    int s4 = scriptCreate(h, "t", "MOD/t.lua", 0);
    CHECK(!h.scripts[s4 - 1].alive && strstr(h.scripts[s4 - 1].err, "boom"), "a script error is caught");
    reset(h);
    // hud.hide set in draw() (the KVN while flying) hides the game's HUD the next frame, then lapses
    gSandboxSrc = "hide = true function draw() if hide then SetBool('hud.hide', true) end end";
    int s5 = scriptCreate(h, "t", "MOD/t.lua", 0);
    scriptStart(h, s5);
    frames(h, 1);
    draw(h);
    frames(h, 1);
    CHECK(h.hideHud, "hud.hide from draw() reaches the next frame");
    luaL_dostring(h.scripts[s5 - 1].L, "hide = false");
    draw(h);
    frames(h, 1);
    CHECK(!h.hideHud, "and lapses when draw() stops asking");
    reset(h);
    // a Teardown function the host lacks: a plain on-screen error naming it, the host goes on
    gSandboxSrc = "function tick()\n SetShapeEmissiveScale(1, 0.5)\nend";
    int s6 = scriptCreate(h, "t", "MOD/t.lua", 0);
    scriptStart(h, s6);
    frames(h, 1);
    CHECK(strstr(h.scripts[s6 - 1].err, "SetShapeEmissiveScale() is not in this game's mod API yet") && strstr(h.scripts[s6 - 1].err, "t.lua:2"),
          h.scripts[s6 - 1].err);
    reset(h);
    // DrawLine is hidden behind the world, DebugLine drawn on top (Teardown's rule)
    F.lines = F.topLines = 0;
    gSandboxSrc = "function tick() DrawLine(Vec(0, 0, 0), Vec(1, 0, 0), 0.4, 0.4, 0.4, 0.5) DebugLine(Vec(0, 0, 0), Vec(0, 1, 0)) end";
    int s7 = scriptCreate(h, "t", "MOD/t.lua", 0);
    scriptStart(h, s7);
    frames(h, 2);
    CHECK(F.lines == 2 && F.topLines == 2, "DrawLine depth-tested, DebugLine on top");
    reset(h);
    // Particles (v70): Teardown's reset state, and the KVN blast's fire, smoke and sparks as the
    // engine's own (mod_particles.h): its tile kept, glowing discs as embers, other glowing
    // particles as flames, smoke without collision in system 0's twin
    F.particles = 0;
    gSandboxSrc =
        "function tick()\n"
        " ParticleReset() SpawnParticle(Vec(0, 1, 0), Vec(0, 0, 0), 1)\n"
        " ParticleReset() ParticleTile(5) ParticleType('plain') ParticleCollide(0) ParticleRadius(1, 0.4) ParticleDrag(0.5)\n"
        "  ParticleEmissive(2, 0) ParticleColor(1, 0.5, 0.3) ParticleGravity(6) ParticleAlpha(1, 0) SpawnParticle(Vec(0, 1, 0), Vec(1, 0, 0), 1.5)\n"
        " ParticleReset() ParticleType('plain') ParticleCollide(0) ParticleRadius(1, 2) ParticleColor(0.8, 0.8, 0.8) ParticleGravity(1)\n"
        "  SpawnParticle(Vec(0, 1, 0), Vec(1, 0, 0), 4)\n"
        " ParticleReset() ParticleEmissive(1, 0, 'easeout') ParticleGravity(-8) ParticleRadius(0.08, 0.0, 'smooth')\n"
        "  ParticleColor(1, .8, 0.6, 1, .2, 0) ParticleTile(4) ParticleDrag(0.04, 0.2) ParticleCollide(0, 1, 'easeout') SpawnParticle(Vec(0, 1, 0), Vec(0, 5, 0), 7)\n"
        " ParticleReset() ParticleType('smoke') ParticleRadius(3) SpawnParticle(Vec(0, 1, 0), Vec(0, 0, 0), 1)\n"
        "end";
    int s8 = scriptCreate(h, "t", "MOD/t.lua", 0);
    scriptStart(h, s8);
    frames(h, 1);
    CHECK(F.particles == 5, "five particles spawned");
    const Particle& p0 = F.part[0];
    CHECK(p0.type == 1 && p0.alpha[0] == 1 && p0.alpha[1] == 0 && p0.collide[0] == 1 && p0.radius[0] == 0.5 && p0.color[4] == 1,
          "ParticleReset: a plain white particle, radius 0.5, colliding, alpha 1 to 0 (Teardown's docs)");
    modfx::Spawn m0 = modfx::map(F.part[0]), fire = modfx::map(F.part[1]), smoke = modfx::map(F.part[2]), spark = modfx::map(F.part[3]),
                 big = modfx::map(F.part[4]);
    float v[4];
    CHECK(m0.system == modfx::kSmoke && m0.tile == modfx::kSoftSprite, "a plain colliding particle (tile 0, smoke): the smoke system, the soft smoke sprite");
    memcpy(v, fire.prm.b + 0x20, 16);
    float fc[4];
    memcpy(fc, fire.prm.b + 0x00, 16);
    CHECK(fire.system == modfx::kFlames && fire.tile == 5 && fabsf(v[0] - 2 * modfx::kGlowGain / modfx::kGlowLit) < 1e-5f && v[1] == 0 && v[2] == 1 &&
              fabsf(v[3] - 0.4f) < 1e-6f,
          "the KVN's fire: flames, tile 5 (fire), its glow from 2 to 0 (unlit, as Teardown draws it), radius 1 to 0.4");
    CHECK(fabsf(fc[0] * v[0] - 2.0f * modfx::kGlowGain) < 1e-4f && fabsf(fc[1] / fc[0] - modfx::linear(0.5)) < 1e-4f,
          "its colour as on screen in Teardown (sRGB, the engine lights linear colour)");
    memcpy(v, smoke.prm.b + 0x00, 16);
    float a1;
    memcpy(&a1, smoke.prm.b + 0x1c, 4);
    CHECK(smoke.system == modfx::kQuietSmoke && smoke.tile == modfx::kSoftSprite && fabsf(v[0] - modfx::linear(0.8) * modfx::kPuffShade) < 1e-6f && v[3] == 1 &&
              a1 == 0,
          "its smoke: system 0's twin without collision, the soft sprite, grey with its shade, alpha 1 to 0");
    memcpy(v, spark.prm.b + 0x30, 16);
    CHECK(spark.system == modfx::kEmbers && spark.tile == 4 && v[0] == -8 && v[1] == -8 && fabsf(v[2] - 0.04f) < 1e-6f && fabsf(v[3] - 0.2f) < 1e-6f,
          "its sparks: embers (collide later in life, bounce), tile 4, gravity and drag start/end kept at 60 fps");
    modfx::Spawn spark30 = modfx::map(F.part[3], 1.0 / 30);
    memcpy(v, spark30.prm.b + 0x30, 16);
    CHECK(fabsf(v[2] - (1 - 0.96f * 0.96f)) < 1e-5f && fabsf(v[3] - (1 - 0.8f * 0.8f)) < 1e-5f,
          "at 30 fps a frame drags as two of Teardown's 60 steps");
    memcpy(v, big.prm.b + 0x20, 16);
    CHECK(fabsf(v[2] - modfx::kSmokeTileScale) < 1e-6f && fabsf(v[3] - modfx::kSmokeTileScale) < 1e-6f && big.tile == modfx::kSoftSprite && big.puff,
          "a smoke-type particle's radius stops at 1.0 (ParticleRadius), then covers as Teardown's smoke tile does");
    // v71: a puff drawn with the soft sprite gets the radius at which it covers what the mod's tile covers in Teardown
    memcpy(v, smoke.prm.b + 0x20, 16);
    CHECK(smoke.puff && fabsf(v[2] - modfx::kSmokeTileScale) < 1e-6f && fabsf(v[3] - 2 * modfx::kSmokeTileScale) < 1e-6f,
          "the KVN's smoke (tile 0, radius 1 to 2): radius x0.755 (smoke tile 0.219 mean red, soft sprite 0.384)");
    sh::Particle wispT = F.part[2];
    wispT.tile = 5;
    wispT.radius[0] = 1.8;
    wispT.radius[1] = 3.6;
    modfx::Spawn wisp = modfx::map(wispT);
    memcpy(v, wisp.prm.b + 0x20, 16);
    CHECK(wisp.puff && wisp.tile == modfx::kSoftSprite && wisp.system == modfx::kQuietSmoke && fabsf(v[2] - 1.8f * modfx::kWispTileScale) < 1e-5f &&
              fabsf(v[3] - 3.6f * modfx::kWispTileScale) < 1e-5f,
          "its smoke spikes (tile 5 not glowing, radius 1.8 to 3.6): soft sprite, radius x0.590 (wisp tile 0.134 mean red)");
    CHECK(!fire.puff && !spark.puff && m0.puff, "fire and sparks are no puffs: their radius is the mod's (the default particle is a puff)");
    int kept650 = 0, kept256 = 0, gapMin = 1 << 30, gapMax = 0, last = -1;
    for (int i = 0; i < 650; ++i) {
        if (!modfx::burstKeep(i, 650)) continue;
        ++kept650;
        if (last >= 0) {
            gapMin = i - last < gapMin ? i - last : gapMin;
            gapMax = i - last > gapMax ? i - last : gapMax;
        }
        last = i;
    }
    for (int i = 0; i < 256; ++i) kept256 += modfx::burstKeep(i, 256);
    CHECK(kept650 == modfx::kBurstPuffs && gapMin >= 2 && gapMax <= 3 && kept256 == 256,
          "a burst of 650 puffs (the KVN's blast) keeps 256, evenly over the spawn order (gaps 2-3); 256 or fewer keep all");
    sh::Particle splash = F.part[0];
    splash.tile = 1;
    modfx::Spawn sp = modfx::map(splash);
    memcpy(v, sp.prm.b + 0x00, 16);
    CHECK(sp.tile == 1 && fabsf(v[0] - 1) < 1e-6f, "a plain particle with another tile (water) keeps its tile and colour");
    modfx::Spawn puff1 = modfx::map(F.part[2], 1.0 / 60, 1), puff2 = modfx::map(F.part[2], 1.0 / 60, 2);
    float c1, c2, hi = modfx::linear(0.8) * modfx::kPuffShade, lo = hi * (1 - modfx::kPuffVary);
    memcpy(&c1, puff1.prm.b, 4);
    memcpy(&c2, puff2.prm.b, 4);
    CHECK(c1 != c2 && c1 >= lo && c1 <= hi && c2 >= lo && c2 <= hi, "smoke puffs each get a little of their own shade");
    uint8_t sys[modfx::kSystems * modfx::kHeader];
    for (size_t i = 0; i < sizeof sys; ++i) sys[i] = (uint8_t)i;
    modfx::smokeTwin(sys);
    uint8_t* twin = sys + modfx::kQuietSmoke * modfx::kHeader;
    const int at6 = modfx::kQuietSmoke * modfx::kHeader;
    CHECK(twin[0] == (uint8_t)at6 && twin[0x17] == (uint8_t)(at6 + 0x17) && twin[0x1b] == 0x1b && twin[0x1c] == 0 && twin[0x2f] == 0x2f,
          "the smoke twin: system 0's flags and floats, no collision, its own particle vector");
    reset(h);
    h.w.readModFile = wReadFile;

    if (argc < 2) {
        printf(fails ? "%d script host checks failed\n" : "script host sandbox checks passed (no mod zip given)\n", fails);
        return fails ? 1 : 0;
    }

    // ---- the KVN drone ----
    snprintf(F.zip, sizeof F.zip, "%s", argv[1]);
    obey::Prefab p;
    bool built = obey::prefabBuild(F.zip, "MOD/kvn.xml", p);
    CHECK(built, p.err.msg);
    if (!built) return 1;
    Xf at = spawnFrame(p, v3(0, 0, 0), 0);
    Placed pl;
    CHECK(place(h, kBuilder, p, "pelm-kvn", at, 0, pl), "the drone is placed");
    obey::prefabFree(p);
    printf("placed: %d handles, %d scripts, %d bodies, %d shapes; drone mass %.2f kg\n", pl.n, pl.nscripts, F.nb, F.ns, F.bodies[0].mass);
    CHECK(pl.nscripts == 1 && h.scripts[pl.scripts[0] - 1].alive, "kvn.lua runs (init done)");
    CHECK(h.scripts[pl.scripts[0] - 1].err[0] == 0, h.scripts[pl.scripts[0] - 1].err);
    int drone = 0;
    // the drone body has the bare tag "kvn"
    for (int i = 0; i < h.nents; ++i) if (h.ents[i].alive && h.ents[i].type == kBody && tagFind(h.ents[i], "kvn")) drone = i + 1;
    CHECK(drone, "the drone body is tagged kvn");
    int db = drone ? h.ents[drone - 1].idx : 0;
    double y0 = F.bodies[db].t.p.y;
    // the fiber tube the drone spawns for itself
    frames(h, 30);
    int tubes = 0;
    for (int i = 0; i < h.nents; ++i) if (h.ents[i].alive && h.ents[i].type == kBody && tagFind(h.ents[i], "fiber")) ++tubes;
    printf("after 0.5 s: %d fiber tube bodies, drone y %.3f\n", tubes, F.bodies[db].t.p.y);
    CHECK(tubes == 1, "the drone spawned its fiber tube (Spawn of MOD/fiber.xml)");
    // look at it and press E
    F.cam = lookAt(v3(0, 0.9, -1.4), F.bodies[db].t.p);
    press("e", true); frames(h, 1); press("e", false); frames(h, 2);
    CHECK(regBool(h, "level.kvn_drone.piloting"), "E while looking at it: piloting");
    CHECK(cameraTaken(h), "the script drives the camera");
    CHECK(h.disableInput, "the game's own input is off while piloting (InputClear)");
    // F starts the motors (2.08 s), then W climbs
    frames(h, 20);
    press("f", true); frames(h, 1); press("f", false);
    frames(h, 150);
    press("w", true);
    frames(h, 180);
    press("w", false);
    double y1 = F.bodies[db].t.p.y;
    printf("throttle: drone y %.3f -> %.3f, loops played %d\n", y0, y1, F.loops);
    CHECK(y1 > y0 + 1.0, "W lifts the drone (thrust through ApplyBodyImpulse)");
    CHECK(F.loops > 0, "motor sound loops play");
    CHECK(F.lines > 0, "the fiber is drawn (DrawLine)");
    printf("joint motor calls: %d (4 propeller hinges)\n", gMotorCalls);
    CHECK(gJoints == 4 && gMotorCalls > 0, "the propellers turn on their hinge motors (SetJointMotor)");
    // damage: voxels lost -> the drone goes off
    for (int s = 0; s < F.ns; ++s) if (F.shapes[s].body == db && F.shapes[s].alive) F.shapes[s].vox -= 10;
    frames(h, 30);
    printf("after damage: holes %lld voxels, particles %d, drone %s\n", (long long)F.holes, F.particles, F.bodies[db].alive ? "alive" : "deleted");
    CHECK(F.holes > 0 && F.particles > 0, "the explosion makes holes and particles");
    CHECK(!F.bodies[db].alive && !ent(h, drone), "the drone body is deleted and its handle invalid");
    CHECK(cameraTaken(h), "the frozen No Image frame holds the camera right after the blast (the mod's after-blast view)");
    frames(h, 60 * 4);
    CHECK(!regBool(h, "level.kvn_drone.piloting") && !cameraTaken(h), "then piloting ends: camera back to the player");
    for (int i = 0; i < h.nscripts; ++i)
        if (h.scripts[i].err[0]) printf("  script %d error: %s\n", i + 1, h.scripts[i].err);
    if (fails) { printf("%d script host checks failed\n", fails); return 1; }
    printf("script host checks passed\n");
    return 0;
}
