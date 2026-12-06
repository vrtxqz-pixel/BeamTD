// ReTeardown first-person shim.
//
// Ships as libTeardownPerfTest_Recompile.so (the name GameActivity loads) and
// pulls in the untouched engine, renamed libTeardownCore.so, as a DT_NEEDED
// dependency. On load it rewrites some of the engine's PLT/GOT slots so the
// engine's own calls land here first. No engine machine code is changed.
//
// Engine facts this relies on (read from the arm64 build; the camera layout was
// also checked on x86_64 and x86):
//   Camera: Vec3 position at +0x0, yaw at +0xC, pitch at +0x10 (radians),
//           "locked" byte at +0x38 (applyTouch returns early when set).
//   RayHit: int at +0x0 (-1 = none), float distance at +0x4.
//   App::explode(pos, size) carves 2.1*size metres.
//   Projectile type 5 is the engine's own gun bullet.
//   Ui::beginFrame(w, h) gets the window size in pixels; UI units are
//   pixels / (w/h > 16:9 ? h/1080 : w/1920). The first call each frame comes
//   right after the scene is tonemapped and before any UI is drawn.
//   drawTouchOverlay draws PAUSE, UP, DOWN and FAST with drawTouchButton.

#include <GLES2/gl2.h>
#include <GLES3/gl3.h>
#include <android/input.h>
#include <android/asset_manager.h>
#include <android/native_activity.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <jni.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include "mods.h"
#include "obey_import.h"
#include "camera_shake.h"
#include "wake_limit.h"
#include "contact_cap.h"
#include "damage.h"
#include "mp.h"
#include "impact_merge.h"
#include "par_pool.h"
#include "particle_par.h"
#include "movement.h"
#include "touch_route.h"
#include "weapon_view.h"
#include "shadow_budget.h"
#include "shadow_motion.h"
#include "voxel_budget.h"
#include "scene_meta.h"
#include "grab.h"
#include "start_guard.h"
#include "sb_audio.h"
#include "glgen.h"
#include "shader_fix.h"
struct lua_State;
typedef int (*lua_CFunction)(lua_State*);
typedef double lua_Number;
typedef void* (*lua_Alloc)(void* ud, void* ptr, size_t osize, size_t nsize);
struct lua_Debug;
typedef void (*lua_Hook)(lua_State*, lua_Debug*);
#define SH_LUA_TYPES
#include "spawn_instance.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "BreakdownFP", __VA_ARGS__)

namespace {

using mv::kCrouch; using mv::kRadius; using mv::kStand; using mv::kStepUp;
struct TouchGeom { float x, y, r; };
const int LUA_GLOBALSINDEX = -10002;

// ---- engine entry points --------------------------------------------------
typedef void (*ApplyTouchFn)(void* cam, float mx, float my, bool up, bool down, bool fast,
                             float lx, float ly, double dt);
typedef void (*UpdateShootingFn)(void* app, int w, int h, float fovDeg);
typedef void (*ProjUpdateFn)(void* proj, const void* scene, float dt, void* impacts, void* splashes);
typedef void (*GameApiBindFn)(lua_State* L, void* app);
typedef bool (*InputPressedFn)(const void* input, int button);
typedef void (*UiBeginFrameFn)(void* ui, int w, int h);
typedef void (*DrawTouchOverlayFn)(void* ui, const void* controls, const void* frame, bool menuOnly);
typedef void (*DrawTouchButtonFn)(void* ui, const TouchGeom* g, const char* label, bool pressed, float alpha);
typedef int32_t (*GetEventFn)(AInputQueue* q, AInputEvent** ev);
typedef int32_t (*MotionIntFn)(const AInputEvent* ev);
typedef int32_t (*MotionIdxIntFn)(const AInputEvent* ev, size_t idx);
typedef size_t (*MotionCountFn)(const AInputEvent* ev);
typedef float (*MotionIdxFloatFn)(const AInputEvent* ev, size_t idx);
typedef float (*MotionAxisFn)(const AInputEvent* ev, int32_t axis, size_t idx);

typedef bool (*RaycastFn)(const void* scene, const Vec3* origin, const Vec3* dir, float maxDist, void* hit);
typedef void (*ProjSpawnFn)(void* proj, const Vec3* pos, const Vec3* dir, int type);
typedef void (*ExplodeFn)(void* app, const Vec3* pos, float size);
typedef void (*GuardedCarveFn)(void* app, const Vec3* pos, float a, float b, float c, int shape, bool flag, int* out);
typedef void (*ApplyImpactsFn)(void* app, const void* impacts);
// libc++ std::string (default ABI): long mode is {capacity | 1, size, data}.
struct LcxxString { size_t cap; size_t size; const char* data; };
typedef void (*PlaySoundFn)(void* audio, const LcxxString* path, float volume);
typedef void (*PlayShotFn)(void* app);
struct Mat4Ret { float m[16]; };  // engine Mat4: 16 floats, column-major, returned by value
typedef Mat4Ret (*ViewFn)(const void* cam);
typedef void (*BasisFn)(const void* cam, Vec3* right, Vec3* up, Vec3* back);
typedef const char* (*LabelFn)(int idx);
typedef void (*ToPixelFn)(const void* ui, float x, float y, float* px, float* py);

ApplyTouchFn o_applyTouch;
ViewFn o_view;
UpdateShootingFn o_updateShooting;
ProjUpdateFn o_projUpdate;
GameApiBindFn o_gameApiBind;
InputPressedFn o_inputPressed;
UiBeginFrameFn o_uiBeginFrame;
DrawTouchOverlayFn o_drawTouchOverlay;
DrawTouchButtonFn o_drawTouchButton;
GetEventFn o_getEvent;
MotionIntFn o_getAction;
MotionCountFn o_getPointerCount;
MotionIdxIntFn o_getPointerId;
MotionIdxFloatFn o_getX, o_getY;
MotionAxisFn o_getAxisValue;

RaycastFn e_raycast;
ProjSpawnFn e_spawn;
ExplodeFn e_explode;
GuardedCarveFn e_carve;
GuardedCarveFn o_guardedCarve;
ApplyImpactsFn o_applyImpacts;
PlaySoundFn o_playSound;
PlayShotFn e_playShot;
BasisFn e_basis;
LabelFn e_label;
ToPixelFn e_toPixel;

void (*l_pushcclosure)(lua_State*, lua_CFunction, int);
void (*l_setfield)(lua_State*, int, const char*);
lua_Number (*l_tonumber)(lua_State*, int);
int (*l_toboolean)(lua_State*, int);
void (*l_pushnumber)(lua_State*, lua_Number);
int (*l_checkstack)(lua_State*, int);
void (*l_pushboolean)(lua_State*, int);
void (*l_pushnil)(lua_State*);
int (*l_gettop)(lua_State*);
void (*l_pushstring)(lua_State*, const char*);
const char* (*l_tolstring)(lua_State*, int, size_t*);
void (*l_createtable)(lua_State*, int, int);
void (*l_rawseti)(lua_State*, int, int);

// ---- state ----------------------------------------------------------------
void* gApp;
void* gCam;
void* gProj;
const void* gScene;

bool gEnabled;          // requested by the HUD each frame
bool gActive;           // enabled and engine pointers known
cs::Shake gShake;
bool gFirePending;      // one-shot request from Lua
bool gFireHeld;         // FIRE touch button is down
bool gInShooting;
double gNow;            // seconds of simulated time seen by updateShooting
double gNextFire;
float gSledgeDue = -1;  // sledge connects a moment into the swing

float gVelY;
bool gGrounded, gLanded;
float gEye = 1.7f;
float gSpeed;           // horizontal m/s
float gYawDelta, gPitchDelta;
Vec3 gSpawn;
bool gHaveSpawn;
unsigned gFrame, gLastPhysFrame = ~0u;
int gFireCount;
int gBulletTool;   // weapon behind the bullets now in flight
bool gInImpacts;   // inside App::applyImpacts
bool gInCollisionDamage;  // inside App::applyCollisionDamage
double gCollisionStart;
const double kCollisionBudgetMs = 8.0;

wv::Anim gAnim;
float gFovDeg = 60.0f;  // horizontal FOV the engine renders with (updateShooting's float argument)
double gLastClock = -1;  // wall clock at the previous updateShooting, seconds
float gFocus = 5.0f;     // depth-of-field focus distance, metres
bool gDof;               // the game's depth-of-field option, sent by the HUD

double nowSec() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// Performance readout, shown by the HUD with the FPS overlay. Each slot sums
// the time spent in that part of the engine between two eglSwapBuffers (the
// engine can run its update more than once per drawn frame); "worst" is the
// largest of the last 2 s. Timed code runs on the main thread; the contact
// counters are also written by physics workers, so they are atomics.
struct Perf {
    // SHADOWS: shadow_motion.h batches; SHADOWMAPS: shadowmap_gl.h; CARSTEP: the soft-body cars' step on its
    // worker (v89, softbody_glue.h), CARWAIT: the game's thread waiting for it
    enum { PHYS, BREAK, PARTICLES, PARTICLE_DRAW, WORLD_DRAW, SHADOWS, SHADOWMAPS, CARSTEP, CARWAIT, SLOTS };
    float cur[SLOTS], last[SLOTS], worst[SLOTS], worstNext[SLOTS];
    float frameMs, frameMax, frameMaxNext;
    double lastSwap, windowStart;
    int raw, kept, rawShown, keptShown;
    int hits, hitsKept, hitsSkipped, hitsShown, hitsKeptShown, hitsSkippedShown;  // debris impacts (main thread)

    void addMs(int slot, double t0) { cur[slot] += (float)((nowSec() - t0) * 1000.0); }
    void endFrame(double now) {
        if (lastSwap > 0) {
            frameMs = (float)((now - lastSwap) * 1000.0);
            frameMaxNext = fmaxf(frameMaxNext, frameMs);
        }
        lastSwap = now;
        for (int i = 0; i < SLOTS; ++i) {
            last[i] = cur[i];
            worstNext[i] = fmaxf(worstNext[i], cur[i]);
            cur[i] = 0;
        }
        if (now - windowStart > 2.0) {
            frameMax = frameMaxNext; frameMaxNext = 0;
            for (int i = 0; i < SLOTS; ++i) { worst[i] = worstNext[i]; worstNext[i] = 0; }
            windowStart = now;
        }
        rawShown = __atomic_exchange_n(&raw, 0, __ATOMIC_RELAXED);
        keptShown = __atomic_exchange_n(&kept, 0, __ATOMIC_RELAXED);
        hitsShown = hits; hitsKeptShown = hitsKept; hitsSkippedShown = hitsSkipped;
        hits = hitsKept = hitsSkipped = 0;
    }
} gPerf;

// Frame time from the engine's clock (Platform::nowSeconds, as App::run steps by), capped so a
// stall or resume cannot jump animations; the wall clock if it is missing. The global lookup first
// (the desktop harness overrides the engine's clock), then the engine's own.
double engineNow() {
    static double (*engineClock)() = []() {
        void* f = dlsym(RTLD_DEFAULT, "_ZN8Platform10nowSecondsEv");
        void* core = f ? nullptr : dlopen("libTeardownCore.so", RTLD_NOW | RTLD_NOLOAD);
        if (core) f = dlsym(core, "_ZN8Platform10nowSecondsEv");
        return (double (*)())f;
    }();
    return engineClock ? engineClock() : nowSec();
}
float frameDt() {
    double now = engineNow();
    double dt = gLastClock < 0 ? 0.0 : now - gLastClock;
    gLastClock = now;
    return dt < 0 ? 0.0f : (dt > 0.1 ? 0.1f : (float)dt);
}

struct ShotTrail { Vec3 end; float age, life; int kind; bool used; };
ShotTrail gTrails[32];

void addTracer(Vec3 end, float life, int kind) {
    for (ShotTrail& t : gTrails)
        if (!t.used) { t = {end, 0.0f, life, kind, true}; return; }
}

// kind is the weapon that placed it (PIPEBOMB/BOMB are drawn, ROCKET is not).
struct Fuse { Vec3 pos; float t; float size; bool used; int kind; float yaw; bool mine; };
Fuse gFuses[8];

// Distance to the first hit along dir, or maxDist when nothing is hit.
// native/bmap_glue.h (included further down): a BeamNG map, not in the engine's scene
namespace bmapg {
inline float ray(Vec3 o, Vec3 d, float maxDist);
inline float fallLimit(float def);
inline void levelLoaded(bool mine);
}  // namespace bmapg

// The level along unit dir: the engine's scene, and a BeamNG map's meshes and terrain.
float rayEngine(Vec3 o, Vec3 dir, float maxDist) {
    if (!gScene || !e_raycast) return maxDist;
    alignas(16) unsigned char hit[256];
    memset(hit, 0, sizeof hit);
    *(int*)hit = -1;
    if (!e_raycast(gScene, &o, &dir, maxDist, hit)) return maxDist;
    float d;
    memcpy(&d, hit + 4, sizeof d);
    if (!(d >= 0.0f) || d > maxDist) return maxDist;
    return d;
}
float ray(Vec3 o, Vec3 dir, float maxDist) { return bmapg::ray(o, dir, rayEngine(o, dir, maxDist)); }

Vec3& camPos(void* cam) { return *(Vec3*)cam; }
float camYaw(void* cam) { return *(float*)((char*)cam + 0xC); }
float camPitch(void* cam) { return *(float*)((char*)cam + 0x10); }

// ---- movement -------------------------------------------------------------
// The physics body (eye position) is kept apart from the camera so the view can
// follow height changes with a short, smooth delay.
Vec3 gBody, gLastWritten;
bool gDead;           // health ran out: no input until respawn
bool gUiCapture;      // chat keyboard open: no moving, looking or firing
bool gScriptPilot;    // a mod script drives the camera (piloting its drone): no moving, looking or firing
// mod_glue.h (defined further down), set in installHooks
void (*gModFrame)(float dt);
bool (*gModSkipPair)(int sa, int sb);
void (*gModBeforeStep)(float dt);
void (*gModSyncCamera)();
bool* gModPilot;
const bool* gModKeyUsed;  // modrt::gKeyUsed: the keys the running scripts read (sh::kKeys indices)
bool modKeyUsed(const char* k) {
    int i = sh::keyIndex(k);
    return gModKeyUsed && i >= 0 && gModKeyUsed[i];
}
// Touch input for mod scripts, consumed by mod_glue.h's frame: keys the stick, JUMP / CROUCH and
// the HUD's key buttons held since the scripts' last frame, and the look drag (their mouse).
bool gModKeys[sh::kNumKeys];
float gModLookX, gModLookY;
bool gModWantInput;  // scripts are running
// The desktop harness's stand-in for the touch controls (mod_glue.h "touch"): stick x, y, look x, y.
float gTestTouch[4];
bool gTestTouchOn;
float gSpawnGrace;    // seconds without fall damage after (re)spawning
void takeDamage(float amount, int cause);
bool gBodyValid;
float gViewOff;  // camera y minus body y
// Grabbing (grab.h): what is held, fingers that may start a grab, the physics clock they
// are timed by, and whether the crosshair is on something to grab (the HUD's hand).
gb::Grab gGrab;
gb::Presses gPresses;
float gGrabClock;
bool gGrabHover;
bool gFireBlock;  // a throw was FIRE: no shot until that finger lifts

// native/softbody_glue.h (included further down): the soft-body cars against the player
namespace sbg {
inline float rayCars(Vec3 o, Vec3 d, float maxDist);
inline bool nearCar(Vec3 p, float eye);
inline void pushFromCars(Vec3& p, float eye);
}  // namespace sbg

// The body's own rays (movement.h) pass through what it holds: on PC the player does not
// collide with a grabbed object (0.9.0), so it can be neither stood on nor walked into.
float rayMoveLevel(Vec3 o, Vec3 dir, float maxDist) {
    if (gGrab.body < 0 || !gScene || !e_raycast) return ray(o, dir, maxDist);
    float went = 0;
    for (int k = 0; k < 4 && went < maxDist; ++k) {
        alignas(16) unsigned char hit[256];
        memset(hit, 0, sizeof hit);
        *(int*)hit = -1;
        Vec3 from = add(o, mul(dir, went));
        float left = maxDist - went;
        if (!e_raycast(gScene, &from, &dir, left, hit)) return maxDist;
        float d;
        memcpy(&d, hit + 4, sizeof d);
        if (!(d >= 0.0f) || d > left) return maxDist;
        if (gb::bodyOfShape(gScene, *(int*)hit) != gGrab.body) return went + d;
        went += fmaxf(d + 0.03f, 0.05f);
    }
    return maxDist;
}
// ...and meet the soft-body cars, which are not engine bodies (the chase camera's rays do not). A ray
// down (the ground search, which starts above step height) meets a car only below the feet: the
// player stands on a car they landed on, but never steps up onto one (a bumper sliding under the
// feet lifted them onto the bonnet and the roof).
float rayMove(Vec3 o, Vec3 dir, float maxDist) {
    float level = rayMoveLevel(o, dir, maxDist), car = sbg::rayCars(o, dir, level);
    if (car < level && dir.y < -0.7f && o.y + dir.y * car > gBody.y - gEye + 0.06f) return level;
    return car;
}

void walk(void* cam, float mx, float my, bool up, bool down, bool fast, float lx, float ly, double dt) {
    Vec3 old = camPos(cam);
    Vec3 moved = {old.x - gLastWritten.x, old.y - gLastWritten.y, old.z - gLastWritten.z};
    if (!gBodyValid || len(moved) > 0.001f) {  // first frame, or something else moved the camera
        gBody = old;
        gViewOff = 0;
        gBodyValid = true;
    }
    float yaw0 = camYaw(cam), pitch0 = camPitch(cam);
    // Let the engine apply look and its own fly movement, then reinterpret it.
    // Dead or typing in chat: no looking or moving, but gravity still applies.
    bool blocked = gDead || gUiCapture || gScriptPilot;
    if (blocked) up = down = fast = false;
    else o_applyTouch(cam, mx, my, false, false, false, lx, ly, dt);
    Vec3 flown = camPos(cam);
    float dyaw = camYaw(cam) - yaw0;
    if (dyaw > 3.14159f) dyaw -= 6.28318f;
    if (dyaw < -3.14159f) dyaw += 6.28318f;
    gYawDelta += dyaw;
    gPitchDelta += camPitch(cam) - pitch0;

    Vec3& p = gBody;
    auto commit = [&]() {
        camPos(cam) = Vec3{p.x, p.y + gViewOff, p.z};
        gLastWritten = camPos(cam);
    };

    float fdt = (float)dt;
    if (!(fdt > 0.0f)) { commit(); return; }
    if (fdt > 0.05f) fdt = 0.05f;

    bool firstThisFrame = gLastPhysFrame != gFrame;
    gLastPhysFrame = gFrame;

    // Crouch automatically when the ceiling is lower than standing height.
    float target = down ? kCrouch : kStand;
    float fits = mv::headroomEye(p, gEye);
    if (target > fits) target = fits > 0.6f ? fits : 0.6f;
    float prevEye = gEye;
    gEye += (target - gEye) * fminf(1.0f, fdt * 12.0f);
    if (gEye > fits && fits >= 0.6f) gEye = fits;
    p.y += gEye - prevEye;

    Vec3 d = {flown.x - old.x, 0.0f, flown.z - old.z};
    float full = len(Vec3{flown.x - old.x, flown.y - old.y, flown.z - old.z});
    float stick = fminf(1.0f, full / (12.0f * (float)dt));
    float speed = (down ? 2.2f : (fast ? 8.0f : 4.5f)) * gb::walkScale(gGrab);
    Vec3 h = mul(norm(d), stick * speed * fdt);
    float hl = len(h);
    gSpeed = hl / fdt;

    if (hl > 1e-5f && !mv::slide(p, gEye, h)) gSpeed *= 0.5f;  // sliding along a wall
    if (sbg::nearCar(p, gEye)) sbg::pushFromCars(p, gEye);  // walked into, or a car driven into the player shoves them

    if (!firstThisFrame) { commit(); return; }  // gamepad and touch may both call in one frame

    bool wasGrounded = gGrounded;
    float bodyY0 = p.y;
    float landSpeed = 0;
    if (mv::fall(p, gEye, gVelY, gGrounded, up, fdt, &landSpeed)) gLanded = true;
    if (landSpeed > 0 && gSpawnGrace <= 0) takeDamage(dmg::fall(landSpeed), dmg::FALL);

    // Walking over steps and bumps: hold the camera where it was and let it
    // catch up over ~0.1 s. In the air it follows the body almost directly.
    if (gGrounded && wasGrounded) gViewOff -= p.y - bodyY0;
    gViewOff *= expf(-fdt * (gGrounded ? 10.0f : 25.0f));
    if (gViewOff > 0.5f) gViewOff = 0.5f;
    if (gViewOff < -0.5f) gViewOff = -0.5f;

    if (p.y < bmapg::fallLimit(-120.0f) && gHaveSpawn) {  // fell out of the world
        p = gSpawn;
        gVelY = 0.0f;
        gViewOff = 0;
    }
    commit();
}

// ---- real lights and smoke ------------------------------------------------
// Short-lived point lights fed to the engine's own lamp pass. The engine's fire
// system rebuilds its light list every frame in App::stepFireSystem through
// App::FireBridge::fireLight, which only reads the App pointer stored after the
// vtable pointer; a two-pointer stand-in object lets us add lights the same way.
struct FakeBridge { const void* vptr; void* app; };
typedef void (*FireLightFn)(FakeBridge* self, const Vec3* pos, const Vec3* color, float reach, float size, float unused);
typedef void (*StepFireFn)(void* app);
typedef void (*SpawnSmokeFn)(void* particles, const Vec3* pos, float amount);
typedef void (*IntegrateFn)(void* particles, float dt);
FireLightFn e_fireLight;
const void* e_bridgeVtable;
StepFireFn o_stepFire;
SpawnSmokeFn e_spawnSmoke;
typedef void (*SpawnFlameFn)(void* particles, const Vec3* pos, const Vec3* vel, float strength);
SpawnFlameFn e_spawnFlame;
IntegrateFn o_integrate;
void* gParticles;  // the engine's ParticleSystems, from its per-frame integrate call
}  // namespace
void snowFrame(void* particles, float dt);  // map mod snow, defined further down
namespace {

struct Flash { Vec3 pos, color; float reach, age, life; bool used; };
Flash gFlashes[16];

void addFlash(Vec3 pos, Vec3 color, float reach, float life) {
    for (Flash& f : gFlashes)
        if (!f.used) { f = {pos, color, reach, 0.0f, life, true}; return; }
}

void smoke(Vec3 pos, float amount) {
    if (gParticles && e_spawnSmoke) e_spawnSmoke(gParticles, &pos, amount);
}

// ---- weapons --------------------------------------------------------------
const float kCooldown[wv::COUNT + 1] = {0, 0.5f, 0.15f, 0.85f, 0.75f, 0.9f, 1.2f};

unsigned gRng = 0x12345678u;
// Same spread from the same seed on every phone.
float seededRand(uint32_t& s) { s = s * 1664525u + 1013904223u; return ((s >> 8) & 0xffff) / 65535.0f * 2.0f - 1.0f; }

void addFuse(Vec3 pos, float t, float size, int kind, float yaw, bool mine) {
    for (Fuse& f : gFuses) if (!f.used) { f = {pos, t, size, true, kind, yaw, mine}; return; }
}

// A rocket in flight: drawn as a missile, trailing engine smoke, lit by its motor.
struct Rocket { Vec3 from, to, dir; float t, flight, smokeT; bool hit, used, mine; };
Rocket gRockets[8];
const float kRocketSpeed = 45.0f;

// ---- health and multiplayer ----------------------------------------------------
// Health is ours in single player; in multiplayer the host's number is the
// truth and ours only follows it (mp.h). Every phone does its own fall and
// explosion damage to itself, and hit tests its own shots against the others.
mp::Session gMp;
// gMp is shared with the network thread (netThreadMain), which keeps answering
// while this thread is stuck loading a level or the app is in the background:
// before v16 the network only ran while frames were drawn, so a joining phone
// loading the map, or a host switching apps to share the address, went silent
// and got dropped. Every use of gMp holds this recursive lock.
pthread_mutex_t gMpMu;
pthread_once_t gMpOnce = PTHREAD_ONCE_INIT;
void initMpMu() {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&gMpMu, &a);
}
struct MpLock {
    MpLock() { pthread_once(&gMpOnce, initMpMu); pthread_mutex_lock(&gMpMu); }
    ~MpLock() { pthread_mutex_unlock(&gMpMu); }
};
uint64_t gUid;
float gHealth = dmg::kMaxHealth;  // single player
float gShownHealth = dmg::kMaxHealth;
float gHurt, gHurtHold;           // red overlay strength 0..0.7, and how long it holds
bool gRespawnAsked;
float gDeadT;
char gDeathText[96];

float gTagX[mp::kMaxPlayers + 1], gTagY[mp::kMaxPlayers + 1];
bool gTagOn[mp::kMaxPlayers + 1];

float currentHealth() { MpLock l; return gMp.active() ? gMp.localHealth() : gHealth; }
bool currentAlive() { MpLock l; return gMp.active() ? gMp.localAlive() : gHealth > 0; }
Vec3 bodyFeet() { return Vec3{gBody.x, gBody.y - gEye, gBody.z}; }

void resetHealth() {
    gHealth = gShownHealth = dmg::kMaxHealth;
    gHurt = gHurtHold = 0;
    gDead = gRespawnAsked = false;
    gDeadT = 0;
    gSpawnGrace = 2.0f;
    gDeathText[0] = 0;
}

void takeDamage(float amount, int cause) {
    MpLock l;
    if (amount <= 0 || gDead || !gActive) return;
    if (gMp.active()) { gMp.selfDamage(amount, cause, nowSec()); return; }  // nothing with PVP off
    gHealth -= amount;
    if (gHealth > 0) return;
    gHealth = 0;
    if (cause == dmg::FALL) snprintf(gDeathText, sizeof gDeathText, "You fell to your death");
    else if (cause == dmg::CRASH) snprintf(gDeathText, sizeof gDeathText, "You died in a crash");
    else snprintf(gDeathText, sizeof gDeathText, "You killed yourself (%s)", dmg::causeName(cause));
}

// Calls f(player, feet, yaw, pitch) for every other player, at their drawn position.
template <class F> void forOthers(F f) {
    MpLock l;
    if (!gMp.active()) return;
    double now = nowSec();
    for (int i = 1; i <= mp::kMaxPlayers; ++i) {
        mp::Player& p = gMp.players[i];
        if (!p.used || i == gMp.myId) continue;
        float feet[3], yaw, pitch;
        gMp.renderPose(p, now, feet, &yaw, &pitch);
        f(p, feet, yaw, pitch);
    }
}

// Nearest other player hit by a ray before `maxDist` (the wall it hits); 0 if none.
int rayHitPlayer(Vec3 o, Vec3 d, float maxDist, float* dist) {
    int best = 0;
    float bestT = maxDist;
    forOthers([&](mp::Player& p, float* feet, float, float) {
        if (!p.alive) return;
        float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
        float t = dmg::rayPlayer(oo, dd, feet, bestT);
        if (t >= 0 && t < bestT) { bestT = t; best = p.id; }
    });
    *dist = bestT;
    return best;
}

// Damage from an explosion we caused: to ourselves and to the others near it.
void explosionDamage(Vec3 pos, float size, int cause) {
    MpLock l;
    auto hurt = [&](Vec3 chest) {
        Vec3 d = {chest.x - pos.x, chest.y - pos.y, chest.z - pos.z};
        float dist = len(d);
        bool blocked = dist > 0.3f && ray(pos, norm(d), dist) < dist - 0.3f;
        return dmg::explosion(size, dist, blocked);
    };
    Vec3 me = bodyFeet();
    takeDamage(hurt(Vec3{me.x, me.y + 0.9f, me.z}), cause);
    double now = nowSec();
    forOthers([&](mp::Player& p, float* feet, float, float) {
        if (p.alive) gMp.hit(p.id, hurt(Vec3{feet[0], feet[1] + 0.9f, feet[2]}), cause, now);
    });
}

struct Aim { Vec3 eye, fwd, right, up, hit, muzzle; float dist; bool didHit; };

void finishAim(Aim& a) {
    a.dist = ray(a.eye, a.fwd, 200.0f);
    a.hit = add(a.eye, mul(a.fwd, a.dist));
    a.didHit = a.dist < 200.0f;
    // Same muzzle offset the engine's own gun uses.
    a.muzzle = add(add(a.eye, mul(a.right, 0.3f)), mul(a.up, -0.3f));
}

bool aim(Aim& a) {
    if (!gCam || !e_basis) return false;
    // Camera::basis returns right, up and FORWARD: the third vector is the
    // negated third row of the lookAt view matrix (which holds -forward).
    e_basis(gCam, &a.right, &a.up, &a.fwd);
    a.eye = camPos(gCam);
    finishAim(a);
    return true;
}

// Another player's aim, from their eye and view direction.
void aimFrom(const float eye[3], const float fwd[3], Aim& a) {
    a.eye = Vec3{eye[0], eye[1], eye[2]};
    a.fwd = norm(Vec3{fwd[0], fwd[1], fwd[2]});
    a.right = norm(Vec3{-a.fwd.z, 0.0f, a.fwd.x});
    a.up = Vec3{a.right.y * a.fwd.z - a.right.z * a.fwd.y, a.right.z * a.fwd.x - a.right.x * a.fwd.z,
                a.right.x * a.fwd.y - a.right.y * a.fwd.x};
    finishAim(a);
}

// The sledge lands as a very short engine bullet, so the engine picks the break
// sound for the material, throws debris and pushes loose objects; its hole is
// resized to sledge size in h_guardedCarve.
void sledgeLand(const Aim& a, bool mine) {
    MpLock l;
    if (!gApp) return;
    if (mine) {
        float pd;
        int who = rayHitPlayer(a.eye, a.fwd, fminf(a.dist, 2.6f), &pd);
        if (who) gMp.hit(who, dmg::bullet(dmg::SLEDGE, pd), dmg::SLEDGE, nowSec());
    }
    if (a.dist > 2.6f) return;
    if (mine) cs::kick(gShake, cs::SLEDGE_HIT);
    if (gProj && e_spawn) {
        Vec3 from = add(a.eye, mul(a.fwd, fmaxf(0.0f, a.dist - 0.4f)));
        gBulletTool = wv::SLEDGE;
        e_spawn(gProj, &from, &a.fwd, 5);
    } else if (e_carve) {
        int out = 0;
        e_carve(gApp, &a.hit, 0.5f, 0.42f, 0.3f, -1, true, &out);
    }
}

void sledgeHit() {
    Aim a;
    if (aim(a)) sledgeLand(a, true);
}

// Other players' sledge swings land a moment after the swing starts, like ours.
struct PendingSwing { Aim aim; float t; bool used; };
PendingSwing gSwings[8];

const Vec3 kMuzzleLight = {6.0f, 4.2f, 2.0f};

// One use of `tool` from aim `a`. `mine` is false when replaying another
// player's shot: the same bullets, holes, bombs and rockets, but no recoil,
// shake, hit tests or damage (the shooter's phone does those).
void fireAt(const Aim& a, int tool, bool mine, uint32_t seed) {
    MpLock l;
    // The light sits just ahead of the barrel so it lights the gun and the room.
    Vec3 flashAt = add(a.muzzle, mul(a.fwd, 0.6f));
    double now = nowSec();
    switch (tool) {
    case wv::SLEDGE:
        if (mine) {
            gSledgeDue = 0.14f;  // when the swing animation reaches the target
            cs::kick(gShake, cs::SLEDGE_SWING);
        } else {
            for (PendingSwing& s : gSwings) if (!s.used) { s = {a, 0.14f, true}; break; }
        }
        break;
    case wv::GUN: {
        if (e_playShot) e_playShot(gApp);
        Vec3 dir = norm(Vec3{a.hit.x - a.muzzle.x, a.hit.y - a.muzzle.y, a.hit.z - a.muzzle.z});
        if (gProj && e_spawn) e_spawn(gProj, &a.muzzle, &dir, 5);
        if (mine) {
            float pd;
            int who = rayHitPlayer(a.muzzle, dir, ray(a.muzzle, dir, 200.0f), &pd);
            if (who) gMp.hit(who, dmg::bullet(dmg::RIFLE, pd), dmg::RIFLE, now);
        }
        addTracer(a.hit, 0.09f, 0);
        addFlash(flashAt, kMuzzleLight, 7.0f, 0.07f);
        smoke(flashAt, 0.25f);
        gBulletTool = wv::GUN;
        if (mine) cs::kick(gShake, cs::RIFLE);
        break;
    }
    case wv::SHOTGUN: {
        if (e_playShot) e_playShot(gApp);
        Vec3 base = norm(Vec3{a.hit.x - a.muzzle.x, a.hit.y - a.muzzle.y, a.hit.z - a.muzzle.z});
        float dealt[mp::kMaxPlayers + 1] = {};
        uint32_t s = seed;
        for (int i = 0; i < 9; ++i) {
            float rx = seededRand(s) * 0.05f, ry = seededRand(s) * 0.05f;
            Vec3 dir = norm(add(base, add(mul(a.right, rx), mul(a.up, ry))));
            if (gProj && e_spawn) e_spawn(gProj, &a.muzzle, &dir, 5);
            float wall = ray(a.muzzle, dir, 120.0f);
            if (i < 5) addTracer(add(a.muzzle, mul(dir, wall)), 0.08f, 0);
            if (mine) {
                float pd;
                int who = rayHitPlayer(a.muzzle, dir, wall, &pd);
                if (who) dealt[who] += dmg::bullet(dmg::SHOTGUN, pd);
            }
        }
        for (int i = 1; i <= mp::kMaxPlayers; ++i) if (dealt[i] > 0) gMp.hit(i, dealt[i], dmg::SHOTGUN, now);
        addFlash(flashAt, mul(kMuzzleLight, 1.4f), 9.0f, 0.09f);
        smoke(flashAt, 0.5f);
        gBulletTool = wv::SHOTGUN;
        if (mine) cs::kick(gShake, cs::SHOTGUN);
        break;
    }
    case wv::PIPEBOMB:
    case wv::BOMB: {
        // Placed where you aim (up to 10 m), or dropped at your feet; either way it
        // settles onto the floor below if there is one close by (else it sticks to the wall).
        bool near = a.didHit && a.dist <= 10.0f;
        Vec3 at = near ? add(a.eye, mul(a.fwd, a.dist - 0.12f)) : a.eye;
        float probe = near ? 0.8f : kStand + 0.6f;
        float down = ray(at, Vec3{0, -1, 0}, probe);
        if (down < probe) at.y -= down - 0.01f;
        float yaw = atan2f(a.fwd.x, a.fwd.z);  // lies along the aim direction
        if (tool == wv::PIPEBOMB) addFuse(at, 3.0f, 0.75f, wv::PIPEBOMB, yaw, mine);
        else addFuse(at, 5.0f, 1.5f, wv::BOMB, yaw, mine);
        if (mine) cs::kick(gShake, cs::PLACE);
        break;
    }
    case wv::ROCKET: {
        if (e_playShot) e_playShot(gApp);
        Vec3 from = add(a.muzzle, mul(a.fwd, 0.5f));
        Vec3 d = {a.hit.x - from.x, a.hit.y - from.y, a.hit.z - from.z};
        float dist = len(d);
        for (Rocket& r : gRockets)
            if (!r.used) { r = {from, a.hit, norm(d), 0.0f, fmaxf(dist, 0.1f) / kRocketSpeed, 0.0f, a.didHit, true, mine}; break; }
        addFlash(flashAt, kMuzzleLight, 8.0f, 0.12f);
        smoke(from, 0.8f);
        if (mine) cs::kick(gShake, cs::ROCKET);
        break;
    }
    }
}

void fire(int tool) {
    MpLock l;
    Aim a;
    if (!gApp || !aim(a)) return;
    gRng = gRng * 1664525u + 1013904223u;
    uint32_t seed = gRng;
    fireAt(a, tool, true, seed);
    float eye[3] = {a.eye.x, a.eye.y, a.eye.z}, fwd[3] = {a.fwd.x, a.fwd.y, a.fwd.z};
    gMp.fire(tool, eye, fwd, seed, nowSec());
    gAnim.useT = 0;
    ++gFireCount;
}

void explosionAt(void* app, const Vec3& pos, float size, bool mine, int cause);

void updateRockets(void* app, float dt) {
    for (Rocket& r : gRockets) {
        if (!r.used) continue;
        r.t += dt;
        float u = fminf(1.0f, r.t / r.flight);
        Vec3 at = add(r.from, mul(Vec3{r.to.x - r.from.x, r.to.y - r.from.y, r.to.z - r.from.z}, u));
        // Engine smoke puffs every ~2.5 m, from just behind the motor.
        r.smokeT += dt;
        if (r.smokeT > 2.5f / kRocketSpeed) { r.smokeT = 0; smoke(add(at, mul(r.dir, -0.4f)), 0.6f); }
        if (u >= 1.0f) {
            r.used = false;
            if (r.hit) explosionAt(app, r.to, 1.0f, r.mine, dmg::ROCKET);
        }
    }
}

// Lights for this frame: muzzle flashes fading out, and each rocket's motor.
void carFireLights(FakeBridge* bridge);  // burning car hoods, with the cars below
void carHeadlights(FakeBridge* bridge);  // the driven car's lamps (the HUD's headlight button)
void h_stepFire(void* app) {
    o_stepFire(app);
    if (!gActive || !e_fireLight) return;
    FakeBridge bridge = {e_bridgeVtable, app};
    for (const Flash& f : gFlashes) {
        if (!f.used) continue;
        float k = 1.0f - f.age / f.life;
        Vec3 c = mul(f.color, k * k);
        e_fireLight(&bridge, &f.pos, &c, f.reach, 0.1f, 0.0f);
    }
    for (const Rocket& r : gRockets) {
        if (!r.used) continue;
        float u = fminf(1.0f, r.t / r.flight);
        Vec3 at = add(add(r.from, mul(Vec3{r.to.x - r.from.x, r.to.y - r.from.y, r.to.z - r.from.z}, u)), mul(r.dir, -0.4f));
        Vec3 c = {5.0f, 2.6f, 0.9f};
        e_fireLight(&bridge, &at, &c, 6.0f, 0.1f, 0.0f);
    }
    carFireLights(&bridge);
    carHeadlights(&bridge);
}

void h_integrate(void* particles, float dt) {
    gParticles = particles;
    snowFrame(particles, dt);
    o_integrate(particles, dt);
}

}  // namespace

#include "weapon_gl.h"
#include "upscale.h"

// ---- drivable vehicles --------------------------------------------------------
// car.h drives the engine's own cars: the chassis stays a dynamic voxel body
// (it collides, pushes debris and can be carved) on a ray-cast suspension that
// runs right before every Physics::step; the wheels are drawn only. The
// player sits in the car with a chase camera (driveFrame); hard hits carve the
// car and what it hit, on every phone in a multiplayer game.
#include "spawn.h"
#include "spawnmods.h"
#include "split_from.h"
void* gPhysScene;  // the SceneData Physics::step runs on (writable)
// What the engine dropped from the level it loaded (h_readCompressed, scene_meta.h): collide="false"
// shapes and the mod's vehicle settings; gMetaScene is that level's SceneData (h_expandVoxels).
meta::Scene gMeta;
void* gMetaScene;
namespace drv {
car::World gW;
// Bound by the load-time constructor, which can run before gW's own
// constructor clears gW.api: kept apart (no constructor) and copied in.
car::Api gApi;
void* gPhys;           // Physics the cars were found in
int gDrive = -1;       // car this player drives
int gNear = -1;        // drivable car within reach with a free seat (DRIVE / RIDE shown)
int gNearSeat;         // ...the seat it would be: 0 driver, 1 passenger
int gSeat;             // seat in gDrive: 0 drives, 1 rides along (no controls)
float gThrottle, gSteerIn;
bool gBrake;
double gInputAt = -1;  // when driveFrame last set the inputs
bool gStepped = true;  // a physics step ran since driveFrame last read the controls
float gCamPitchSign = 0, gCamYawSign = 0;
float gLastHeading;
struct Hit { car::V3 at; float radius; };
Hit gHits[8];
int gNHits;
struct CarHit { int car; float strength; };
CarHit gCarHits[4];
car::Spawner gSpawner;
struct SpawnReq { int tpl; float x, y, z, yaw; bool mine; };  // y: chassis height, or NAN to find the ground
SpawnReq gSpawnQ[4];
int gNSpawnQ;
const char* gSpawnMsg = "";  // why the last spawn from this phone failed ("" if it did not)
double gSpawnMsgAt = -1;
int gNCarHits;

car::V3 v(Vec3 a) { return car::v3(a.x, a.y, a.z); }
Vec3 w(car::V3 a) { return Vec3{a.x, a.y, a.z}; }
float wrapPi(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}
bool apiReady() {
    gW.api = gApi;
    gW.meta = &gMeta;
    return gW.api.ray && gW.api.velAt && gW.api.impulse && gW.api.wake && gW.api.gridBuild;
}

// A new level reuses nothing we changed: the first wheel we unpinned is pinned again.
bool stale(const void* scene) {
    if (!gW.n) return false;
    car::Span wv = car::span(scene, car::kSdWheels);
    const car::Wheel& w0 = gW.cars[0].w[0];
    if (w0.rec < 0) return false;  // a map mod's car: level loads are seen by h_physBuild
    if ((size_t)w0.rec >= wv.n(car::kWheelSz)) return true;
    return *(const int*)(wv.b + (size_t)w0.rec * car::kWheelSz + 0x68) != -1;
}

// Map mod settings (mod.json map.vehicles / map.solid) for the level the menu is
// starting (FpModWeather), applied when that level is loaded (Physics::build,
// called only by App::loadLevel). A later load of a level with the same number of
// bodies (a restart) keeps them; any other level gets none.
struct ModLevel {
    int nVeh = 0;
    int veh[car::kMaxCars][1 + car::kMaxWheels] = {};
    int wheels[car::kMaxCars] = {};
    bool solid = false;
};
ModLevel gNextMod;
bool gNextFresh = false;   // set by FpModWeather, taken by the next level load
size_t gModBodies = 0;     // body count of the level it was applied to
unsigned gLevelGen = 0, gLevelSeen = 0;
bool gSolidActive = false;  // the base (body 0) of this level never splits

void applyLevel(void* scene) {
    size_t nb = car::span(scene, car::kSdBodies).n(car::kBodySz);
    bool use = gNextFresh || (gModBodies && nb == gModBodies);
    if (gNextFresh) gModBodies = nb;
    gNextFresh = false;
    gW.builtFor = nullptr;
    gW.n = 0;
    gDrive = gNear = -1;
    gW.nMod = 0;
    gSolidActive = use && gNextMod.solid;
    bmapg::levelLoaded(use);  // a map mod's BeamNG mesh (map.mesh), or none
    if (!use) return;
    for (int i = 0; i < gNextMod.nVeh; ++i) {
        bool ok = true;
        for (int k = 0; k <= gNextMod.wheels[i]; ++k) ok = ok && (size_t)gNextMod.veh[i][k] < nb;
        if (!ok) continue;
        memcpy(gW.mod[gW.nMod], gNextMod.veh[i], sizeof gW.mod[0]);
        gW.modWheels[gW.nMod++] = gNextMod.wheels[i];
    }
    LOG("map mod level: %d vehicles listed, solid base %d", gW.nMod, gSolidActive ? 1 : 0);
}

// Right before Physics::step: inputs, other phones' cars, suspension.
void before(void* phys, void* scene, float dt) {
    if (!apiReady() || !scene || !phys) return;
    if (gLevelSeen != gLevelGen) { gLevelSeen = gLevelGen; applyLevel(scene); }
    if (phys != gPhys || stale(scene)) { gW.builtFor = nullptr; gW.n = 0; gDrive = gNear = -1; }
    gPhys = phys;
    if (car::init(gW, scene, phys)) LOG("vehicles: %d", gW.n);
    if (gDrive >= gW.n) gDrive = -1;
    double now = nowSec();
    for (int i = 0; i < gW.n; ++i) {
        car::Car& c = gW.cars[i];
        c.remote = false;
        c.throttle = c.steerIn = 0;
        c.brake = false;
        c.handbrake = c.drivable;
    }
    if (gDrive >= 0 && gSeat == 0) {
        car::Car& c = gW.cars[gDrive];
        bool fresh = now - gInputAt < 0.3;  // no input (paused, menu): coast to a stop
        c.throttle = fresh ? gThrottle : 0;
        c.steerIn = fresh ? gSteerIn : 0;
        c.brake = fresh && gBrake;
        c.handbrake = !fresh;
    }
    {
        MpLock l;
        if (gMp.active()) {
            for (int i = 1; i <= mp::kMaxPlayers; ++i) {
                const mp::Player& p = gMp.players[i];
                if (!p.used || i == gMp.myId || p.car < 0 || p.car >= gW.n || p.seat != 0 || (p.car == gDrive && gSeat == 0)) continue;
                car::Car& c = gW.cars[p.car];
                float ahead = (float)fmin(0.5, fmax(0.0, now - p.carAt));  // their pose, extrapolated to now
                c.remote = true;
                c.rVel = car::v3(p.carVel[0], p.carVel[1], p.carVel[2]);
                c.rPos = car::add(car::v3(p.carPos[0], p.carPos[1], p.carPos[2]), car::scl(c.rVel, ahead));
                c.rQ = car::qnorm(car::Q{p.carQ[0], p.carQ[1], p.carQ[2], p.carQ[3]});
                c.rSteer = p.carSteer;
            }
        }
    }
    car::substep(gW, scene, phys, dt);
    gStepped = true;
}

// Right after it: wheels follow, and hard hits are queued for carving.
void after(void* phys, void* scene, float dt) {
    if (!gW.n || phys != gPhys) return;
    car::visuals(gW, scene);
    car::snapTemplates(gSpawner, gW, scene);  // the level's cars as they are at load, for the spawn menu
    car::Crash cr[4];
    int n = car::crashes(gW, scene, phys, dt, cr, 4);
    bool online;
    { MpLock l; online = gMp.active(); }
    for (int i = 0; i < n; ++i)  // our car's hits hurt it and us (applied in carFrame, outside the step)
        if (!gW.cars[cr[i].car].remote && cr[i].car == gDrive && gSeat == 0 && gNCarHits < 4) gCarHits[gNCarHits++] = {cr[i].car, cr[i].strength};
    for (int i = 0; i < n && gNHits < 8; ++i) {
        // Online, each phone carves for its own car and tells the others.
        if (gW.cars[cr[i].car].remote || (online && cr[i].car != gDrive)) continue;
        float r = car::clampf(0.3f + 0.045f * cr[i].strength, 0.35f, 1.2f);
        gHits[gNHits++] = {car::add(cr[i].point, car::scl(cr[i].dir, 0.15f)), r};
    }
}

void carveAt(car::V3 at, float r) {
    if (!e_carve || !gApp) return;
    Vec3 p = w(at);
    int out = 0;
    e_carve(gApp, &p, r, r * 0.8f, r * 0.55f, -1, true, &out);
}

// Once a frame, outside the physics step.
void carveHits() {
    int n = gNHits;
    gNHits = 0;
    for (int i = 0; i < n; ++i) {
        carveAt(gHits[i].at, gHits[i].radius);
        if (gDrive >= 0) cs::kick(gShake, cs::SLEDGE_HIT);
        MpLock l;
        float p[3] = {gHits[i].at.x, gHits[i].at.y, gHits[i].at.z};
        gMp.carve(p, gHits[i].radius, nowSec());
    }
}

// ---- seats --------------------------------------------------------------------
// The pickup and the semi seat two: whoever gets in first drives, the second
// rides along with no controls. The loader seats one. Other phones say which
// car and seat their player is in; if two phones take the same seat at once,
// the lower player id keeps it.
int otherIn(int car, int seat) {  // id of another player in that seat, 0 if free
    MpLock l;
    if (!gMp.active()) return 0;
    for (int i = 1; i <= mp::kMaxPlayers; ++i) {
        const mp::Player& p = gMp.players[i];
        if (p.used && i != gMp.myId && p.car == car && p.seat == seat) return i;
    }
    return 0;
}
int freeSeat(int car) {
    if (car < 0 || car >= gW.n) return -1;
    if (!otherIn(car, 0)) return 0;
    if (gW.cars[car].seats > 1 && !otherIn(car, 1)) return 1;
    return -1;
}
// Our seat after a clash with another phone, -1 when there is none left for us.
int keepSeat() {
    int me;
    { MpLock l; me = gMp.active() ? gMp.myId : 0; }
    int o = otherIn(gDrive, gSeat);
    if (!o || o > me) return gSeat;
    if (gSeat == 0 && gW.cars[gDrive].seats > 1 && !otherIn(gDrive, 1)) return 1;
    return -1;
}

// ---- damage, fire, explosion ----------------------------------------------------
car::V3 hoodPos(const void* scene, const car::Car& c) {
    car::V3 size = car::sub(c.boxHi, c.boxLo);
    car::V3 l = car::v3(0.5f * (c.boxLo.x + c.boxHi.x), c.boxLo.y + 0.6f * size.y, c.boxLo.z + 0.15f * size.z);  // front is -z
    return car::add(car::chassisPos(scene, c), car::rot(car::chassisQ(scene, c), l));
}

// A hit our car took (strength: m/s lost), or one another phone reports for its car.
void carHit(int ci, float strength, float healthAfter, bool burning, bool mine) {
    if (ci < 0 || ci >= gW.n) return;
    car::Car& c = gW.cars[ci];
    c.health = fmaxf(0.0f, fminf(c.health, healthAfter));
    if (burning && c.burning < 0) { c.burning = 0; c.fireMine = mine; }
    if (gDrive == ci) {  // driver and passenger are both hurt
        takeDamage(dmg::crash(strength), dmg::CRASH);
        cs::kick(gShake, cs::SLEDGE_HIT);
    }
}

// The car's state changes at once; the blast itself (App::explode and its
// damage) runs in the game's frame update, outside the physics step.
struct Boom { car::V3 at; bool mine; };
Boom gBooms[4];
int gNBooms;
void explodeCar(int ci, car::V3 at, bool mine) {
    car::Car& c = gW.cars[ci];
    c.burning = -1;
    c.fireMine = false;
    c.health = 0;
    if (gNBooms < 4) gBooms[gNBooms++] = {at, mine};
    if (!mine) return;
    MpLock l;
    float a[4] = {at.x, at.y, at.z, 0};
    gMp.carEvent(mp::EV_CARBOOM, ci, a, nowSec());
}
void flushBooms(void* app) {
    int n = gNBooms;
    gNBooms = 0;
    for (int i = 0; i < n && app; ++i) explosionAt(app, w(gBooms[i].at), dmg::kCarExplosion, gBooms[i].mine, dmg::CAR);
}

// ---- spawn menu -----------------------------------------------------------------
// The renderer the engine draws with (App::carve picks it the same way):
// Es2Scene when the flag is set, else VoxelRenderer. App offsets per ABI.
#if defined(__aarch64__) || defined(__x86_64__)
const size_t kAppUseEs2 = 0x2b71, kAppEs2 = 0x1838, kAppVoxR = 0x15f8;
#elif defined(__arm__)
const size_t kAppUseEs2 = 0x21d1, kAppEs2 = 0x1468, kAppVoxR = 0x12a0;
#else
const size_t kAppUseEs2 = 0x2191, kAppEs2 = 0x1444, kAppVoxR = 0x1280;
#endif
typedef void (*AddShapesFn)(void* renderer, const void* scene, const void* shapes);
AddShapesFn e_es2AddShapes, e_voxAddShapes;

const char* spawnName(int ti) {
    if (ti < 0 || ti >= gSpawner.n) return "";
    const car::Car& c = gW.cars[gSpawner.t[ti].car];
    if (c.n >= 6) return "Semi truck";
    if (c.seats == 1) return "Front loader";
    return "Pickup";
}

// Where a new car goes: in front of the player, facing the way they look, on
// the ground, with room for it up to the first wall. False if there is none.
bool spawnSpot(int ti, Vec3 feet, Vec3 fwd, float* x, float* z, float* yaw) {
    const car::Car& c = gW.cars[gSpawner.t[ti].car];
    float halfLen = 0.5f * (c.boxHi.z - c.boxLo.z), halfW = 0.5f * (c.boxHi.x - c.boxLo.x);
    Vec3 f = norm(Vec3{fwd.x, 0, fwd.z});
    if (len(f) < 0.5f) return false;
    Vec3 eye = {feet.x, feet.y + 1.2f, feet.z};
    float clear = ray(eye, f, 30.0f);
    float d = fminf(halfLen + 3.0f, clear - halfLen - 0.5f);
    if (d < halfW + 1.2f) return false;
    *x = feet.x + f.x * d;
    *z = feet.z + f.z * d;
    *yaw = atan2f(-f.x, -f.z);  // the car's forward is its -z
    return true;
}

// Make queued cars, outside the physics step (from the game's frame update).
void flushSpawns(void* app) {
    int n = gNSpawnQ;
    gNSpawnQ = 0;
    void* scene = (void*)gPhysScene;
    if (!scene || !gPhys || !app) return;
    for (int i = 0; i < n; ++i) {
        const SpawnReq& r = gSpawnQ[i];
        if (r.tpl < 0 || r.tpl >= gSpawner.n) continue;
        const car::Car& src = gW.cars[gSpawner.t[r.tpl].car];
        float lowest = 0;
        for (int k = 0; k < src.n; ++k) lowest = fminf(lowest, src.w[k].local.y - src.w[k].radius);
        car::V3 at = car::v3(r.x, r.y, r.z);
        if (!(r.y == r.y)) {  // ours: on the ground below the spot
            Vec3 top = {r.x, bodyFeet().y + 4.0f, r.z};
            float down = ray(top, Vec3{0, -1, 0}, 12.0f);
            if (down >= 12.0f) { gSpawnMsg = "No ground there"; gSpawnMsgAt = nowSec(); continue; }
            at.y = top.y - down - lowest + 0.1f;
        }
        int shapes[1 + car::kMaxWheels], nNew = 0;
        int ci = car::spawnCar(gSpawner, gW, scene, gPhys, r.tpl, at, r.yaw, shapes, &nNew);
        if (ci < 0) { if (r.mine) { gSpawnMsg = "Too many cars"; gSpawnMsgAt = nowSec(); } continue; }
        LOG("spawned %s as car %d (%d shapes)", spawnName(r.tpl), ci, nNew);
        // Drawn from now on: the renderer gets the new shapes.
        const int* sv[3] = {shapes, shapes + nNew, shapes + nNew};
        bool es2 = *((unsigned char*)app + kAppUseEs2) != 0;
        if (es2 && e_es2AddShapes) e_es2AddShapes((char*)app + kAppEs2, scene, sv);
        if (!es2 && e_voxAddShapes) e_voxAddShapes((char*)app + kAppVoxR, scene, sv);
        if (r.mine) {
            gSpawnMsg = "";
            MpLock l;
            float a[4] = {at.x, at.y, at.z, r.yaw};
            gMp.carEvent(mp::EV_CARSPAWN, r.tpl, a, nowSec());
        }
    }
}

// After each physics step: our car's hits, the burning hoods, explosions.
void carFrame(float dt) {
    const void* scene = gPhysScene;
    int n = gNCarHits;
    gNCarHits = 0;
    if (!scene || !gW.n) return;
    for (int i = 0; i < n; ++i) {
        car::Car& c = gW.cars[gCarHits[i].car];
        float s = gCarHits[i].strength;
        float health = fmaxf(0.0f, c.health - dmg::carWear(s));
        bool fire = c.burning >= 0 || (s >= dmg::kCarFireStrength && c.health > 0);
        carHit(gCarHits[i].car, s, health, fire, true);
        MpLock l;
        float a[4] = {s, health, fire ? 1.0f : 0.0f, 0};
        gMp.carEvent(mp::EV_CARHIT, gCarHits[i].car, a, nowSec());
    }
    for (int i = 0; i < gW.n; ++i) {
        car::Car& c = gW.cars[i];
        if (c.burning < 0) continue;
        c.burning += dt;
        car::V3 hood = hoodPos(scene, c);
        if (gParticles && e_spawnFlame) {
            const char* pb = car::physBody(gPhys, c.chassis);
            Vec3 vel = pb ? w(car::rd3(pb + car::kPbVel)) : Vec3{0, 0, 0};
            for (int k = 0; k < 2; ++k) {
                Vec3 p = {hood.x + ((gRng = gRng * 1664525u + 1013904223u) >> 8) / 16777216.0f * 0.6f - 0.3f, hood.y,
                          hood.z + ((gRng = gRng * 1664525u + 1013904223u) >> 8) / 16777216.0f * 0.6f - 0.3f};
                e_spawnFlame(gParticles, &p, &vel, fminf(1.0f, 0.4f + c.burning * 0.15f));
            }
        }
        if (fmodf(c.burning, 0.2f) < dt) smoke(w(car::add(hood, car::v3(0, 0.4f, 0))), 0.5f);
        if (c.fireMine && c.burning >= dmg::kCarFireTime) explodeCar(i, hood, true);
        else if (!c.fireMine && c.burning > dmg::kCarFireTime + 3.0f) c.burning = -1;  // its phone left
    }
}
}  // namespace drv

namespace {
void carFireLights(FakeBridge* bridge) {
    if (!gPhysScene) return;
    for (int i = 0; i < drv::gW.n; ++i) {
        const car::Car& c = drv::gW.cars[i];
        if (c.burning < 0) continue;
        Vec3 at = drv::w(car::add(drv::hoodPos(gPhysScene, c), car::v3(0, 0.3f, 0)));
        float flicker = 0.8f + 0.2f * sinf(c.burning * 23.0f) * sinf(c.burning * 7.0f);
        Vec3 col = {5.0f * flicker, 2.2f * flicker, 0.6f * flicker};
        e_fireLight(bridge, &at, &col, 7.0f, 0.2f, 0.0f);
    }
}
}  // namespace
int gSbDrive = -1;  // the soft-body car the player drives (native/softbody_glue.h), or -1
double gSbStepAt;   // when the last physics step ran
// In a car: one of the level's (drv::gDrive) or a soft-body one.
bool gDriving() { return drv::gDrive >= 0 || gSbDrive >= 0; }
#include "fx_gl.h"
#include "line_gl.h"
#include "snow_particles.h"

// ---- snow (map mods with "weather": {"snow": a}) ------------------------------
// Flakes are the engine's own particles (snow_particles.h): drawn, lit, fogged
// and hidden behind walls by its particle renderer. Spawned around the eye
// once per engine frame, from the particle integrate hook.
float gSnowAmount = 0;   // falling snow of the map mod being played (0: none)
float gSnowCarry = 0;
uint32_t gSnowSeed = 12345;
typedef int (*ParticleSpawnFn)(void*, int, const void*, const Vec3*, const Vec3*, float, int);
ParticleSpawnFn e_particleSpawn;

void snowFrame(void* particles, float dt) {
    if (gSnowAmount <= 0 || !particles || !e_particleSpawn || !gCam || !gScene || !(dt > 0) || dt > 0.25f) return;
    static snowp::Params prm;
    static float prmFor = -1;
    if (prmFor != gSnowAmount) { prm = snowp::params(gSnowAmount); prmFor = gSnowAmount; }
    Vec3 e = camPos(gCam);
    snowp::V3 eye = {e.x, e.y, e.z};
    auto cast = [](snowp::V3 o, snowp::V3 d, float m) { return ray(Vec3{o.x, o.y, o.z}, Vec3{d.x, d.y, d.z}, m); };
    int n = snowp::perFrame(gSnowAmount, dt, gSnowCarry);
    for (int i = 0; i < n; ++i) {
        snowp::V3 p, v;
        float life;
        if (!snowp::spawnOne(cast, eye, gSnowSeed, &p, &v, &life)) continue;
        Vec3 pp = {p.x, p.y, p.z}, vv = {v.x, v.y, v.z};
        e_particleSpawn(particles, snowp::kSystem, &prm, &pp, &vv, life, snowp::kSprite);
    }
}

namespace {

// native/softbody_glue.h (included further down, after h_readAsset)
namespace sbg {
inline void frame(void* phys, void* sc, float dt);
inline bool chaseCam(float dt);
inline void flush(void* app);
inline void explode(const Vec3& at, float size);
inline bool driveFrame(void* cam, float lx, float ly, bool up, bool down, bool fast, double dt, bool* tap);
inline void camModeRead();
inline void setCamMode(int m);
inline bool hasEye();
inline void drawDeferred(const void* cam, int w, int h, float fov, const void* stable, const void* old);
inline void drawForward(const void* vp, const void* light);
}  // namespace sbg
namespace bmapg {
inline void drawDeferred(const void* cam, int w, int h, float fov, const void* stable, const void* old);
inline void drawForward(const void* vp, const void* light);
}  // namespace bmapg
// native/shadowmap_gl.h through smapg (further down, after softbody_glue.h)
namespace smapg {
inline void frame(const void* cam, int w, int h, float fov, const void* stable);
}  // namespace smapg
// native/daylight_glue.h: the time of day, every frame at the swap
namespace sky {
inline void frame();
}  // namespace sky

// ---- FIRE button and touch routing ----------------------------------------
int gWinW, gWinH;
unsigned gDrawnFrame = ~0u;

float uiScale() {
    if (gWinW <= 0 || gWinH <= 0) return 1.0f;
    return (float)gWinW / gWinH > 1.7778f ? gWinH / 1080.0f : gWinW / 1920.0f;
}

TouchGeom gUp, gFast, gStick, gDownG;  // gStick: the move stick's base (x, y; r unused)
bool gHaveUp, gHaveFast, gHaveStick, gHaveDown, gInOverlay;
float gTouchAlpha = 1.0f;
// Native buttons in window pixels; r == 0 when not shown.
enum { BTN_FIRE = 1, BTN_SWAP = 2, BTN_CHAT = 3, BTN_DRIVE = 4, BTN_LEFT = 5, BTN_RIGHT = 6, BTN_KEY0 = 7 };
struct Circle { float x, y, r; };
Circle gBtn[7];  // by button: FIRE, SWAP, and at the wheel the steering < and >
Circle gEngBtn[3];  // the engine's JUMP, CROUCH and >> in window pixels (no grab starts there)
tr::Router gRouter;
// The HUD's Chat button (window pixels), set by Lua each frame it is drawn.
// Its fingers are ours: in the left half they would otherwise also drive the
// movement stick, and the engine's single UI pointer could miss the tap.
float gChatRect[4];
double gChatRectAt = -1;
bool gChatTap;
double gChatTapAt;
// The HUD's DRIVE / EXIT button, claimed the same way.
float gDriveRect[4];
double gDriveRectAt = -1;
bool gDriveTap;
// The driving HUD's controls (hud.lua fpDriveHud: steering, pedals, handbrake, horn, engine, camera, lights,
// the gear + / -, the indicator lamps and hazard of its warning-light bar, and its row of tools: recover,
// photo, map, repair) in window pixels, set by Lua every frame they are drawn; their fingers are ours,
// like the DRIVE button's.
enum { HUD_LEFT, HUD_RIGHT, HUD_GAS, HUD_BRAKE, HUD_HBRAKE, HUD_HORN, HUD_ENGINE, HUD_CAMERA, HUD_LIGHTS, HUD_UP,
       HUD_DOWN, HUD_SIGL, HUD_SIGR, HUD_HAZARD, HUD_RECOVER, HUD_PHOTO, HUD_MAP, HUD_REPAIR, kHudCtls };
const char* const kHudCtlNames[kHudCtls] = {"left", "right", "gas", "brake", "handbrake", "horn", "engine", "camera", "lights",
                                            "up", "down", "sigleft", "sigright", "hazard", "recover", "photo", "map", "repair"};
const int BTN_HUD0 = 20;
struct HudCtl { float r[4]; double at = -1; };
HudCtl gHudCtl[kHudCtls];
bool gHudTap[kHudCtls];  // pressed since the car last looked (the engine and camera buttons)
bool hudShown(int i) { return gHudCtl[i].at >= 0 && nowSec() - gHudCtl[i].at < 0.3; }
bool hudHeld(int i) { return hudShown(i) && gRouter.held(BTN_HUD0 + i); }
// The HUD draws the pedals: the engine's own buttons (JUMP, CROUCH, >>) are hidden and do nothing in a car.
bool hudDriving() { return hudShown(HUD_GAS); }
bool hudTap(int i) { bool t = gHudTap[i] && hudShown(i); gHudTap[i] = false; return t; }
float steerInput() {
    return (gRouter.held(BTN_RIGHT) || hudHeld(HUD_RIGHT) ? 1.0f : 0.0f) - (gRouter.held(BTN_LEFT) || hudHeld(HUD_LEFT) ? 1.0f : 0.0f);
}
// Chase camera distance (the HUD's camera button): normal, far, close.
const float kChaseScale[4] = {1.0f, 1.45f, 0.7f, 1.0f};  // v93: 3 is inside a soft-body car (sbg::chaseCam; the engine's cars: the normal chase)
int gChaseMode;
// The car's lights (the HUD's headlight button: 0 off, 1 low, 2 high beam) and indicators (0 off, 1 left,
// 2 right, 3 hazard) blinking from gSignalAt; both off again once the player is out of the car.
int gLights, gSignal;
double gSignalAt;
bool gBlinkWas;
const double kBlinkPeriod = 0.8;
bool blinkOn() { return gSignal != 0 && fmod(nowSec() - gSignalAt, kBlinkPeriod) < kBlinkPeriod * 0.5; }
// What the driving HUD shows (FpDriveInfo); rpm < 0 where it is not known (the engine's own cars).
struct DriveInfo {
    float kmh = 0, rpm = -1, maxRpm = 0, redRpm = 0, health = 100;
    float boost = 0, temp = 90, fuel = 1;  // intake pressure (bar over the air's), coolant (C), tank 0-1
    char gear[4] = "";
    bool engine = true, engineCtl = false, burning = false, handbrake = false, abs = false, manual = false;
    bool soft = false;   // a soft-body car: recover, repair and the gear + / - work
    // body damage 0..1 as BeamNG's damage app splits it: front, middle and rear, left and right
    float zone[6] = {};  // FL, FR, ML, MR, RL, RR
    int wheel[4] = {};   // 0 sound, 1 damaged, 2 broken: front left, front right, rear left, rear right
};
// The HUD's buttons for keys mod scripts read (E, F...), claimed the same way; held, or tapped
// since the scripts' last frame, they are those keys (gModKeys).
const int kKeyBtns = 6;
struct KeyBtn { float r[4]; double at = -1; int key = -1; bool tap = false; };
KeyBtn gKeyBtn[kKeyBtns];
int classifyKey(float x, float y) {
    double now = nowSec();
    for (int i = 0; i < kKeyBtns; ++i) {
        const KeyBtn& b = gKeyBtn[i];
        if (b.key >= 0 && b.at >= 0 && now - b.at < 0.3 && x >= b.r[0] && x <= b.r[2] && y >= b.r[1] && y <= b.r[3]) return BTN_KEY0 + i;
    }
    return 0;
}

// Pointer indices the engine is allowed to see for the event being processed.
struct Filtered { const AInputEvent* ev; int n; int map[16]; int32_t action; } gF;

int classifyTouch(float x, float y) {
    if (!gActive) return 0;
    if (gChatRectAt >= 0 && nowSec() - gChatRectAt < 0.3 && x >= gChatRect[0] && x <= gChatRect[2] && y >= gChatRect[1] && y <= gChatRect[3])
        return BTN_CHAT;
    if (gDriveRectAt >= 0 && nowSec() - gDriveRectAt < 0.3 && x >= gDriveRect[0] && x <= gDriveRect[2] && y >= gDriveRect[1] && y <= gDriveRect[3])
        return BTN_DRIVE;
    for (int i = 0; i < kHudCtls; ++i) {
        const HudCtl& c = gHudCtl[i];
        if (hudShown(i) && x >= c.r[0] && x <= c.r[2] && y >= c.r[1] && y <= c.r[3]) return BTN_HUD0 + i;
    }
    if (int k = classifyKey(x, y)) return k;
    for (int b = BTN_FIRE; b <= BTN_RIGHT; ++b) {
        const Circle& c = gBtn[b];
        float dx = x - c.x, dy = y - c.y, r = c.r * 1.15f;
        if (c.r > 0 && dx * dx + dy * dy <= r * r) return b;
    }
    return 0;
}

void selectNextTool() {
    gAnim.want = gAnim.want % wv::COUNT + 1;
}

void recordTouches(const AInputEvent* ev);

// Where a finger held still may grab: the look side, below the weapon bar, off the engine's
// own buttons (ours capture their fingers in gRouter).
bool grabArea(float x, float y) {
    if (gWinW <= 0 || gWinH <= 0) return true;  // no window yet (desktop harness)
    if (x < 0.45f * gWinW || y < 0.13f * gWinH) return false;
    for (const Circle& c : gEngBtn) {
        float dx = x - c.x, dy = y - c.y, r = c.r * 1.2f;
        if (c.r > 0 && dx * dx + dy * dy <= r * r) return false;
    }
    return true;
}

// Fingers that may start a grab (grab.h); the holding finger lifting lets go.
void trackPresses(int32_t action, int count, const int32_t* ids, const float* xs, const float* ys) {
    int masked = action & AMOTION_EVENT_ACTION_MASK;
    int idx = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    float slop = gWinW > 0 && gWinH > 0 ? gb::kPressSlop * (float)(gWinW < gWinH ? gWinW : gWinH) : 20.0f;
    if (masked == AMOTION_EVENT_ACTION_DOWN) { gPresses.clear(); idx = 0; }
    if ((masked == AMOTION_EVENT_ACTION_DOWN || masked == AMOTION_EVENT_ACTION_POINTER_DOWN) && idx < count &&
        gRouter.find(ids[idx]) < 0 && grabArea(xs[idx], ys[idx]))
        gPresses.down(ids[idx], xs[idx], ys[idx], gGrabClock);
    for (int i = 0; i < count; ++i) gPresses.move(ids[i], xs[i], ys[i], slop);
    if (masked == AMOTION_EVENT_ACTION_UP || masked == AMOTION_EVENT_ACTION_CANCEL) {
        gPresses.clear();
        gGrab.body = -1;
    } else if (masked == AMOTION_EVENT_ACTION_POINTER_UP && idx < count) {
        gPresses.up(ids[idx]);
        if (ids[idx] == gGrab.pointer) gGrab.body = -1;
    }
}

// Returns false when the event should be swallowed entirely.
bool routeTouch(const AInputEvent* ev) {
    gF.ev = nullptr;
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) return true;
    if (!(AInputEvent_getSource(ev) & AINPUT_SOURCE_TOUCHSCREEN)) return true;
    recordTouches(ev);
    // Dead or typing: our buttons are hidden; the engine gets the touches, walk() ignores them.
    if (gUiCapture || gDead) { gRouter.clear(); gFireHeld = false; gPresses.clear(); gGrab.body = -1; return true; }
    // Piloting a mod's drone: only the mod's key buttons are ours; the stick and the look drag
    // stay the engine's (modStick passes them on).
    bool pilot = gScriptPilot;
    if (pilot) { gPresses.clear(); gGrab.body = -1; }
    int count = (int)AMotionEvent_getPointerCount(ev);
    if (count > 16) count = 16;
    int32_t ids[16];
    float xs[16], ys[16];
    for (int i = 0; i < count; ++i) {
        ids[i] = AMotionEvent_getPointerId(ev, i);
        xs[i] = AMotionEvent_getX(ev, i);
        ys[i] = AMotionEvent_getY(ev, i);
    }
    tr::Result r = tr::route(gRouter, AMotionEvent_getAction(ev), count, ids, xs, ys, pilot ? classifyKey : classifyTouch);
    if (!pilot) trackPresses(AMotionEvent_getAction(ev), count, ids, xs, ys);
    gFireHeld = gRouter.held(BTN_FIRE);
    if (!gFireHeld) gFireBlock = false;
    if (r.pressed >= BTN_KEY0 && r.pressed < BTN_KEY0 + kKeyBtns) gKeyBtn[r.pressed - BTN_KEY0].tap = true;
    if (r.pressed == BTN_FIRE) {
        if (gGrab.body >= 0) { gGrab.throwReq = true; gFireBlock = true; }  // holding: FIRE is THROW
        else gFirePending = true;  // a quick tap still fires once
    }
    if (r.pressed == BTN_SWAP) selectNextTool();
    if (r.pressed == BTN_CHAT) { gChatTap = true; gChatTapAt = nowSec(); }
    if (r.pressed == BTN_DRIVE) gDriveTap = true;
    if (r.pressed >= BTN_HUD0 && r.pressed < BTN_HUD0 + kHudCtls) gHudTap[r.pressed - BTN_HUD0] = true;
    if (r.swallow) return false;  // only our buttons' fingers: the engine never sees it
    if (r.remapped) {
        gF.ev = ev;
        gF.n = r.n;
        memcpy(gF.map, r.map, sizeof gF.map);
        gF.action = r.action;
    }
    return true;
}

size_t mapIdx(const AInputEvent* ev, size_t i) {
    return (ev == gF.ev && (int)i < gF.n) ? (size_t)gF.map[i] : i;
}


// ---- raw touches for the on-screen keyboard ---------------------------------
// The engine's UI buttons follow a single pointer and never see fingers that its
// touch controls (stick, jump...) claim, so keys under those areas, or a second
// finger pressed before the first lifted, were lost. The keyboard reads every
// finger-down from here instead (FpUiTouches) and hit-tests its own keys.
struct RawTouch { int32_t id; float x, y; };
RawTouch gTaps[16], gHeldTouches[10];
int gNTaps, gNHeldTouches;
void* gUiPtr;  // the Ui of the latest frame, to map pixels to UI units

void recordTouches(const AInputEvent* ev) {
    int32_t a = AMotionEvent_getAction(ev);
    int act = a & AMOTION_EVENT_ACTION_MASK;
    int idx = (a & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    int count = (int)AMotionEvent_getPointerCount(ev);
    if ((act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_POINTER_DOWN) && idx < count && gNTaps < 16) {
        gTaps[gNTaps++] = {AMotionEvent_getPointerId(ev, idx), AMotionEvent_getX(ev, idx), AMotionEvent_getY(ev, idx)};
    }
    gNHeldTouches = 0;
    if (act == AMOTION_EVENT_ACTION_UP || act == AMOTION_EVENT_ACTION_CANCEL) return;
    for (int i = 0; i < count && gNHeldTouches < 10; ++i) {
        if (act == AMOTION_EVENT_ACTION_POINTER_UP && i == idx) continue;
        gHeldTouches[gNHeldTouches++] = {AMotionEvent_getPointerId(ev, i), AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i)};
    }
}

// Window pixels -> root UI units (inverse of Ui::toPixel's affine map).
void pixelToUi(float px, float py, float* ux, float* uy) {
    if (gUiPtr && e_toPixel) {
        float ox, oy, ax, ay, bx, by;
        e_toPixel(gUiPtr, 0, 0, &ox, &oy);
        e_toPixel(gUiPtr, 1, 0, &ax, &ay);
        e_toPixel(gUiPtr, 0, 1, &bx, &by);
        float m00 = ax - ox, m10 = ay - oy, m01 = bx - ox, m11 = by - oy;
        float det = m00 * m11 - m01 * m10;
        if (fabsf(det) > 1e-9f) {
            float dx = px - ox, dy = py - oy;
            *ux = (m11 * dx - m01 * dy) / det;
            *uy = (-m10 * dx + m00 * dy) / det;
            return;
        }
    }
    float s = uiScale();
    *ux = px / s;
    *uy = py / s;
}

// ---- clipboard ----------------------------------------------------------------
// Through JNI on the NativeActivity. The ClipboardManager is fetched on the Java
// main thread in ANativeActivity_onCreate (older Androids need a Looper for
// that); copying and pasting are then plain binder calls from the game thread.
JavaVM* gVm;
jobject gClipboard;  // global ref, or null
jobject gActivity;   // the current NativeActivity (global ref), for opening links

JNIEnv* jniEnv() {
    if (!gVm) return nullptr;
    JNIEnv* env = nullptr;
    if (gVm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) return env;
    if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
    return env;
}
bool jniFailed(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

void initClipboard(ANativeActivity* act) {
    if (!act || !act->vm || !act->env || !act->clazz || gClipboard) return;
    gVm = act->vm;
    JNIEnv* env = act->env;
    jclass ctx = env->GetObjectClass(act->clazz);
    jmethodID gss = env->GetMethodID(ctx, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring name = env->NewStringUTF("clipboard");
    jobject cm = gss ? env->CallObjectMethod(act->clazz, gss, name) : nullptr;
    if (jniFailed(env)) cm = nullptr;
    if (cm) gClipboard = env->NewGlobalRef(cm);
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(ctx);
    if (cm) env->DeleteLocalRef(cm);
}

bool clipboardSet(const char* text) {
    JNIEnv* env = jniEnv();
    if (!env || !gClipboard) return false;
    env->PushLocalFrame(16);
    bool ok = false;
    jclass clipData = env->FindClass("android/content/ClipData");
    if (!jniFailed(env) && clipData) {
        jmethodID mk = env->GetStaticMethodID(clipData, "newPlainText",
                                              "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;");
        jclass cmc = env->GetObjectClass(gClipboard);
        jmethodID set = env->GetMethodID(cmc, "setPrimaryClip", "(Landroid/content/ClipData;)V");
        if (!jniFailed(env) && mk && set) {
            jobject clip = env->CallStaticObjectMethod(clipData, mk, env->NewStringUTF("Breakdown"), env->NewStringUTF(text));
            if (!jniFailed(env) && clip) {
                env->CallVoidMethod(gClipboard, set, clip);
                ok = !jniFailed(env);
            }
        }
    }
    env->PopLocalFrame(nullptr);
    return ok;
}

// Clipboard text (at most n-1 bytes), or false if empty or unavailable.
bool clipboardGet(char* out, size_t n) {
    out[0] = 0;
    JNIEnv* env = jniEnv();
    if (!env || !gClipboard) return false;
    env->PushLocalFrame(16);
    jclass cmc = env->GetObjectClass(gClipboard);
    jmethodID get = env->GetMethodID(cmc, "getPrimaryClip", "()Landroid/content/ClipData;");
    jobject clip = (!jniFailed(env) && get) ? env->CallObjectMethod(gClipboard, get) : nullptr;
    if (jniFailed(env)) clip = nullptr;
    if (clip) {
        jclass cdc = env->GetObjectClass(clip);
        jmethodID cnt = env->GetMethodID(cdc, "getItemCount", "()I");
        jmethodID at = env->GetMethodID(cdc, "getItemAt", "(I)Landroid/content/ClipData$Item;");
        if (!jniFailed(env) && cnt && at && env->CallIntMethod(clip, cnt) > 0 && !jniFailed(env)) {
            jobject item = env->CallObjectMethod(clip, at, 0);
            if (!jniFailed(env) && item) {
                jclass ic = env->GetObjectClass(item);
                jmethodID gt = env->GetMethodID(ic, "getText", "()Ljava/lang/CharSequence;");
                jobject cs = (!jniFailed(env) && gt) ? env->CallObjectMethod(item, gt) : nullptr;
                if (!jniFailed(env) && cs) {
                    jclass csc = env->FindClass("java/lang/Object");
                    jmethodID ts = env->GetMethodID(csc, "toString", "()Ljava/lang/String;");
                    jstring s = (jstring)env->CallObjectMethod(cs, ts);
                    if (!jniFailed(env) && s) {
                        const char* utf = env->GetStringUTFChars(s, nullptr);
                        if (utf) {
                            strncpy(out, utf, n - 1);
                            out[n - 1] = 0;
                            env->ReleaseStringUTFChars(s, utf);
                        }
                    }
                }
            }
        }
    }
    env->PopLocalFrame(nullptr);
    return out[0] != 0;
}
int32_t h_getEvent(AInputQueue* q, AInputEvent** out) {
    for (;;) {
        int32_t r = o_getEvent(q, out);
        if (r < 0 || !*out) return r;
        if (routeTouch(*out)) return r;
        AInputQueue_finishEvent(q, *out, 1);
    }
}
int32_t h_getAction(const AInputEvent* ev) { return ev == gF.ev ? gF.action : o_getAction(ev); }
size_t h_getPointerCount(const AInputEvent* ev) { return ev == gF.ev ? (size_t)gF.n : o_getPointerCount(ev); }
int32_t h_getPointerId(const AInputEvent* ev, size_t i) { return o_getPointerId(ev, mapIdx(ev, i)); }
float h_getX(const AInputEvent* ev, size_t i) { return o_getX(ev, mapIdx(ev, i)); }
float h_getY(const AInputEvent* ev, size_t i) { return o_getY(ev, mapIdx(ev, i)); }
float h_getAxisValue(const AInputEvent* ev, int32_t axis, size_t i) { return o_getAxisValue(ev, axis, mapIdx(ev, i)); }

char gOverlayDrawn[128];  // harness ("overlay"): the touch buttons drawn in the last overlay
void noteDrawn(const char* label) {
    size_t n = strlen(gOverlayDrawn);
    snprintf(gOverlayDrawn + n, sizeof gOverlayDrawn - n, "%s%s", n ? " " : "", label ? label : "?");
}
void h_drawTouchButton(void* ui, const TouchGeom* g, const char* label, bool pressed, float alpha) {
    if (gInOverlay && e_label && label) {
        bool isUp = label == e_label(0) || !strcmp(label, e_label(0));
        bool isDown = label == e_label(1) || !strcmp(label, e_label(1));
        bool isFast = label == e_label(2) || !strcmp(label, e_label(2));
        if (isUp) { gUp = *g; gHaveUp = true; gTouchAlpha = alpha; }
        if (isDown) { gDownG = *g; gHaveDown = true; }
        if (isFast) { gFast = *g; gHaveFast = true; if (gActive && gDriving()) label = "STOP"; }
        if (gActive && gScriptPilot) {
            // Piloting a mod's drone: UP / DOWN give its script space / ctrl (modStick), shown only
            // when a running script reads them; >> gives it nothing.
            if (isFast) return;
            if (isUp) { if (modKeyUsed("space")) label = "SPACE"; else if (modKeyUsed("jump")) label = "JUMP"; else return; }
            if (isDown) { if (modKeyUsed("ctrl")) label = "CTRL"; else if (modKeyUsed("crouch")) label = "CROUCH"; else return; }
        } else {
            // A passenger has no pedals; the driving HUD draws its own.
            if (gActive && gDriving() && (drv::gSeat != 0 || hudDriving()) && (isUp || isDown || isFast)) return;
            // In first person UP/DOWN jump and crouch; at the wheel they are the pedals.
            if (gActive && isUp) label = gDriving() ? "GAS" : "JUMP";
            if (gActive && isDown) label = gDriving() ? "BRAKE" : "CROUCH";
        }
    }
    if (gInOverlay) noteDrawn(label);
    o_drawTouchButton(ui, g, label, pressed, alpha);
}

// The move stick: noted for where the steering buttons go; not drawn in a car.
typedef void (*DrawTouchStickFn)(void* ui, float baseX, float baseY, float knobX, float knobY, float alpha, float scale);
DrawTouchStickFn o_drawTouchStick;
void h_drawTouchStick(void* ui, float baseX, float baseY, float knobX, float knobY, float alpha, float scale) {
    if (gInOverlay) { gStick = {baseX, baseY, 0}; gHaveStick = true; }
    if (gActive && gDriving()) return;
    o_drawTouchStick(ui, baseX, baseY, knobX, knobY, alpha, scale);
}

Circle toWindow(void* ui, const TouchGeom& g) {
    if (e_toPixel) {
        float px, py, ex, ey;
        e_toPixel(ui, g.x, g.y, &px, &py);
        e_toPixel(ui, g.x + g.r, g.y, &ex, &ey);
        return {px, py, fabsf(ex - px)};
    }
    float s = uiScale();
    return {g.x * s, g.y * s, g.r * s};
}

void h_drawTouchOverlay(void* ui, const void* controls, const void* frame, bool menuOnly) {
    auto hideOurs = [] { for (Circle& c : gBtn) c.r = 0; };
    gOverlayDrawn[0] = 0;
    if (gActive && (gUiCapture || gDead)) { hideOurs(); return; }
    bool driving = gDriving();
    gHaveUp = gHaveFast = gHaveDown = false;
    gInOverlay = true;
    o_drawTouchOverlay(ui, controls, frame, menuOnly);
    gInOverlay = false;
    gEngBtn[0] = gHaveUp ? toWindow(ui, gUp) : Circle{0, 0, 0};
    gEngBtn[1] = gHaveDown ? toWindow(ui, gDownG) : Circle{0, 0, 0};
    gEngBtn[2] = gHaveFast ? toWindow(ui, gFast) : Circle{0, 0, 0};
    // Piloting a mod's drone: the engine's stick (its W/A/S/D) and PAUSE stay, no weapon buttons.
    if (gActive && gScriptPilot) { hideOurs(); return; }
    if (!gActive || menuOnly || !gHaveUp || !gHaveFast) { hideOurs(); return; }
    float r = gUp.r;
    if (driving) {  // no weapon at the wheel; the driver steers with < and > where the stick was
        hideOurs();
        if (drv::gSeat != 0 || hudShown(HUD_LEFT)) return;  // the driving HUD draws its steering
        float sx = gHaveStick ? gStick.x : 2.4f * r, sy = gHaveStick ? gStick.y : gFast.y;
        if (sx < 2.3f * r) sx = 2.3f * r;
        TouchGeom leftG = {sx - 1.15f * r, sy, r}, rightG = {sx + 1.15f * r, sy, r};
        o_drawTouchButton(ui, &leftG, "<", gRouter.held(BTN_LEFT), gTouchAlpha);
        o_drawTouchButton(ui, &rightG, ">", gRouter.held(BTN_RIGHT), gTouchAlpha);
        noteDrawn("<");
        noteDrawn(">");
        gBtn[BTN_LEFT] = toWindow(ui, leftG);
        gBtn[BTN_RIGHT] = toWindow(ui, rightG);
        return;
    }
    gBtn[BTN_LEFT].r = gBtn[BTN_RIGHT].r = 0;
    // Same style and size as UP. FIRE takes the free slot above >>, SWAP the one
    // left of >>; both follow a custom layout.
    TouchGeom fireG = {gFast.x, gUp.y, r};
    TouchGeom swapG = {gFast.x - (gUp.x - gFast.x), gFast.y, r};
    o_drawTouchButton(ui, &fireG, gGrab.body >= 0 ? "THROW" : "FIRE", gFireHeld, gTouchAlpha);
    o_drawTouchButton(ui, &swapG, "SWAP", wv::switching(gAnim), gTouchAlpha);
    noteDrawn(gGrab.body >= 0 ? "THROW" : "FIRE");
    noteDrawn("SWAP");
    gBtn[BTN_FIRE] = toWindow(ui, fireG);
    gBtn[BTN_SWAP] = toWindow(ui, swapG);
}

// Placed bombs to draw: hidden when the line of sight to them is blocked, with a
// light that blinks faster as the fuse runs out.
int collectProps(const WorldView* view, Prop* out) {
    int n = 0;
    auto visibleFrom = [&](Vec3 target) {
        if (!view) return false;
        Vec3 eye = {view->eye[0], view->eye[1], view->eye[2]};
        Vec3 d = {target.x - eye.x, target.y - eye.y, target.z - eye.z};
        float dist = len(d);
        return dist < 0.3f || ray(eye, norm(d), dist) >= dist - 0.3f;
    };
    for (const Fuse& f : gFuses) {
        if (!f.used || (f.kind != wv::PIPEBOMB && f.kind != wv::BOMB) || n >= kMaxProps) continue;
        Prop& p = out[n++];
        p = Prop{};
        p.pos[0] = f.pos.x; p.pos[1] = f.pos.y; p.pos[2] = f.pos.z;
        p.yaw = f.yaw;
        p.kind = f.kind;
        float rate = f.t > 2.0f ? 2.0f : (f.t > 1.0f ? 4.0f : 8.0f);
        p.blink = sinf((float)gNow * rate * 6.2831853f) > 0 ? 1.0f : 0.15f;
        p.visible = visibleFrom(Vec3{f.pos.x, f.pos.y + 0.1f, f.pos.z});
    }
    for (const Rocket& r : gRockets) {
        if (!r.used || n >= kMaxProps) continue;
        float u = fminf(1.0f, r.t / r.flight);
        Vec3 at = add(r.from, mul(Vec3{r.to.x - r.from.x, r.to.y - r.from.y, r.to.z - r.from.z}, u));
        Prop& p = out[n++];
        p = Prop{};
        p.pos[0] = at.x; p.pos[1] = at.y; p.pos[2] = at.z;
        p.yaw = atan2f(r.dir.x, r.dir.z);
        p.pitch = asinf(fmaxf(-1.0f, fminf(1.0f, r.dir.y)));
        p.kind = kMissileModel;
        p.centred = true;
        p.visible = visibleFrom(at);
    }
    // Other players: the figure at their feet, their weapon in the right hand.
    // Nothing is drawn behind walls (no scene depth here), so each is shown
    // when its head or chest can be seen from the eye.
    for (int i = 0; i <= mp::kMaxPlayers; ++i) gTagOn[i] = false;
    forOthers([&](mp::Player& pl, float* feet, float yaw, float pitch) {
        if (!pl.alive || n + 2 > kMaxProps) return;
        bool seen = visibleFrom(Vec3{feet[0], feet[1] + 1.6f, feet[2]}) || visibleFrom(Vec3{feet[0], feet[1] + 1.0f, feet[2]});
        bool shown = seen && pl.car < 0;  // at the wheel: the car is what they see
        Prop& body = out[n++];
        body = Prop{};
        body.pos[0] = feet[0]; body.pos[1] = feet[1]; body.pos[2] = feet[2];
        body.yaw = yaw;
        body.kind = kPlayerModel;
        body.visible = shown;
        if (pl.tool >= 1 && pl.tool <= wv::COUNT) {
            // Right hand, from the figure's point of view (it faces +z before turning).
            const float hx = -0.42f, hy = 1.05f, hz = 0.25f;
            float c = cosf(yaw), s = sinf(yaw);
            Prop& w = out[n++];
            w = Prop{};
            w.pos[0] = feet[0] + hx * c + hz * s;
            w.pos[1] = feet[1] + hy;
            w.pos[2] = feet[2] - hx * s + hz * c;
            w.yaw = yaw;
            w.pitch = pitch;
            w.kind = pl.tool;
            w.centred = true;
            w.visible = shown;
        }
        if (view && seen) {
            float head[3] = {feet[0], feet[1] + 2.05f, feet[2]}, ndc[2];
            float aspect = gWinH > 0 ? (float)gWinW / (float)gWinH : 16.0f / 9.0f;
            if (worldToNdc(*view, aspect, head, ndc)) {
                gTagX[pl.id] = ndc[0] * 0.5f + 0.5f;
                gTagY[pl.id] = 0.5f - ndc[1] * 0.5f;
                gTagOn[pl.id] = true;
            }
        }
    });
    return n;
}

// Bullet holes: the engine's impact handler carves r = 1.5/1.1 m per bullet,
// meant for its own heavy gun. First-person bullets get rifle/pellet sized holes.
void h_applyImpacts(void* app, const void* impacts) {
    gInImpacts = true;
    o_applyImpacts(app, impacts);
    gInImpacts = false;
}

void h_guardedCarve(void* app, const Vec3* pos, float a, float b, float c, int shape, bool flag, int* out) {
    if (gInCollisionDamage) {
        // Debris impacts: strongest first (h_collectImpacts), within a time budget
        // per physics step; bullets, explosions and fire never come through here.
        double now = nowSec();
        if ((now - gCollisionStart) * 1000.0 > kCollisionBudgetMs) {
            if (out) *out = 0;
            ++gPerf.hitsSkipped;
            return;
        }
        o_guardedCarve(app, pos, a, b, c, shape, flag, out);
        return;
    }
    if (gInImpacts && gActive) {
        // Engine bullets carve 1.5 m. Rifle 0.45 m; shotgun 0.4 m per pellet x 9 in a
        // tight cone; sledge 0.55 m.
        float k = gBulletTool == wv::SHOTGUN ? 0.27f : (gBulletTool == wv::SLEDGE ? 0.37f : 0.3f);
        a *= k; b *= k; c *= k;
    }
    o_guardedCarve(app, pos, a, b, c, shape, flag, out);
}

// The engine decodes a sound the first time it is played, which lost the first
// explosion's sound. Play each explosion sound once, silently and one at a time,
// when first person starts, so they are already decoded when a bomb goes off.
void* gAudio;
int gWarmNext = -1;  // next clip to warm up, -1 when not started
unsigned gWarmFrame;
const char* const kWarmSounds[] = {
    "data/snd/explosion/s0.ogg", "data/snd/explosion/s1.ogg", "data/snd/explosion/s2.ogg", "data/snd/explosion/s3.ogg",
    "data/snd/explosion/m0.ogg", "data/snd/explosion/m1.ogg", "data/snd/explosion/m2.ogg", "data/snd/explosion/m3.ogg",
    "data/snd/explosion/m4.ogg", "data/snd/explosion/m5.ogg", "data/snd/explosion/m6.ogg", "data/snd/explosion/l0.ogg",
    "data/snd/explosion/l1.ogg", "data/snd/explosion/l2.ogg", "data/snd/explosion/l3.ogg", "data/snd/explosion/l4.ogg",
};

void h_playSound(void* audio, const LcxxString* path, float volume) {
    gAudio = audio;
    o_playSound(audio, path, volume);
}

// The soft-body cars' own sounds (native/sb_audio.h), added to every block the engine mixes on its
// audio thread, at the player's sound volume.
typedef void (*MixIntoFn)(void* audio, short* out, int frames);
MixIntoFn o_mixInto;
void h_mixInto(void* audio, short* out, int frames) {
    o_mixInto(audio, out, frames);
    if (out && frames > 0) sba::mix(out, frames);
}
typedef void (*SetVolumesFn)(void* audio, float music, float sound);
SetVolumesFn o_setVolumes;
void h_setVolumes(void* audio, float music, float sound) {
    sba::gVolume = sound >= 0 && sound <= 4 ? sound : 1.0f;
    o_setVolumes(audio, music, sound);
}

void warmSounds() {
    if (!gAudio || !o_playSound || gWarmNext < 0) return;
    const int count = (int)(sizeof kWarmSounds / sizeof kWarmSounds[0]);
    if (gWarmNext >= count || gFrame - gWarmFrame < 6) return;
    gWarmFrame = gFrame;
    const char* p = kWarmSounds[gWarmNext++];
    size_t n = strlen(p);
    LcxxString s = {((n + 16) & ~(size_t)15) | 1, n, p};  // a valid long-mode string the callee only reads
    o_playSound(gAudio, &s, 0.0f);
}

void drawFlares();  // v91: the lit lamps' flares (native/flare_gl.h, defined after daylight_glue.h)
void drawRain();    // v95: the rain's streaks, splashes and drops on the lens (native/rain_gl.h)
void h_uiBeginFrame(void* ui, int w, int h) {
    gUiPtr = ui;
    // The first call of a frame comes straight after the scene, before any UI.
    bool levelFrame = gFrame != gDrawnFrame;
    gDrawnFrame = gFrame;
    gWinW = w;
    gWinH = h;
    if (levelFrame && gActive) {
        WorldView view = {};
        if (gCam && e_basis) {
            Vec3 r, u, b;
            e_basis(gCam, &r, &u, &b);
            Vec3 p = camPos(gCam);
            float* dst[4] = {view.eye, view.right, view.up, view.fwd};
            Vec3 src[4] = {p, r, u, b};
            for (int i = 0; i < 4; ++i) { dst[i][0] = src[i].x; dst[i][1] = src[i].y; dst[i][2] = src[i].z; }
            view.hfovDeg = gFovDeg;
            view.focus = gFocus;
            view.dof = gDof ? 1.0f : 0.0f;
            view.valid = true;
        }
        Tracer tracers[32];
        int n = 0;
        for (const ShotTrail& t : gTrails)
            if (t.used) tracers[n++] = {{t.end.x, t.end.y, t.end.z}, t.age, t.life, t.kind};
        Prop props[kMaxProps];
        int np = collectProps(view.valid ? &view : nullptr, props);
        gHideHeld = gDriving() || gGrab.body >= 0 || gScriptPilot;  // piloting: the view is the drone's camera
        gGrabLine = false;
        if (gGrab.body >= 0 && gPhysScene && view.valid) {
            float aspect = gWinH > 0 ? (float)gWinW / (float)gWinH : 16.0f / 9.0f, sx, sy;
            if (gb::camToScreen(gGrab.dirCam, gFovDeg, aspect, &sx, &sy)) {
                car::V3 at = gb::grabPoint(gGrab, gPhysScene);
                gGrabFrom[0] = sx * 2.0f - 1.0f;
                gGrabFrom[1] = 1.0f - sy * 2.0f;
                gGrabTo[0] = at.x; gGrabTo[1] = at.y; gGrabTo[2] = at.z;
                gGrabAlpha = car::clampf(0.25f + gGrab.lag, 0.25f, 0.8f);
                gGrabLine = true;
            }
        }
        // the lit lamps' glare over the finished frame, under the held weapon and the HUD
        drawRain();
        drawFlares();
        drawWeapon(gAnim, &view, tracers, n, props, np);
        // Hurt and death: over the 3D frame and the held weapon, under the HUD.
        float red = gDead ? 0.7f : gHurt;
        float black = gDead ? fminf(0.9f, gDeadT / 3.0f * 0.9f) : 0.0f;
        if (red > 0.002f || black > 0.002f) {
            GLint vp[4];
            glGetIntegerv(GL_VIEWPORT, vp);
            const char* ver = (const char*)glGetString(GL_VERSION);
            fx::draw(red, black, vp, ver && strstr(ver, "OpenGL ES 3"));
        }
    }
    o_uiBeginFrame(ui, w, h);
}

// ---- debris impact damage ----------------------------------------------------
// App::applyCollisionDamage carves once per physics impact; see impact_merge.h.
typedef void (*CollectImpactsFn)(const void* phys, void* impacts);
CollectImpactsFn o_collectImpacts;
void h_collectImpacts(const void* phys, void* impacts) {
    o_collectImpacts(phys, impacts);
    if (!gInCollisionDamage) return;
    uint8_t** vec = (uint8_t**)impacts;  // libc++ vector {begin, end, cap}
    size_t bytes = (size_t)(vec[1] - vec[0]);
    if (bytes % im::kRecord) return;
    int n = (int)(bytes / im::kRecord);
    int kept = im::merge(vec[0], n);
    vec[1] = vec[0] + (size_t)kept * im::kRecord;
    gPerf.hits += n;
    gPerf.hitsKept += kept;
}

typedef void (*ApplyCollisionDamageFn)(void* app);
ApplyCollisionDamageFn o_applyCollisionDamage;
void h_applyCollisionDamage(void* app) {
    // Only in play: level loading settles with the engine's own behaviour.
    gInCollisionDamage = gActive;
    gCollisionStart = nowSec();
    o_applyCollisionDamage(app);
    gInCollisionDamage = false;
}

// ---- physics cost ----------------------------------------------------------
// collideShapePair appends one 52-byte VoxelContact per touching voxel to a
// libc++ vector {begin, end, cap}; big pairs are thinned in place (contact_cap.h).
// Runs on physics worker threads: no shared state but the atomic counters.
typedef int (*CollidePairFn)(const void* a, int ai, const void* b, int bi, const void* ta,
                             const void* tb, const void* tc, const void* td, void* contacts);
CollidePairFn o_collidePair;
int h_collidePair(const void* a, int ai, const void* b, int bi, const void* ta, const void* tb,
                  const void* tc, const void* td, void* contacts) {
    // Teardown's collide="false" (scene_meta.h): the engine keeps no shape flags, so such a shape
    // (a tank's tracks) would carry the vehicle and drag on the ground. On PC it touches nothing.
    if (gMeta.noCollide && gMetaScene) {
        car::Span s = car::span(gMetaScene, car::kSdShapes);
        const char *pa = (const char*)a, *pb = (const char*)b;
        const int ia = pa >= s.b && pa < s.e ? (int)((size_t)(pa - s.b) / car::kShapeSz) : -1;
        const int ib = pb >= s.b && pb < s.e ? (int)((size_t)(pb - s.b) / car::kShapeSz) : -1;
        if (meta::noCollide(gMeta, ia) || meta::noCollide(gMeta, ib)) return 0;
    }
    // spawn mods (mod_glue.h): jointed bodies that do not collide, collide="false" shapes
    if (gModSkipPair && gPhysScene) {
        car::Span s = car::span(gPhysScene, car::kSdShapes);
        const char *pa = (const char*)a, *pb = (const char*)b;
        const int ia = pa >= s.b && pa < s.e ? (int)((size_t)(pa - s.b) / car::kShapeSz) : -1;
        const int ib = pb >= s.b && pb < s.e ? (int)((size_t)(pb - s.b) / car::kShapeSz) : -1;
        if (gModSkipPair(ia, ib)) return 0;
    }
    uint8_t** vec = (uint8_t**)contacts;
    size_t before = (size_t)(vec[1] - vec[0]);
    int r = o_collidePair(a, ai, b, bi, ta, tb, tc, td, contacts);
    size_t after = (size_t)(vec[1] - vec[0]);
    if (after <= before || (after - before) % cc::kRecord) return r;
    int n = (int)((after - before) / cc::kRecord);
    int kept = cc::reduce(vec[0] + before, n);
    vec[1] = vec[0] + before + (size_t)kept * cc::kRecord;
    __atomic_fetch_add(&gPerf.raw, n, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gPerf.kept, kept, __ATOMIC_RELAXED);
    return r == n ? kept : r;  // the count is what the caller expects back
}

typedef void (*PhysStepFn)(void* phys, void* scene, float dt);
PhysStepFn o_physStep;
void chaseCam(float dt);

// ---- grabbing (grab.h) ---------------------------------------------------------------
// Right before Physics::step, after the cars: a finger held still on a loose object grabs
// it, what is held is pulled to where it is held (or thrown), and the HUD learns whether
// the crosshair is on something to grab. Timed by physics time: a paused game grabs nothing.
bool grabView(gb::View* v) {
    if (!gCam || !e_basis) return false;
    Vec3 r, u, f;
    e_basis(gCam, &r, &u, &f);
    Vec3 p = camPos(gCam);
    v->eye = car::v3(p.x, p.y, p.z);
    v->right = car::v3(r.x, r.y, r.z);
    v->up = car::v3(u.x, u.y, u.z);
    v->fwd = car::v3(f.x, f.y, f.z);
    v->hfovDeg = gFovDeg;
    v->aspect = gWinW > 0 && gWinH > 0 ? (float)gWinW / (float)gWinH : 16.0f / 9.0f;
    return true;
}

void grabStep(void* phys, void* scene, float dt) {
    if (dt > 0) gGrabClock += dt;
    gGrabHover = false;
    gb::View v;
    if (!gActive || gDead || gUiCapture || gScriptPilot || gDriving() || !drv::apiReady() || !grabView(&v)) {
        gGrab.body = -1;
        gPresses.clear();
        return;
    }
    const car::Api& api = drv::gW.api;
    if (gGrab.body >= 0) {
        if (gGrab.throwReq) {
            gb::throwIt(gGrab, api, phys, scene, v);
            gGrab.body = -1;
        } else if (!gb::step(gGrab, api, phys, scene, dt, v)) {
            gGrab.body = -1;
        }
    }
    if (gGrab.body < 0) {
        int i = gPresses.due(gGrabClock);
        if (i >= 0) {
            gb::Press& p = gPresses.p[i];
            p.tried = true;
            // Through the finger: an object under it within reach (no window: the crosshair).
            car::V3 d = gWinW > 0 && gWinH > 0
                ? gb::toWorld(v, gb::screenToCam(p.x / (float)gWinW, p.y / (float)gWinH, v.hfovDeg, v.aspect))
                : v.fwd;
            float dist = 0, mass = 0;
            int b = gb::pick(api, scene, &gMeta, v.eye, d, gb::kReach, &dist);
            if (gb::canGrab(drv::gW, phys, b, &mass) == gb::OK) {
                gb::start(gGrab, scene, b, mass, gb::jointed(scene, b), car::add(v.eye, car::scl(d, dist)), v, p.id);
                LOG("grab: body %d, %.0f kg%s, %.2f m", b, mass, gGrab.joint ? ", jointed" : "", dist);
            }
        }
    }
    if (gGrab.body < 0) {
        float dist = 0;
        int b = gb::pick(api, scene, &gMeta, v.eye, v.fwd, gb::kReach, &dist);
        gGrabHover = gb::canGrab(drv::gW, phys, b, nullptr) == gb::OK;
    }
}

// ---- lights that belong to no shape (maps built before v64, the bundled Russian Town) -------
// The engine switches a light off when the shape it belongs to breaks (updateLights) and moves
// it with that shape's body (syncLightTransforms); a light with no shape never goes out. Builders
// from v64 give each light its <vox> (tdmod_obey._light). For older builds, at the first step of
// a level: each light without a shape joins the nearest lamp-sized shape (at most kLampSize
// across) with a solid voxel within kLightReach - 120 of the bundled Russian Town's 128 lights.
// LightInstance (LP64: x86_64, arm64; 0xa4 bytes): local pos +0x0c, quat +0x18, shape +0x28,
// body +0x2c, world pos +0x30. 32-bit builds keep the old behaviour (layout not read there).
typedef bool (*ClosestVoxelFn)(const void* scene, const void* shape, const float* p, float maxDist, float* dist);
ClosestVoxelFn e_closestVoxel;  // closestShapeVoxel(SceneData const&, ShapeInstance const&, Vec3 const&, float, float*)
bool gLightAttachPending, gLightAttach = true;
const float kLightReach = 0.5f, kLampSize = 8.0f;
extern "C" __attribute__((visibility("default"))) void fp_set_light_attach(int on) { gLightAttach = on != 0; }
void attachLooseLights(void* scene) {
    if (!car::k64 || !e_closestVoxel || !gLightAttach) return;
    car::Span lights = car::span(scene, 0x48), shapes = car::span(scene, car::kSdShapes);
    const size_t nl = lights.n(0xa4), ns = shapes.n(car::kShapeSz);
    int attached = 0, loose = 0;
    for (size_t i = 0; i < nl; ++i) {
        char* r = lights.b + i * 0xa4;
        if (*(int*)(r + 0x28) >= 0) continue;
        ++loose;
        const float* p = (const float*)(r + 0x30);
        int best = -1;
        float bestD = kLightReach;
        for (size_t s = 0; s < ns; ++s) {
            const char* sh = shapes.b + s * car::kShapeSz;
            const int* dims = (const int*)(sh + car::kShDims);
            if (dims[0] <= 0 || dims[1] <= 0 || dims[2] <= 0) continue;
            const float* a = (const float*)(sh + car::kShAabb);
            bool lamp = true, near = true;
            for (int k = 0; k < 3; ++k) {
                lamp = lamp && a[3 + k] - a[k] <= kLampSize;
                near = near && p[k] >= a[k] - kLightReach && p[k] <= a[3 + k] + kLightReach;
            }
            float d = kLightReach;
            if (lamp && near && e_closestVoxel(scene, sh, p, kLightReach, &d) && d < bestD) {
                bestD = d;
                best = (int)s;
            }
        }
        if (best < 0) continue;
        int b = *(const int*)(shapes.b + (size_t)best * car::kShapeSz + car::kShBody);
        car::V3 lp = car::rd3(r + 0x30);
        car::Q lq = car::rdq(r + 0x3c);
        if (const char* bd = car::body(scene, b)) {  // in the body's frame, as syncLightTransforms reads it
            car::Q iq = car::qconj(car::rdq(bd + 0xc));
            lp = car::rot(iq, car::sub(lp, car::rd3(bd)));
            lq = car::qmul(iq, lq);
        }
        memcpy(r + 0x0c, &lp, 12);
        memcpy(r + 0x18, &lq, 16);
        *(int*)(r + 0x28) = best;
        *(int*)(r + 0x2c) = b;
        ++attached;
    }
    if (loose) LOG("lights: %d of %d with no shape now belong to the lamp they sit in (they go out when it breaks)", attached, loose);
}

// ---- moving shadows (native/shadow_motion.h) ---------------------------------
typedef void (*UpdateRegionFn)(void* sv, const void* scene, const float* lo, const float* hi);
UpdateRegionFn e_updateRegion;  // ShadowVolume::updateRegion(SceneData const&, Vec3 const&, Vec3 const&)
void* gSv;                      // the level's ShadowVolume (h_shadowBuild)
float gSvTexel = 0.5f;
bool gSvReady;
int gMovingShadows = sm::ON;    // Options > Graphics > Moving shadows (FpSetMovingShadows)
sm::Tracker gSm;
int gSmWaits = -1;              // during a batch: GPU waits so far (the first one is enough)
double gSmMs, gSmWaitMs;         // totals for the desktop harness (fp_debug_shadow_stats)
int gSmBatches, gSmRegions;
void (*o_texWait)();
void h_texWait() {
    // After the batch's first glFinish only our own uploads are queued: no draw reads the
    // volume until the batch ends, so the engine's later waits would only stall again.
    if (gSmWaits >= 1) return;
    if (gSmWaits >= 0) ++gSmWaits;
    const double t0 = nowSec();
    o_texWait();
    if (gSmWaits > 0) gSmWaitMs += (nowSec() - t0) * 1000.0;
}
void (*o_svDestroy)(void* sv);
void h_svDestroy(void* sv) {
    if (sv == gSv) {
        gSvReady = false;
        gSm.reset();
    }
    o_svDestroy(sv);
}
struct SmView {
    void* phys;
    car::Span b, s;
    int bodies() const { return (int)b.n(car::kBodySz); }
    bool dynamic(int i) const {
        char* pb = car::physBody(phys, i);
        float inv = 0;
        if (pb) memcpy(&inv, pb + car::kPbInvMass, 4);
        return inv > 0;
    }
    int shapes() const { return (int)s.n(car::kShapeSz); }
    int body(int i) const { int v; memcpy(&v, s.b + (size_t)i * car::kShapeSz + car::kShBody, 4); return v; }
    bool solid(int i) const {
        int d[3];
        memcpy(d, s.b + (size_t)i * car::kShapeSz + car::kShDims, sizeof d);
        return d[0] > 0 && d[1] > 0 && d[2] > 0;
    }
    const float* aabb(int i) const { return (const float*)(s.b + (size_t)i * car::kShapeSz + car::kShAabb); }
};
void movingShadows(void* phys, void* scene, float dt) {
    if (!gSvReady || !e_updateRegion || !scene || !phys) return;
    if (!sm::due(gSm, gMovingShadows, dt)) return;
    SmView v{phys, car::span(scene, car::kSdBodies), car::span(scene, car::kSdShapes)};
    sm::Box regions[sm::kMaxRegions];
    const double t0 = nowSec();
    const int n = sm::collect(gSm, v, gSvTexel, regions);
    gSmWaits = 0;
    for (int i = 0; i < n; ++i) e_updateRegion(gSv, scene, regions[i].lo, regions[i].hi);
    gSmWaits = -1;
    if (n) { gSmMs += (nowSec() - t0) * 1000.0; ++gSmBatches; gSmRegions += n; }
}
// The desktop harness (tools/harness/render_run.cpp RH_SHADOWS) moves a body as a push would.
void* gPhysLast;  // the Physics of the last step
int gDebugPushBody = -1;
float gDebugPush[3];
extern "C" __attribute__((visibility("default"))) void fp_debug_push(int body, float dx, float dy, float dz) {
    gDebugPush[0] = dx;
    gDebugPush[1] = dy;
    gDebugPush[2] = dz;
    gDebugPushBody = body;
}
extern "C" __attribute__((visibility("default"))) void fp_set_moving_shadows(int mode) { gMovingShadows = mode; }
extern "C" __attribute__((visibility("default"))) void* fp_debug_shadow() { return gSvReady ? gSv : nullptr; }
extern "C" __attribute__((visibility("default"))) void fp_debug_shadow_stats(double* ms, double* waitMs, int* batches, int* regions) {
    *waitMs = gSmWaitMs;
    *ms = gSmMs;
    *batches = gSmBatches;
    *regions = gSmRegions;
}
extern "C" __attribute__((visibility("default"))) int fp_debug_dynamic(int body) { return SmView{gPhysLast, {}, {}}.dynamic(body) ? 1 : 0; }
void debugPush(void* phys) {
    if (gDebugPushBody < 0) return;
    if (char* pb = car::physBody(phys, gDebugPushBody)) {
        float* p = (float*)(pb + car::kPbPos);
        for (int k = 0; k < 3; ++k) p[k] += gDebugPush[k];
        if (drv::gApi.wake) drv::gApi.wake(phys, gDebugPushBody);
    }
    gDebugPushBody = -1;
}

void h_physStep(void* phys, void* scene, float dt) {
    double t0 = nowSec();
    gPhysScene = scene;
    gPhysLast = phys;
    if (gLightAttachPending) {
        gLightAttachPending = false;
        attachLooseLights(scene);
    }
    drv::before(phys, scene, dt);
    grabStep(phys, scene, dt);
    debugPush(phys);
    if (gModBeforeStep) gModBeforeStep(dt);
    o_physStep(phys, scene, dt);
    drv::after(phys, scene, dt);
    sbg::frame(phys, scene, dt);
    gSbStepAt = nowSec();
    drv::carFrame(dt);
    chaseCam(dt);
    sbg::chaseCam(dt);
    gPerf.addMs(Perf::PHYS, t0);
    const double ts = nowSec();
    movingShadows(phys, scene, dt);
    gPerf.addMs(Perf::SHADOWS, ts);
}

// ---- particle collision on several threads ----------------------------------
// collideParticles runs closestScenePoint for every particle every frame; with
// a dust cloud that is thousands of scene queries on one core. The particles
// are independent, so slices run on a small pool (particle_par.h). The only
// shared state on that path is the grid's built-in query scratch
// (ShapeGrid::queryBox(min, max) uses the one at grid+0x100), so pool threads
// get their own scratch, and the grid's lazily built loose-shape index is
// built on the main thread first.
typedef int (*CollideParticlesFn)(void* systems, const void* scene);
typedef void* (*QueryBoxFn)(const void* grid, const Vec3* lo, const Vec3* hi);
typedef void* (*QueryBoxScratchFn)(const void* grid, const Vec3* lo, const Vec3* hi, void* scratch);
typedef void (*EnsureLooseFn)(const void* grid);
CollideParticlesFn o_collideParticles;
QueryBoxFn o_queryBox;
QueryBoxScratchFn e_queryBoxScratch;
EnsureLooseFn e_ensureLoose;

// ShapeGrid::Scratch: result vector<int>, stamp vector<int>, stamp counter.
// Zeroed is a valid empty one; queryBox grows the vectors itself.
struct alignas(16) GridScratch { unsigned char bytes[128]; };
GridScratch gWorkerScratch[par::kWorkers + 1];
__thread GridScratch* tScratch;  // set on pool threads only
__thread bool tCaptureGrid;
const void* gCapturedGrid;
par::Pool gPool;

void* h_queryBox(const void* grid, const Vec3* lo, const Vec3* hi) {
    if (tScratch && e_queryBoxScratch) return e_queryBoxScratch(grid, lo, hi, tScratch);
    if (tCaptureGrid) gCapturedGrid = grid;
    return o_queryBox(grid, lo, hi);
}

struct CollideJob {
    void* systems;
    const void* scene;
    pp::Slice slices[pp::kMaxSlices];
    int first;  // slices before this ran on the main thread already
    int hits;
};

void collideSliceTask(void* ctx, int index, int worker) {
    CollideJob& job = *(CollideJob*)ctx;
    alignas(16) uint8_t headers[pp::kHeaders];
    pp::sliceHeaders((const uint8_t*)job.systems, job.slices[job.first + index], headers);
    tScratch = worker ? &gWorkerScratch[worker] : nullptr;
    int r = o_collideParticles(headers, job.scene);
    tScratch = nullptr;
    __atomic_fetch_add(&job.hits, r, __ATOMIC_RELAXED);
}

CollideJob gCollideJob;
int h_collideParticles(void* systems, const void* scene) {
    double t0 = nowSec();
    CollideJob& job = gCollideJob;
    size_t total = 0;
    int n = pp::plan((const uint8_t*)systems, job.slices, &total);
    int r;
    if (total < pp::kMinParallel || n < 2 || !e_queryBoxScratch || !e_ensureLoose) {
        r = o_collideParticles(systems, scene);
    } else {
        job.systems = systems; job.scene = scene; job.hits = 0;
        // First slice on this thread, noting which grid the queries use (it is
        // re-read every frame, so a level change cannot leave it stale).
        gCapturedGrid = nullptr;
        tCaptureGrid = true;
        job.first = 0;
        collideSliceTask(&job, 0, 0);
        tCaptureGrid = false;
        job.first = 1;
        if (gCapturedGrid) {
            e_ensureLoose(gCapturedGrid);
            par::run(gPool, n - 1, collideSliceTask, &job);
        } else {
            for (int i = 0; i < n - 1; ++i) collideSliceTask(&job, i, 0);
        }
        r = job.hits;
    }
    gPerf.addMs(Perf::PARTICLES, t0);
    return r;
}

// ---- timers only -------------------------------------------------------------
typedef int (*CarveFn)(void* app, const Vec3* at, float a, float b, float c, int d, bool e);
CarveFn o_carve;
// The hole being carved, for h_wakeNear (App::carve's only wakeNear call).
float gCarveHole = 0;
wl::Source gCarveSrc = wl::OTHER;
bool gInCarve = false;
int h_carve(void* app, const Vec3* at, float a, float b, float c, int d, bool e) {
    double t0 = nowSec();
    gCarveHole = a;
    gCarveSrc = !gActive ? wl::OTHER : gInCollisionDamage ? wl::DEBRIS : gInImpacts ? wl::SHOT : wl::OTHER;
    gInCarve = true;
    int r = o_carve(app, at, a, b, c, d, e);
    gInCarve = false;
    gPerf.addMs(Perf::BREAK, t0);
    return r;
}

typedef void (*WakeNearFn)(void* phys, const void* scene, const Vec3* at, float r);
WakeNearFn o_wakeNear;
void h_wakeNear(void* phys, const void* scene, const Vec3* at, float r) {
    if (gInCarve) r = wl::radius(r, gCarveHole, gCarveSrc);
    o_wakeNear(phys, scene, at, r);
}

// Physics::build: only App::loadLevel calls it, so it marks a level load.
typedef void (*PhysBuildFn)(void* phys, void* scene);
PhysBuildFn o_physBuild;
void* gLoading = nullptr;  // the level being loaded: from expandShapeVoxels to Physics::build (h_expandVoxels)
void h_physBuild(void* phys, void* scene) {
    o_physBuild(phys, scene);
    gLoading = nullptr;  // loaded: App::run's sweep keeps the unpacked voxels within the budget from here
    ++drv::gLevelGen;
    splitf::reset();
}

// App::splitDamaged -> splitBodyIntoIslands: the parts of a hit body that no longer
// touch the rest become loose. A map mod with "solid": true keeps its base (body 0)
// whole: holes are carved, nothing of the base falls.
// The bodies it appends are the loose parts: split_from.h notes where they came from.
typedef void (*SplitIslandsFn)(void* scene, int body, const Vec3* lo, const Vec3* hi, void* outA, void* outB);
SplitIslandsFn o_splitIslands;
void h_splitIslands(void* scene, int body, const Vec3* lo, const Vec3* hi, void* outA, void* outB) {
    if (drv::gSolidActive && body == 0) return;
    size_t n0 = car::span(scene, car::kSdBodies).n(car::kBodySz);
    o_splitIslands(scene, body, lo, hi, outA, outB);
    size_t n1 = car::span(scene, car::kSdBodies).n(car::kBodySz);
    for (size_t i = n0; i < n1; ++i) splitf::note((int)i, body);
}

// App::carve -> spawnDebrisBodies: what a big hole cuts loose, one new body per piece in order
// (spawn.h), each piece cut from the shape at DebrisPiece +0. The shim's own spawns call the
// engine function directly, so only the engine's debris passes here.
typedef void (*SpawnDebrisFn)(void* scene, const void* pieces, void* outShapes, void* outBodies);
SpawnDebrisFn o_spawnDebris;
void h_spawnDebris(void* scene, const void* pieces, void* outShapes, void* outBodies) {
    car::IntVec* ob = (car::IntVec*)outBodies;
    size_t k0 = ob->n();
    o_spawnDebris(scene, pieces, outShapes, outBodies);
    char* const* pv = (char* const*)pieces;
    size_t np = pv[0] && pv[1] > pv[0] ? (size_t)(pv[1] - pv[0]) / car::kPieceSz : 0;
    if (ob->n() != k0 + np) return;
    for (size_t i = 0; i < np; ++i)
        if (char* src = car::shape(scene, *(const int*)(pv[0] + i * car::kPieceSz)))
            splitf::note(ob->b[k0 + i], *(const int*)(src + car::kShBody));
}

typedef void (*AgeFn)(void* systems, float dt);
AgeFn o_age;
void h_age(void* systems, float dt) {
    double t0 = nowSec();
    o_age(systems, dt);
    gPerf.addMs(Perf::PARTICLES, t0);
}

typedef long (*ParticleRenderFn)(void* r, void* ps, const void* cam, int w, int h, float fov, unsigned a,
                                 unsigned b, float c, const void* m0, const void* m1, const void* light);
ParticleRenderFn o_particleRender;
int gParticleDrawDepth;  // renderForward calls render: count the outer call only
Mat4Ret h_viewProj(const void* cam, int w, int h, float fov);
Mat4Ret h_viewProjStable(const void* cam, int w, int h, float fov);  // v92: the flares' matrix (softbody_glue.h)
// The overdraw budget (particle_par.h): the systems' vectors shortened for this draw only.
float gFillBudget = pp::kFillBudget;  // harness "fillbudget <screens>" (0: off)
double gFillCover[pp::kSystems], gFillTotal, gFillDrawn;  // harness "pfill": the last draw's screens of quads
long h_particleRender(void* r, void* ps, const void* cam, int w, int h, float fov, unsigned a, unsigned b,
                      float c, const void* m0, const void* m1, const void* light) {
    double t0 = nowSec();
    uint8_t* ends[pp::kSystems] = {};
    const bool outer = gParticleDrawDepth == 0;
    if (outer) {
        size_t n = 0;
        for (int s = 0; s < pp::kSystems; ++s) {
            const uint8_t* hd = (const uint8_t*)ps + s * pp::kHeader;
            if (pp::vecEnd(hd) > pp::vecBegin(hd)) n += (size_t)(pp::vecEnd(hd) - pp::vecBegin(hd)) / pp::kParticle;
        }
        gFillTotal = gFillDrawn = 0;
        if (n >= 64 && w > 0 && h > 0) {  // a few chimneys and fires cannot reach the budget: no pass over them
            const Mat4Ret vp = h_viewProj(cam, w, h, fov);
            gFillTotal = pp::cover((const uint8_t*)ps, vp.m, gFillCover);
            gFillDrawn = pp::budget((uint8_t*)ps, gFillCover, ends, gFillBudget);
        }
    }
    if (outer && light) {  // the mesh renderer: a BeamNG map and the soft-body cars before the particles
        bmapg::drawForward(m0, light);
        sbg::drawForward(m0, light);
    }
    ++gParticleDrawDepth;
    long ret = o_particleRender(r, ps, cam, w, h, fov, a, b, c, m0, m1, light);
    if (--gParticleDrawDepth == 0) gPerf.addMs(Perf::PARTICLE_DRAW, t0);
    if (outer) pp::restore((uint8_t*)ps, ends);
    return ret;
}

typedef unsigned (*SwapFn)(void* display, void* surface);
SwapFn o_swap;

// ---- multiplayer glue ------------------------------------------------------------

// Keeps the session answering while the main thread is not drawing: loading a
// level (the joiner right after it is let in), or the app in the background
// (the host switched apps to send the join code). Frames normally drive
// gMp.update; this only steps in when they have stopped for a moment.
double gLastNetTick;
void* netThreadMain(void*) {
    for (;;) {
        int fd = -1;
        {
            MpLock l;
            if (gMp.status != mp::OFF || gMp.discovering) fd = gMp.sock.fd();
        }
        if (fd >= 0) {
            pollfd p = {fd, POLLIN, 0};
            poll(&p, 1, 100);
        } else {
            usleep(200000);
        }
        MpLock l;
        double now = nowSec();
        if (now - gLastNetTick > 0.25 && (gMp.status != mp::OFF || gMp.discovering)) gMp.update(now);
    }
    return nullptr;
}
void startNetThread() {
    static bool started;
    if (started) return;
    started = true;
    pthread_t t;
    if (pthread_create(&t, nullptr, netThreadMain, nullptr) == 0) pthread_detach(t);
}
// The session runs once per drawn frame (menus and pause included), on the main
// thread; netThreadMain covers the gaps.
void netTick() {
    MpLock l;
    gLastNetTick = nowSec();
    double now = nowSec();
    if (gMp.active() && gActive && gCam && e_basis) {
        Vec3 r, u, f;
        e_basis(gCam, &r, &u, &f);
        Vec3 feet = bodyFeet();
        float fp[3] = {feet.x, feet.y, feet.z};
        gMp.setLocal(fp, atan2f(f.x, f.z), asinf(fmaxf(-1.0f, fminf(1.0f, f.y))), gAnim.tool, gDead ? 1 : 0);
        float cp[3] = {}, cq[4] = {0, 0, 0, 1}, cv[3] = {}, steer = 0;
        int driving = -1;
        if (drv::gDrive >= 0 && gPhysScene) {  // soft-body cars are not shared
            const car::Car& c = drv::gW.cars[drv::gDrive];
            car::V3 p = car::chassisPos(gPhysScene, c);
            car::Q q = car::chassisQ(gPhysScene, c);
            const char* pb = car::physBody(drv::gPhys, c.chassis);
            car::V3 vel = pb ? car::rd3(pb + car::kPbVel) : car::v3(0, 0, 0);
            cp[0] = p.x; cp[1] = p.y; cp[2] = p.z;
            cq[0] = q.x; cq[1] = q.y; cq[2] = q.z; cq[3] = q.w;
            cv[0] = vel.x; cv[1] = vel.y; cv[2] = vel.z;
            steer = c.steer;
            driving = drv::gDrive;
        }
        gMp.setLocalCar(driving, drv::gSeat, cp, cq, cv, steer);
    }
    gMp.update(now);
    for (int i = 0; i < gMp.nEvents; ++i) {
        const mp::Event& e = gMp.events[i];
        if (!gActive || !gApp) continue;
        if (e.type == mp::EV_CARVE) {  // another player's crash
            drv::carveAt(car::v3(e.eye[0], e.eye[1], e.eye[2]), e.fwd[0]);
            continue;
        }
        if (e.type == mp::EV_CARHIT) {  // their car took a hit: its health, fire, and us if we ride in it
            if (gPhysScene) drv::carHit(e.tool, e.fwd[0], e.fwd[1], e.fwd[2] > 0.5f, false);
            continue;
        }
        if (e.type == mp::EV_CARBOOM) {  // their burning car blew up (they deal the damage)
            if (gPhysScene && e.tool < drv::gW.n) drv::explodeCar(e.tool, car::v3(e.eye[0], e.eye[1], e.eye[2]), false);
            continue;
        }
        if (e.type == mp::EV_CARSPAWN) {  // they spawned a car: the same one here, same place
            if (drv::gNSpawnQ < 4) drv::gSpawnQ[drv::gNSpawnQ++] = {e.tool, e.eye[0], e.eye[1], e.eye[2], e.fwd[0], false};
            continue;
        }
        if (e.type != mp::EV_FIRE) continue;
        Aim a;
        aimFrom(e.eye, e.fwd, a);
        fireAt(a, e.tool, false, e.seed);
    }
    gMp.nEvents = 0;
}

// Files in the app's private folder: our device id, and the host's ban list.
bool appFile(const char* name, char* out, size_t n) {
    char pkg[128] = {};
    FILE* f = fopen("/proc/self/cmdline", "rb");
    if (!f) return false;
    size_t k = fread(pkg, 1, sizeof pkg - 1, f);
    fclose(f);
    pkg[k < sizeof pkg ? k : sizeof pkg - 1] = 0;
    if (char* colon = strchr(pkg, ':')) *colon = 0;
    if (!pkg[0]) return false;
    snprintf(out, n, "/data/data/%s/files/%s", pkg, name);
    return true;
}

void loadUid() {
    if (gUid) return;
    char path[256];
    if (appFile("mp_id", path, sizeof path)) {
        if (FILE* f = fopen(path, "rb")) { if (fread(&gUid, sizeof gUid, 1, f) != 1) gUid = 0; fclose(f); }
    }
    if (gUid) return;
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    gUid = ((uint64_t)ts.tv_sec << 32) ^ (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 16) ^ (uint64_t)(uintptr_t)&ts;
    if (!gUid) gUid = 1;
    if (appFile("mp_id", path, sizeof path))
        if (FILE* f = fopen(path, "wb")) { fwrite(&gUid, sizeof gUid, 1, f); fclose(f); }
}

void loadBans() {
    MpLock l;
    char path[256];
    if (!appFile("mp_bans", path, sizeof path)) return;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    int n = 0;
    if (fread(&n, sizeof n, 1, f) == 1 && n >= 0 && n <= mp::kBans &&
        fread(gMp.banUid, sizeof(uint64_t), (size_t)n, f) == (size_t)n && fread(gMp.banIp, sizeof(uint32_t), (size_t)n, f) == (size_t)n)
        gMp.nBans = n;
    fclose(f);
}

void saveBans() {
    MpLock l;
    char path[256];
    if (!appFile("mp_bans", path, sizeof path)) return;
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fwrite(&gMp.nBans, sizeof gMp.nBans, 1, f);
    fwrite(gMp.banUid, sizeof(uint64_t), (size_t)gMp.nBans, f);
    fwrite(gMp.banIp, sizeof(uint32_t), (size_t)gMp.nBans, f);
    fclose(f);
}

#include "gpu_time.h"

unsigned gSwaps;  // frames shown (the soft-body cars' last-frame node positions)
unsigned h_swap(void* display, void* surface) {
    ++gSwaps;
    netTick();
    sky::frame();  // the time of day for the next frame (Pause > Sky)
    gPerf.endFrame(nowSec());
    gpuT::swapBefore();
    const unsigned r = o_swap(display, surface);
    gpuT::swapAfter();
    return r;
}

typedef long (*VoxelRenderFn)(void* r, const void* cam, int w, int h, float fov, unsigned a, const float* b,
                              unsigned c, float d, const void* m0, const void* m1, const void* cull);
VoxelRenderFn o_voxelRender;
void rainBeforeWorld(void* r, const void* m0);                     // v95: native/rain_gl.h, further down
void rainAfterWorld(const void* cam, int w, int h, float fov);
// v92: the viewport the engine's tonemap pass put the 3D picture on the screen with (h_glDrawArrays), and the
// frame: the flares are drawn through it, whatever viewport the UI starts with (on the phone the flares sat
// about 9 % nearer the screen's middle than the lamps, a centred 0.905 scale the desktop never showed)
GLint gFinalVp[4];
unsigned gFinalSwap = ~0u;
long h_voxelRender(void* r, const void* cam, int w, int h, float fov, unsigned a, const float* b, unsigned c,
                   float d, const void* m0, const void* m1, const void* cull) {
    double t0 = nowSec();
    gpuT::mark(gpuT::SHADOWMAPS);
    gpuT::finishSwitch(gpuT::kOursShadow);
    rainBeforeWorld(r, m0);  // v95: the rain's cover map, the wet voxels (timed as the rain's own part)
    smapg::frame(cam, w, h, fov, m0);  // the sun's shadow maps first: before anything of this frame's G-buffer
    gPerf.addMs(Perf::SHADOWMAPS, t0);
    t0 = nowSec();
    gpuT::mark(gpuT::GBUFFER);
    gpuT::finishSwitch(0);
    long ret = o_voxelRender(r, cam, w, h, fov, a, b, c, d, m0, m1, cull);
    gpuT::finishSwitch(gpuT::kOursMap);
    bmapg::drawDeferred(cam, w, h, fov, m0, m1);  // a BeamNG map into the G-buffer, lit with the world
    gpuT::finishSwitch(gpuT::kOursCars);
    sbg::drawDeferred(cam, w, h, fov, m0, m1);  // soft-body cars into the G-buffer, lit with the world
    rainAfterWorld(cam, w, h, fov);  // v95: the frame's depth and camera, for the rain
    gpuT::finishSwitch(0);
    gpuT::mark(gpuT::AFTER);
    gPerf.addMs(Perf::WORLD_DRAW, t0);
    return ret;
}

// VoxelRenderer::upload (App::loadLevel) and buildShadowsOnly build the level's shadow volume
// here: at a texel it fits shadow::kBudget at (shadow_budget.h), not the 802 MB New York made.
typedef void (*ShadowBuildFn)(void* sv, const void* scene, float texel);
ShadowBuildFn o_shadowBuild;
void h_shadowBuild(void* sv, const void* scene, float texel) {
    float lo[3], hi[3];
    if (shadow::bounds(scene, lo, hi)) {
        const float t = shadow::texel(lo, hi, texel);
        if (t != texel)
            LOG("shadow volume over %.0f x %.0f x %.0f m: %.0f M texels at %.2f m, built at %.2f m (%.0f M)", hi[0] - lo[0],
                hi[1] - lo[1], hi[2] - lo[2], shadow::texels(lo, hi, texel) / 1e6, texel, t, shadow::texels(lo, hi, t) / 1e6);
        texel = t;
    }
    gSvReady = false;
    o_shadowBuild(sv, scene, texel);
    gSv = sv;  // moving shadows (shadow_motion.h): this volume, primed by the next batch
    gSvTexel = texel;
    gSm.reset();
    gSvReady = true;
    gLightAttachPending = true;  // a level was just built: its lights at the next step
}

// Levels too big to hold unpacked (voxel_budget.h) load with the engine's compressed voxels, as on
// phones under 4 GB: VoxelStore mode 1 for that level, and a sweep every few shapes while it loads.
// App::applyMemoryTier's own mode and budget (hooked) come back with the next level that fits.
typedef void (*SceneMutFn)(void* scene);
typedef void (*ShapeMutFn)(void* shape);
typedef void (*SurfaceFn)(void* shape, const void* palette);
typedef void (*StoreModeFn)(int mode);
typedef void (*StoreBudgetFn)(long long bytes);
SceneMutFn o_expandVoxels;
ShapeMutFn o_shapeStats;
SurfaceFn o_buildSurface;
StoreModeFn o_storeMode;
StoreBudgetFn o_storeBudget;
int (*e_storeModeNow)();
void (*e_storeSweep)(void* scene);
int (*e_totalMemoryMB)();
long (*e_storeExpansions)();  // harness "slots": shapes unpacked, and packed again, so far
long (*e_storeEvictions)();
int gTierMode = 0;           // the VoxelStore mode the memory tier asked for (0: unpacked, MemTier 3)
long long gTierBudget = 0;   // and its budget (0 at tier 3)
bool gPacked = false;        // the current level keeps compressed voxels although its tier unpacks them
int gLoadedShapes = 0;

void h_storeMode(int mode) {
    gTierMode = mode;
    o_storeMode(gPacked ? 1 : mode);
}
void h_storeBudget(long long bytes) {
    gTierBudget = bytes;
    o_storeBudget(gPacked ? vbud::budget(bytes) : bytes);
}
// What VoxelStore::sweep does every frame in App::run, every kSweepEvery shapes while a level loads:
// the shapes unpacked longest ago are packed again above the budget.
void loadSweep() {
    if (gLoading && ++gLoadedShapes % vbud::kSweepEvery == 0 && e_storeModeNow && e_storeSweep && e_storeModeNow() == 1)
        e_storeSweep(gLoading);
}
// SceneFile::parse: the level's shapes are read (RLE) and are about to be unpacked.
void h_expandVoxels(void* scene) {
    gMetaScene = scene;
    const long long cells = vbud::cells(scene);
    const int mb = e_totalMemoryMB ? e_totalMemoryMB() : 0;
    const bool pack = gTierMode == 0 && vbud::pack(cells, mb);
    if (pack != gPacked) {
        gPacked = pack;
        o_storeMode(pack ? 1 : gTierMode);
        o_storeBudget(pack ? vbud::budget(gTierBudget) : gTierBudget);
    }
    if (pack)
        LOG("level of %.0f M voxel cells (%.1f GB unpacked) on a %d MB phone: voxels kept compressed, at most %lld MB unpacked",
            cells / 1e6, cells * vbud::kBytesPerCell / 1e9, mb, vbud::budget(gTierBudget) >> 20);
    gLoading = scene;
    gLoadedShapes = 0;
    o_expandVoxels(scene);
}
void h_shapeStats(void* shape) {
    o_shapeStats(shape);
    loadSweep();
}
void h_buildSurface(void* shape, const void* palette) {
    o_buildSurface(shape, palette);
    loadSweep();
}

// Content::readCompressed: only SceneFile::parse calls it, with the level's scene, decompressed.
// What the engine drops from it is read from the same bytes (scene_meta.h).
typedef bool (*ReadCompressedFn)(const void* path, void* out);
ReadCompressedFn o_readCompressed;
bool h_readCompressed(const void* path, void* out) {
    const bool r = o_readCompressed(path, out);
    meta::release(gMeta);
    gMetaScene = nullptr;
    uint8_t* const* v = (uint8_t* const*)out;
    if (r && v[0] && v[1] > v[0]) {
        if (meta::read(v[0], (size_t)(v[1] - v[0]), gMeta)) {
            int off = 0;
            for (size_t i = 0; i < gMeta.nShapes; ++i) off += meta::noCollide(gMeta, (int)i);
            if (!off) { free(gMeta.noCollide); gMeta.noCollide = nullptr; }  // every shape collides: h_collidePair checks nothing
            LOG("scene: %zu shapes, %d with collide=\"false\", %d vehicles with their own settings", gMeta.nShapes, off, gMeta.nVehicles);
        } else {
            LOG("scene: extras not read (layout not recognised): every shape collides, cars from their shapes");
        }
    }
    return r;
}

// ---- hooks ----------------------------------------------------------------
// Every view the engine renders with (viewProj, viewProjStable, basis) comes from
// Camera::view through the PLT, so shaking it here moves the whole picture, the
// crosshair aim and our in-world items together. Camera yaw/pitch are untouched.
bool (*gModView)(float* m);  // modrt::view: a mod script's camera, set in installHooks
Mat4Ret h_view(const void* cam) {
    Mat4Ret r = o_view(cam);
    if (gActive && cam == gCam && gModView && gModView(r.m)) return r;
    if (gActive && cam == gCam && !gDriving() && !cs::idle(gShake)) cs::applyToView(gShake, r.m);
    return r;
}

void explosionAt(void* app, const Vec3& pos, float size, bool mine, int cause) {
    if (gCam) {
        Vec3 e = camPos(gCam);
        cs::explosion(gShake, len(Vec3{pos.x - e.x, pos.y - e.y, pos.z - e.z}), size);
    }
    if (mine) explosionDamage(pos, size, cause);  // others' bombs: their phone does the damage
    sbg::explode(pos, size);  // e_explode is the engine's own: the App::explode hook does not see it
    if (e_explode) e_explode(app, &pos, size);
}

// Damage overlay, death and respawn; once per game frame.
void tickHealth(float dt) {
    MpLock l;
    if (gSpawnGrace > 0) gSpawnGrace -= dt;
    float h = currentHealth();
    if (h < gShownHealth - 0.01f) {
        gHurt = fmaxf(gHurt, dmg::hurtAlpha(gShownHealth - h));
        gHurtHold = 0.15f;
    }
    gShownHealth = h;
    if (gHurtHold > 0) gHurtHold -= dt;
    else gHurt = fmaxf(0.0f, gHurt - dt * 0.55f);  // fades back to normal over ~1 s

    bool alive = currentAlive();
    if (!alive && !gDead) {
        gDead = true;
        gDeadT = 0;
        gRespawnAsked = false;
        gFireHeld = false;
    }
    if (gMp.active() && gMp.deathText[0]) memcpy(gDeathText, gMp.deathText, sizeof gDeathText);
    if (!gDead) return;
    gDeadT += dt;
    if (gDeadT >= dmg::kRespawnTime && !gRespawnAsked) {
        gRespawnAsked = true;
        if (gHaveSpawn) { gBody = gSpawn; gVelY = 0; gViewOff = 0; }
        gSpawnGrace = 2.0f;
        if (gMp.active()) gMp.respawn(nowSec());
        else gHealth = dmg::kMaxHealth;
    }
    if (gRespawnAsked && currentAlive()) {
        gDead = false;
        gHurt = 0;
        gShownHealth = currentHealth();
        gDeathText[0] = 0;
        gMp.deathText[0] = 0;
    }
}


// While driving: the camera's forward, and which way yaw / pitch turn it (read
// once from Camera::basis, so the chase camera does not assume the engine's
// conventions).
Vec3 camFwd(void* cam) { Vec3 r, u, f; e_basis(cam, &r, &u, &f); return f; }
void learnCamSigns(void* cam) {
    if (drv::gCamYawSign != 0 || !e_basis) return;
    float* yp = (float*)((char*)cam + 0xC);
    float* pp = (float*)((char*)cam + 0x10);
    float y0 = *yp, p0 = *pp;
    Vec3 f0 = camFwd(cam);
    *yp = y0 + 0.05f;
    Vec3 f1 = camFwd(cam);
    *yp = y0;
    *pp = p0 + 0.05f;
    Vec3 f2 = camFwd(cam);
    *pp = p0;
    float da = drv::wrapPi(atan2f(f1.x, f1.z) - atan2f(f0.x, f0.z));
    if (fabsf(da) > 1e-4f) drv::gCamYawSign = da > 0 ? 1.0f : -1.0f;
    if (fabsf(f2.y - f0.y) > 1e-4f) drv::gCamPitchSign = f2.y > f0.y ? 1.0f : -1.0f;
}
float camElevation(void* cam) { return asinf(fmaxf(-1.0f, fminf(1.0f, camFwd(cam).y))); }
float* camYawP(void* cam) { return (float*)((char*)cam + 0xC); }
float* camPitchP(void* cam) { return (float*)((char*)cam + 0x10); }
float carHeading(const void* scene, const car::Car& c) {
    car::V3 f = car::rot(car::chassisQ(scene, c), car::v3(0, 0, -1));
    return atan2f(f.x, f.z);
}
double gLookAt;    // when the player last turned the chase camera
float gCamDist;

// Out of the car: beside it on solid ground, else on top of it. Sides are
// picked in world directions from the car's heading, at the height of its
// centre (in the car's own frame a car on its side has its "left" in the
// street, and the player fell through into the void, v28). A spot counts only
// with ground at most 1 m below the car's lowest point and room to stand.
void exitCar(void* cam, const void* scene) {
    const car::Car& c = drv::gW.cars[drv::gDrive];
    car::V3 cpos = car::chassisPos(scene, c);
    car::Q q = car::chassisQ(scene, c);
    car::V3 mid = car::scl(car::add(c.boxLo, c.boxHi), 0.5f);
    car::V3 centre = car::add(cpos, car::rot(q, mid));
    car::V3 corner[8];
    float lowest = 1e9f, highest = -1e9f;
    for (int k = 0; k < 8; ++k) {
        car::V3 l = car::v3((k & 1) ? c.boxHi.x : c.boxLo.x, (k & 2) ? c.boxHi.y : c.boxLo.y, (k & 4) ? c.boxHi.z : c.boxLo.z);
        corner[k] = car::add(cpos, car::rot(q, l));
        lowest = fminf(lowest, corner[k].y);
        highest = fmaxf(highest, corner[k].y);
    }
    car::V3 fwd = car::flat(car::rot(q, car::v3(0, 0, -1))), right = car::flat(car::rot(q, car::v3(1, 0, 0)));
    if (fabsf(fwd.y) > 0.5f) fwd = car::v3(0, 0, -1);    // standing on its nose or tail
    if (fabsf(right.y) > 0.5f) right = car::v3(1, 0, 0);  // flat() keeps a vertical axis as is
    right = car::unit(car::sub(right, car::scl(fwd, car::dot(right, fwd))));
    car::V3 dirs[4] = {car::scl(right, -1.0f), right, car::scl(fwd, -1.0f), fwd};  // left, right, behind, ahead
    auto standable = [&](car::V3 at, float maxDrop, car::V3* feet) {
        Vec3 top = {at.x, at.y, at.z};
        float g = ray(top, Vec3{0, -1, 0}, maxDrop);
        if (g >= maxDrop) return false;
        Vec3 f = {at.x, at.y - g, at.z};
        if (ray(Vec3{f.x, f.y + 0.05f, f.z}, Vec3{0, 1, 0}, kStand + 0.1f) < kStand) return false;  // no headroom
        *feet = drv::v(f);
        return true;
    };
    car::V3 feet = car::v3(centre.x, highest + 0.05f, centre.z);  // nothing works: on top of it
    bool found = false;
    for (const car::V3& d : dirs) {
        float reach = 0;
        for (const car::V3& k : corner) reach = fmaxf(reach, car::dot(car::sub(k, centre), d));
        reach += 0.6f;
        car::V3 at = car::add(centre, car::scl(d, reach));
        if (car::castRay(drv::gW, c, scene, centre, d, reach + 0.3f) >= 0) continue;  // a wall
        if (standable(at, (at.y - lowest) + 1.0f, &feet)) { found = true; break; }
    }
    if (!found) standable(car::v3(centre.x, highest + 2.0f, centre.z), 2.0f + (highest - lowest) + 1.0f, &feet);
    gEye = kStand;
    gBody = Vec3{feet.x, feet.y + kStand, feet.z};
    gVelY = 0;
    gViewOff = 0;
    camPos(cam) = gBody;
    gLastWritten = gBody;
    gBodyValid = true;
    drv::gDrive = -1;
}
// Every frame: find cars, handle DRIVE / RIDE / EXIT, and in the driver's seat
// read the controls (GAS / BRAKE / STOP on the right, < and > steer). The chase
// camera is placed after the physics step (chaseCam). True when it handled the frame.
bool driveFrame(void* cam, float mx, float my, bool up, bool down, bool fast, float lx, float ly, double dt) {
    (void)mx; (void)my;
    drv::carveHits();
    const void* scene = gPhysScene;
    bool tap = gDriveTap;
    gDriveTap = false;
    bool atWheel = gDriving() && drv::gSeat == 0 && !gUiCapture && !gDead && !gScriptPilot;
    sbg::camModeRead();
    if (hudTap(HUD_CAMERA)) sbg::setCamMode((gChaseMode + 1) % (sbg::hasEye() ? 4 : 3));  // v93: inside a soft-body car as the 4th
    // the lights and indicators: the HUD's headlight button, and the arrows and hazard of its warning-light bar
    if (!gDriving()) gLights = gSignal = 0;
    if (atWheel && hudTap(HUD_LIGHTS)) gLights = (gLights + 1) % 3;
    int sig = gSignal;
    if (atWheel && hudTap(HUD_SIGL)) sig = gSignal == 1 ? 0 : 1;
    if (atWheel && hudTap(HUD_SIGR)) sig = gSignal == 2 ? 0 : 2;
    if (atWheel && hudTap(HUD_HAZARD)) sig = gSignal == 3 ? 0 : 3;
    if (sig != gSignal) { gSignal = sig; gSignalAt = nowSec(); }
    bool blink = blinkOn();
    if (blink != gBlinkWas) {  // the relay clicks on each edge
        gBlinkWas = blink;
        if (sba::gTickPcm < 0) sba::makeTick();
        __atomic_add_fetch(&sba::gTickWant, 1, __ATOMIC_RELAXED);
    }
    sba::gHornWant = atWheel && hudHeld(HUD_HORN) ? 1.0f : 0.0f;
    if (sba::gHornWant > 0 && sba::gHornPcm < 0) sba::makeHorn();
    if (sbg::driveFrame(cam, lx, ly, up, down, fast, dt, &tap)) return true;  // in a soft-body car
    if (!scene || !drv::gW.n) { drv::gDrive = drv::gNear = -1; return false; }
    if (!gDriving()) {
        drv::gNear = gDead || gUiCapture ? -1 : car::nearest(drv::gW, scene, drv::v(bodyFeet()), 2.0f);
        drv::gNearSeat = drv::freeSeat(drv::gNear);
        if (drv::gNearSeat < 0) drv::gNear = -1;
        if (!tap || drv::gNear < 0) return false;
        drv::gDrive = drv::gNear;
        drv::gSeat = drv::gNearSeat;
        drv::gThrottle = drv::gSteerIn = 0;
        drv::gBrake = false;
        gFireHeld = gFirePending = false;
        learnCamSigns(cam);
        const car::Car& c = drv::gW.cars[drv::gDrive];
        drv::gLastHeading = carHeading(scene, c);
        if (drv::gCamYawSign != 0 && e_basis) {  // start behind the car, looking a little down
            Vec3 f = camFwd(cam);
            *camYawP(cam) += drv::wrapPi(drv::gLastHeading - atan2f(f.x, f.z)) * drv::gCamYawSign;
        }
        if (drv::gCamPitchSign != 0 && e_basis) *camPitchP(cam) += (-0.3f - camElevation(cam)) * drv::gCamPitchSign;
        gCamDist = 0;
        gLookAt = 0;
    } else if (tap || gDead) {
        exitCar(cam, scene);
        return false;
    } else {
        int seat = drv::keepSeat();  // another phone took our seat at the same moment
        if (seat < 0) { exitCar(cam, scene); return false; }
        drv::gSeat = seat;
    }
    double now = nowSec();

    // Look with the right side as always. The stick does nothing in a car (the
    // camera stays where chaseCam put it).
    Vec3 eye = gLastWritten;
    float yaw0 = camYaw(cam), pitch0 = camPitch(cam);
    bool blocked = gUiCapture || gDead || gScriptPilot;
    if (!blocked) o_applyTouch(cam, 0, 0, false, false, false, lx, ly, dt);  // lx, ly: the look drag; mx, my: the hidden stick
    camPos(cam) = eye;
    if (camYaw(cam) != yaw0 || camPitch(cam) != pitch0) gLookAt = now;
    bool driver = drv::gSeat == 0 && !blocked;
    if (hudDriving()) { up = hudHeld(HUD_GAS); down = hudHeld(HUD_BRAKE); fast = hudHeld(HUD_HBRAKE); }
    if (!driver) up = down = fast = false;
    float str = driver ? steerInput() : 0.0f;
    // The engine calls this twice a frame: touch controls, then the gamepad
    // (all zero on a phone). Combine what arrives between physics steps, or the
    // second call wipes GAS, BRAKE and steering before the step reads them (v24).
    static bool accUp, accDown, accFast;
    static float accStr;
    if (drv::gStepped) { accUp = accDown = accFast = false; accStr = 0; drv::gStepped = false; }
    accUp |= up; accDown |= down; accFast |= fast;
    if (fabsf(str) > fabsf(accStr)) accStr = str;
    // GAS forward; BRAKE slows, then reverses once stopped (car.h brakes when
    // the throttle opposes the motion); STOP holds the brakes.
    drv::gThrottle = accUp ? 1.0f : (accDown ? -1.0f : 0.0f);
    drv::gSteerIn = accStr;
    drv::gBrake = accFast;
    drv::gInputAt = now;
    return true;
}

// Chase camera, right after each physics step: it sits behind where the car is
// drawn this frame. Placed before the step (v25) it was one uneven frame step
// behind the car, so the car shook on screen. It turns with the car, swings
// back behind it a moment after the player stops looking around, rides over the
// suspension's bounce, never goes below the ground or through walls.
float gCamTargetY;
void chaseCam(float dt) {
    void* cam = gCam;
    const void* scene = gPhysScene;
    if (!cam || !gActive || drv::gDrive < 0 || !scene) return;
    float fdt = dt > 0 ? fminf(dt, 0.1f) : 0.0f;
    double now = nowSec();
    car::Car& c = drv::gW.cars[drv::gDrive];
    car::V3 cpos = car::chassisPos(scene, c);
    car::Q q = car::chassisQ(scene, c);
    float heading = carHeading(scene, c);
    float turn = drv::wrapPi(heading - drv::gLastHeading);
    drv::gLastHeading = heading;
    if (e_basis && drv::gCamYawSign != 0) {
        *camYawP(cam) += turn * drv::gCamYawSign;
        if (now - gLookAt > 1.2 && fabsf(c.speed) > 1.5f) {
            Vec3 f = camFwd(cam);
            float off = drv::wrapPi(heading - atan2f(f.x, f.z));
            *camYawP(cam) += off * drv::gCamYawSign * fminf(1.0f, fdt * 2.0f);
        }
    }
    if (e_basis && drv::gCamPitchSign != 0) {
        float elev = camElevation(cam);
        if (elev < -1.0f) *camPitchP(cam) += (-1.0f - elev) * drv::gCamPitchSign;
        if (elev > 0.3f) *camPitchP(cam) += (0.3f - elev) * drv::gCamPitchSign;
    }
    car::V3 mid = car::scl(car::add(c.boxLo, c.boxHi), 0.5f), size = car::sub(c.boxHi, c.boxLo);
    car::V3 target = car::add(car::add(cpos, car::rot(q, mid)), car::v3(0, 0.5f * size.y + 0.7f, 0));
    // Height eased (about 0.15 s), so the suspension's bounce does not shake the view.
    gCamTargetY = gCamDist <= 0 ? target.y : gCamTargetY + (target.y - gCamTargetY) * fminf(1.0f, fdt * 7.0f);
    target.y = gCamTargetY;
    float want = car::clampf(0.75f * car::length(size) + 2.0f, 5.0f, 14.0f) * kChaseScale[gChaseMode];
    car::V3 back = car::scl(drv::v(e_basis ? camFwd(cam) : Vec3{0, 0, 1}), -1.0f);
    float hit = car::castRay(drv::gW, c, scene, target, back, want + 0.4f);
    if (hit >= 0) want = fmaxf(0.8f, hit - 0.4f);
    // Pull in at once when something is in the way; ease back out.
    gCamDist = (gCamDist <= 0 || want < gCamDist) ? want : gCamDist + (want - gCamDist) * fminf(1.0f, fdt * 3.0f);
    Vec3 eye = drv::w(car::add(target, car::scl(back, gCamDist)));
    camPos(cam) = eye;
    gLastWritten = eye;
    gEye = kStand;
    gBody = Vec3{cpos.x, cpos.y + kStand, cpos.z};  // what other players see
    gVelY = 0;
    gSpeed = fabsf(c.speed);
    gGrounded = true;
}
// Mod scripts read the touch controls as a PC player's keys and mouse: the stick as W/A/S/D (and
// the up/down/left/right actions), JUMP / CROUCH as space / ctrl, the look drag as mousedx / mousedy
// (the engine turns it into 0.00245 rad per unit, about a PC mouse pixel). The stick's direction
// comes from the engine moving a level scratch copy of the camera (applyTouch reads and writes
// only +0x0..+0x38), so no sign convention of the stick is assumed.
void modStick(void* cam, float mx, float my, bool up, bool down, float lx, float ly) {
    gModLookX += lx;
    gModLookY += ly;
    auto set = [](const char* k) { int i = sh::keyIndex(k); if (i >= 0) gModKeys[i] = true; };
    if (up) { set("space"); set("jump"); }
    if (down) { set("ctrl"); set("crouch"); }
    if (mx * mx + my * my < 0.25f * 0.25f || !e_basis) return;  // dead zone
    alignas(16) unsigned char tmp[0x3c];
    memcpy(tmp, cam, sizeof tmp);
    tmp[0x38] = 0;
    *(float*)(tmp + 0x10) = 0;  // pitch: level
    o_applyTouch(tmp, mx, my, false, false, false, 0, 0, 1.0);
    Vec3 p0 = camPos(cam), p1 = camPos(tmp), f = camFwd(cam);
    float dx = p1.x - p0.x, dz = p1.z - p0.z, dl = sqrtf(dx * dx + dz * dz), fl = sqrtf(f.x * f.x + f.z * f.z);
    if (!(dl > 1e-6f) || !(fl > 1e-6f)) return;
    float fx = f.x / fl, fz = f.z / fl;
    float ahead = (dx * fx + dz * fz) / dl, right = (dz * fx - dx * fz) / dl;  // right of the view: (-fz, 0, fx)
    if (ahead > 0.38f) { set("w"); set("up"); }
    if (ahead < -0.38f) { set("s"); set("down"); }
    if (right > 0.38f) { set("d"); set("right"); }
    if (right < -0.38f) { set("a"); set("left"); }
}

void h_applyTouch(void* cam, float mx, float my, bool up, bool down, bool fast, float lx, float ly, double dt) {
    gCam = cam;
    gActive = gEnabled && gScene && gApp;
    if (gTestTouchOn) { mx = gTestTouch[0]; my = gTestTouch[1]; lx = gTestTouch[2]; ly = gTestTouch[3]; }
    if (gModWantInput && !gUiCapture && !gDead) modStick(cam, mx, my, up, down, lx, ly);
    if (!gActive || *((unsigned char*)cam + 0x38)) {
        o_applyTouch(cam, mx, my, up, down, fast, lx, ly, dt);
        return;
    }
    if (!gHaveSpawn) { gSpawn = camPos(cam); gHaveSpawn = true; }
    if (driveFrame(cam, mx, my, up, down, fast, lx, ly, dt)) return;
    walk(cam, mx, my, up, down, fast, lx, ly, dt);
}

void h_projUpdate(void* proj, const void* scene, float dt, void* impacts, void* splashes) {
    gProj = proj;
    gScene = scene;
    o_projUpdate(proj, scene, dt, impacts, splashes);
}

bool h_inputPressed(const void* input, int button) {
    bool r = o_inputPressed(input, button);
    // In first person the engine's tap-to-shoot is replaced by the FIRE button.
    if (gInShooting && gActive) return false;
    return r;
}

// The engine passes its field of view here (it forwards it to Camera::viewProj),
// not a time step, so time comes from frameDt().
void h_updateShooting(void* app, int w, int h, float fovDeg) {
    gApp = app;
    ++gFrame;
    if (fovDeg > 10.0f && fovDeg < 170.0f) gFovDeg = fovDeg;
    gInShooting = true;
    o_updateShooting(app, w, h, fovDeg);
    gInShooting = false;
    float fdt = frameDt();
    gNow += fdt;

    for (ShotTrail& t : gTrails) {
        if (!t.used) continue;
        t.age += fdt;
        if (t.age > t.life) t.used = false;
    }
    for (Flash& f : gFlashes) {
        if (!f.used) continue;
        f.age += fdt;
        if (f.age > f.life) f.used = false;
    }
    updateRockets(app, fdt);
    drv::flushSpawns(app);
    sbg::flush(app);
    drv::flushBooms(app);
    for (int i = 0; i < kKeyBtns; ++i) {  // the HUD's key buttons, for this frame of the scripts
        KeyBtn& b = gKeyBtn[i];
        if (b.key >= 0 && b.at >= 0 && nowSec() - b.at < 0.3 && (b.tap || gRouter.held(BTN_KEY0 + i))) gModKeys[b.key] = true;
        b.tap = false;
    }
    if (gModFrame) gModFrame(fdt);
    gScriptPilot = gModPilot && *gModPilot;
    if (gModSyncCamera) gModSyncCamera();

    if (!gActive) { gFireHeld = false; gRouter.clear(); gFirePending = false; return; }
    if (gWarmNext < 0) gWarmNext = 0;
    warmSounds();

    if ((gFirePending || gFireHeld) && gNow >= gNextFire && !wv::switching(gAnim) && !gDead && !gUiCapture && !gScriptPilot && !gDriving() &&
        gGrab.body < 0 && !gFireBlock) {
        gNextFire = gNow + kCooldown[gAnim.tool];
        fire(gAnim.tool);
    }
    gFirePending = false;

    if (gSledgeDue >= 0) {
        gSledgeDue -= fdt;
        if (gSledgeDue < 0) sledgeHit();
    }

    // Autofocus on whatever is under the crosshair, easing over ~0.15 s.
    {
        Aim fa;
        if (aim(fa)) gFocus += (fmaxf(fa.dist, 0.3f) - gFocus) * fminf(1.0f, fdt * 7.0f);
    }
    wv::update(gAnim, fdt, gSpeed, gGrounded, gLanded, gYawDelta, gPitchDelta);
    // In a car (either kind, driving or riding) the view does not shake: the walking sway followed the
    // car's speed (gSpeed), and its crashes, carving and blasts kicked it.
    if (gDriving()) gShake = cs::Shake();
    else cs::update(gShake, fdt, gAnim.walk, gAnim.bob);
    tickHealth(fdt);
    for (PendingSwing& s : gSwings) {
        if (!s.used) continue;
        s.t -= fdt;
        if (s.t <= 0) { s.used = false; sledgeLand(s.aim, false); }
    }
    gLanded = false;
    gYawDelta = gPitchDelta = 0;

    for (Fuse& f : gFuses) {
        if (!f.used) continue;
        f.t -= fdt;
        if (f.t <= 0.0f) {
            f.used = false;
            explosionAt(app, f.pos, f.size, f.mine, f.kind);
        }
    }
}

// ---- Lua API --------------------------------------------------------------
int lua_FpSetEnabled(lua_State* L) {
    bool on = l_toboolean(L, 1) != 0;
    if (on && !gEnabled) { gHaveSpawn = false; gVelY = 0.0f; gGrounded = false; gEye = kStand; gShake = cs::Shake(); resetHealth(); }
    gEnabled = on;
    return 0;
}
int lua_FpIsActive(lua_State* L) { l_pushboolean(L, gActive); return 1; }
int lua_FpSetDof(lua_State* L) { gDof = l_toboolean(L, 1) != 0; return 0; }
int lua_FpSetUpscale(lua_State* L) { us::gS.enabled = l_toboolean(L, 1) != 0; return 0; }
int lua_FpSetMovingShadows(lua_State* L) { gMovingShadows = (int)l_tonumber(L, 1); return 0; }
extern int gShadowMaps;
int lua_FpSetShadowMaps(lua_State* L) {
    const int m = (int)l_tonumber(L, 1);
    gShadowMaps = m >= 0 && m <= 2 ? m : 0;
    return 0;
}
// The desktop harness (tools/harness/render_run.cpp, RH_UPSCALE) switches it without the HUD.
extern "C" __attribute__((visibility("default"))) void fp_set_upscale(int on) { us::gS.enabled = on != 0; }
// ... and reads the SceneData physics runs on (lights, bodies) for its checks.
extern "C" __attribute__((visibility("default"))) void* fp_debug_scene() { return gPhysScene; }
void carLightsInfo(float* out);  // below, with native/carlight_gl.h
// Frame ms and worst; then for physics, breaking, particle simulation, particle
// drawing and world drawing: ms and worst; then contacts made and kept.
int lua_FpGetPerf(lua_State* L) {
    // 40 values: Lua 5.1 only promises a C function 20 free slots (v89's 10 more wrote past the stack
    // while the overlay was up, and the frame came out different)
    const int kValues = 7 + 2 * Perf::SHADOWS + 4 + 10 + 3 + 6 + 1;
    if (!l_checkstack || !l_checkstack(L, kValues)) return 0;
    gpuT::asked();  // the overlay is up: the GPU's time is measured while it is
    const Perf& p = gPerf;
    l_pushnumber(L, p.frameMs); l_pushnumber(L, p.frameMax);
    for (int i = 0; i < Perf::SHADOWS; ++i) { l_pushnumber(L, p.last[i]); l_pushnumber(L, p.worst[i]); }
    l_pushnumber(L, p.rawShown); l_pushnumber(L, p.keptShown);
    l_pushnumber(L, p.hitsShown); l_pushnumber(L, p.hitsKeptShown); l_pushnumber(L, p.hitsSkippedShown);
    l_pushnumber(L, p.last[Perf::SHADOWS]); l_pushnumber(L, p.worst[Perf::SHADOWS]);  // appended: older HUDs read the rest by position
    l_pushnumber(L, p.last[Perf::SHADOWMAPS]); l_pushnumber(L, p.worst[Perf::SHADOWMAPS]);  // v85
    l_pushnumber(L, p.last[Perf::CARSTEP]); l_pushnumber(L, p.worst[Perf::CARSTEP]);        // v89
    l_pushnumber(L, p.last[Perf::CARWAIT]); l_pushnumber(L, p.worst[Perf::CARWAIT]);
    const float* g = gpuT::gLast;
    const float other = g[gpuT::BEFORE] + g[gpuT::AFTER];
    l_pushnumber(L, g[gpuT::TOTAL]); l_pushnumber(L, gpuT::gWorst[gpuT::TOTAL]);
    l_pushnumber(L, g[gpuT::SHADOWMAPS]); l_pushnumber(L, g[gpuT::GBUFFER]);
    l_pushnumber(L, other + g[gpuT::SUN] + g[gpuT::AMBIENT] + g[gpuT::REFLECT] + g[gpuT::LAMPS] + g[gpuT::FOG] + g[gpuT::RAIN]);
    l_pushnumber(L, gpuT::gState);
    float lights[3];
    carLightsInfo(lights);
    for (float v : lights) l_pushnumber(L, v);
    // v94: the rest by pass
    l_pushnumber(L, g[gpuT::SUN]); l_pushnumber(L, g[gpuT::AMBIENT]); l_pushnumber(L, g[gpuT::REFLECT]);
    l_pushnumber(L, g[gpuT::LAMPS]); l_pushnumber(L, g[gpuT::FOG]); l_pushnumber(L, other);
    l_pushnumber(L, g[gpuT::RAIN]);  // v95: the rain (its cover map, streaks, drops)
    return kValues;
}
int lua_FpSetTool(lua_State* L) {
    int t = (int)l_tonumber(L, 1);
    if (t >= 1 && t <= wv::COUNT) gAnim.want = t;
    return 0;
}
int lua_FpGetTool(lua_State* L) { l_pushnumber(L, gAnim.want); return 1; }
int lua_FpFire(lua_State*) {
    if (gGrab.body >= 0) gGrab.throwReq = true;  // holding: FIRE throws
    else gFirePending = true;
    return 0;
}
// FpGrab() -> state (0 nothing, 1 the crosshair is on something to grab, 2 holding), the
// hand's screen position (0..1 from the top left: the centre, or where the held object is
// held), and whether the held object is too heavy to lift (dragged).
int lua_FpGrab(lua_State* L) {
    int state = gGrab.body >= 0 ? 2 : gGrabHover ? 1 : 0;
    float x = 0.5f, y = 0.5f;
    if (state == 2) {
        float aspect = gWinW > 0 && gWinH > 0 ? (float)gWinW / (float)gWinH : 16.0f / 9.0f;
        if (!gb::camToScreen(gGrab.dirCam, gFovDeg, aspect, &x, &y)) x = y = 0.5f;
    }
    l_pushnumber(L, state);
    l_pushnumber(L, x);
    l_pushnumber(L, y);
    l_pushboolean(L, state == 2 && !gGrab.lifts());
    return 4;
}

// ---- multiplayer Lua API -----------------------------------------------------------
const char* argStr(lua_State* L, int i) {
    size_t n = 0;
    const char* s = l_tolstring ? l_tolstring(L, i, &n) : nullptr;
    return s ? s : "";
}
void setStr(lua_State* L, const char* k, const char* v) { l_pushstring(L, v); l_setfield(L, -2, k); }
void setNum(lua_State* L, const char* k, double v) { l_pushnumber(L, v); l_setfield(L, -2, k); }
void setBool(lua_State* L, const char* k, bool v) { l_pushboolean(L, v); l_setfield(L, -2, k); }
bool haveTables() { return l_pushstring && l_tolstring && l_createtable && l_rawseti; }

// FpNetHost(mapId, pvp, name) -> ok.
int lua_FpNetHost(lua_State* L) {
    MpLock l;
    startNetThread();
    char name[mp::kNameLen + 1];
    snprintf(name, sizeof name, "%s", argStr(L, 3));
    bool ok = haveTables() && gMp.host(name, argStr(L, 1), l_toboolean(L, 2) != 0, nowSec());
    if (ok) loadBans();
    l_pushboolean(L, ok);
    return 1;
}
// FpNetHostOnline(mapId, pvp, name, relayAddress) -> ok; then FpNetOnline() until "ready".
// An empty relayAddress uses the free public brokers.
int lua_FpNetHostOnline(lua_State* L) {
    MpLock l;
    loadUid();
    startNetThread();
    gMp.uid = gUid;
    char name[mp::kNameLen + 1];
    snprintf(name, sizeof name, "%s", argStr(L, 3));
    bool ok = haveTables() && gMp.hostOnline(name, argStr(L, 1), l_toboolean(L, 2) != 0, argStr(L, 4), nowSec());
    if (ok) loadBans();
    l_pushboolean(L, ok);
    return 1;
}
// FpNetJoin(code, name, relayAddress) -> ok
int lua_FpNetJoin(lua_State* L) {
    MpLock l;
    loadUid();
    startNetThread();
    // A LAN join code (or a typed address) goes straight to the host; anything
    // else is an online code: public (XXXXX-XXXXX) or a relay room.
    const char* text = argStr(L, 1);
    uint32_t lanIp = mp::parseJoin(text);
    char name[mp::kNameLen + 1];
    snprintf(name, sizeof name, "%s", argStr(L, 2));
    bool ok = haveTables() &&
              (lanIp ? gMp.join(lanIp, name, gUid, nowSec()) : gMp.joinOnline(text, argStr(L, 3), name, gUid, nowSec()));
    l_pushboolean(L, ok);
    return 1;
}
// FpNetOnline() -> state ("off", "connecting", "ready", "failed"), room code, error
int lua_FpNetOnline(lua_State* L) {
    MpLock l;
    const relay::Transport& t = gMp.sock;
    const char* st = !t.isRelay() ? "off" : t.state == relay::READY ? "ready" : t.state == relay::FAILED ? "failed" : "connecting";
    l_pushstring(L, st);
    l_pushstring(L, t.code);
    l_pushstring(L, t.error);
    return 3;
}
int lua_FpNetStop(lua_State*) {
    MpLock l;
    gMp.stop(nowSec());
    gMp.stopDiscovery();
    gMp.status = mp::OFF;
    gUiCapture = false;
    return 0;
}
int lua_FpNetDiscover(lua_State* L) {
    MpLock l;
    if (l_toboolean(L, 1)) { startNetThread(); gMp.startDiscovery(nowSec()); }
    else gMp.stopDiscovery();
    return 0;
}
// List of {name, map, players, max, pvp, ip}.
int lua_FpNetServers(lua_State* L) {
    MpLock l;
    l_createtable(L, mp::kServers, 0);
    int k = 0;
    for (const mp::Server& s : gMp.servers) {
        if (!s.used) continue;
        l_createtable(L, 0, 6);
        setStr(L, "name", s.name); setStr(L, "map", s.map); setStr(L, "code", s.code);
        setNum(L, "players", s.players); setNum(L, "max", s.max); setBool(L, "pvp", s.pvp);
        l_rawseti(L, -2, ++k);
    }
    return 1;
}
// status, map, isHost, pvp, myId, players
int lua_FpNetStatus(lua_State* L) {
    MpLock l;
    l_pushstring(L, mp::statusName(gMp.status));
    l_pushstring(L, gMp.map);
    l_pushboolean(L, gMp.isHost);
    l_pushboolean(L, gMp.pvp);
    l_pushnumber(L, gMp.myId);
    l_pushnumber(L, gMp.count());
    l_pushstring(L, gMp.detail);
    return 7;
}
// List of {id, name, health, alive, host, me, tool, x, y, onscreen}; x, y are 0..1 of the screen.
int lua_FpNetPlayers(lua_State* L) {
    MpLock l;
    l_createtable(L, mp::kMaxPlayers, 0);
    int k = 0;
    for (int i = 1; i <= mp::kMaxPlayers; ++i) {
        const mp::Player& p = gMp.players[i];
        if (!p.used) continue;
        l_createtable(L, 0, 10);
        setNum(L, "id", i); setStr(L, "name", p.name); setNum(L, "health", p.health);
        setBool(L, "alive", p.alive); setBool(L, "host", p.isHost); setBool(L, "me", i == gMp.myId);
        setNum(L, "tool", p.tool);
        setBool(L, "onscreen", gTagOn[i] && i != gMp.myId);
        setNum(L, "x", gTagX[i]); setNum(L, "y", gTagY[i]);
        l_rawseti(L, -2, ++k);
    }
    return 1;
}
// FpNetKick(id, ban)
int lua_FpNetKick(lua_State* L) {
    MpLock l;
    bool ban = l_toboolean(L, 2) != 0;
    gMp.kick((int)l_tonumber(L, 1), ban, nowSec());
    if (ban) saveBans();
    return 0;
}
int lua_FpNetSetPvp(lua_State* L) { MpLock l; gMp.setPvp(l_toboolean(L, 1) != 0, nowSec()); return 0; }
int lua_FpNetChat(lua_State* L) { MpLock l; gMp.chat(argStr(L, 1), nowSec()); return 0; }
// Newest last: {text, age, kind} with kind 0 chat, 1 system.
int lua_FpNetMessages(lua_State* L) {
    MpLock l;
    l_createtable(L, gMp.msgCount, 0);
    double now = nowSec();
    for (int i = 0; i < gMp.msgCount; ++i) {
        const mp::Message& m = gMp.msgs[(gMp.msgHead - gMp.msgCount + i + mp::kMsgs) % mp::kMsgs];
        l_createtable(L, 0, 3);
        setStr(L, "text", m.text); setNum(L, "age", now - m.t); setNum(L, "kind", m.kind);
        l_rawseti(L, -2, i + 1);
    }
    return 1;
}
// This phone's join codes, for others to type in, and for each its kind:
// "local" (Wi-Fi, hotspot) or "vpn" (ZeroTier, Tailscale: reachable from anywhere
// by phones in the same virtual network).
int lua_FpNetMyIps(lua_State* L) {
    MpLock l;
    net::Iface ifs[8];
    int n = net::interfaces(ifs, 8);
    l_createtable(L, n, 0);
    for (int i = 0; i < n; ++i) {
        char code[10];
        mp::makeCode(ifs[i].ip, code);
        l_pushstring(L, code);
        l_rawseti(L, -2, i + 1);
    }
    l_createtable(L, n, 0);
    for (int i = 0; i < n; ++i) {
        l_pushstring(L, ifs[i].rank == net::kVpnRank ? "vpn" : "local");
        l_rawseti(L, -2, i + 1);
    }
    return 2;
}
// health, dead, deathText, secondsDead
int lua_FpGetHealth(lua_State* L) {
    l_pushnumber(L, currentHealth());
    l_pushboolean(L, gDead);
    l_pushstring(L, gDeathText);
    l_pushnumber(L, gDeadT);
    return 4;
}
// FpSetChatButton(x, y, w, h) in root UI units, every frame the button is shown.
int lua_FpSetChatButton(lua_State* L) {
    float x = (float)l_tonumber(L, 1), y = (float)l_tonumber(L, 2), w = (float)l_tonumber(L, 3), h = (float)l_tonumber(L, 4);
    float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (gUiPtr && e_toPixel) {
        e_toPixel(gUiPtr, x, y, &x0, &y0);
        e_toPixel(gUiPtr, x + w, y + h, &x1, &y1);
    } else {
        float s = uiScale();
        x0 *= s; y0 *= s; x1 *= s; y1 *= s;
    }
    gChatRect[0] = x0 < x1 ? x0 : x1; gChatRect[2] = x0 < x1 ? x1 : x0;
    gChatRect[1] = y0 < y1 ? y0 : y1; gChatRect[3] = y0 < y1 ? y1 : y0;
    gChatRectAt = nowSec();
    return 0;
}
// FpSetDriveButton(x, y, w, h): the DRIVE / EXIT button, every frame it is shown.
int lua_FpSetDriveButton(lua_State* L) {
    float x = (float)l_tonumber(L, 1), y = (float)l_tonumber(L, 2), w = (float)l_tonumber(L, 3), h = (float)l_tonumber(L, 4);
    float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (gUiPtr && e_toPixel) {
        e_toPixel(gUiPtr, x, y, &x0, &y0);
        e_toPixel(gUiPtr, x + w, y + h, &x1, &y1);
    } else {
        float s = uiScale();
        x0 *= s; y0 *= s; x1 *= s; y1 *= s;
    }
    gDriveRect[0] = x0 < x1 ? x0 : x1; gDriveRect[2] = x0 < x1 ? x1 : x0;
    gDriveRect[1] = y0 < y1 ? y0 : y1; gDriveRect[3] = y0 < y1 ? y1 : y0;
    gDriveRectAt = nowSec();
    return 0;
}
// FpSetKeyButton(slot, key, x, y, w, h): a button (slot 1-6) for a key mod scripts read, every
// frame it is shown.
int lua_FpSetKeyButton(lua_State* L) {
    int s = (int)l_tonumber(L, 1) - 1;
    const char* k = l_tolstring(L, 2, nullptr);
    if (s < 0 || s >= kKeyBtns || !k) return 0;
    float x = (float)l_tonumber(L, 3), y = (float)l_tonumber(L, 4), w = (float)l_tonumber(L, 5), h = (float)l_tonumber(L, 6);
    float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (gUiPtr && e_toPixel) {
        e_toPixel(gUiPtr, x, y, &x0, &y0);
        e_toPixel(gUiPtr, x + w, y + h, &x1, &y1);
    } else {
        float sc = uiScale();
        x0 *= sc; y0 *= sc; x1 *= sc; y1 *= sc;
    }
    KeyBtn& b = gKeyBtn[s];
    b.key = sh::keyIndex(k);
    b.r[0] = x0 < x1 ? x0 : x1; b.r[2] = x0 < x1 ? x1 : x0;
    b.r[1] = y0 < y1 ? y0 : y1; b.r[3] = y0 < y1 ? y1 : y0;
    b.at = nowSec();
    return 0;
}
// FpSpawnList() -> names of the cars the spawn menu offers (the level's own
// drivable cars), then how many more cars fit, then the last failure message
// from this phone ("" if none in the last 3 s).
int lua_FpSpawnList(lua_State* L) {
    l_createtable(L, drv::gSpawner.n, 0);
    for (int i = 0; i < drv::gSpawner.n; ++i) {
        l_pushstring(L, drv::spawnName(i));
        l_rawseti(L, -2, i + 1);
    }
    l_pushnumber(L, drv::gW.n < car::kMaxSpawned ? car::kMaxSpawned - drv::gW.n : 0);
    l_pushstring(L, nowSec() - drv::gSpawnMsgAt < 3.0 ? drv::gSpawnMsg : "");
    return 3;
}
// FpSpawnCar(i) -> true when car i of FpSpawnList will appear in front of the player.
bool spawnCarIndex(int i);
int lua_FpSpawnCar(lua_State* L) {
    l_pushboolean(L, spawnCarIndex((int)l_tonumber(L, 1) - 1));
    return 1;
}
bool spawnCarIndex(int i) {
    bool ok = false;
    if (gDriving()) { drv::gSpawnMsg = "Get out of the car first"; drv::gSpawnMsgAt = nowSec(); }
    else if (gActive && gCam && e_basis && i >= 0 && i < drv::gSpawner.n && drv::gNSpawnQ < 4) {
        float x, z, yaw;
        if (drv::gW.n >= car::kMaxSpawned) { drv::gSpawnMsg = "Too many cars"; drv::gSpawnMsgAt = nowSec(); }
        else if (!drv::spawnSpot(i, bodyFeet(), camFwd(gCam), &x, &z, &yaw)) { drv::gSpawnMsg = "No room in front of you"; drv::gSpawnMsgAt = nowSec(); }
        else { drv::gSpawnQ[drv::gNSpawnQ++] = {i, x, NAN, z, yaw, true}; ok = true; }
    }
    return ok;
}
// The Spawn panel (assets/ui/spawn.lua). FpSpawnCatalog() -> { {key, name, category,
// source, mod}, ... }: the level's cars ("car:N") and the items of installed spawn mods
// ("mod:<id>:<file>"), then how many more cars fit and the last failure message.
const char* spawnCategory(int ti) {
    const char* n = drv::spawnName(ti);
    if (!strcmp(n, "Semi truck")) return "Truck";
    if (!strcmp(n, "Front loader")) return "Heavy machinery";
    return "Car";
}
void spawnEntry(lua_State* L, int i, const char* key, const char* name, const char* cat, const char* source, bool mod) {
    l_createtable(L, 0, 5);
    l_pushstring(L, key); l_setfield(L, -2, "key");
    l_pushstring(L, name); l_setfield(L, -2, "name");
    l_pushstring(L, cat); l_setfield(L, -2, "category");
    l_pushstring(L, source); l_setfield(L, -2, "source");
    l_pushboolean(L, mod); l_setfield(L, -2, "mod");
    l_rawseti(L, -2, i);
}
bool modFilesDir(char* out, size_t n);
#include "mod_glue.h"
// A mod's sound files: the engine asks PlatformFile::readAsset for "fpmod/<mod>/<path>"
// (modrt::wLoadSound names them "data/fpmod/..."); its fonts and images for "ui/fpmod/<mod>/<path>"
// (modrt::modUiPath names them "fpmod/...", the engine's Ui adds "ui/"). Served from the mod's kept ZIP.
struct ByteVec { unsigned char* b; unsigned char* e; unsigned char* cap; };
typedef bool (*ReadAssetFn)(const LcxxString* name, ByteVec* out);
ReadAssetFn o_readAsset;
bool h_readAsset(const LcxxString* name, ByteVec* out) {
    const unsigned char* raw = (const unsigned char*)name;
    const char* data;
    size_t n;
    if (raw[0] & 1) { data = name->data; n = name->size; }
    else { data = (const char*)raw + 1; n = raw[0] >> 1; }
    if (n > 9 && !memcmp(data, "ui/fpmod/", 9)) { data += 3; n -= 3; }
    if (n > 6 && n < 400 && !memcmp(data, "fpmod/", 6) && modrt::e_new && drv::gW.api.freeMem) {
        char path[400];
        memcpy(path, data + 6, n - 6);
        path[n - 6] = 0;
        char* slash = strchr(path, '/');
        if (!slash) return false;
        *slash = 0;
        size_t len = 0;
        char* bytes = modrt::readZipFile(path, slash + 1, &len);
        if (!bytes) return false;
        unsigned char* nb = (unsigned char*)modrt::e_new(len ? len : 1);
        if (!nb) { free(bytes); return false; }
        memcpy(nb, bytes, len);
        free(bytes);
        if (out->b) drv::gW.api.freeMem(out->b);
        out->b = nb;
        out->e = nb + len;
        out->cap = nb + len;
        return true;
    }
    return o_readAsset(name, out);
}
#include "bmap_glue.h"
#include "softbody_glue.h"
#include "carlight_gl.h"
// The engine's deferred lamp pass, then the soft-body cars' lamps into the same light buffer (native/carlight_gl.h, v89).
typedef void (*LampRenderFn)(void* self, void* hdr, const void* scene, const void* cull, const void* cam, int w, int h, float f,
                             const void* sv, unsigned a, unsigned b, unsigned c);
LampRenderFn o_lampRender;
void h_lampRender(void* self, void* hdr, const void* scene, const void* cull, const void* cam, int w, int h, float f, const void* sv,
                  unsigned a, unsigned b, unsigned c) {
    o_lampRender(self, hdr, scene, cull, cam, w, h, f, sv, a, b, c);
    if (gActive) clgl::afterLamps(hdr, gSwaps);
}
// The FPS overlay (v90): the driven car's lamp lights - how many it casts, how many the light pass drew
// (-1: the engine's lamp pass did not run) and why not (carlight_gl.h gWhy).
void carLightsInfo(float* out) {
    sbg::LampLight ll[clgl::kMax];
    out[0] = gSbDrive >= 0 ? (float)sbg::lampLights(gSbDrive, ll, clgl::kMax) : 0.0f;
    out[1] = gSwaps - clgl::gAt <= 2u ? (float)clgl::gDrawn : -1.0f;
    out[2] = (float)clgl::gWhy;
}
#include "shadowmap_gl.h"

// ---- shadow maps (native/shadowmap_gl.h): Options > Graphics > Shadow maps -------------------------
int gShadowMaps = smap::OFF;  // FpSetShadowMaps: Off (0, default), On (1), High (2)
float envLightMax();  // v91: the engine's light, brightest channel (after daylight_glue.h)
namespace smapg {
inline double now() { return nowSec(); }
int gCasterMask = 7;  // the harness's "shadowmaps casters m": 1 the map's terrain, 2 its instances, 4 the cars
inline void casters(const float* lightVp, const float* eye, int, float minRadius) {
    if (bmapg::g.active && (gCasterMask & 3)) bmgl::drawShadow(bmapg::g.map, lightVp, eye, minRadius, gCasterMask & 3);
    if (gCasterMask & 4) sbg::drawShadowCasters(lightVp);
}
unsigned gLastSwap = ~0u;
float gFarTest = 0;  // the harness's "shadowmaps far m": the far cap instead of the draw distance
// At the start of VoxelRenderer::render (the G-buffer bound): once a drawn frame.
inline void frame(const void* cam, int w, int h, float fov, const void* stable) {
    if (gLastSwap == gSwaps || !stable) return;
    GLint fb = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    if (!fb) return;  // not the deferred renderer's G-buffer
    gLastSwap = gSwaps;
    if (smgl::gAo.p || smgl::gNSsr) {
        const Mat4Ret vp = h_viewProj(cam, w, h, fov);
        smgl::setAo(bmapg::g.active, vp.m);
        smgl::setSsr(bmapg::g.active && smgl::gSsrWanted, vp.m);  // v94: reflections on BeamNG maps
    }
    // v95: the cars' paint reflects the road then; outside the block so it cannot stay on once the reflection
    // programs are gone (Ray tracing off: setSsr returns early and leaves gSsrOn as it was)
    sbgl::gSsrSeen = smgl::gNSsr > 0 && smgl::gSsrOn;
    bmgl::gShadowStats = bmgl::ShadowStats{0, 0, 0};
    sbgl::gDepthDrawn = 0;
    // the far cascade on a BeamNG map, out to its draw distance (nothing past it is drawn)
    float farCap = bmapg::g.active ? bmgl::gView.drawDist : 0.0f;
    if (gFarTest > 0) farCap = gFarTest;
    pthread_mutex_lock(&bmapg::gLock);
    smgl::render(gShadowMaps, (const float*)stable, casters, now, farCap, envLightMax());
    pthread_mutex_unlock(&bmapg::gLock);
}
// The harness: "shadowmaps 0|1|2" sets the mode, "shadowmaps stat" tells what the last frame drew;
// "far m" caps the reach (0: the draw distance); "casters m" draws only some casters (1 the map's
// terrain, 2 its instances, 4 the cars: which of them casts a shadow); "glerror" leaves a GL error pending and "lose"
// deletes the maps behind their back (as a lost context does) - shadow maps must come back from both;
// "unpatch" takes the sun programs for unpatched ones (the overlay must say so).
inline const char* debugCommand(const char* cmd) {
    static char out[320];
    if (!strcmp(cmd, "stat")) {
        snprintf(out, sizeof out,
                 "mode %d sun %u res %d cascades %d draws %d inst %d chunks %d cars %d ms %.2f sundir %.3f %.3f %.3f maps %d far %.0f status %d known %d el %.1f last %d plain %d",
                 gShadowMaps, smgl::sunProgram(), smgl::gGpu.res, smgl::gStats.cascades, bmgl::gShadowStats.draws,
                 bmgl::gShadowStats.inst, bmgl::gShadowStats.chunks, sbgl::gDepthDrawn, smgl::gMs, smgl::gPlan.sun[0], smgl::gPlan.sun[1],
                 smgl::gPlan.sun[2], smgl::gLive, smgl::gFar, smgl::gStatus, smgl::gNSun, smgl::gSunEl, smgl::gLastSun, smgl::gNPlain);
        return out;
    }
    if (!strncmp(cmd, "far ", 4)) {
        gFarTest = (float)atof(cmd + 4);
        snprintf(out, sizeof out, "shadow maps far cap %.0f", gFarTest);
        return out;
    }
    if (!strncmp(cmd, "casters ", 8)) {
        gCasterMask = atoi(cmd + 8) & 7;
        snprintf(out, sizeof out, "shadow maps casters %d", gCasterMask);
        return out;
    }
    if (!strncmp(cmd, "ssr", 3) && (!cmd[3] || cmd[3] == ' ')) {  // v94: "ssr 0|1" the reflections' screen-space rays; "ssr" tells
        if (cmd[3]) smgl::gSsrWanted = atoi(cmd + 4) != 0;
        snprintf(out, sizeof out, "ssr wanted %d on %d programs %d", smgl::gSsrWanted ? 1 : 0, smgl::gSsrOn ? 1 : 0, smgl::gNSsr);
        return out;
    }
    if (!strcmp(cmd, "glerror")) {
        glBindTexture(0x1234, 0);  // GL_INVALID_ENUM, left pending
        snprintf(out, sizeof out, "shadow maps: a GL error left pending");
        return out;
    }
    if (!strcmp(cmd, "lose")) {
        if (smgl::gGpu.fbo[0]) glDeleteFramebuffers(smap::kCascades, smgl::gGpu.fbo);
        if (smgl::gGpu.tex) glDeleteTextures(1, &smgl::gGpu.tex);
        snprintf(out, sizeof out, "shadow maps: their GL objects deleted behind their back");
        return out;
    }
    if (!strcmp(cmd, "unpatch")) {  // as if the engine's sun pass had linked without the patch
        GLint prev = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
        while (smgl::gNSun) {
            const GLuint p = smgl::gSuns[smgl::gNSun - 1].p;
            glUseProgram(p);
            glUniform4f(smgl::gSuns[smgl::gNSun - 1].misc, 0, 0, 0, 0);
            smgl::dropSun(smgl::gNSun - 1);
            smgl::notePlain(p, true);
        }
        glUseProgram((GLuint)prev);
        smgl::gApplied = false;
        snprintf(out, sizeof out, "shadow maps: the sun programs taken for unpatched ones (%d)", smgl::gNPlain);
        return out;
    }
    int m = atoi(cmd);
    if (m < 0 || m > 2) return "shadowmaps: 0, 1, 2, stat, far m, casters m, glerror, lose or unpatch";
    gShadowMaps = m;
    snprintf(out, sizeof out, "shadow maps %d", m);
    return out;
}
}  // namespace smapg
// The FPS overlay's shadow-map line (hud.lua): smgl::Status, the cascades in use, how far they reach
// (m), the GL error or framebuffer status when the GPU refused the maps, the sun's height (degrees).
int lua_FpShadowMapInfo(lua_State* L) {
    l_pushnumber(L, smgl::gStatus);
    l_pushnumber(L, smgl::gLive);
    l_pushnumber(L, smgl::gFar);
    l_pushnumber(L, smgl::gFailedErr);
    l_pushnumber(L, smgl::gSunEl);
    return 5;
}
#include "daylight_glue.h"
#include "flare_gl.h"
#include "rain_gl.h"
// v91: the lit lamps' flares over the finished frame (h_uiBeginFrame, before the held weapon), fainter by
// day as the engine's environment says
void drawFlares() { flgl::draw(gSwaps, sky::env(), gFinalSwap == gSwaps ? gFinalVp : nullptr); }

// ---- rain (v95: native/weather.h, native/rain_gl.h): Pause > Sky's Rain and Fog ----------------------------
// The cover map's casters: the map and the cars standing still as the shadow maps draw them (things under 25 cm
// left out). A car on the move keeps no ground dry, and leaves no dry patch behind it as the map is redrawn.
inline void rainCasters(const float* vp, const float* eye) {
    pthread_mutex_lock(&bmapg::gLock);
    if (bmapg::g.active) bmgl::drawShadow(bmapg::g.map, vp, eye, 0.25f, 3);
    pthread_mutex_unlock(&bmapg::gLock);
    sbg::drawCoverCasters(vp);
}
// The lens stays dry inside the car (the inside view: 2, no lens at all) and under the map's roofs (1: a ray
// up, 4 times a second)
inline int rainEyeCovered(const float* eye) {
    if (gChaseMode == 3 && sbg::hasEye()) return 2;
    static double at = -1;
    static bool covered;
    const double now = nowSec();
    if (now - at < 0.25) return covered ? 1 : 0;
    at = now;
    pthread_mutex_lock(&bmapg::gLock);
    covered = bmapg::g.active && bmapg::ray(Vec3{eye[0], eye[1] + 0.3f, eye[2]}, Vec3{0, 1, 0}, 40.0f) < 40.0f;
    pthread_mutex_unlock(&bmapg::gLock);
    return covered ? 1 : 0;
}
// The rain's GPU time is its own part (gpu_time.h RAIN) wherever in the frame it falls; then back to the part
// it interrupted
struct RainTimed {
    int was = -1;
    bool on;
    explicit RainTimed(bool o, GLuint next) : on(o) {
        if (on) was = gpuT::current(), gpuT::mark(gpuT::RAIN);
        gpuT::finishSwitch(on ? gpuT::kOursRain : next);
    }
    void done(GLuint next) {
        gpuT::finishSwitch(next);
        if (on && was >= 0) gpuT::mark(was);
    }
};
void rainBeforeWorld(void* r, const void* m0) {
    wx::g.map = bmapg::g.active;
    rngl::gClock = engineNow;  // v96: the engine's clock (the harness steps it a frame at a time)
    rngl::step(sky::gLoads);
    rngl::gEyeCovered = rainEyeCovered;
    RainTimed t(rngl::active(), gpuT::kOursShadow);
    rngl::cover((const float*)m0, rainCasters);
    rngl::voxelWet(r, sky::env());
    t.done(gpuT::kOursShadow);
}
void rainAfterWorld(const void* cam, int w, int h, float fov) {
    const Mat4Ret sv = h_viewProjStable(cam, w, h, fov);
    rngl::capture(sv.m, gSwaps);
}
void drawRain() {
    RainTimed t(rngl::active(), 0);
    rngl::draw(gSwaps, sky::env(), gFinalSwap == gSwaps ? gFinalVp : nullptr);
    t.done(0);
}
// The engine's barrel pass is about to draw the picture to the screen (h_glDrawArrays): the picture the drops and
// the streaks read, and the drops' map, first
void rainBeforeBarrel(GLuint cur) {
    if (!rngl::pictureWanted()) return;
    RainTimed t(true, cur);
    rngl::beforeBarrel(cur, flgl::gBarrelVp, gSwaps);
    t.done(cur);
}
// The harness: "rain set <rain %> <fog %> [now]" (now: the ground as wet as that rain makes it at once; held
// while the HUD's own setting stays as it was), "rain drops <n> [tiny]" (the lens holds just these, for 30 s),
// "rain air <m/s> | off" (v96: the air meeting the lens head-on, as driving; off: the camera's own),
// "rain pin <wet %> <puddles %>" / "rain pin off" (the ground's wetness and puddles held, whatever the rain),
// "rain show <streaks 0|1> <drops 0|1>" (what of the rain is drawn), "rain stat".
const char* rainCommand(const char* cmd) {
    static char out[640];
    float r = 0, f = 0;
    if (sscanf(cmd, "set %f %f", &r, &f) == 2) {
        wx::g.rain = wx::clampf(r / 100.0f, 0, 1);
        wx::g.fog = wx::clampf(f / 100.0f, 0, 1);
        if (strstr(cmd, "now")) wx::step(wx::g, 0, true);
        snprintf(out, sizeof out, "rain %.2f fog %.2f wet %.2f puddles %.2f", wx::g.rain, wx::g.fog, wx::g.wet, wx::g.puddles);
    } else if (sscanf(cmd, "drops %f", &r) == 1) {
        if (sscanf(cmd, "drops %f %f", &r, &f) < 2) f = 0;
        snprintf(out, sizeof out, "drops %d", rngl::seedDrops((int)r, (int)f));
    } else if (!strcmp(cmd, "air off")) {
        rngl::gAirOverride = -1;
        snprintf(out, sizeof out, "air off");
    } else if (sscanf(cmd, "air %f", &r) == 1) {
        rngl::gAirOverride = fmaxf(0.0f, r);
        snprintf(out, sizeof out, "air %.1f m/s", rngl::gAirOverride);
    } else if (!strcmp(cmd, "pin off")) {
        rngl::gPinWet = rngl::gPinPuddles = -1;
        snprintf(out, sizeof out, "pin off");
    } else if (sscanf(cmd, "pin %f %f", &r, &f) == 2) {
        rngl::gPinWet = wx::g.wet = wx::clampf(r / 100.0f, 0, 1);
        rngl::gPinPuddles = wx::g.puddles = wx::clampf(f / 100.0f, 0, 1);
        snprintf(out, sizeof out, "pin wet %.2f puddles %.2f", rngl::gPinWet, rngl::gPinPuddles);
    } else if (sscanf(cmd, "show %f %f", &r, &f) == 2) {
        rngl::gShowStreaks = r != 0, rngl::gShowDrops = f != 0;
        snprintf(out, sizeof out, "show streaks %d drops %d", rngl::gShowStreaks ? 1 : 0, rngl::gShowDrops ? 1 : 0);
    } else if (!strcmp(cmd, "stat")) {
        const wx::State& s = wx::g;
        const ldrop::Stats d = ldrop::stats(rngl::gSim, rngl::gAspect);
        snprintf(out, sizeof out,
                 "rain %.2f fog %.2f wet %.2f puddles %.2f overcast %.2f fogamt %.2f cap %.0f cover %d renders %d %.2f ms at %.1f %.1f top %.1f "
                 "streaks %d drops %d drawn %d why %d voxwet %d sky %d covered %d pic %d big %d tiny %d moving %d ymean %.3f rad %.3f "
                 "wob %.3f air %.1f lat %.1f map %d merges %d trails %d down %.3f up %.3f out %.3f in %.3f",
                 s.rain, s.fog, s.wet, s.puddles, s.overcast, s.fogAmt, s.drawCap, s.coverOn ? 1 : 0, rngl::gCoverRenders, rngl::gCoverMs, s.cover[0],
                 s.cover[1], s.cover[3], rngl::gStreaks, rngl::gSim.n, rngl::gDropsDrawn, rngl::gWhy, rngl::gVoxWrote ? 1 : 0, sky::gOn ? 1 : 0,
                 rngl::gCovered, rngl::gPicSrc, d.big, d.tiny, d.moving, d.meanY, d.meanRad, d.wob, rngl::gAirHead,
                 sqrtf(rngl::gAirLat[0] * rngl::gAirLat[0] + rngl::gAirLat[1] * rngl::gAirLat[1]), rngl::gMapFmt, rngl::gSim.merges,
                 rngl::gSim.trails, d.down, d.up, d.out, d.in);
    } else {
        snprintf(out, sizeof out, "rain: set <rain %%> <fog %%> [now] | drops <n> [tiny] | air <m/s> | air off | pin <wet %%> <puddles %%> | pin off | show <streaks> <drops> | stat");
    }
    return out;
}
// The FPS overlay (v92): the flares drawn last frame, the viewport they went through (the 3D picture's, as the
// engine's tonemap pass drew it) and the UI's, which differ on a phone that draws the picture elsewhere.
int lua_FpFlareInfo(lua_State* L) {
    l_pushnumber(L, gSwaps - flgl::gAt <= 2u ? flgl::gN : 0);
    for (int k = 0; k < 4; ++k) l_pushnumber(L, flgl::gVpPic[k]);
    for (int k = 0; k < 4; ++k) l_pushnumber(L, flgl::gVpUi[k]);
    // v93: the engine's barrel distortion the flares followed last frame (-1: its pass did not run)
    l_pushnumber(L, gSwaps - flgl::gBarrelAt <= 2u ? flgl::gBarrel : -1.0f);
    return 10;
}
// v91: the engine's light (env 5-7), brightest channel: the shadow maps rest when it is too dim to cast
// shadows that show (shadowmap_gl.h kDimLight); 1 without a scene
float envLightMax() {
    const float* e = sky::env();
    return e ? fmaxf(e[5], fmaxf(e[6], e[7])) : 1.0f;
}

// A new engine context (native/glgen.h): the game opened again in the process Android kept after Quit.
// Before the new engine compiles anything, every module forgets the GL names and engine program numbers
// it holds (they were the old context's) and the old level's soft-body cars and scene go.
typedef void* (*CreateCtxFn)(void* dpy, void* cfg, void* share, const int* attr);
CreateCtxFn o_createCtx;
void* h_createCtx(void* dpy, void* cfg, void* share, const int* attr) {
    void* ctx = o_createCtx(dpy, cfg, share, attr);
    if (!ctx) return ctx;
    ++glgen::gGen;
    sbg::newEngine();
    sky::newEngine();
    gPhysScene = nullptr;
    sbgl::forget();
    clgl::lost();
    flgl::forget();
    rngl::forget();
    bmgl::forgetGl();
    smgl::forget();
    dlgl::forget();
    gpuT::reset();
    us::forget();
    weaponForget();
    fx::forget();
    lines::forget();
    LOG("GL context %u: our GL objects are made again in it", glgen::gGen);
    return ctx;
}
// The driven car's headlights (the HUD's button: low, then high beam), as the engine's lights for this
// frame: two warm lamps a little ahead of its nose, and on high beam a third further down the road.
// Soft-body cars with BeamNG's lamps (LMP1, v89) light the world through native/carlight_gl.h instead.
void carHeadlights(FakeBridge* bridge) {
    if (gLights <= 0 || !gDriving() || sbg::hasLamps(gSbDrive)) return;
    Vec3 o, f, r;
    float half;
    if (gSbDrive >= 0 && sbg::gCars[gSbDrive].used) {
        const sb::Car& c = sbg::gCars[gSbDrive].car;
        o = Vec3{c.origin.x, c.origin.y, c.origin.z};
        f = Vec3{c.fwd.x, c.fwd.y, c.fwd.z};
        r = Vec3{c.right.x, c.right.y, c.right.z};
        half = 0.5f * sbg::carLength(sbg::gCars[gSbDrive].cat);
    } else if (drv::gDrive >= 0 && drv::gDrive < drv::gW.n && gPhysScene) {
        const car::Car& c = drv::gW.cars[drv::gDrive];
        car::Q q = car::chassisQ(gPhysScene, c);
        car::V3 mid = car::scl(car::add(c.boxLo, c.boxHi), 0.5f);
        o = drv::w(car::add(car::chassisPos(gPhysScene, c), car::rot(q, mid)));
        f = drv::w(car::rot(q, car::v3(0, 0, -1)));
        r = drv::w(car::rot(q, car::v3(1, 0, 0)));
        half = 0.5f * (c.boxHi.z - c.boxLo.z);
    } else {
        return;
    }
    const float k = gLights == 2 ? 1.35f : 1.0f;
    Vec3 col = {1.7f * k, 1.62f * k, 1.4f * k};
    const float sides[2] = {-0.7f, 0.7f};
    for (float side : sides) {
        Vec3 at = add(add(o, mul(f, half + 2.5f)), mul(r, side));
        e_fireLight(bridge, &at, &col, gLights == 2 ? 15.0f : 12.0f, 0.2f, 0.0f);
    }
    if (gLights == 2) {
        Vec3 far = add(o, mul(f, half + 11.0f));
        Vec3 fc = {2.2f, 2.1f, 1.85f};
        e_fireLight(bridge, &far, &fc, 18.0f, 0.3f, 0.0f);
    }
}
void modWeather(float snow, const char* id);  // FpModWeather, further down
// The harness: "sb ..." for the soft-body cars, "sky ..." for the time of day, "bmap ..." for a BeamNG map,
// "modplay [id]" for the map the menu is about to start (as FpModWeather), anything else for the mods.
extern "C" __attribute__((visibility("default"))) const char* fp_debug_mod(const char* cmd) {
    if (!strncmp(cmd, "sky ", 4)) return sky::debugCommand(cmd + 4);
    if (!strncmp(cmd, "rain ", 5)) return rainCommand(cmd + 5);  // v95: the weather (native/rain_gl.h)
    if (!strcmp(cmd, "carlight")) {  // the cars' lamp light pass (native/carlight_gl.h): lights drawn last frame, why not
        static char out[96];
        snprintf(out, sizeof out, "carlight drawn %d why %d program %d", clgl::gDrawn, clgl::gWhy, clgl::gOk ? 1 : 0);
        return out;
    }
    if (!strncmp(cmd, "carlight ground ", 16)) {  // v90: the brightest ground each kind of lamp lights, and under the car
        static char out[160];
        float k[6], under;
        const int n = sbg::groundLight(atoi(cmd + 16), k, &under);
        snprintf(out, sizeof out, "ground lights %d head %.3f tail %.3f reverse %.3f signal %.3f under %.3f", n, k[sb::LAMP_HEAD],
                 k[sb::LAMP_TAIL], k[sb::LAMP_REVERSE], k[sb::LAMP_SIGNAL], under);
        return out;
    }
    if (!strncmp(cmd, "flare", 5) && (cmd[5] == 0 || cmd[5] == ' ')) {  // v91: the flares (native/flare_gl.h)
        const char* a = cmd[5] ? cmd + 6 : "";
        if (!strcmp(a, "off")) flgl::gOff = true;
        else if (!strcmp(a, "on")) flgl::gOff = flgl::gAll = false;
        else if (!strcmp(a, "all")) flgl::gOff = false, flgl::gAll = true;
        else if (!strcmp(a, "inside")) sbg::gFlareInside = true;   // v92: v91's points, inside the lamps
        else if (!strcmp(a, "glass")) sbg::gFlareInside = false;   // v92: on the front glass (the default)
        static char out[640];
        int at = snprintf(out, sizeof out, "flare n %d facing %d why %d gain %.2f drawn %d program %d off %d all %d forced %d"
                 " ndc vp %.4f %.4f m0 %.4f %.4f view %.4f %.4f picture %d %d %d %d known %d ui %d %d %d %d", flgl::gN, flgl::gFacing,
                 flgl::gWhy, flgl::gGain, gSwaps - flgl::gAt <= 2u ? 1 : 0, flgl::gOk ? 1 : 0, flgl::gOff ? 1 : 0, flgl::gAll ? 1 : 0,
                 flgl::gForced, flgl::gNdc[0], flgl::gNdc[1], flgl::gNdc[2], flgl::gNdc[3], flgl::gNdc[4], flgl::gNdc[5],
                 flgl::gVpPic[0], flgl::gVpPic[1], flgl::gVpPic[2], flgl::gVpPic[3], flgl::gVpKnown ? 1 : 0,
                 flgl::gVpUi[0], flgl::gVpUi[1], flgl::gVpUi[2], flgl::gVpUi[3]);
        // v92: every flare's place on screen (the picture's matrix), for tools/harness/rh_flarepos.py
        if (at > 0 && at < (int)sizeof out) at += snprintf(out + at, sizeof out - at, " at");
        for (int k = 0; k < flgl::gN && k < flgl::kMax && at > 0 && at < (int)sizeof out; ++k)
            at += snprintf(out + at, sizeof out - at, " %.4f %.4f", flgl::gNdcAll[2 * k], flgl::gNdcAll[2 * k + 1]);
        // v93: the engine's barrel distortion the flares went through (-1: its pass did not run that frame)
        if (at > 0 && at < (int)sizeof out)
            snprintf(out + at, sizeof out - at, " barrel %.3f", gSwaps - flgl::gBarrelAt <= 2u ? flgl::gBarrel : -1.0f);
        return out;
    }
    if (!strncmp(cmd, "bmap ", 5)) return bmapg::debugCommand(cmd + 5);
    if (!strncmp(cmd, "gpu", 3) && (!cmd[3] || cmd[3] == ' ')) {  // v94: "gpu on|off" measures without the overlay; "gpu" tells
        static char out[1600];
        if (!strcmp(cmd, "gpu on")) gpuT::gForce = true;
        if (!strcmp(cmd, "gpu off")) gpuT::gForce = false;
        if (!strcmp(cmd, "gpu finish")) {  // the wall-clock table from now on (gpu_time.h)
            gpuT::gFinish = true;
            gpuT::gNProgTimes = gpuT::gFinishFrames = 0;
            gpuT::gProg = 0;
        }
        if (!strcmp(cmd, "gpu programs")) {  // the costliest programs a frame since "gpu finish", by their uniforms
            gpuT::ProgTime t[gpuT::kProgTimes];
            const int n = gpuT::gNProgTimes;
            memcpy(t, gpuT::gProgTimes, sizeof(gpuT::ProgTime) * (size_t)n);
            for (int i = 1; i < n; ++i)  // costliest first
                for (int k = i; k > 0 && t[k].ms > t[k - 1].ms; --k) {
                    const gpuT::ProgTime s = t[k];
                    t[k] = t[k - 1];
                    t[k - 1] = s;
                }
            static const char* kNames[] = {"uVoxels", "uLightSpread", "uAmbientColorAvg", "uCubeMap", "uJitter", "uNew", "uLightType", "uLampPos",
                                           "uFogScale", "uReflection", "uFogTex", "uThreshold", "uBrightness", "uExposure", "uHdr", "uGammaCorrection",
                                           "uHistory", "uLast", "uMotion", "uFocusMin", "uMaxRadius", "uAmount", "uSkyEncoded", "uTexture",
                                           "uPixelSize", "uScale", "uDir", "uAlbedo", "uNearFar", "uFoamTex", "uMvp", "uColor", "uFpSm", "uNodes", "uTex"};
            const double fr = gpuT::gFinishFrames > 0 ? gpuT::gFinishFrames : 1;
            int at = snprintf(out, sizeof out, "gpu programs over %d frames:", gpuT::gFinishFrames);
            for (int i = 0; i < n && i < 14 && at < (int)sizeof out - 80; ++i) {
                at += snprintf(out + at, sizeof out - at, " | %u %.2f ms", t[i].p, t[i].ms / fr);
                if (t[i].p >= gpuT::kOursShadow)
                    at += snprintf(out + at, sizeof out - at, " %s", t[i].p == gpuT::kOursShadow ? "ours:shadowmaps" : t[i].p == gpuT::kOursMap ? "ours:map" : t[i].p == gpuT::kOursRain ? "ours:rain" : "ours:cars");
                for (const char* u : kNames)
                    if (t[i].p < gpuT::kOursShadow && at < (int)sizeof out - 24 && glIsProgram(t[i].p) && glGetUniformLocation(t[i].p, u) >= 0)
                        at += snprintf(out + at, sizeof out - at, " %s", u);
            }
            // v95: the rain's row and the whole frame, whether or not the rain is among the costliest
            double all = 0, rain = 0;
            for (int i = 0; i < n; ++i) {
                all += t[i].ms;
                if (t[i].p == gpuT::kOursRain) rain += t[i].ms;
            }
            if (at < (int)sizeof out - 48) snprintf(out + at, sizeof out - at, " || rain %.2f ms of %.2f ms", rain / fr, all / fr);
            return out;
        }
        const float* g = gpuT::gLast;
        snprintf(out, sizeof out, "gpu state %d total %.2f shadowmaps %.2f world %.2f sun %.2f ambient %.2f reflect %.2f lamps %.2f fog %.2f other %.2f rain %.2f",
                 gpuT::gState, g[gpuT::TOTAL], g[gpuT::SHADOWMAPS], g[gpuT::GBUFFER], g[gpuT::SUN], g[gpuT::AMBIENT], g[gpuT::REFLECT],
                 g[gpuT::LAMPS], g[gpuT::FOG], g[gpuT::BEFORE] + g[gpuT::AFTER], g[gpuT::RAIN]);
        return out;
    }
    if (!strncmp(cmd, "shadowmaps ", 11)) return smapg::debugCommand(cmd + 11);
    if (!strncmp(cmd, "modplay", 7) && (!cmd[7] || cmd[7] == ' ')) {
        static char out[700];
        modWeather(0, cmd[7] ? cmd + 8 : "");
        snprintf(out, sizeof out, "next map mesh %s", bmapg::g.next[0] ? bmapg::g.next : "none");
        return out;
    }
    return !strncmp(cmd, "sb ", 3) ? sbg::debugCommand(cmd + 3) : modrt::debugCommand(cmd);
}
// The engine's line pass (shot tracers), every frame inside the 3D render with the scene's depth
// buffer and view: the mod scripts' DrawLine / DebugLine lines are drawn right after it.
typedef void (*LineRenderFn)(void* self, const float* viewProj, const void* tracers);
LineRenderFn o_lineRender;
void h_lineRender(void* self, const float* viewProj, const void* tracers) {
    o_lineRender(self, viewProj, tracers);
    modrt::drawLines(viewProj);
}
// The field of view a mod script asked for (SetCameraTransform's second argument).
typedef Mat4Ret (*ViewProjFn)(const void* cam, int w, int h, float fov);
ViewProjFn o_viewProj, o_viewProjStable;
Mat4Ret h_viewProj(const void* cam, int w, int h, float fov) { return o_viewProj(cam, w, h, cam == gCam ? modrt::fov(fov) : fov); }
Mat4Ret h_viewProjStable(const void* cam, int w, int h, float fov) { return o_viewProjStable(cam, w, h, cam == gCam ? modrt::fov(fov) : fov); }
// Spawns item "<mod id>:<file>" of an installed spawn mod (spawn_prefab.h).
bool spawnModItem(const char* item) { return modrt::request(item); }
int spawnModEntries(lua_State* L, int n) {
    char files[400];
    static spawnmods::Mod sms[spawnmods::kMaxMods];
    int ns = modFilesDir(files, sizeof files) ? spawnmods::list(files, sms, spawnmods::kMaxMods) : 0;
    char key[300];
    for (int i = 0; i < ns; ++i) {
        if (!sms[i].enabled) continue;
        for (int k = 0; k < sms[i].nitems; ++k) {
            snprintf(key, sizeof key, "mod:%s:%s", sms[i].id, sms[i].items[k].file);
            spawnEntry(L, ++n, key, sms[i].items[k].name, sms[i].items[k].category, sms[i].name, true);
        }
    }
    return n;
}
int lua_FpSpawnCatalog(lua_State* L) {
    ++modrt::gCatalogCalls;
    l_createtable(L, drv::gSpawner.n, 0);
    int n = 0;
    char key[32];
    for (int i = 0; i < drv::gSpawner.n; ++i) {
        snprintf(key, sizeof key, "car:%d", i + 1);
        spawnEntry(L, ++n, key, drv::spawnName(i), spawnCategory(i), "Built-in", false);
    }
    n = spawnModEntries(L, n);
    n = sbg::catalogEntries(L, n);
    l_pushnumber(L, drv::gW.n < car::kMaxSpawned ? car::kMaxSpawned - drv::gW.n : 0);
    l_pushstring(L, nowSec() - drv::gSpawnMsgAt < 3.0 ? drv::gSpawnMsg : "");
    return 3;
}
// FpSpawnItem(key) -> true when it will appear in front of the player.
int lua_FpSpawnItem(lua_State* L) {
    const char* key = l_tolstring(L, 1, nullptr);
    bool ok = false;
    if (key && !strncmp(key, "car:", 4)) ok = spawnCarIndex(atoi(key + 4) - 1);
    else if (key && !strncmp(key, "mod:", 4)) ok = spawnModItem(key + 4);
    else if (key && !strncmp(key, "sb:", 3)) ok = sbg::requestSpawn(atoi(key + 3));
    snprintf(modrt::gLastSpawn, sizeof modrt::gLastSpawn, "%s %s", key ? key : "?", ok ? "ok" : "refused");
    l_pushboolean(L, ok);
    return 1;
}
// FpVehicle() -> state ("none" | "near" | "nearride" | "driving" | "riding"),
// speed in km/h, the car's health (0-100), whether its hood is on fire.
int lua_FpVehicle(lua_State* L) {
    const char* sst;
    float skmh, shealth;
    if (drv::gDrive < 0 && sbg::vehicleState(&sst, &skmh, &shealth)) {
        l_pushstring(L, sst);
        l_pushnumber(L, skmh);
        l_pushnumber(L, shealth);
        l_pushboolean(L, false);
        return 4;
    }
    int ci = drv::gDrive >= 0 ? drv::gDrive : drv::gNear;
    const car::Car* c = ci >= 0 && ci < drv::gW.n ? &drv::gW.cars[ci] : nullptr;
    const char* st = "none";
    if (drv::gDrive >= 0) st = drv::gSeat == 0 ? "driving" : "riding";
    else if (c) st = drv::gNearSeat == 0 ? "near" : "nearride";
    l_pushstring(L, st);
    l_pushnumber(L, drv::gDrive >= 0 && c ? fabsf(c->speed) * 3.6f : 0.0f);
    l_pushnumber(L, c ? c->health : 100.0f);
    l_pushboolean(L, c && c->burning >= 0);
    return 4;
}
// FpDriveControl(name, x, y, w, h): one of the driving HUD's controls ("left", "right", "gas", "brake",
// "handbrake", "horn", "engine", "camera"), every frame it is shown; its fingers are ours.
int lua_FpDriveControl(lua_State* L) {
    const char* k = l_tolstring(L, 1, nullptr);
    int i = 0;
    while (k && i < kHudCtls && strcmp(k, kHudCtlNames[i])) ++i;
    if (!k || i >= kHudCtls) return 0;
    float x = (float)l_tonumber(L, 2), y = (float)l_tonumber(L, 3), w = (float)l_tonumber(L, 4), h = (float)l_tonumber(L, 5);
    float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (gUiPtr && e_toPixel) {
        e_toPixel(gUiPtr, x, y, &x0, &y0);
        e_toPixel(gUiPtr, x + w, y + h, &x1, &y1);
    } else {
        float s = uiScale();
        x0 *= s; y0 *= s; x1 *= s; y1 *= s;
    }
    HudCtl& c = gHudCtl[i];
    c.r[0] = fminf(x0, x1); c.r[2] = fmaxf(x0, x1);
    c.r[1] = fminf(y0, y1); c.r[3] = fmaxf(y0, y1);
    c.at = nowSec();
    return 0;
}
// FpDriveInfo() -> false when not in a car; else a table for the driving HUD: driver, kmh, rpm, maxRpm,
// redRpm, gear ("R", "N", "1"..), engine (running), engineCtl (START / STOP works), soft (a soft-body car:
// recover, repair, + / - work), manual (+ / - chose the gear), handbrake, abs, health (0-100), burning,
// cam (chase distance 0-2), boost (intake, bar over the air's), temp (coolant C), fuel (0-1), lights (0 off,
// 1 low, 2 high), signal (0 off, 1 left, 2 right, 3 hazard) and blink (its lamps lit now), zone {FL, FR,
// ML, MR, RL, RR} body damage 0-1, wheel {FL, FR, RL, RR} 0 sound / 1 damaged / 2 broken, held {control:
// a finger on it now} and tapped {photo, map: tapped since the last call}. The engine's own cars have no
// engine to read: their revs and gear are estimated from the speed (a five-speed automatic).
int lua_FpDriveInfo(lua_State* L) {
    if (!gDriving()) { l_pushboolean(L, false); return 1; }
    DriveInfo o;
    if (drv::gDrive >= 0 || !sbg::driveInfo(o)) {
        const car::Car* c = drv::gDrive >= 0 && drv::gDrive < drv::gW.n ? &drv::gW.cars[drv::gDrive] : nullptr;
        if (c) {
            o.kmh = fabsf(c->speed) * 3.6f;
            o.health = c->health;
            o.burning = c->burning >= 0;
            float dmg = fminf(fmaxf(1.0f - c->health / 100.0f, 0.0f), 1.0f);  // no parts: the whole car
            for (float& z : o.zone) z = dmg;
            const float up[4] = {32, 60, 95, 135};  // km/h where each gear hands over
            int g = 0;
            while (g < 4 && o.kmh > up[g]) ++g;
            float lo = g ? up[g - 1] : 0, hi = g < 4 ? up[g] : 200;
            float t = fminf(fmaxf((o.kmh - lo) / (hi - lo), 0.0f), 1.0f);
            o.maxRpm = o.redRpm = 6500;
            o.engine = c->health > 0;
            o.rpm = !o.engine ? 0 : c->speed < -0.5f ? 900 + fminf(o.kmh * 120, 3000) : g ? 2900 + t * 3000 : 900 + t * 5000;
            if (c->speed < -0.5f) snprintf(o.gear, sizeof o.gear, "R");
            else snprintf(o.gear, sizeof o.gear, "%d", g + 1);
            o.boost = o.engine ? -0.65f * (1.0f - fminf(fabsf(drv::gThrottle), 1.0f)) : 0.0f;
        }
        o.handbrake = drv::gBrake;
    }
    o.abs = drv::gSeat == 0 && gRouter.held(BTN_HUD0 + HUD_BRAKE) && o.kmh > 15;
    l_createtable(L, 0, 32);
    l_pushboolean(L, drv::gSeat == 0);
    l_setfield(L, -2, "driver");
    setNum(L, "kmh", o.kmh);
    setNum(L, "rpm", o.rpm);
    setNum(L, "maxRpm", o.maxRpm);
    setNum(L, "redRpm", o.redRpm);
    setStr(L, "gear", o.gear);
    setNum(L, "health", o.health);
    setNum(L, "cam", gChaseMode);
    setNum(L, "boost", o.boost);
    setNum(L, "temp", o.temp);
    setNum(L, "fuel", o.fuel);
    setNum(L, "lights", gLights);
    setNum(L, "signal", gSignal);
    const bool flags[8] = {o.engine, o.engineCtl, o.handbrake, o.burning, o.abs, o.manual, o.soft, blinkOn()};
    const char* const fnames[8] = {"engine", "engineCtl", "handbrake", "burning", "abs", "manual", "soft", "blink"};
    for (int i = 0; i < 8; ++i) { l_pushboolean(L, flags[i]); l_setfield(L, -2, fnames[i]); }
    l_createtable(L, 6, 0);
    for (int i = 0; i < 6; ++i) { l_pushnumber(L, o.zone[i]); l_rawseti(L, -2, i + 1); }
    l_setfield(L, -2, "zone");
    l_createtable(L, 4, 0);
    for (int i = 0; i < 4; ++i) { l_pushnumber(L, o.wheel[i]); l_rawseti(L, -2, i + 1); }
    l_setfield(L, -2, "wheel");
    l_createtable(L, 0, kHudCtls);
    // the finger itself (asked before this frame shows the controls again, so not hudHeld: a slow frame
    // outlasts its freshness)
    for (int i = 0; i < kHudCtls; ++i) { l_pushboolean(L, gRouter.held(BTN_HUD0 + i)); l_setfield(L, -2, kHudCtlNames[i]); }
    l_setfield(L, -2, "held");
    l_createtable(L, 0, 2);  // the HUD's own toggles: taken here, once
    const int toggles[2] = {HUD_PHOTO, HUD_MAP};
    for (int i : toggles) { l_pushboolean(L, hudTap(i)); l_setfield(L, -2, kHudCtlNames[i]); }
    l_setfield(L, -2, "tapped");
    return 1;
}
// FpMiniMap() -> false when not in a car; else the minimap's view: x, z (the driven car, world), fx, fz (its
// heading on the ground), nx, nz (north: +z, BeamNG's +y on its maps) and cars {x, z, x, z...}: the other
// cars, soft-body and the engine's. (Not FpMapView: that name is the Map panel's, registered after these.)
int lua_FpMiniMap(lua_State* L) {
    if (!gDriving()) { l_pushboolean(L, false); return 1; }
    float px = 0, pz = 0, fx = 0, fz = -1;
    if (gSbDrive >= 0 && sbg::gCars[gSbDrive].used) {
        const sb::Car& c = sbg::gCars[gSbDrive].car;
        px = c.origin.x; pz = c.origin.z;
        fx = c.fwd.x; fz = c.fwd.z;
    } else if (drv::gDrive >= 0 && drv::gDrive < drv::gW.n && gPhysScene) {
        const car::Car& c = drv::gW.cars[drv::gDrive];
        car::V3 p = car::chassisPos(gPhysScene, c), f = car::rot(car::chassisQ(gPhysScene, c), car::v3(0, 0, -1));
        px = p.x; pz = p.z;
        fx = f.x; fz = f.z;
    }
    float fl = sqrtf(fx * fx + fz * fz);
    if (fl > 1e-4f) { fx /= fl; fz /= fl; } else { fx = 0; fz = -1; }
    l_createtable(L, 0, 7);
    setNum(L, "x", px);
    setNum(L, "z", pz);
    setNum(L, "fx", fx);
    setNum(L, "fz", fz);
    setNum(L, "nx", 0);
    setNum(L, "nz", 1);
    l_createtable(L, 16, 0);
    int n = 0;
    for (int i = 0; i < sbg::kMaxCars; ++i) {
        if (!sbg::gCars[i].used || i == gSbDrive) continue;
        l_pushnumber(L, sbg::gCars[i].car.origin.x); l_rawseti(L, -2, ++n);
        l_pushnumber(L, sbg::gCars[i].car.origin.z); l_rawseti(L, -2, ++n);
    }
    for (int i = 0; gPhysScene && i < drv::gW.n; ++i) {
        if (i == drv::gDrive) continue;
        car::V3 p = car::chassisPos(gPhysScene, drv::gW.cars[i]);
        l_pushnumber(L, p.x); l_rawseti(L, -2, ++n);
        l_pushnumber(L, p.z); l_rawseti(L, -2, ++n);
    }
    l_setfield(L, -2, "cars");
    return 1;
}
// FpMapRoads(x, z, r) -> {x0, z0, x1, z1, radius, drivability, ...}: the loaded BeamNG map's road segments
// (its NAV1, BeamNG's navigation graph) within r of (x, z), at most 6000; {} without one.
int lua_FpMapRoads(lua_State* L) {
    float x = (float)l_tonumber(L, 1), z = (float)l_tonumber(L, 2), r = (float)l_tonumber(L, 3);
    const int kMax = 6000;
    static float seg[kMax * 6];
    int n = 0;
    pthread_mutex_lock(&bmapg::gLock);
    if (bmapg::g.active && bmap::hasNav(bmapg::g.map)) n = bmap::navSegments(bmapg::g.map, x, z, r, seg, kMax);
    pthread_mutex_unlock(&bmapg::gLock);
    l_createtable(L, n * 6, 0);
    for (int i = 0; i < n * 6; ++i) { l_pushnumber(L, seg[i]); l_rawseti(L, -2, i + 1); }
    return 1;
}
// FpTakeChatTap() -> true once after the Chat button was touched.
int lua_FpTakeChatTap(lua_State* L) {
    l_pushboolean(L, gChatTap && nowSec() - gChatTapAt < 0.5);  // not a stale tap from before a pause
    gChatTap = false;
    return 1;
}
int lua_FpSetUiCapture(lua_State* L) {
    gUiCapture = l_toboolean(L, 1) != 0;
    if (gUiCapture) { gFireHeld = false; gFirePending = false; }
    return 0;
}
int lua_FpGetState(lua_State* L) {
    l_pushboolean(L, gGrounded);
    l_pushnumber(L, gSpeed);
    l_pushnumber(L, gFireCount);
    float soonest = -1.0f;
    for (Fuse& f : gFuses) if (f.used && (soonest < 0 || f.t < soonest)) soonest = f.t;
    l_pushnumber(L, soonest);
    return 4;
}

// FpUiTouches() -> taps, held: fingers put down since the last call, and the
// fingers down now, each {x, y} in root UI units.
int lua_FpUiTouches(lua_State* L) {
    for (int list = 0; list < 2; ++list) {
        const RawTouch* t = list ? gHeldTouches : gTaps;
        int n = list ? gNHeldTouches : gNTaps;
        l_createtable(L, n, 0);
        for (int i = 0; i < n; ++i) {
            float x, y;
            pixelToUi(t[i].x, t[i].y, &x, &y);
            l_createtable(L, 0, 2);
            setNum(L, "x", x);
            setNum(L, "y", y);
            l_rawseti(L, -2, i + 1);
        }
    }
    gNTaps = 0;
    return 2;
}
int lua_FpClipboardSet(lua_State* L) {
    l_pushboolean(L, clipboardSet(argStr(L, 1)));
    return 1;
}
int lua_FpClipboardGet(lua_State* L) {
    char buf[512];
    if (clipboardGet(buf, sizeof buf) || !l_pushnil) l_pushstring(L, buf);
    else l_pushnil(L);
    return 1;
}

// ---- mods (native/mods.h, docs/TDMOD-FORMAT.md) -------------------------------------
// One job at a time: install the file the Android picker copied in, or a mod
// bundled in the APK. These bindings exist only for the
// game's own menu scripts; format 1 mods run no Lua at all.
struct ModJob {
    int state = 0;  // 0 idle, 1 downloading, 2 installing, 3 done, 4 failed, 5 building (Workshop ZIP), 6 choosing its level
    char msg[200] = "", id[33] = "", name[41] = "";
    volatile long got = 0;
    long total = 0;
    int libN = 0;
    obey::Levels levels = {};  // state 6: what the Workshop ZIP can start (obey_levels.h)
    int chosen = -1;           // FpModChoose: 0-based
};
ModJob gModJob;
obeyimp::Job gObeyJob;  // the Workshop ZIP build's progress, read by FpModJob without the lock
pthread_mutex_t gModMu = PTHREAD_MUTEX_INITIALIZER;
struct ModLock { ModLock() { pthread_mutex_lock(&gModMu); } ~ModLock() { pthread_mutex_unlock(&gModMu); } };
bool modFilesDir(char* out, size_t n) {
    if (!appFile("", out, n)) return false;
    size_t k = strlen(out);
    if (k && out[k - 1] == '/') out[k - 1] = 0;
    return true;
}

void modFinish(bool ok, const tdmod::Manifest& m, const char* err, const char* how = "installed") {
    ModLock l;
    gModJob.state = ok ? 3 : 4;
    snprintf(gModJob.id, sizeof gModJob.id, "%s", ok ? m.id : "");
    snprintf(gModJob.name, sizeof gModJob.name, "%s", ok ? m.name : "");
    snprintf(gModJob.msg, sizeof gModJob.msg, "%s", ok ? how : err);
}

// The picker's file: a .tdmod is installed as it is; anything else is taken for a
// Workshop map ZIP and built on this thread (native/obey_import.h), at a lower
// priority so the menu keeps its frame rate.
void* modInstallThread(void* arg) {
    char* path = (char*)arg;
    char files[400];
    tdmod::Manifest m;
    tdmod::Err e;
    const char* how = "installed";
    bool ok = modFilesDir(files, sizeof files);
    if (ok && !obeyimp::isTdmod(path) && spawnmods::isSpawnMod(path)) {
        static spawnmods::Mod sm;
        obey::Err se = {};
        ok = spawnmods::install(path, files, sm, se);
        LOG("spawn mod: %s %s", ok ? "installed" : "refused:", ok ? sm.id : se.msg);
        remove(path);
        {
            ModLock l;
            gModJob.state = ok ? 3 : 4;
            snprintf(gModJob.id, sizeof gModJob.id, "%s", ok ? sm.id : "");
            snprintf(gModJob.name, sizeof gModJob.name, "%.40s", ok ? sm.name : "");
            snprintf(gModJob.msg, sizeof gModJob.msg, "%s", ok ? "installed" : se.msg);
        }
        free(path);
        return nullptr;
    }
    if (ok && !obeyimp::isTdmod(path)) {
        { ModLock l; gModJob.state = 5; }
        setpriority(PRIO_PROCESS, (id_t)gettid(), 10);
        // the levels it can start: more than one and the player picks (state 6, FpModChoose)
        obey::Levels lv;
        obey::Err le = obey::Err();
        if (!obey::levelsOf(path, lv, le)) lv.n = 0;
        int pick = 0;
        if (lv.n > 1) {
            { ModLock l; gModJob.levels = lv; gModJob.chosen = -1; gModJob.state = 6; }
            for (;;) {
                usleep(50000);
                ModLock l;
                if (__atomic_load_n(&gObeyJob.prog.cancel, __ATOMIC_RELAXED)) { pick = -1; break; }
                if (gModJob.chosen >= 0 && gModJob.chosen < lv.n) { pick = gModJob.chosen; gModJob.state = 5; break; }
            }
        }
        if (pick < 0) {
            ok = false;
            snprintf(e.msg, sizeof e.msg, "cancelled");
        } else {
            ok = obeyimp::importZip(path, files, &gObeyJob, m, e, 0, lv.n ? lv.l[pick].scene : "main.xml", lv.n ? lv.l[pick].layers : "");
            how = gObeyJob.cached ? "cached" : "built";
            LOG("workshop zip: %s %s (%s %s, %.1f s, peak %.0f MB)", ok ? how : "failed:", ok ? m.id : e.msg, gObeyJob.scene,
                gObeyJob.layers, gObeyJob.seconds, gObeyJob.prog.peakBytes / 1048576.0);
        }
    } else if (ok) {
        ok = tdmod::install(path, files, m, e);
    }
    if (!ok && !e.msg[0]) snprintf(e.msg, sizeof e.msg, "cannot find the game's storage");
    remove(path);  // the picker's copy
    modFinish(ok, m, e.msg, how);
    free(path);
    return nullptr;
}

bool modStart(void* (*fn)(void*), char* arg, int state, int libN) {
    {
        ModLock l;
        if (gModJob.state == 1 || gModJob.state == 2 || gModJob.state >= 5) { free(arg); return false; }
        gModJob = ModJob();
        gModJob.state = state;
        gModJob.libN = libN;
        gObeyJob = obeyimp::Job();
    }
    pthread_t t;
    if (pthread_create(&t, nullptr, fn, arg) != 0) {
        ModLock l;
        gModJob.state = 4;
        snprintf(gModJob.msg, sizeof gModJob.msg, "could not start");
        free(arg);
        return false;
    }
    pthread_detach(t);
    return true;
}

// Map mods that ship inside the APK (assets/mods/<id>.tdmod), installed through the
// normal installer the first time the game sees each build of them. A marker
// (files/mods/.bundled-<id>-<size>) keeps a mod the player deleted deleted.
AAssetManager* gAssetMgr;
const char* const kBundledMods[] = {"russian-town-winter", "beamng-gridmap", "beamng-peppervalley"};

void bundledMarker(const char* files, const char* id, long size, char* out, size_t n) {
    snprintf(out, n, "%s/mods/.bundled-%s-%ld", files, id, size);
}

void* modBundledThread(void* arg) {
    char* id = (char*)arg;
    char files[400], asset[96], path[400], marker[600];
    tdmod::Manifest m;
    tdmod::Err e;
    snprintf(asset, sizeof asset, "mods/%s.tdmod", id);
    AAsset* a = gAssetMgr ? AAssetManager_open(gAssetMgr, asset, AASSET_MODE_BUFFER) : nullptr;
    long size = a ? (long)AAsset_getLength(a) : 0;
    const void* buf = a ? AAsset_getBuffer(a) : nullptr;
    bool ok = buf && size > 0 && modFilesDir(files, sizeof files) && appFile("mod_bundled.tdmod", path, sizeof path) &&
              tdmod::writeFile(path, buf, (size_t)size);
    if (a) AAsset_close(a);
    if (ok) ok = tdmod::install(path, files, m, e);
    remove(path);
    if (ok) {
        bundledMarker(files, id, size, marker, sizeof marker);
        tdmod::writeFile(marker, "1", 1);
    }
    modFinish(ok, m, e.msg[0] ? e.msg : "the built-in map could not be read");
    free(id);
    return nullptr;
}

// From FpMods: start installing the next bundled mod not seen yet, one at a time. Each is tried
// once a run (a failed one waits for the next start); the next starts once the Mods screen has
// shown the last one's result (the job idle again).
void maybeInstallBundled() {
    static bool done = false;
    static unsigned tried = 0;
    if (done || !gAssetMgr) return;
    char files[400], asset[96], marker[600];
    if (!modFilesDir(files, sizeof files)) return;
    {
        ModLock l;
        if (gModJob.state != 0) return;
    }
    for (unsigned i = 0; i < sizeof kBundledMods / sizeof *kBundledMods; ++i) {
        if (tried & (1u << i)) continue;
        const char* id = kBundledMods[i];
        snprintf(asset, sizeof asset, "mods/%s.tdmod", id);
        AAsset* a = AAssetManager_open(gAssetMgr, asset, AASSET_MODE_STREAMING);
        if (!a) { tried |= 1u << i; continue; }
        long size = (long)AAsset_getLength(a);
        AAsset_close(a);
        bundledMarker(files, id, size, marker, sizeof marker);
        struct stat st;
        if (stat(marker, &st) == 0) { tried |= 1u << i; continue; }
        char* arg = strdup(id);
        if (arg && modStart(modBundledThread, arg, 2, 0)) tried |= 1u << i;
        return;
    }
    done = true;
}

// FpModInstall("picker") -> true when started: installs the file the Android
// picker copied to files/map_picker_input.bin. No other path is accepted.
int lua_FpModInstall(lua_State* L) {
    char* path = (char*)malloc(400);
    bool ok = path && !strcmp(argStr(L, 1), "picker") && appFile("map_picker_input.bin", path, 400);
    if (!ok) free(path);
    l_pushboolean(L, ok && modStart(modInstallThread, path, 2, 0));
    return 1;
}

// The player's own Teardown data (obey_import.h addData): the picked ZIP is kept on this
// phone for BUILT-IN/ paths. Ends as "done" with message "data" (name: what it holds) or "failed".
char gDataName[128];
void* modDataThread(void* arg) {
    char* path = (char*)arg;
    char files[400], summary[96] = "";
    tdmod::Err e;
    char name[128];
    { ModLock l; snprintf(name, sizeof name, "%s", gDataName); }
    bool ok = modFilesDir(files, sizeof files) && obeyimp::addData(path, files, name, &gObeyJob, summary, sizeof summary, e);
    if (!ok && !e.msg[0]) snprintf(e.msg, sizeof e.msg, "cannot find the game's storage");
    remove(path);  // gone already when it was kept
    LOG("teardown data: %s %s", ok ? "added" : "failed:", ok ? summary : e.msg);
    {
        ModLock l;
        gModJob.state = ok ? 3 : 4;
        gModJob.id[0] = 0;
        snprintf(gModJob.name, sizeof gModJob.name, "%s", ok ? summary : "");
        snprintf(gModJob.msg, sizeof gModJob.msg, "%s", ok ? "data" : e.msg);
    }
    free(path);
    return nullptr;
}
// FpDataAdd(display name) -> true when started: the picker's file as Teardown data.
int lua_FpDataAdd(lua_State* L) {
    char* path = (char*)malloc(400);
    bool ok = path && appFile("map_picker_input.bin", path, 400);
    if (!ok) free(path);
    if (ok) { ModLock l; snprintf(gDataName, sizeof gDataName, "%s", argStr(L, 1)); }
    l_pushboolean(L, ok && modStart(modDataThread, path, 2, 0));
    return 1;
}
// FpDataInfo() -> data files, their bytes, "N .vox, N brushes, N prefabs".
int lua_FpDataInfo(lua_State* L) {
    char files[400], text[96] = "";
    uint64_t bytes = 0;
    int n = modFilesDir(files, sizeof files) ? obeyimp::dataInfo(files, &bytes, text, sizeof text) : 0;
    l_pushnumber(L, n);
    l_pushnumber(L, (double)bytes);
    l_pushstring(L, text);
    return 3;
}
// FpDataClear() -> true: every data file removed (not while a map is being built).
int lua_FpDataClear(lua_State* L) {
    char files[400];
    bool ok;
    {
        ModLock l;  // held while removing, so modStart cannot begin a build that opens them meanwhile
        ok = !(gModJob.state == 1 || gModJob.state == 2 || gModJob.state >= 5) && modFilesDir(files, sizeof files);
        if (ok) obeyimp::dataClear(files);
    }
    l_pushboolean(L, ok);
    return 1;
}

// FpModJob() -> state ("idle", "downloading", "installing", "done", "failed",
// "building", "choosing": a Workshop ZIP waits for FpModChoose), message, mod id, mod name, bytes so far, bytes expected, library
// entry, then for "building": stage text, done and total within the stage.
// A finished build's message is "built" or "cached" (installed from an earlier build).
int lua_FpModJob(lua_State* L) {
    static const char* const names[] = {"idle", "downloading", "installing", "done", "failed", "building", "choosing"};
    ModLock l;
    l_pushstring(L, names[gModJob.state]);
    l_pushstring(L, gModJob.msg);
    l_pushstring(L, gModJob.id);
    l_pushstring(L, gModJob.name);
    l_pushnumber(L, (double)gModJob.got);
    l_pushnumber(L, (double)gModJob.total);
    l_pushnumber(L, gModJob.libN);
    const obey::Progress& p = gObeyJob.prog;
    int stage = __atomic_load_n(&p.stage, __ATOMIC_RELAXED);
    bool inst = gObeyJob.installing != 0;
    l_pushstring(L, gModJob.state != 5 ? "" : inst ? "Installing" : obeyimp::stageName(stage));
    l_pushnumber(L, inst ? 0.0 : (double)__atomic_load_n(&p.done, __ATOMIC_RELAXED));
    l_pushnumber(L, inst ? 0.0 : (double)__atomic_load_n(&p.total, __ATOMIC_RELAXED));
    return 10;
}
// FpModJobClear(): back to idle once a finished job has been shown.
int lua_FpModJobClear(lua_State*) {
    ModLock l;
    if (gModJob.state == 3 || gModJob.state == 4) gModJob = ModJob();
    return 0;
}
// FpModCancel() -> true when a Workshop ZIP build was asked to stop (it ends as
// "failed" with "cancelled"). The picker's copy is cancelled by Lua (map_picker.cancel).
int lua_FpModCancel(lua_State* L) {
    ModLock l;
    bool on = (gModJob.state == 5 && !gObeyJob.installing) || gModJob.state == 6;
    if (on) __atomic_store_n(&gObeyJob.prog.cancel, 1, __ATOMIC_RELAXED);
    l_pushboolean(L, on);
    return 1;
}
// FpModLevels() -> { {scene = "x.xml", layers = "day"}, ... } while a Workshop ZIP waits for
// its level ("choosing"); the first is the default. Empty otherwise.
int lua_FpModLevels(lua_State* L) {
    ModLock l;
    int n = gModJob.state == 6 ? gModJob.levels.n : 0;
    l_createtable(L, n, 0);
    for (int i = 0; i < n; ++i) {
        l_createtable(L, 0, 2);
        l_pushstring(L, gModJob.levels.l[i].scene);
        l_setfield(L, -2, "scene");
        l_pushstring(L, gModJob.levels.l[i].layers);
        l_setfield(L, -2, "layers");
        l_rawseti(L, -2, i + 1);
    }
    return 1;
}
// FpModChoose(i) -> true: build level i (1-based) of FpModLevels.
int lua_FpModChoose(lua_State* L) {
    int i = (int)l_tonumber(L, 1) - 1;
    ModLock l;
    bool ok = gModJob.state == 6 && i >= 0 && i < gModJob.levels.n;
    if (ok) gModJob.chosen = i;
    l_pushboolean(L, ok);
    return 1;
}
// FpModReport(id) -> the build report of a map built from a Workshop ZIP, or nil.
int lua_FpModReport(lua_State* L) {
    const char* id = argStr(L, 1);
    char files[400], path[700];
    static char text[obeyimp::kReportMax + 1];
    if (!tdmod::idOk(id) || !modFilesDir(files, sizeof files)) { l_pushnil(L); return 1; }
    snprintf(path, sizeof path, "%s/mods/%s/build-report.txt", files, id);
    size_t n = tdmod::readFile(path, text, sizeof text);
    if (n) l_pushstring(L, text);
    else l_pushnil(L);
    return 1;
}

// FpMods() -> { {id, name, version, author, type, desc, tags = {...}, category,
// snow, enabled, slot, mission, size}, ... } sorted by name.
int lua_FpMods(lua_State* L) {
    maybeInstallBundled();
    char files[400];
    static tdmod::Installed list[tdmod::kMaxMods];
    int n = modFilesDir(files, sizeof files) ? tdmod::list(files, list, tdmod::kMaxMods) : 0;
    l_createtable(L, n, 0);
    for (int i = 0; i < n; ++i) {
        const tdmod::Installed& it = list[i];
        char mission[32];
        snprintf(mission, sizeof mission, "user_maps/map_%04d", it.slot);
        l_createtable(L, 0, 14);
        setStr(L, "id", it.m.id);
        setStr(L, "name", it.m.name);
        setStr(L, "version", it.m.version);
        setStr(L, "author", it.m.author);
        setStr(L, "type", it.m.type);
        setStr(L, "desc", it.m.desc);
        setStr(L, "category", it.m.category);
        setStr(L, "mission", mission);
        setNum(L, "snow", it.m.snow);
        setNum(L, "slot", it.slot);
        setNum(L, "size", (double)it.sceneBytes);
        setBool(L, "enabled", it.enabled);
        char rp[700];
        struct stat st;
        snprintf(rp, sizeof rp, "%s/mods/%s/build-report.txt", files, it.m.id);
        setBool(L, "report", stat(rp, &st) == 0);
        l_createtable(L, it.m.ntags, 0);
        for (int k = 0; k < it.m.ntags; ++k) { l_pushstring(L, it.m.tags[k]); l_rawseti(L, -2, k + 1); }
        l_setfield(L, -2, "tags");
        l_rawseti(L, -2, i + 1);
    }
    static spawnmods::Mod sms[spawnmods::kMaxMods];
    int ns = n ? spawnmods::list(files, sms, spawnmods::kMaxMods) : (modFilesDir(files, sizeof files) ? spawnmods::list(files, sms, spawnmods::kMaxMods) : 0);
    for (int i = 0; i < ns; ++i) {
        const spawnmods::Mod& sm = sms[i];
        l_createtable(L, 0, 12);
        setStr(L, "id", sm.id);
        setStr(L, "name", sm.name);
        setStr(L, "version", "");
        setStr(L, "author", sm.author);
        setStr(L, "type", "spawn");
        setStr(L, "desc", sm.desc);
        setStr(L, "category", "spawn");
        setNum(L, "size", (double)sm.bytes);
        setNum(L, "items", sm.nitems);
        setBool(L, "enabled", sm.enabled);
        setBool(L, "report", false);
        l_createtable(L, 1, 0);
        l_pushstring(L, "Spawn");
        l_rawseti(L, -2, 1);
        l_setfield(L, -2, "tags");
        l_rawseti(L, -2, n + i + 1);
    }
    return 1;
}

int lua_FpModSetEnabled(lua_State* L) {
    char files[400];
    bool ok = modFilesDir(files, sizeof files);
    l_pushboolean(L, ok && (tdmod::setEnabled(files, argStr(L, 1), l_toboolean(L, 2) != 0) || spawnmods::setEnabled(files, argStr(L, 1), l_toboolean(L, 2) != 0)));
    return 1;
}
int lua_FpModDelete(lua_State* L) {
    char files[400];
    bool ok = modFilesDir(files, sizeof files);
    l_pushboolean(L, ok && (tdmod::removeMod(files, argStr(L, 1)) || spawnmods::removeMod(files, argStr(L, 1))));
    return 1;
}
// FpModWeather(snow[, id]): the map about to start (the menu passes a map mod's
// snow and id, or 0 for every other map). The mod's mod.json gives its vehicles,
// solid base and BeamNG mesh, applied when the level loads (drv::applyLevel).
void modWeather(float a, const char* id) {
    gSnowAmount = a > 0 && a <= 1 ? a : 0;
    gSnowCarry = 0;
    drv::gNextMod = drv::ModLevel();
    drv::gNextFresh = true;
    drv::gModBodies = 0;
    bmapg::setNext("");
    char files[400], path[700];
    if (tdmod::idOk(id) && modFilesDir(files, sizeof files)) {
        snprintf(path, sizeof path, "%s/mods/%s/mod.json", files, id);
        static char js[16 << 10];
        static tdmod::Manifest m;
        m = tdmod::Manifest();
        tdmod::Err e;
        size_t len = tdmod::readFile(path, js, sizeof js);
        if (len && tdmod::parseManifest(js, len, m, e)) {
            drv::gNextMod.solid = m.solid;
            if (m.mesh[0]) {  // map.mesh (game 40): a BeamNG map drawn and collided as meshes
                char mesh[700];
                snprintf(mesh, sizeof mesh, "%s/mods/%s/%s", files, id, m.mesh);
                bmapg::setNext(mesh);
            }
            for (int i = 0; i < m.nVehicles && i < car::kMaxCars; ++i) {
                memcpy(drv::gNextMod.veh[i], m.vehicle[i], sizeof drv::gNextMod.veh[i]);
                drv::gNextMod.wheels[i] = m.vehicleWheels[i];
                drv::gNextMod.nVeh = i + 1;
            }
        } else {
            LOG("map mod %s: mod.json not read (%s)", id, e.msg);
        }
    }
}
int lua_FpModWeather(lua_State* L) {
    modWeather((float)l_tonumber(L, 1), argStr(L, 2));
    return 0;
}

void reg(lua_State* L, const char* name, lua_CFunction fn) {
    l_pushcclosure(L, fn, 0);
    l_setfield(L, LUA_GLOBALSINDEX, name);
}

void h_gameApiBind(lua_State* L, void* app) {
    o_gameApiBind(L, app);
    gApp = app;
    if (!l_pushcclosure || !l_setfield) return;
    modrt::copyUi(L);
    reg(L, "FpSetEnabled", lua_FpSetEnabled);
    reg(L, "FpUiTouches", lua_FpUiTouches);
    reg(L, "FpSetChatButton", lua_FpSetChatButton);
    reg(L, "FpTakeChatTap", lua_FpTakeChatTap);
    reg(L, "FpSetDriveButton", lua_FpSetDriveButton);
    reg(L, "FpSetKeyButton", lua_FpSetKeyButton);
    reg(L, "FpVehicle", lua_FpVehicle);
    reg(L, "FpDriveControl", lua_FpDriveControl);
    reg(L, "FpDriveInfo", lua_FpDriveInfo);
    reg(L, "FpMiniMap", lua_FpMiniMap);
    reg(L, "FpMapRoads", lua_FpMapRoads);
    reg(L, "FpSpawnList", lua_FpSpawnList);
    reg(L, "FpSpawnCar", lua_FpSpawnCar);
    reg(L, "FpSpawnCatalog", lua_FpSpawnCatalog);
    reg(L, "FpScriptState", modrt::lua_FpScriptState);
    reg(L, "FpScriptInput", modrt::lua_FpScriptInput);
    reg(L, "FpScriptDraw", modrt::lua_FpScriptDraw);
    reg(L, "FpSpawnItem", lua_FpSpawnItem);
    reg(L, "FpMods", lua_FpMods);
    reg(L, "FpModInstall", lua_FpModInstall);
    reg(L, "FpDataAdd", lua_FpDataAdd);
    reg(L, "FpDataInfo", lua_FpDataInfo);
    reg(L, "FpDataClear", lua_FpDataClear);
    reg(L, "FpModJob", lua_FpModJob);
    reg(L, "FpModJobClear", lua_FpModJobClear);
    reg(L, "FpModCancel", lua_FpModCancel);
    reg(L, "FpModLevels", lua_FpModLevels);
    reg(L, "FpModChoose", lua_FpModChoose);
    reg(L, "FpModReport", lua_FpModReport);
    reg(L, "FpModSetEnabled", lua_FpModSetEnabled);
    reg(L, "FpModDelete", lua_FpModDelete);
    reg(L, "FpModWeather", lua_FpModWeather);
    reg(L, "FpClipboardSet", lua_FpClipboardSet);
    reg(L, "FpClipboardGet", lua_FpClipboardGet);
    reg(L, "FpIsActive", lua_FpIsActive);
    reg(L, "FpSetTool", lua_FpSetTool);
    reg(L, "FpGetTool", lua_FpGetTool);
    reg(L, "FpFire", lua_FpFire);
    reg(L, "FpGrab", lua_FpGrab);
    reg(L, "FpGetState", lua_FpGetState);
    reg(L, "FpSetDof", lua_FpSetDof);
    reg(L, "FpSetUpscale", lua_FpSetUpscale);
    reg(L, "FpSetMovingShadows", lua_FpSetMovingShadows);
    reg(L, "FpSetShadowMaps", lua_FpSetShadowMaps);
    reg(L, "FpShadowMapInfo", lua_FpShadowMapInfo);
    reg(L, "FpFlareInfo", lua_FpFlareInfo);
    reg(L, "FpSetSky", lua_FpSetSky);
    reg(L, "FpSetWeather", lua_FpSetWeather);
    reg(L, "FpSky", lua_FpSky);
    reg(L, "FpMapView", bmapg::luaGet);
    reg(L, "FpSetMapView", bmapg::luaSet);
    reg(L, "FpCarDamage", sbg::luaDamage);
    reg(L, "FpSetCarDamage", sbg::luaSetDamage);
    reg(L, "FpSkyLevel", lua_FpSkyLevel);
    reg(L, "FpGetPerf", lua_FpGetPerf);
    reg(L, "FpGetHealth", lua_FpGetHealth);
    reg(L, "FpSetUiCapture", lua_FpSetUiCapture);
    if (!haveTables()) return;
    reg(L, "FpNetHost", lua_FpNetHost);
    reg(L, "FpNetJoin", lua_FpNetJoin);
    reg(L, "FpNetHostOnline", lua_FpNetHostOnline);
    reg(L, "FpNetOnline", lua_FpNetOnline);
    reg(L, "FpNetStop", lua_FpNetStop);
    reg(L, "FpNetDiscover", lua_FpNetDiscover);
    reg(L, "FpNetServers", lua_FpNetServers);
    reg(L, "FpNetStatus", lua_FpNetStatus);
    reg(L, "FpNetPlayers", lua_FpNetPlayers);
    reg(L, "FpNetKick", lua_FpNetKick);
    reg(L, "FpNetSetPvp", lua_FpNetSetPvp);
    reg(L, "FpNetChat", lua_FpNetChat);
    reg(L, "FpNetMessages", lua_FpNetMessages);
    reg(L, "FpNetMyIps", lua_FpNetMyIps);
}

// ---- start-up: the player's Graphics step stays (native/start_guard.h) -----
double (*o_quickGpuScore)(double);
double h_quickGpuScore(double seconds) {
    LOG("start-up GPU preflight skipped: the saved Graphics step stays");
    return sg::preflightScore(seconds);
}
FILE* (*o_fopen)(const char*, const char*);
FILE* h_fopen(const char* path, const char* mode) {
    if (!sg::isGuardProbe(path, mode)) return o_fopen(path, mode);
    sg::Outcome o = sg::CLEAN;
    FILE* f = sg::probe(o_fopen, path, mode, &o);
    if (o == sg::RETRY) LOG("the last start did not finish building the renderer: building it again, Graphics step kept");
    if (o == sg::FALLBACK) LOG("two starts in a row did not finish building the renderer: the engine falls back to VeryLow");
    return f;
}
// The Options machine check keeps ray tracing (native/start_guard.h, CheckWrites).
typedef void (*SetIntFn)(void* reg, const void* key, int value);
SetIntFn o_setInt;
void (*o_adUpdate)(void* self, void* reg, double dt);
sg::CheckWrites g_check;
pthread_t g_checkThread;
void h_setInt(void* reg, const void* key, int value) {
    if (g_check.active && pthread_equal(pthread_self(), g_checkThread)) {
        size_t n = 0;
        const char* k = sg::lcxxView(key, &n);
        if (g_check.hold(k, n, value)) return;
    }
    o_setInt(reg, key, value);
}
void h_adUpdate(void* self, void* reg, double dt) {
    g_checkThread = pthread_self();
    g_check.begin();
    o_adUpdate(self, reg, dt);
    sg::CheckResult r = g_check.end([&](const char* key, int value) {
        size_t len = strlen(key);
        LcxxString s = {(len + 1) | 1, len, key};  // long mode: read-only for the engine
        o_setInt(reg, &s, value);
    });
    if (r == sg::CHECK_TIMEOUT)
        LOG("machine check ran past 20 s: its minimum profile (ray tracing off) is not saved, settings kept");
    if (r == sg::CHECK_KEPT) LOG("machine check finished: results saved, ray tracing and a Graphics step of Low or higher kept");
}

// ---- sharp upscaling: the engine's GL calls it needs (native/upscale.h) ----
void (*o_glUseProgram)(GLuint);
void (*o_glLinkProgram)(GLuint);
void (*o_glDrawArrays)(GLenum, GLint, GLsizei);
void h_glUseProgram(GLuint p) {
    us::onUseProgram(p);
    gpuT::program(p);  // v94: the GPU's time by pass
    gpuT::finishSwitch(p);
    o_glUseProgram(p);
    smgl::onUseProgram(p);
}
// (the program holding the patched sun shader gets its shadow-map uniforms, and the engine's sun pass
// linked without the patch is noted: shadowmap_gl.h)
void h_glLinkProgram(GLuint p) {
    o_glLinkProgram(p);
    us::onLink(p);
    smgl::noteLink(p);
    sky::noteLink(p);
    flgl::noteLink(p);  // v93: the engine's barrel distortion pass, for the flares
    gpuT::classify(p);
}
void h_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (us::isTonemap()) {
        GLint fb = -1;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
        if (fb == 0) glGetIntegerv(GL_VIEWPORT, gFinalVp), gFinalSwap = gSwaps;
    }
    flgl::onDraw(us::gS.cur, gSwaps);
    // v95: the barrel pass about to draw the picture to the screen: the lens drops' picture from its input first
    if (us::gS.cur && us::gS.cur == flgl::gBarrelProg && flgl::gBarrelAt == gSwaps && flgl::gBarrelScreen) rainBeforeBarrel(us::gS.cur);
    if (!us::draw(o_glDrawArrays, mode, first, count)) o_glDrawArrays(mode, first, count);
}

// ---- the engine's shaders corrected as they compile (native/shader_fix.h) ----
void (*o_glShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
void h_glShaderSource(GLuint s, GLsizei n, const GLchar* const* str, const GLint* len) {
    sfix::Which which = sfix::NONE;
    if (char* fixed = sfix::patchParts(n, str, len, &which)) {
        // a fix that does not compile here falls back to the engine's own text (a GPU's compiler
        // refusing it must not cost the pass); the check compiles it once in a scratch shader
        GLint type = 0, ok = 0;
        glGetShaderiv(s, GL_SHADER_TYPE, &type);
        GLuint probe = type ? glCreateShader((GLenum)type) : 0;
        const GLchar* one = fixed;
        if (probe) {
            glShaderSource(probe, 1, &one, nullptr);
            glCompileShader(probe);
            glGetShaderiv(probe, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char log[512] = "";
                glGetShaderInfoLog(probe, sizeof log, nullptr, log);
                LOG("shader %u: our fix does not compile on this GPU, left as the engine wrote it: %s", s, log);
            }
            glDeleteShader(probe);
        }
        if (ok) {
            o_glShaderSource(s, 1, &one, nullptr);
            if (which & sfix::SUN) smgl::noteShader(s);
            if (which & sfix::AO) smgl::noteAoShader(s);
            if (which & sfix::REFL) smgl::noteSsrShader(s);
            LOG("engine shader %u:%s%s%s%s%s%s%s", s, (which & sfix::SMOOTH) ? " normal smoothing shader fixed (the line across the ground 4 m ahead)" : "",
                (which & (sfix::BOX | sfix::BOX2)) ? " rays skip the voxel volume's box when they miss it" : "",
                (which & sfix::SUN) ? " sun shadow maps (Options > Graphics > Shadow maps)" : "",
                (which & sfix::AO) ? " screen-space AO for BeamNG maps with Ray tracing on" : "",
                (which & sfix::DARK) ? " the ambient floor follows the night (black nights)" : "",
                (which & sfix::AMBFAST) ? " ambient rays that cannot reach the voxels summed at once" : "",
                (which & sfix::REFL) ? " screen-space reflections for BeamNG maps with Ray tracing on" : "");
            free(fixed);
            return;
        }
        free(fixed);
    }
    o_glShaderSource(s, n, str, len);
}

// ---- GOT patching ---------------------------------------------------------
#if defined(__LP64__)
typedef Elf64_Rela PltRel;
#define REL_SYM(i) ELF64_R_SYM(i)
#else
typedef Elf32_Rel PltRel;
#define REL_SYM(i) ELF32_R_SYM(i)
#endif

struct Hook { const char* sym; void* replacement; void** original; };

struct Found { uintptr_t base; const ElfW(Phdr)* phdr; int phnum; };

int findCore(struct dl_phdr_info* info, size_t, void* data) {
    if (info->dlpi_name && strstr(info->dlpi_name, "libTeardownCore.so")) {
        Found* f = (Found*)data;
        f->base = info->dlpi_addr;
        f->phdr = info->dlpi_phdr;
        f->phnum = info->dlpi_phnum;
        return 1;
    }
    return 0;
}

int installHooks(Hook* hooks, int n) {
    Found f = {};
    dl_iterate_phdr(findCore, &f);
    if (!f.base) { LOG("engine library not found"); return 0; }
    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < f.phnum; ++i)
        if (f.phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn)*)(f.base + f.phdr[i].p_vaddr);
    if (!dyn) return 0;
    const ElfW(Sym)* symtab = nullptr;
    const char* strtab = nullptr;
    const PltRel* jmprel = nullptr;
    size_t pltsz = 0;
    // Android's linker leaves these as offsets; glibc (the desktop shim test) rebases them.
    auto at = [&](uintptr_t p) { return p >= f.base ? p : f.base + p; };
    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
        case DT_SYMTAB: symtab = (const ElfW(Sym)*)at(dyn->d_un.d_ptr); break;
        case DT_STRTAB: strtab = (const char*)at(dyn->d_un.d_ptr); break;
        case DT_JMPREL: jmprel = (const PltRel*)at(dyn->d_un.d_ptr); break;
        case DT_PLTRELSZ: pltsz = dyn->d_un.d_val; break;
        }
    }
    if (!symtab || !strtab || !jmprel) return 0;
    long page = sysconf(_SC_PAGESIZE);
    int done = 0;
    for (size_t i = 0; i < pltsz / sizeof(PltRel); ++i) {
        const char* name = strtab + symtab[REL_SYM(jmprel[i].r_info)].st_name;
        for (int k = 0; k < n; ++k) {
            if (strcmp(name, hooks[k].sym) != 0) continue;
            void** slot = (void**)(f.base + jmprel[i].r_offset);
            uintptr_t pg = (uintptr_t)slot & ~(uintptr_t)(page - 1);
            if (mprotect((void*)pg, page, PROT_READ | PROT_WRITE) != 0) { LOG("mprotect failed for %s", name); continue; }
            if (!*hooks[k].original) *hooks[k].original = *slot;
            *slot = hooks[k].replacement;
            mprotect((void*)pg, page, PROT_READ);
            __builtin___clear_cache((char*)slot, (char*)(slot + 1));
            ++done;
        }
    }
    return done;
}

template <typename T> void sym(void* h, const char* name, T& out) { out = (T)dlsym(h, name); if (!out) LOG("missing %s", name); }

__attribute__((constructor)) void init() {
    void* core = dlopen("libTeardownCore.so", RTLD_NOW | RTLD_NOLOAD);
    if (!core) core = dlopen("libTeardownCore.so", RTLD_NOW);
    if (!core) { LOG("cannot open engine: %s", dlerror()); return; }

    sym(core, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit", e_raycast);
    drv::gApi.ray = (int (*)(const void*, const car::V3*, const car::V3*, float, void*))(void*)e_raycast;
    sym(core, "_ZNK7Physics10velocityAtEiRK4Vec3", drv::gApi.velAt);
    sym(core, "_ZN7Physics12applyImpulseERK9SceneDataiRK4Vec3S5_f", drv::gApi.impulse);
    sym(core, "_ZN7Physics8wakeBodyEi", drv::gApi.wake);
    sym(core, "stb_vorbis_decode_memory", sba::gDecode);  // the soft-body cars' sounds (sb_audio.h)
    sym(core, "_ZN12ShadowVolume12updateRegionERK9SceneDataRK4Vec3S5_", e_updateRegion);
    sym(core, "_Z17closestShapeVoxelRK9SceneDataRK13ShapeInstanceRK4Vec3fPf", e_closestVoxel);
    sym(core, "_ZN9ShapeGrid5buildERK9SceneDataf", drv::gApi.gridBuild);
    sym(core, "_Z17spawnDebrisBodiesR9SceneDataRKNSt6__ndk16vectorI11DebrisPieceNS1_9allocatorIS3_EEEERNS2_IiNS4_IiEEEESB_", drv::gApi.spawnDebris);
    sym(core, "_ZN7Physics7addBodyERK9SceneDatai", drv::gApi.addBody);
    sym(core, "_ZN10VoxelScopeC1ERK13ShapeInstance", drv::gApi.voxScope);
    sym(core, "_ZN10VoxelScopeD1Ev", drv::gApi.voxScopeEnd);
    sym(core, "_ZdlPv", drv::gApi.freeMem);
    sym(core, "_ZN10VoxelStore4modeEv", e_storeModeNow);
    sym(core, "_ZN10VoxelStore5sweepER9SceneData", e_storeSweep);
    sym(core, "_ZN8Platform13totalMemoryMBEv", e_totalMemoryMB);
    sym(core, "_ZN10VoxelStore10expansionsEv", e_storeExpansions);
    sym(core, "_ZN10VoxelStore9evictionsEv", e_storeEvictions);
    sym(core, "_ZN8Es2Scene9addShapesERK9SceneDataRKNSt6__ndk16vectorIiNS3_9allocatorIiEEEE", drv::e_es2AddShapes);
    sym(core, "_ZN13VoxelRenderer9addShapesERK9SceneDataRKNSt6__ndk16vectorIiNS3_9allocatorIiEEEE", drv::e_voxAddShapes);
    mv::ray = rayMove;
    sym(core, "_ZNK9ShapeGrid8queryBoxERK4Vec3S2_RNS_7ScratchE", e_queryBoxScratch);
    sym(core, "_ZNK9ShapeGrid15ensureLooseGridEv", e_ensureLoose);
    sym(core, "_ZN11Projectiles5spawnERK4Vec3S2_i", e_spawn);
    sym(core, "_ZN3App7explodeERK4Vec3f", e_explode);
    sym(core, "_ZN3App12guardedCarveERK4Vec3fffibRi", e_carve);
    sym(core, "_ZN3App13playShotSoundEv", e_playShot);
    sym(core, "_ZNK6Camera5basisER4Vec3S1_S1_", e_basis);
    sym(core, "_ZN11TouchLayout5labelEi", e_label);
    sym(core, "_ZN3App10FireBridge9fireLightERK4Vec3S3_fff", e_fireLight);
    sym(core, "_Z14spawnFireSmokeR15ParticleSystemsRK4Vec3f", e_spawnSmoke);
    sym(core, "_ZN15ParticleSystems5spawnEiRK14ParticleParamsRK4Vec3S5_fi", e_particleSpawn);
    sym(core, "_Z14spawnFireFlameR15ParticleSystemsRK4Vec3S3_f", e_spawnFlame);
    {
        // Point the stand-in bridge at the real vtable (past offset-to-top and typeinfo).
        const void* const* vt = (const void* const*)dlsym(core, "_ZTVN3App10FireBridgeE");
        e_bridgeVtable = vt ? (const void*)(vt + 2) : nullptr;
    }
    sym(core, "_ZNK2Ui7toPixelEffRfS0_", e_toPixel);
    sym(core, "lua_pushcclosure", l_pushcclosure);
    sym(core, "lua_setfield", l_setfield);
    sym(core, "lua_tonumber", l_tonumber);
    sym(core, "lua_toboolean", l_toboolean);
    sym(core, "lua_pushnumber", l_pushnumber);
    sym(core, "lua_checkstack", l_checkstack);
    sym(core, "_ZNK9HdrTarget15bindLightBufferEv", clgl::e_bindLight);
    sym(core, "lua_pushboolean", l_pushboolean);
    sym(core, "lua_pushnil", l_pushnil);
    sym(core, "lua_gettop", l_gettop);
    sym(core, "lua_pushstring", l_pushstring);
    sym(core, "lua_tolstring", l_tolstring);
    sym(core, "lua_createtable", l_createtable);
    sym(core, "lua_rawseti", l_rawseti);

    modrt::bindLua(core);
    gModView = modrt::view;
    gModFrame = modrt::frame;
    gModSkipPair = modrt::skipPair;
    gModBeforeStep = modrt::beforeStep;
    gModSyncCamera = modrt::syncCamera;
    gModPilot = &modrt::gPilot;
    gModKeyUsed = modrt::gKeyUsed;
    Hook hooks[] = {
        {"_ZN12PlatformFile9readAssetERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE", (void*)h_readAsset, (void**)&o_readAsset},
        {"_ZNK6Camera8viewProjEiif", (void*)h_viewProj, (void**)&o_viewProj},
        {"_ZNK6Camera14viewProjStableEiif", (void*)h_viewProjStable, (void**)&o_viewProjStable},
        {"_ZN12LineRenderer6renderERK4Mat4RKNSt6__ndk16vectorI6TracerNS3_9allocatorIS5_EEEE", (void*)h_lineRender, (void**)&o_lineRender},
        {"_ZN6Camera10applyTouchEffbbbffd", (void*)h_applyTouch, (void**)&o_applyTouch},
        {"_ZNK6Camera4viewEv", (void*)h_view, (void**)&o_view},
        {"_Z16collideShapePairRK13ShapeInstanceiS1_iRK9TransformS4_S4_S4_RNSt6__ndk16vectorI12VoxelContactNS5_9allocatorIS7_EEEE", (void*)h_collidePair, (void**)&o_collidePair},
        {"_ZN7Physics4stepER9SceneDataf", (void*)h_physStep, (void**)&o_physStep},
        {"_Z16collideParticlesR15ParticleSystemsRK9SceneData", (void*)h_collideParticles, (void**)&o_collideParticles},
        {"_ZNK9ShapeGrid8queryBoxERK4Vec3S2_", (void*)h_queryBox, (void**)&o_queryBox},
        {"_ZN3App5carveERK4Vec3fffib", (void*)h_carve, (void**)&o_carve},
        {"_ZN7Physics8wakeNearERK9SceneDataRK4Vec3f", (void*)h_wakeNear, (void**)&o_wakeNear},
        {"_ZN7Physics5buildER9SceneData", (void*)h_physBuild, (void**)&o_physBuild},
        {"_Z20splitBodyIntoIslandsR9SceneDataiRK4Vec3S3_RNSt6__ndk16vectorIiNS4_9allocatorIiEEEES9_", (void*)h_splitIslands, (void**)&o_splitIslands},
        {"_Z17spawnDebrisBodiesR9SceneDataRKNSt6__ndk16vectorI11DebrisPieceNS1_9allocatorIS3_EEEERNS2_IiNS4_IiEEEESB_", (void*)h_spawnDebris, (void**)&o_spawnDebris},
        {"_ZN15ParticleSystems3ageEf", (void*)h_age, (void**)&o_age},
        {"_ZN16ParticleRenderer6renderER15ParticleSystemsRK6CameraiifjjfRK4Mat4S7_PKNS_12ForwardLightE", (void*)h_particleRender, (void**)&o_particleRender},
        {"_ZN13VoxelRenderer6renderERK6CameraiifjPKfjfRK4Mat4S7_PK9CullQueue", (void*)h_voxelRender, (void**)&o_voxelRender},
        {"_ZN12ShadowVolume5buildERK9SceneDataf", (void*)h_shadowBuild, (void**)&o_shadowBuild},
        {"_ZN12ShadowVolume7destroyEv", (void*)h_svDestroy, (void**)&o_svDestroy},
        {"_Z27tdGlWaitBeforeTextureUpdatev", (void*)h_texWait, (void**)&o_texWait},
        {"_Z17expandShapeVoxelsR9SceneData", (void*)h_expandVoxels, (void**)&o_expandVoxels},
        {"_Z17computeShapeStatsR13ShapeInstance", (void*)h_shapeStats, (void**)&o_shapeStats},
        {"_Z17buildVoxelSurfaceR13ShapeInstanceRK7Palette", (void*)h_buildSurface, (void**)&o_buildSurface},
        {"_ZN10VoxelStore7setModeENS_4ModeE", (void*)h_storeMode, (void**)&o_storeMode},
        {"_ZN10VoxelStore14setBudgetBytesEx", (void*)h_storeBudget, (void**)&o_storeBudget},
        {"_ZN7Content14readCompressedERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERNS0_6vectorIhNS4_IhEEEE", (void*)h_readCompressed, (void**)&o_readCompressed},
        {"eglSwapBuffers", (void*)h_swap, (void**)&o_swap},
        {"eglCreateContext", (void*)h_createCtx, (void**)&o_createCtx},
        {"_ZNK7Physics14collectImpactsERNSt6__ndk16vectorINS_6ImpactENS0_9allocatorIS2_EEEE", (void*)h_collectImpacts, (void**)&o_collectImpacts},
        {"_ZN3App20applyCollisionDamageEv", (void*)h_applyCollisionDamage, (void**)&o_applyCollisionDamage},
        {"_ZN3App14updateShootingEiif", (void*)h_updateShooting, (void**)&o_updateShooting},
        {"_ZN11Projectiles6updateERK9SceneDatafRNSt6__ndk16vectorI6ImpactNS3_9allocatorIS5_EEEERNS4_I6SplashNS6_ISA_EEEE", (void*)h_projUpdate, (void**)&o_projUpdate},
        {"_ZN7GameApi4bindEP9lua_StateP3App", (void*)h_gameApiBind, (void**)&o_gameApiBind},
        {"_ZNK5Input7pressedEi", (void*)h_inputPressed, (void**)&o_inputPressed},
        {"_ZN2Ui10beginFrameEii", (void*)h_uiBeginFrame, (void**)&o_uiBeginFrame},
        {"_ZN3App12applyImpactsERKNSt6__ndk16vectorI6ImpactNS0_9allocatorIS2_EEEE", (void*)h_applyImpacts, (void**)&o_applyImpacts},
        {"_ZN3App12guardedCarveERK4Vec3fffibRi", (void*)h_guardedCarve, (void**)&o_guardedCarve},
        {"_ZN5Audio9playSoundERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEf", (void*)h_playSound, (void**)&o_playSound},
        {"_ZN5Audio7mixIntoEPsi", (void*)h_mixInto, (void**)&o_mixInto},
        {"_ZN5Audio10setVolumesEff", (void*)h_setVolumes, (void**)&o_setVolumes},
        {"_ZN3App14stepFireSystemEv", (void*)h_stepFire, (void**)&o_stepFire},
        {"_ZN8LampPass6renderER9HdrTargetRK9SceneDataRK9CullQueueRK6CameraiifRK12ShadowVolumejjj", (void*)h_lampRender, (void**)&o_lampRender},
        {"_ZN3App7explodeERK4Vec3f", (void*)h_explode, (void**)&o_explode},
        {"_ZN11SkyRenderer4loadERK9SceneData", (void*)h_skyLoad, (void**)&o_skyLoad},
        {"_Z15readSceneHeaderR11SceneReaderR10SceneStatsP9SceneData", (void*)h_sceneHeader, (void**)&o_sceneHeader},
        {"_ZN15ParticleSystems9integrateEf", (void*)h_integrate, (void**)&o_integrate},
        {"_Z16drawTouchOverlayR2UiRK13TouchControlsRK10TouchFrameb", (void*)h_drawTouchOverlay, (void**)&o_drawTouchOverlay},
        {"_Z15drawTouchButtonR2UiRK15TouchButtonGeomPKcbf", (void*)h_drawTouchButton, (void**)&o_drawTouchButton},
        {"_Z14drawTouchStickR2Uiffffff", (void*)h_drawTouchStick, (void**)&o_drawTouchStick},
        {"AInputQueue_getEvent", (void*)h_getEvent, (void**)&o_getEvent},
        {"AMotionEvent_getAction", (void*)h_getAction, (void**)&o_getAction},
        {"AMotionEvent_getPointerCount", (void*)h_getPointerCount, (void**)&o_getPointerCount},
        {"AMotionEvent_getPointerId", (void*)h_getPointerId, (void**)&o_getPointerId},
        {"AMotionEvent_getX", (void*)h_getX, (void**)&o_getX},
        {"AMotionEvent_getY", (void*)h_getY, (void**)&o_getY},
        {"AMotionEvent_getAxisValue", (void*)h_getAxisValue, (void**)&o_getAxisValue},
        {"_ZN10AutoDetect13quickGpuScoreEd", (void*)h_quickGpuScore, (void**)&o_quickGpuScore},
        {"_ZN10AutoDetect6updateER8Registryd", (void*)h_adUpdate, (void**)&o_adUpdate},
        {"_ZN8Registry6setIntERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEi", (void*)h_setInt, (void**)&o_setInt},
        {"fopen", (void*)h_fopen, (void**)&o_fopen},
        {"glUseProgram", (void*)h_glUseProgram, (void**)&o_glUseProgram},
        {"glLinkProgram", (void*)h_glLinkProgram, (void**)&o_glLinkProgram},
        {"glDrawArrays", (void*)h_glDrawArrays, (void**)&o_glDrawArrays},
        {"glShaderSource", (void*)h_glShaderSource, (void**)&o_glShaderSource},
    };
    int n = installHooks(hooks, sizeof hooks / sizeof hooks[0]);
    LOG("first-person hooks installed: %d of %d", n, (int)(sizeof hooks / sizeof hooks[0]));
}

}  // namespace

// NativeActivity looks this up in the library it loaded; forward to the engine.
extern "C" __attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
    static void (*real)(ANativeActivity*, void*, size_t);
    if (!real) {
        void* core = dlopen("libTeardownCore.so", RTLD_NOW | RTLD_NOLOAD);
        real = (void (*)(ANativeActivity*, void*, size_t))dlsym(core, "ANativeActivity_onCreate");
    }
    if (activity && activity->env && activity->clazz) {  // a new activity after a restart: the link target too
        if (gActivity) activity->env->DeleteGlobalRef(gActivity);
        gActivity = activity->env->NewGlobalRef(activity->clazz);
    }
    if (activity) gAssetMgr = activity->assetManager;
    initClipboard(activity);
    if (real) real(activity, state, size);
}
