// Soft-body cars in the running game (included by fp_shim.cpp inside its namespace, after
// h_readAsset): native/softbody.h's cars, drawn as BeamNG's own meshes by native/softbody_gl.h.
//
// A car is spawned from a .sbc (tools/beam_convert.py): bundled ones are listed in the APK's
// assets/softbody/cars.txt ("file.sbc|Name" per line) and read through the engine's own asset
// reader; the player's own sit in files/softbody/*.sbc. It is not an engine body: its nodes collide
// with a voxel grid sampled once a frame from the level's shapes around it; hard hits carve what they
// hit and push loose bodies. Its look is its BeamNG mesh, bent on the GPU from the nodes and drawn
// into the engine's G-buffer (or forward with the mesh renderer). Driving uses the vehicle controls
// (GAS, BRAKE, STOP, < >) and a chase camera. Single player only: other phones do not see these cars.
#include "softbody.h"
#include "softbody_gl.h"

namespace sbg {

const int kMaxCars = 3, kMaxCat = 24;
static_assert(kMaxCars <= sbgl::kMaxCarsGl && kMaxCat <= sbgl::kMaxDefs, "softbody_gl.h sizes");
static_assert(kMaxCars == bmapg::kCars, "bmap_glue.h keeps a map surface per car slot");
struct Entry { char file[160]; char name[64]; bool asset; };
Entry gCat[kMaxCat];
int gNCat;
bool gCatDone;
sb::Def gDefs[kMaxCat];
bool gDefOk[kMaxCat];
inline float damage();  // the damage setting (below, with the Spawn panel)

struct Slot {
    bool used;
    int cat;
    sb::Car car;
    sb::Car run;  // v89: the copy a frame's step runs on, on the worker (frame, finish; sb::carCopy)
    bool driven;
    bool underRoof;  // v95: a map roof over it (a ray up, roofAt): its tyres on dry ground in the rain
    double roofAt;
    // sounds (native/sb_audio.h): the engine runs while the car is driven, BeamNG's starter first
    bool engineOn;
    double startAt, crashAt, shrapAt;
    int crashSize;
    float lastDef;
    int lastBroken;
    float launchI;  // BeamNG's clutch launch integral (sb::launchStep)
    // the driving HUD's damage diagram (driveInfo), worked out four times a second
    double dmgAt;
    float dmgZone[6];
    int dmgWheel[4];
    // the HUD's gauges with nothing in the car to read: the intake's pressure (bar over the air's: a
    // closed throttle's vacuum) and the coolant warming up while the engine runs (spawned cold, 30 C)
    float boost;
    float coolant = 30;
    double gaugeAt;
    // lamps (v89, sb::LampDef): each one's level this frame (lampsFrame), the groups gone for good, and
    // the harness's "sb lamptest" (electrics as if the car were driven: lights, signal, brake, reverse)
    float lampLevel[sb::kMaxLamps];
    float lampCast[sb::kMaxLamps];  // the light it casts: 0 none, else a brightness (a tail lamp's 1 braking)
    float propVal[sb::kMaxProps];   // v94: each prop's value this frame (propsFrame)
    uint8_t lampGone[sb::kMaxLampGroups];
    int lampBeams;  // the lights as the lamps were worked out: 0 off, 1 low, 2 high beam
    bool lampTest;
    int testLights, testSignal;
    float testBrake;
    bool testReverse;
    // v93: its last clear spots (noteClear), oldest first: where the repair and recover fall back to
    struct Spot { sb::V3 origin, fwd; };
    Spot clear[8];
    int nClear;
    double clearAt, hitAt;
};
Slot gCars[kMaxCars];
bool gSbEngineOff;  // the driving HUD's START / STOP: the driven car's engine switched off
const void* gScene;
struct Req { int cat; float x, z, fx, fz, yaw, room; };  // room: how much further the view is clear
Req gReq[2];
int gNReq;
char gMsg[96] = "";
char gLoadErr[128] = "That car could not be read";
double gMsgAt = -1;
int gNear = -1;
// controls while driving (driveFrame), and the harness's autopilot ("sb drive")
float gThrottle, gSteer, gBrake;
bool gBrakeLamp;  // v98: the BRAKE button held while not yet backing up (the user, of v97: no brake lights)
bool gStop;
double gInputAt = -1;
bool gAuto;
float gAutoT, gAutoS, gAutoB;
int gAutoCar;
// Per car, beside gCars (freeSlot's `s = Slot()` must not drop a buffer): its collision grid and the
// shapes its cells are tagged with (cars running together each need their own), its steering after
// the input filter, the car-to-car contacts it has had, and its box for the player's rays.
struct Grid {
    uint16_t* cells;
    size_t cap;
    sb::World w;
    int shape[4096];
    int nShape, seen, read, solid;  // shapes tagged; in its box, of them read, solid cells
};
Grid gGrids[kMaxCars];
float gSteerF[kMaxCars];
int gCarHits[kMaxCars];
sb::V3 gBoxLo[kMaxCars], gBoxHi[kMaxCars];
const float kFallOut = -120.0f;  // a car whose middle falls below this left the world (the player's limit too)
double gStepMs, gGridMs, gPoseMs;  // the last frame, all cars
float gFitGround;  // the last fit check: the ground it found, the level cells inside the car (-1: none checked)
int gFitInside;
sb::V3 gFitTowards;  // v93: and the summed direction from the car to what was in it (the repair's ring search)
// v93: a BeamNG map's part of the fit check (bmsb::blocked): the car's nodes P relative to sh, its
// beams (skip: left out) and centre; the blocked count (0: clear, or no map). Game thread only.
inline int mapBlocked(sb::V3 sh, const sb::V3* P, int n, const sb::BeamDef* beams, int nb, const uint8_t* skip, sb::V3 centre) {
    if (!bmapg::g.active) return 0;
    static sb::MapStore st;
    static bmap::Tri* scratch;
    if (!scratch) scratch = (bmap::Tri*)malloc(sizeof(bmap::Tri) * bmapg::kScratch);
    if (!scratch) return 0;
    return bmsb::blocked(bmapg::g.map, st, scratch, bmapg::kScratch, sh, P, n, beams, nb, skip, centre, &gFitTowards);
}

inline void say(const char* m) { snprintf(gMsg, sizeof gMsg, "%s", m); gMsgAt = nowSec(); }
// 0-100 for the HUD from how far the beams have bent in total (a 50 km/h wall crash bends about 9 m);
// at 0 the engine is dead, as for the level's cars.
inline float carHealth(const sb::Car& c) { return fmaxf(0.0f, 100.0f * (1.0f - c.deformation / 30.0f)); }

// ---- files ---------------------------------------------------------------------------------------
inline char* readAssetFile(const char* path, size_t* len) {
    *len = 0;
    if (!o_readAsset || !drv::gApi.freeMem) return nullptr;
    size_t n = strlen(path);
    LcxxString s = {((n + 16) & ~(size_t)15) | 1, n, path};  // long mode: the engine only reads it
    ByteVec v = {nullptr, nullptr, nullptr};
    bool ok = o_readAsset(&s, &v);
    char* out = nullptr;
    if (ok && v.b && v.e > v.b) {
        size_t m = (size_t)(v.e - v.b);
        out = (char*)malloc(m + 1);
        if (out) { memcpy(out, v.b, m); out[m] = 0; *len = m; }
    }
    if (v.b) drv::gApi.freeMem(v.b);
    return out;
}
inline char* readDiskFile(const char* path, size_t* len) {
    *len = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* out = n > 0 && n < (64L << 20) ? (char*)malloc((size_t)n + 1) : nullptr;
    if (out && fread(out, 1, (size_t)n, f) == (size_t)n) { out[n] = 0; *len = (size_t)n; }
    else { free(out); out = nullptr; }
    fclose(f);
    return out;
}

inline void readCatalog() {
    if (gCatDone) return;
    gCatDone = true;
    size_t n = 0;
    char* txt = readAssetFile("softbody/cars.txt", &n);
    for (char* line = txt; line && *line && gNCat < kMaxCat;) {
        char* end = strchr(line, '\n');
        if (end) *end = 0;
        char* bar = strchr(line, '|');
        size_t ln = strlen(line);
        if (ln && line[ln - 1] == '\r') line[--ln] = 0;
        if (bar && bar > line && strstr(line, ".sbc")) {
            *bar = 0;
            Entry& e = gCat[gNCat++];
            snprintf(e.file, sizeof e.file, "softbody/%s", line);
            snprintf(e.name, sizeof e.name, "%s", bar + 1);
            e.asset = true;
        }
        line = end ? end + 1 : nullptr;
    }
    free(txt);
    char files[400], dir[460];
    if (modFilesDir(files, sizeof files)) {
        snprintf(dir, sizeof dir, "%s/softbody", files);
        if (DIR* dp = opendir(dir)) {
            while (struct dirent* de = readdir(dp)) {
                size_t l = strlen(de->d_name);
                if (gNCat >= kMaxCat || l < 5 || strcmp(de->d_name + l - 4, ".sbc")) continue;
                Entry& e = gCat[gNCat];
                snprintf(e.file, sizeof e.file, "%s/%s", dir, de->d_name);
                e.asset = false;
                FILE* f = fopen(e.file, "rb");
                unsigned char head[136] = {};
                bool ok = f && fread(head, 1, sizeof head, f) == sizeof head && !memcmp(head, "SBC1", 4);
                if (f) fclose(f);
                if (!ok) continue;
                memcpy(e.name, head + 72, 63);
                e.name[63] = 0;
                ++gNCat;
            }
            closedir(dp);
        }
    }
    LOG("soft-body cars: %d in the catalog", gNCat);
}

inline bool loadDef(int ci) {
    if (ci < 0 || ci >= gNCat) return false;
    if (gDefOk[ci]) return true;
    size_t n = 0;
    char* data = gCat[ci].asset ? readAssetFile(gCat[ci].file, &n) : readDiskFile(gCat[ci].file, &n);
    char err[128] = "";
    gDefOk[ci] = data && sb::defLoad(gDefs[ci], (const uint8_t*)data, n, err, sizeof err);
    if (!gDefOk[ci]) {
        LOG("soft-body car %s: %s", gCat[ci].file, data ? err : "cannot read it");
        // a car converted before version 2 (voxels): the player is told to convert it again
        snprintf(gLoadErr, sizeof gLoadErr, "%s", data ? err : "That car could not be read");
    }
    free(data);
    return gDefOk[ci];
}

// ---- spawning ----------------------------------------------------------------------------------------
inline void* physics() { return drv::gPhys ? drv::gPhys : gPhysLast; }

// ---- sounds (native/sb_audio.h): BeamNG's own, from the car's SND1 section --------------------------------
// Engine slot i is car slot i. Its bands go to the mixer and every sample of the car is queued for
// decoding (a sample two cars share is decoded once).
inline int soundSet(const sb::Def& d, const char* name) {
    for (int k = 0; k < d.nSet; ++k)
        if (!strcmp(d.sets[k].name, name)) return k;
    return -1;
}
inline int pcmOf(const sb::Def& d, int sample) {
    if (sample < 0 || sample >= d.nSnd) return -1;
    return sba::sample(d.snd[sample].name, d.snd[sample].data, d.snd[sample].bytes);
}
inline void registerSounds(int slot, const sb::Def& d) {
    sba::Engine& e = sba::gEng[slot];
    e.on = 0;
    e.rpm = d.idleRpm, e.load = 0;  // the smoothing starts from idle, not the last car's state
    __atomic_store_n(&e.nBands, 0, __ATOMIC_RELEASE);
    if (!d.nSnd) return;
    for (int k = 0; k < d.nSet; ++k)  // the one-shots first: a crash can come before the engine runs
        for (int j = 0; j < d.sets[k].n; ++j) pcmOf(d, d.sets[k].samples[j]);
    int n = 0;
    for (int b = 0; b < d.nBand && n < sba::kMaxBands; ++b) {
        const sb::SndBand& bd = d.bands[b];
        e.bands[n++] = sba::Band{pcmOf(d, bd.sample), bd.layer, bd.load, bd.ref, bd.in0, bd.in1, bd.out0, bd.out1, powf(10.0f, bd.trimDb / 20)};
    }
    e.layerGain[0] = powf(10.0f, d.engGainDb / 20);
    e.layerGain[1] = powf(10.0f, d.exhGainDb / 20);
    for (int b = 0; b < n; ++b) e.pos[b] = 0, e.cur[b] = 0;
    __atomic_store_n(&e.nBands, n, __ATOMIC_RELEASE);
}

uint32_t gSndSeed = 0x9e3779b9u;
inline float rnd() { gSndSeed = gSndSeed * 1664525u + 1013904223u; return (float)(gSndSeed >> 8) / 16777216.0f; }
// The listener: the camera, and which way is its right.
inline bool listener(Vec3* at, Vec3* right) {
    if (!gCam || !e_basis) return false;
    *at = camPos(gCam);
    Vec3 f = camFwd(gCam);
    float l = sqrtf(f.x * f.x + f.z * f.z);
    *right = l > 1e-4f ? Vec3{-f.z / l, 0, f.x / l} : Vec3{1, 0, 0};
    return true;
}
inline void placeAt(sb::V3 p, float vol, float ref, float* gl, float* gr) {
    Vec3 at, right;
    if (!listener(&at, &right)) { *gl = *gr = vol * 0.7f; return; }
    sb::V3 dv = p - sb::v3(at.x, at.y, at.z);
    float dist = sb::len(dv);
    float side = dist > 1e-3f ? (dv.x * right.x + dv.z * right.z) / dist : 0.0f;
    sba::place(vol, dist, side, ref, gl, gr);
}
// One of a set's samples, a little higher or lower each time.
inline void playSet(const sb::Def& d, int set, sb::V3 at, float vol, float ref) {
    if (set < 0 || set >= d.nSet || !d.sets[set].n) return;
    const sb::SndSet& s = d.sets[set];
    int pcm = pcmOf(d, s.samples[(int)(rnd() * s.n) % s.n]);
    float gl, gr;
    placeAt(at, vol * s.gain, ref, &gl, &gr);
    sba::play(pcm, gl, gr, 0.94f + 0.12f * rnd());
}

// Shards of a window that fell out (shatter 2) or a lamp lens (1): small, light, bouncing on the level.
inline void shards(const sb::Car& c, sb::V3 at, sb::V3 out, int shatter, float dt) {
    if (!gParticles || !e_particleSpawn) return;
    sh::Particle t;
    memset(&t, 0, sizeof t);
    t.type = 1;
    t.tile = 4;
    t.alpha[0] = 1, t.alpha[1] = 0.6;
    for (int k = 0; k < 6; ++k) t.color[k] = k % 3 == 0 ? 0.78 : 0.86;
    t.gravity[0] = t.gravity[1] = -10;
    t.drag[0] = t.drag[1] = 0.02;
    t.collide[0] = t.collide[1] = 1;
    t.emissive[0] = t.emissive[1] = 0.02;  // the embers' system: they bounce and streak, as glass does
    int n = shatter == 2 ? 36 : 12;
    for (int k = 0; k < n; ++k) {
        float r = (shatter == 2 ? 0.012f : 0.008f) + 0.012f * rnd();
        t.radius[0] = t.radius[1] = r;
        modfx::Spawn s = modfx::map(t, fmaxf(dt, 1.0f / 120), (uint32_t)k);
        sb::V3 p = at + sb::v3(rnd() - 0.5f, rnd() - 0.5f, rnd() - 0.5f) * 0.5f;
        sb::V3 v = c.vel + out * (1.0f + 2.5f * rnd()) + sb::v3(rnd() - 0.5f, 0.6f + rnd(), rnd() - 0.5f) * 1.5f;
        Vec3 pp = {p.x, p.y, p.z}, vv = {v.x, v.y, v.z};
        e_particleSpawn(gParticles, s.system, &s.prm, &pp, &vv, 2.5f + 1.5f * rnd(), s.tile);
    }
}

// Crash sizes by how fast the car bends (m of plastic change a second over its beams): the metal impacts
// BeamNG has, a low thump with the big ones, shrapnel when parts break off.
const float kCrashAt[5] = {0.15f, 0.6f, 2.0f, 6.0f, 16.0f};
const char* const kCrashSet[5] = {"impact_vsmall", "impact_small", "impact_medium", "impact_large", "impact_vlarge"};
inline void sounds(int i, Slot& s, float fdt, double now) {
    sb::Car& c = s.car;
    const sb::Def& d = *c.d;
    sba::Engine& e = sba::gEng[i];
    // the engine: on while driven (or the harness's autopilot), the starter first, catching at 0.6 s
    bool want = (s.driven && !gSbEngineOff) || (gAuto && i == gAutoCar);
    if (want && !s.engineOn) {
        s.engineOn = true;
        s.startAt = now;
        playSet(d, soundSet(d, "starter"), c.origin + c.fwd * 1.2f, 1.0f, 4.0f);
    }
    if (!want) s.engineOn = false;
    float on = s.engineOn && now - s.startAt > 0.6 ? 1.0f : 0.0f;
    e.on += (on - e.on) * fminf(1.0f, fdt * 5.0f);
    float idle = d.idleRpm > 0 ? d.idleRpm : 800;
    // heard as BeamNG's engine sound is: its rpm and load smoothed (combustionEngine.lua), the rpm the
    // road speed's rather than a spinning wheel's, pulling away as its clutch holds it (sb::heardRpm)
    s.launchI = sb::launchStep(c, s.launchI, fdt);
    e.rpm = fminf(fmaxf(sba::smooth(e.rpm, sb::heardRpm(d, c, s.launchI), 15, 25, fdt), idle * 0.8f), d.revLimit * 1.05f);
    // load: the throttle; at idle the engine holds itself up (BeamNG's idle is its on-load bands)
    float load = c.throttle > 0.02f ? c.throttle : c.rpm < idle * 1.3f ? 0.35f : 0.0f;
    e.load = sba::smooth(e.load, load, 20, 20, fdt);
    placeAt(c.origin + c.fwd * 1.2f, 1.0f, 5.0f, &e.gl, &e.gr);
    // crashes
    float bend = fdt > 0 ? (c.deformation - s.lastDef) / fdt : 0.0f;
    s.lastDef = c.deformation;
    int broke = c.beamsBroken - s.lastBroken;
    s.lastBroken = c.beamsBroken;
    int size = -1;
    for (int k = 0; k < 5; ++k)
        if (bend >= kCrashAt[k]) size = k;
    if (now - s.crashAt > 0.18) s.crashSize = -1;
    if (size > s.crashSize) {
        playSet(d, soundSet(d, kCrashSet[size]), c.origin, 0.45f + 0.14f * size, 8.0f);
        if (size >= 3) playSet(d, soundSet(d, "impact_lfe"), c.origin, 0.8f, 8.0f);
        s.crashAt = now;
        s.crashSize = size;
    }
    if (broke >= 6 && now - s.shrapAt > 0.3) {
        playSet(d, soundSet(d, "shrapnel"), c.origin, 0.7f, 8.0f);
        s.shrapAt = now;
    }
    // windows and lenses that went this frame
    for (int k = 0; k < c.nDgEvents; ++k) {
        const sb::Car::DgEvent& ev = c.dgEvents[k];
        const sb::DgGroup& g = d.dg[ev.group];
        if (g.sound != 0xFF) playSet(d, g.sound, ev.at, g.volume, 6.0f);
        if (g.shatter) shards(c, ev.at, ev.normal, g.shatter, fdt);
        LOG("soft-body car %d: %s went (%s)", i, g.name, g.shatter == 2 ? "shattered" : g.shatter == 1 ? "lens broken" : "cracked");
    }
    c.nDgEvents = 0;
}

inline void finish();   // the step on the worker taken back (below, with frame)
inline void discard();  // or dropped, its scene gone

inline void freeSlot(Slot& s, bool) {
    finish();
    if (s.driven && gSbDrive >= 0) gSbDrive = -1;
    if (&s >= gCars && &s < gCars + kMaxCars) {
        int i = (int)(&s - gCars);
        sbgl::release(i);
        gSteerF[i] = 0;
        gCarHits[i] = 0;
        sba::gEng[i].on = 0;  // its engine falls silent (eased out on the audio thread)
    }
    sb::carFree(s.car);
    sb::carFree(s.run);
    s = Slot();
}

inline int spawn(void* app, int ci, sb::V3 at, float yaw) {
    void* sc = gPhysScene;
    void* phys = physics();
    if (!sc || !phys || !app || !car::shape(sc, 0)) { say("Not in a level"); return -1; }
    if (!loadDef(ci)) { say(gLoadErr); return -1; }
    if (gScene != sc) {
        discard();
        for (Slot& s : gCars) if (s.used) freeSlot(s, false);
        gScene = sc;
    }
    finish();
    int slot = -1;
    for (int i = 0; i < kMaxCars; ++i) if (!gCars[i].used) { slot = i; break; }
    if (slot < 0) { say("Too many soft-body cars (3)"); return -1; }
    Slot& s = gCars[slot];
    s = Slot();
    const sb::Def& d = gDefs[ci];
    if (!sb::carInit(s.car, d, at, yaw)) { say("Out of memory"); return -1; }
    // the step's copy (its state comes from car at each step); a car with voxel pieces steps inline
    if (!d.nPieces && !sb::carInit(s.run, d, at, yaw)) { sb::carFree(s.car); say("Out of memory"); return -1; }
    s.car.deformScale = damage();
    sb::visuals(s.car);
    s.used = true;
    s.cat = ci;
    gSteerF[slot] = 0;
    gCarHits[slot] = 0;
    sb::bounds(s.car, &gBoxLo[slot], &gBoxHi[slot]);
    registerSounds(slot, d);
    s.lastDef = s.car.deformation;
    s.crashSize = -1;
    LOG("soft-body car %s spawned: %d triangles, %d nodes, %d beams, %d deform groups, %d sounds", d.name, d.nIdx / 3, d.nNodes,
        d.nBeams, d.nDg, d.nSnd);
    return slot;
}

// ---- the world around a car ---------------------------------------------------------------------------
// The level's shapes (not the cars', hidden or non-colliding ones) sampled into grid, zeroed by the
// caller: a cell is solid when its centre is in a solid voxel, tagged with the shape (g.shape).
inline void sampleLevel(void* sc, const float* org, const int* dims, float cell, uint16_t* grid, Grid& g) {
    g.nShape = g.seen = g.read = g.solid = 0;
    float glo[3] = {org[0], org[1], org[2]}, ghi[3] = {org[0] + dims[0] * cell, org[1] + dims[1] * cell, org[2] + dims[2] * cell};
    car::Span shapes = car::span(sc, car::kSdShapes);
    size_t ns = shapes.n(car::kShapeSz);
    const car::Api& a = drv::gApi;
    for (size_t si = 0; si < ns; ++si) {
        if (si < (1u << 16) && (modrt::gNoColShape[si] || modrt::gHidden[si])) continue;
        char* sh = shapes.b + si * car::kShapeSz;
        const float* box = (const float*)(sh + car::kShAabb);
        if (box[3] < glo[0] || box[0] > ghi[0] || box[4] < glo[1] || box[1] > ghi[1] || box[5] < glo[2] || box[2] > ghi[2]) continue;
        ++g.seen;
        const int* sd = (const int*)(sh + car::kShDims);
        float scale;
        memcpy(&scale, sh + modrt::kShScale, 4);
        if (sd[0] < 1 || sd[1] < 1 || sd[2] < 1 || !(scale > 0.001f)) continue;
        alignas(16) unsigned char scope[64] = {};
        if (a.voxScope) a.voxScope(scope, sh);
        car::Span vox = car::span(sh, car::kShVox);
        size_t nv = (size_t)sd[0] * sd[1] * sd[2];
        if (vox.n(1) == nv) {
            ++g.read;
            uint16_t tag = g.nShape < 4096 ? (uint16_t)(++g.nShape) : 0xFFFF;
            if (tag != 0xFFFF) g.shape[tag - 1] = (int)si;
            sb::V3 sp;
            sb::Q sq;
            memcpy(&sp, sh, 12);
            memcpy(&sq, sh + 0xc, 16);
            sb::Q qi = sb::qconj(sq);
            float inv = 1.0f / scale;
            int x0 = (int)floorf((fmaxf(box[0], glo[0]) - org[0]) / cell), x1 = (int)ceilf((fminf(box[3], ghi[0]) - org[0]) / cell);
            int y0 = (int)floorf((fmaxf(box[1], glo[1]) - org[1]) / cell), y1 = (int)ceilf((fminf(box[4], ghi[1]) - org[1]) / cell);
            int z0 = (int)floorf((fmaxf(box[2], glo[2]) - org[2]) / cell), z1 = (int)ceilf((fminf(box[5], ghi[2]) - org[2]) / cell);
            x0 = x0 < 0 ? 0 : x0; y0 = y0 < 0 ? 0 : y0; z0 = z0 < 0 ? 0 : z0;
            x1 = x1 > dims[0] ? dims[0] : x1; y1 = y1 > dims[1] ? dims[1] : y1; z1 = z1 > dims[2] ? dims[2] : z1;
            const uint8_t* vb = (const uint8_t*)vox.b;
            for (int z = z0; z < z1; ++z)
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        size_t gi = (size_t)x + (size_t)dims[0] * ((size_t)y + (size_t)dims[1] * z);
                        if (grid[gi]) continue;
                        sb::V3 p = sb::v3(org[0] + (x + 0.5f) * cell, org[1] + (y + 0.5f) * cell, org[2] + (z + 0.5f) * cell);
                        sb::V3 l = sb::qrot(qi, p - sp) * inv;
                        int lx = (int)floorf(l.x), ly = (int)floorf(l.y), lz = (int)floorf(l.z);
                        if ((unsigned)lx >= (unsigned)sd[0] || (unsigned)ly >= (unsigned)sd[1] || (unsigned)lz >= (unsigned)sd[2]) continue;
                        if (vb[(size_t)lx + (size_t)sd[0] * ((size_t)ly + (size_t)sd[1] * lz)]) { grid[gi] = tag; ++g.solid; }
                    }
        }
        if (a.voxScopeEnd) a.voxScopeEnd(scope);
    }
}

inline void buildGrid(Grid& g, const sb::Car& c, float dt) {
    void* sc = gPhysScene;
    g.w.cells = nullptr;
    g.nShape = g.seen = g.read = g.solid = 0;
    if (!sc) return;
    sb::V3 lo, hi;
    sb::bodyBounds(c, &lo, &hi);  // v94: not a piece left behind (the grid is at most 16 m across: it missed the car)
    float m = 0.7f + fabsf(c.speed) * fminf(dt, 0.1f) * 1.5f;
    const float cell = 0.1f;
    float org[3] = {floorf((lo.x - m) / cell) * cell, floorf((lo.y - m) / cell) * cell, floorf((lo.z - m) / cell) * cell};
    int dims[3] = {(int)ceilf((hi.x + m - org[0]) / cell), (int)ceilf((hi.y + m - org[1]) / cell), (int)ceilf((hi.z + m - org[2]) / cell)};
    for (int k = 0; k < 3; ++k) dims[k] = dims[k] < 1 ? 1 : (dims[k] > 160 ? 160 : dims[k]);
    size_t cells = (size_t)dims[0] * dims[1] * dims[2];
    if (cells > g.cap) {
        free(g.cells);
        g.cells = (uint16_t*)malloc(cells * sizeof(uint16_t));
        g.cap = g.cells ? cells : 0;
        if (!g.cells) return;
    }
    memset(g.cells, 0, cells * sizeof(uint16_t));
    sampleLevel(sc, org, dims, cell, g.cells, g);
    memcpy(g.w.org, org, sizeof org);
    memcpy(g.w.dims, dims, sizeof dims);
    g.w.cell = cell;
    g.w.cells = g.cells;
    g.w.friction = 1.0f;
    g.w.gravity = 9.81f;
}

// The harness: the level sampled over a box as buildGrid samples it, to a file the desktop test
// replays ("SBGRID1", org[3], cell, dims[3], then the cells as uint16).
inline bool dumpGrid(const float* lo, const float* hi, const char* path) {
    void* sc = gPhysScene;
    if (!sc) return false;
    const float cell = 0.1f;
    float org[3];
    int dims[3];
    for (int k = 0; k < 3; ++k) {
        org[k] = floorf(lo[k] / cell) * cell;
        dims[k] = (int)ceilf((hi[k] - org[k]) / cell);
        if (dims[k] < 1 || dims[k] > 1000) return false;
    }
    size_t cells = (size_t)dims[0] * dims[1] * dims[2];
    uint16_t* g = (uint16_t*)calloc(cells, sizeof(uint16_t));
    FILE* f = g ? fopen(path, "wb") : nullptr;
    bool ok = f != nullptr;
    if (ok) {
        static Grid tags;  // the dump's own tags: the cars' grids are left alone
        sampleLevel(sc, org, dims, cell, g, tags);
        ok = fwrite("SBGRID1", 1, 8, f) == 8 && fwrite(org, 4, 3, f) == 3 && fwrite(&cell, 4, 1, f) == 1 && fwrite(dims, 4, 3, f) == 3 &&
             fwrite(g, sizeof(uint16_t), cells, f) == cells;
    }
    if (f) fclose(f);
    free(g);
    return ok;
}

// A car's hits since the last frame: a loose body it hit is pushed, and a hard hit breaks what it hit
// (at most 3 holes a car a frame). Both as fast as sb::carveRadius / sb::pushSpeed allow: no faster
// than the car itself came at the face, so a crushed node ringing on a parked wreck digs nothing.
inline void impacts(Slot& s, const Grid& g, void* sc, void* phys) {
    sb::Impact im[sb::kMaxImpacts];
    int n = sb::takeImpacts(s.car, im, sb::kMaxImpacts), carves = 0;
    for (int i = 0; i < n; ++i) {
        const sb::Impact& ip = im[i];
        int si = ip.who >= 1 && ip.who <= g.nShape ? g.shape[ip.who - 1] : -1;
        char* sh = si >= 0 ? car::shape(sc, si) : nullptr;
        int body = sh ? *(const int*)(sh + car::kShBody) : -1;
        char* b = body >= 0 ? car::body(sc, body) : nullptr;
        float push = sb::pushSpeed(ip);
        if (b && b[modrt::kBodyDyn] && drv::gApi.impulse && push > 0) {
            car::V3 at = car::v3(ip.at.x, ip.at.y, ip.at.z);
            car::V3 j = car::v3(-ip.normal.x * ip.mass * push, -ip.normal.y * ip.mass * push, -ip.normal.z * ip.mass * push);
            drv::gApi.impulse(phys, sc, body, &at, &j, 20.0f);
            if (drv::gApi.wake) drv::gApi.wake(phys, body);
        }
        // queued: carved once a frame outside the step; a BeamNG map is never damaged
        float r = ip.who == sb::kWhoMap ? 0.0f : sb::carveRadius(ip);
        if (r > 0 && carves < 3 && drv::gNHits < 8) {
            car::V3 at = car::v3(ip.at.x - ip.normal.x * 0.12f, ip.at.y - ip.normal.y * 0.12f, ip.at.z - ip.normal.z * 0.12f);
            bool close = false;
            for (int k = 0; k < drv::gNHits && !close; ++k) close = car::length(car::sub(drv::gHits[k].at, at)) < r;
            if (!close) { drv::gHits[drv::gNHits++] = {at, r}; ++carves; }
        }
    }
}

// The touch buttons' steering (< >) eased the way BeamNG's keyboard filter (input.lua) eases its keys,
// faster: full lock in 0.25 s, back to the middle in 0.12 s. The hydros follow at their own rate.
const float kSteerOut = 4.0f, kSteerBack = 8.0f;  // input units a second
inline float steerFilter(int i, float want, float dt) {
    float& s = gSteerF[i];
    bool out = want * s >= 0 && fabsf(want) > fabsf(s);
    float mx = (out ? kSteerOut : kSteerBack) * dt;
    s += sb::clampf(want - s, -mx, mx);
    if (fabsf(s) < 1e-4f) s = 0;
    return s;
}

inline bool boxesMeet(sb::V3 alo, sb::V3 ahi, sb::V3 blo, sb::V3 bhi) {
    return alo.x <= bhi.x && blo.x <= ahi.x && alo.y <= bhi.y && blo.y <= ahi.y && alo.z <= bhi.z && blo.z <= ahi.z;
}

// ---- the cars' step on a worker thread (v89) ---------------------------------------------------------
// On the phone this step took 11.9 ms of a 23 ms frame on the game's thread (v86's overlay). frame()
// hands it to a worker, which runs it on each car's copy (Slot::run, sb::carCopy) while the game updates
// and draws; the next frame() takes it back (finish: the copies back into Slot::car) and takes its results
// (post: removals, impacts, sounds, the player's boxes). Everything else reads and writes Slot::car on
// the game's thread as before: whatever changes a car outside frame() calls finish() first, so the step
// coming back cannot undo the change. The cars shown are one step behind the controls. Inline (the
// harness's "sb thread 0", a car with voxel pieces, no thread) the step runs on the cars as before v89.
namespace job {
struct Group { int n; int idx[kMaxCars]; };
Group gGroups[kMaxCars];
int gNGroups = 0;
float gDt = 0, gFdt = 0;
bool gOn = true;       // the worker (else inline)
bool gOut = false;     // a step handed to the worker and not taken back (game thread)
bool gPostDue = false; // a step taken back whose results the next frame() takes
double gMs = 0;        // the last step's time on the worker
pthread_t gThread;
pthread_mutex_t gM = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t gCv = PTHREAD_COND_INITIALIZER;
bool gStarted = false, gFailed = false;
bool gGo = false, gBusy = false;  // under gM

// The groups' cars stepped: their copies (the worker) or the cars themselves (inline).
inline void stepAll(bool copies) {
    for (int g = 0; g < gNGroups; ++g) {
        sb::Car* cars[kMaxCars];
        const sb::World* worlds[kMaxCars];
        const int n = gGroups[g].n;
        for (int k = 0; k < n; ++k) {
            Slot& s = gCars[gGroups[g].idx[k]];
            cars[k] = copies ? &s.run : &s.car;
            worlds[k] = &gGrids[gGroups[g].idx[k]].w;
        }
        if (n == 1) sb::step(*cars[0], *worlds[0], gDt);
        else sb::stepTogether(cars, worlds, n, gDt);
    }
}
inline void* worker(void*) {
    pthread_mutex_lock(&gM);
    for (;;) {
        while (!gGo) pthread_cond_wait(&gCv, &gM);
        gGo = false;
        gBusy = true;
        pthread_mutex_unlock(&gM);
        const double t0 = nowSec();
        stepAll(true);
        gMs = (nowSec() - t0) * 1000.0;
        pthread_mutex_lock(&gM);
        gBusy = false;
        pthread_cond_broadcast(&gCv);
    }
    return nullptr;
}
// Until the worker is idle. Any thread: a BeamNG map unloading waits for the step that reads its terrain.
inline void wait() {
    if (!gStarted) return;
    pthread_mutex_lock(&gM);
    while (gGo || gBusy) pthread_cond_wait(&gCv, &gM);
    pthread_mutex_unlock(&gM);
}
inline bool start() {
    if (gStarted) return true;
    if (gFailed) return false;
    if (pthread_create(&gThread, nullptr, worker, nullptr) != 0) {
        gFailed = true;
        LOG("soft-body cars: no worker thread, the step runs on the game's thread");
        return false;
    }
    pthread_detach(gThread);
    gStarted = true;
    return true;
}
}  // namespace job

inline void post(void* phys, void* sc, float fdt, double now);  // below
inline void noteClear(Slot& s, bool hit, double now);           // below (v93)

inline void finish() {
    if (!job::gOut) return;
    const double t0 = nowSec();
    job::wait();
    const double waited = (nowSec() - t0) * 1000.0;
    job::gOut = false;
    for (int g = 0; g < job::gNGroups; ++g)
        for (int k = 0; k < job::gGroups[g].n; ++k) {
            Slot& s = gCars[job::gGroups[g].idx[k]];
            if (s.used) sb::carCopy(s.car, s.run);
        }
    job::gPostDue = true;
    gStepMs = job::gMs;
    ::gPerf.cur[Perf::CARSTEP] += (float)job::gMs;
    ::gPerf.cur[Perf::CARWAIT] += (float)waited;
}
inline void discard() {
    job::wait();
    job::gOut = false;
    job::gPostDue = false;
    job::gNGroups = 0;
}
inline void waitStep() { job::wait(); }
// A new engine in the same process (the game opened again, native/glgen.h): the cars were the old one's
// level's - freed here (sbgl::forget then drops their GL names without deleting them).
inline void newEngine() {
    discard();
    for (Slot& s : gCars)
        if (s.used) freeSlot(s, false);
    gScene = nullptr;
}

// ---- lamps (v89, sb::LampDef) -------------------------------------------------------------------------
// Once a frame on the game's thread, from the cars as their last step left them: the driven car's
// electrics from the driving HUD (lights, the indicators blinking, the brake, reverse gear), every other
// car's off (unless the harness's "sb lamptest" sets them, indicators steady), the groups gone for good,
// each lamp's level and the light it casts: headlights and reverse lamps while lit, tail lamps dim with
// the lights and bright braking, indicators only while their own signal is lit (not as marker lamps).
const float kTailBlink = 0.6f;  // lampCast of a tail lamp blinking as its side's indicator (not braking)
bool gFlareInside;  // the harness's "flare inside": v91's flare points (the lamps' centroids), to compare
// v94: each car's props (PRP1) from the car as its last step left it: the driven (or harness-driven) car's engine
// and indicator; a parked car's engine off, its dials at rest.
inline void propsFrame() {
    for (int i = 0; i < kMaxCars; ++i) {
        Slot& s = gCars[i];
        if (!s.used || !s.car.d || !s.car.d->nProps) continue;
        const sb::Car& c = s.car;
        const sb::Def& d = *c.d;
        const bool driven = i == gSbDrive;
        const bool engine = ((driven && !gSbEngineOff) || (gAuto && i == gAutoCar)) && carHealth(c) > 0;
        for (int k = 0; k < d.nProps; ++k)
            s.propVal[k] = sb::propValue(d.props[k], sb::propElectric(d, c, d.props[k].func, engine, driven ? gSignal : 0));
    }
}
inline void lampsFrame() {
    const bool blink = blinkOn();
    for (int i = 0; i < kMaxCars; ++i) {
        Slot& s = gCars[i];
        if (!s.used || !s.car.d || !s.car.d->nLamp) continue;
        const sb::Car& c = s.car;
        const sb::Def& d = *c.d;
        float el[sb::E_COUNT] = {};
        s.lampBeams = 0;
        if (s.lampTest) {
            sb::electrics(c, s.testLights, s.testSignal, s.testSignal != 0, el);
            el[sb::E_BRAKE] = s.testBrake;
            el[sb::E_REVERSE] = el[sb::E_AUTO_R] = s.testReverse ? 1.0f : 0.0f;
            s.lampBeams = s.testLights;
        } else if (i == gSbDrive) {
            sb::electrics(c, gLights, gSignal, blink, el);
            if (gBrakeLamp) el[sb::E_BRAKE] = 1.0f;
            s.lampBeams = gLights;
        }
        sb::lampGroups(c, s.lampGone);
        // v94: the gauges' backlight with the engine running (sb::backlight), not only with the headlights
        const bool engineRuns = !s.lampTest && i == gSbDrive && !gSbEngineOff && carHealth(c) > 0;
        for (int l = 0; l < d.nLamp; ++l) {
            const sb::LampDef& L = d.lamps[l];
            const bool gone = L.group != 0xFFFF && s.lampGone[L.group];
            float lv = gone ? 0.0f : sb::lampLevel(L, el);
            if (lv <= 0 && !gone && engineRuns && sb::backlight(L)) lv = L.on;
            s.lampLevel[l] = lv;
            float cast = 0;
            if (lv > 0) {
                bool braking = false, signalling = false;
                for (int k = 0; k < L.nE; ++k) {
                    braking = braking || (L.e[k] == sb::E_BRAKE && el[sb::E_BRAKE] > 0.1f);
                    signalling = signalling || ((L.e[k] == sb::E_SIGNAL_L || L.e[k] == sb::E_SIGNAL_R || L.e[k] == sb::E_HAZARD) && el[L.e[k]] > 0);
                }
                if (L.kind == sb::LAMP_HEAD || L.kind == sb::LAMP_REVERSE) cast = 1;
                // v92: a tail lamp that is also its side's indicator (BeamNG's D-Series: the red stop / turn lamp
                // of American trucks, signal_L x 0.49 + brake x 0.49) casts as an indicator while it blinks (v93:
                // only on cars sb::lampRoles left as BeamNG has them; the D-Series' blink amber now)
                else if (L.kind == sb::LAMP_TAIL) cast = braking ? 1.0f : signalling ? kTailBlink : 0.3f;
                else if (L.kind == sb::LAMP_SIGNAL) cast = signalling ? 1.0f : 0.0f;
            }
            s.lampCast[l] = cast;
        }
    }
}
inline bool hasLamps(int i) { return i >= 0 && i < kMaxCars && gCars[i].used && gCars[i].car.d && gCars[i].car.d->nLamp > 0; }

// The light car i's lit lamps cast this frame (native/carlight_gl.h adds it to the engine's light buffer
// after its own lamps): each headlight a cone from its lens (low beam a little down and wide, high beam
// level, narrow and long); reverse lamps, braking tail lamps and lit indicators a wide cone out of their
// lens and down. A lamp of a kind within 0.3 m of one already cast shares its light. At most maxn,
// headlights first.
struct LampLight { Vec3 at, colour; float reach; Vec3 dir; float cosOuter, cosInner; uint8_t kind; };  // cosOuter < -1: all round
inline int lampLights(int i, LampLight* out, int maxn) {
    if (!hasLamps(i)) return 0;
    const Slot& s = gCars[i];
    const sb::Car& c = s.car;
    const sb::Def& d = *c.d;
    static const uint8_t order[4] = {sb::LAMP_HEAD, sb::LAMP_REVERSE, sb::LAMP_TAIL, sb::LAMP_SIGNAL};
    int n = 0;
    sb::V3 placed[32];
    uint8_t placedKind[32];
    int nPlaced = 0;
    for (int pass = 0; pass < 4; ++pass)
        for (int l = 0; l < d.nLamp && n < maxn; ++l) {
            const sb::LampDef& L = d.lamps[l];
            const float cast = s.lampCast[l];
            if (L.kind != order[pass] || cast <= 0) continue;
            if (L.kind == sb::LAMP_TAIL && cast < kTailBlink) continue;  // lights on, not braking: the lens glows, no light
            sb::V3 dir, p = sb::lampAt(c, L, &dir);
            bool dup = false;
            for (int k = 0; k < nPlaced && !dup; ++k) dup = placedKind[k] == L.kind && sb::len(placed[k] - p) < 0.3f;
            if (dup || nPlaced >= 32) continue;
            placed[nPlaced] = p;
            placedKind[nPlaced++] = L.kind;
            LampLight o;
            o.kind = L.kind;
            float k = 1.5f, ahead = 0.3f;
            o.reach = 4.0f;
            o.cosOuter = o.cosInner = -2.0f;
            sb::V3 aim = dir;
            if (L.kind == sb::LAMP_HEAD) {
                const bool high = s.lampBeams == 2;
                aim = sb::unit(dir - c.up * (high ? 0.0f : 0.06f));
                k = high ? 90.0f : 45.0f;
                o.reach = high ? 60.0f : 32.0f;
                o.cosOuter = high ? 0.914f : 0.848f;  // 24 / 32 degrees
                o.cosInner = high ? 0.985f : 0.951f;  // 10 / 18 degrees
                ahead = 0.15f;
            } else {
                // v90, as BeamNG's reverse, brake and indicator lights (their SPOTLIGHT props): tipped down
                // (baseRotation x -40) in a 120-degree cone fading from its axis (lightInnerAngle 0), so they
                // light the ground behind or beside the car and none under it; dimmer than the low beam
                // (lightBrightness 0.3 reverse, 0.5 brake, 0.2 indicators against its 0.8). v89 cast these all
                // round (through the car onto the ground under it) and the reverse lamps as bright as
                // headlights.
                aim = sb::unit(dir - c.up * 0.7f);  // 35 degrees down
                o.cosOuter = 0.5f;
                o.cosInner = 1.0f;
                ahead = 0.15f;
                if (L.kind == sb::LAMP_REVERSE) {
                    k = 2.5f;
                    o.reach = 9.0f;
                } else if (L.kind == sb::LAMP_TAIL && cast >= 1) {
                    k = 2.5f;
                    o.reach = 6.0f;
                } else {  // indicators, and tail lamps blinking as one (v92)
                    k = 1.6f;
                    o.reach = 4.0f;
                }
            }
            const sb::V3 at = p + dir * ahead;
            o.at = Vec3{at.x, at.y, at.z};
            o.colour = Vec3{L.colour[0] * k, L.colour[1] * k, L.colour[2] * k};
            o.dir = Vec3{aim.x, aim.y, aim.z};
            out[n++] = o;
        }
    return n;
}
// The flares car i's lit lamps show the camera (v91, native/flare_gl.h): each lamp on its front glass as the
// eye sees it (v92, sb::lensAt; null eye: the lamp's own point, where its light is still cast from) and the
// way its lens faces, its light's colour, and how wide (m) and strongly it glares by kind: headlights most (high
// beam more), braking tail lamps, reverse lamps and lit indicators less, tail lamps lit with the lights a
// little; indicators lit only as markers none. Lamps of a kind within 0.15 m share one (the pickup's
// headlights are two lamp layers 1.6 cm apart, its tail lamps two sections). At most maxn, headlights first.
struct LampFlare { Vec3 at, dir, colour; float radius, strength, seen; uint8_t kind; };  // seen: lensAt's area
inline int lampFlares(int i, LampFlare* out, int maxn, const Vec3* eye) {
    if (!hasLamps(i)) return 0;
    const Slot& s = gCars[i];
    const sb::Car& c = s.car;
    const sb::Def& d = *c.d;
    static const uint8_t order[4] = {sb::LAMP_HEAD, sb::LAMP_TAIL, sb::LAMP_REVERSE, sb::LAMP_SIGNAL};
    int n = 0;
    for (int pass = 0; pass < 4; ++pass)
        for (int l = 0; l < d.nLamp && n < maxn; ++l) {
            const sb::LampDef& L = d.lamps[l];
            const float cast = s.lampCast[l];
            if (L.kind != order[pass] || s.lampLevel[l] <= 0) continue;
            if (L.kind == sb::LAMP_SIGNAL && cast <= 0) continue;
            sb::V3 dir, p = sb::lampAt(c, L, &dir);
            float seen = 0;
            if (eye && !gFlareInside) p = sb::lensAt(c, l, sb::v3(eye->x, eye->y, eye->z), &seen);  // v92: on its front glass
            int dup = -1;
            for (int k = 0; k < n && dup < 0; ++k)
                if (out[k].kind == L.kind && sb::len(sb::v3(out[k].at.x, out[k].at.y, out[k].at.z) - p) < 0.15f) dup = k;
            if (dup >= 0) {
                // v92: one flare for lamps of a kind this close (a tail lamp's two sections), at their glass's
                // centre as the eye sees it, each by the area it shows (v91 kept the first lamp's point)
                LampFlare& o = out[dup];
                const float w = fmaxf(seen, 1e-7f), t = eye && !gFlareInside ? w / (o.seen + w) : 0.0f;
                o.at = Vec3{o.at.x + (p.x - o.at.x) * t, o.at.y + (p.y - o.at.y) * t, o.at.z + (p.z - o.at.z) * t};
                o.seen += w;
                continue;
            }
            LampFlare f;
            f.seen = fmaxf(seen, 1e-7f);
            f.kind = L.kind;
            if (L.kind == sb::LAMP_HEAD) {
                const bool high = s.lampBeams == 2;
                f.radius = high ? 0.55f : 0.4f;
                f.strength = high ? 1.4f : 1.0f;
            } else if (L.kind == sb::LAMP_TAIL) {
                // braking; blinking as its side's indicator (v92) like one; lit with the lights a little
                f.radius = cast >= 1 ? 0.25f : cast >= kTailBlink ? 0.2f : 0.18f;
                f.strength = cast >= 1 ? 0.6f : cast >= kTailBlink ? 0.55f : 0.2f;
            } else if (L.kind == sb::LAMP_REVERSE) {
                f.radius = 0.25f;
                f.strength = 0.5f;
            } else {
                f.radius = 0.2f;
                f.strength = 0.55f;
            }
            f.at = Vec3{p.x, p.y, p.z};
            f.dir = Vec3{dir.x, dir.y, dir.z};
            f.colour = Vec3{L.colour[0], L.colour[1], L.colour[2]};
            out[n++] = f;
        }
    return n;
}
// What one light adds at p (surface normal n), as carlight_gl.h's shader adds it (keep the two alike),
// by its brightest channel.
inline float lampLightAt(const LampLight& L, sb::V3 p, sb::V3 n) {
    const sb::V3 d = sb::v3(L.at.x, L.at.y, L.at.z) - p;
    const float dist = sb::len(d);
    if (dist >= L.reach || dist < 1e-3f) return 0;
    float win = dist / L.reach;
    win *= win;
    win *= win;
    win = fmaxf(0.0f, 1.0f - win);
    win *= win;
    float att = win / (dist * dist + 2.0f);
    const sb::V3 l = d * (1.0f / dist);
    if (L.cosOuter > -1.5f) {
        const float x = -(L.dir.x * l.x + L.dir.y * l.y + L.dir.z * l.z);
        const float t = fminf(fmaxf((x - L.cosOuter) / (L.cosInner - L.cosOuter), 0.0f), 1.0f);
        att *= t * t * (3.0f - 2.0f * t);
    }
    const float nl = fmaxf(n.x * l.x + n.y * l.y + n.z * l.z, 0.0f);
    return fmaxf(L.colour.x, fmaxf(L.colour.y, L.colour.z)) * att * nl;
}
// The harness's "carlight ground i": the light car i's lamps cast on flat ground at the bottom of its
// wheels, 0.2 m apart over 24 x 24 m round it - the brightest point lit by each kind of lamp, and the
// brightest under the car (its box less 0.25 m all round; the car's lights cast no shadows).
inline int groundLight(int i, float* byKind, float* under) {
    for (int k = 0; k < 6; ++k) byKind[k] = 0;
    *under = 0;
    LampLight ll[8];
    const int n = lampLights(i, ll, 8);
    if (!n) return 0;
    sb::V3 lo, hi;
    sb::bounds(gCars[i].car, &lo, &hi);
    const sb::V3 up = sb::v3(0, 1, 0);
    const float cx = 0.5f * (lo.x + hi.x), cz = 0.5f * (lo.z + hi.z);
    for (float x = cx - 12; x <= cx + 12; x += 0.2f)
        for (float z = cz - 12; z <= cz + 12; z += 0.2f) {
            const sb::V3 p = sb::v3(x, lo.y, z);
            const bool below = x > lo.x + 0.25f && x < hi.x - 0.25f && z > lo.z + 0.25f && z < hi.z - 0.25f;
            for (int k = 0; k < n; ++k) {
                const float e = lampLightAt(ll[k], p, up);
                if (e > byKind[ll[k].kind % 6]) byKind[ll[k].kind % 6] = e;
                if (below && e > *under) *under = e;
            }
        }
    return n;
}

inline void frame(void* phys, void* sc, float dt) {
    if (!sc) return;
    __atomic_store_n(&sba::gFade, 0, __ATOMIC_RELAXED);  // the game runs: the cars' sounds play on
    if (gScene && sc != gScene) {
        discard();
        for (Slot& s : gCars) if (s.used) freeSlot(s, false);
        gScene = nullptr;
    }
    double now = nowSec();
    float fdt = fminf(fmaxf(dt, 0.0f), 0.1f);
    gGridMs = gPoseMs = 0;
    finish();  // the last frame's step, from the worker
    if (job::gPostDue) post(phys, sc, job::gFdt, now);
    lampsFrame();  // the lamps from the cars as that step left them
    propsFrame();  // v94: and the steering wheel, the needles, the pedals
    // the controls, and each car's box grown by 0.3 m and how far it goes this frame
    sb::V3 lo[kMaxCars], hi[kMaxCars];
    int group[kMaxCars];
    for (int i = 0; i < kMaxCars; ++i) {
        group[i] = i;
        Slot& s = gCars[i];
        if (!s.used) continue;
        sb::Car& c = s.car;
        s.driven = gSbDrive == i;
        if (gAuto && i == gAutoCar) {
            c.throttle = gAutoT; c.steer = steerFilter(i, gAutoS, fdt); c.brake = gAutoB; c.handbrake = false;
        } else if (s.driven && now - gInputAt < 0.3) {
            c.throttle = carHealth(c) > 0 && !gSbEngineOff ? sb::tractionThrottle(c, gThrottle, fdt) : 0.0f; c.steer = steerFilter(i, gSteer, fdt); c.brake = gBrake; c.handbrake = gStop;  // a wreck does not drive
        } else {
            c.throttle = 0; c.steer = steerFilter(i, 0, fdt); c.brake = s.driven ? 1.0f : 0.0f; c.handbrake = true;
        }
        // v98: the light switch, for hydros that follow it (the Civetta Bolide's pop-up headlights), as lampsFrame lights the lamps
        c.lights = s.lampTest ? (s.testLights > 0 ? 1.0f : 0.0f) : s.driven && gLights > 0 ? 1.0f : 0.0f;
        sb::bounds(c, &lo[i], &hi[i]);
        float m = 0.3f + sb::len(c.vel) * fdt;
        lo[i] = lo[i] - sb::v3(m, m, m);
        hi[i] = hi[i] + sb::v3(m, m, m);
    }
    // cars whose boxes meet run together (sb::stepTogether: common substeps, node-on-triangle contacts)
    for (int a = 0; a < kMaxCars; ++a)
        for (int b = a + 1; b < kMaxCars; ++b)
            if (gCars[a].used && gCars[b].used && group[a] != group[b] && boxesMeet(lo[a], hi[a], lo[b], hi[b])) {
                int from = group[b];
                for (int k = 0; k < kMaxCars; ++k) if (group[k] == from) group[k] = group[a];
            }
    job::gNGroups = 0;
    for (int g = 0; g < kMaxCars; ++g) {
        int idx[kMaxCars], n = 0;
        bool run = false;  // as stepBegin decides: a group that all sleeps is not stepped and needs no grid
        for (int i = 0; i < kMaxCars; ++i) {
            if (!gCars[i].used || group[i] != g) continue;
            sb::Car& c = gCars[i].car;
            run = run || !c.asleep || c.throttle != 0 || c.brake > 0 || c.steer != 0 || !c.handbrake;
            idx[n++] = i;
        }
        if (!n) continue;
        double t0 = nowSec();
        if (run)
            for (int k = 0; k < n; ++k) {
                buildGrid(gGrids[idx[k]], gCars[idx[k]].car, dt);
                bmapg::carWorld(idx[k], gCars[idx[k]].car, dt, gGrids[idx[k]].w);  // a BeamNG map's surfaces round it, or none
                // v95: the rain on the ground (weather.h): the puddles only where the map draws them; dry under a
                // roof, as the map's shader keeps the ground there (a ray up four times a second)
                Slot& sl = gCars[idx[k]];
                if (bmapg::g.active && wx::g.wet > 0.002f) {
                    const double now = nowSec();
                    if (now - sl.roofAt > 0.25 || now < sl.roofAt) {
                        const sb::V3 o = sl.car.origin - sl.car.anchor;
                        sl.underRoof = bmapg::ray(Vec3{o.x, o.y + 0.5f, o.z}, Vec3{0, 1, 0}, 40.0f) < 40.0f;
                        sl.roofAt = now;
                    }
                } else {
                    sl.underRoof = false;
                }
                gGrids[idx[k]].w.wet = sl.underRoof ? 0.0f : wx::g.wet;
                gGrids[idx[k]].w.puddles = bmapg::g.active && !sl.underRoof ? wx::g.puddles : 0.0f;
            }
        gGridMs += (nowSec() - t0) * 1000;
        job::Group& jg = job::gGroups[job::gNGroups++];
        jg.n = n;
        for (int k = 0; k < n; ++k) jg.idx[k] = idx[k];
    }
    if (!job::gNGroups) return;
    job::gDt = dt;
    job::gFdt = fdt;
    // to the worker, each car as its copy
    bool copies = job::gOn;
    for (int g = 0; g < job::gNGroups && copies; ++g)
        for (int k = 0; k < job::gGroups[g].n && copies; ++k) {
            Slot& s = gCars[job::gGroups[g].idx[k]];
            copies = sb::carCopy(s.run, s.car);
        }
    if (copies && job::start()) {
        pthread_mutex_lock(&job::gM);
        job::gGo = true;
        pthread_cond_broadcast(&job::gCv);
        pthread_mutex_unlock(&job::gM);
        job::gOut = true;
        return;
    }
    // inline, as before v89: the step and its results now
    const double t1 = nowSec();
    job::stepAll(false);
    gStepMs = (nowSec() - t1) * 1000;
    post(phys, sc, fdt, nowSec());
}

// The results of a step (game thread): cars that fell apart or out of the world removed; impacts, sounds
// and the player's boxes from the others.
inline void post(void* phys, void* sc, float fdt, double now) {
    job::gPostDue = false;
    const double t0 = nowSec();
    for (int g = 0; g < job::gNGroups; ++g)
        for (int k = 0; k < job::gGroups[g].n; ++k) {
            int i = job::gGroups[g].idx[k];
            Slot& s = gCars[i];
            if (!s.used) continue;
            sb::Car& c = s.car;
            if (c.dead || c.origin.y < bmapg::fallLimit(kFallOut)) {
                say(c.dead ? "The soft-body car fell apart" : "The soft-body car fell out of the world");
                LOG("soft-body car %d %s: removed", i, c.dead ? "blew up numerically" : "fell out of the world");
                freeSlot(s, true);
                continue;
            }
            if (i == gSbDrive) noteClear(s, c.nImpacts > 0 || c.carHits > 0, now);
            gCarHits[i] += c.carHits;
            c.carHits = 0;
            sb::visuals(c);
            impacts(s, gGrids[i], sc, phys);
            sounds(i, s, fdt, now);
            // for the player's rays until the next step
            sb::bounds(c, &gBoxLo[i], &gBoxHi[i]);
            float m = 0.3f + sb::len(c.vel) * 0.1f;
            gBoxLo[i] = gBoxLo[i] - sb::v3(m, m, m);
            gBoxHi[i] = gBoxHi[i] + sb::v3(m, m, m);
        }
    gPoseMs += (nowSec() - t0) * 1000;
}

// ---- the player against the cars (fp_shim.cpp: rayMove, walk) ----------------------------------------
// The cars are not engine bodies, so the engine's raycast misses them: the movement rays also meet
// their collision triangles and tyres (sb::rayCar). The chase camera's and the exit's rays do not.
inline bool rayHitsBox(Vec3 o, Vec3 d, float maxd, sb::V3 lo, sb::V3 hi) {
    const float ok[3] = {o.x, o.y, o.z}, dk[3] = {d.x, d.y, d.z}, lk[3] = {lo.x, lo.y, lo.z}, hk[3] = {hi.x, hi.y, hi.z};
    float t0 = 0, t1 = maxd;
    for (int k = 0; k < 3; ++k) {
        if (fabsf(dk[k]) < 1e-9f) {
            if (ok[k] < lk[k] || ok[k] > hk[k]) return false;
            continue;
        }
        float a = (lk[k] - ok[k]) / dk[k], b = (hk[k] - ok[k]) / dk[k];
        if (a > b) { float t = a; a = b; b = t; }
        t0 = fmaxf(t0, a);
        t1 = fminf(t1, b);
        if (t0 > t1) return false;
    }
    return true;
}

// Distance along unit d to the nearest car, or maxDist.
inline float rayCars(Vec3 o, Vec3 d, float maxDist) {
    float best = maxDist;
    for (int i = 0; i < kMaxCars; ++i) {
        if (!gCars[i].used || !rayHitsBox(o, d, best, gBoxLo[i], gBoxHi[i])) continue;
        float t = sb::rayCar(gCars[i].car, sb::v3(o.x, o.y, o.z), sb::v3(d.x, d.y, d.z), best);
        if (t >= 0 && t < best) best = t;
    }
    return best;
}
// As rayCars, but each car where the step on the worker will leave it (v89: the cars shown are one step
// behind): moved on by its mean velocity for that step. Pushing the player out of the car as shown let
// a car driven into them overlap them by that much.
inline float rayCarsAhead(Vec3 o, Vec3 d, float maxDist) {
    const float lag = job::gOut ? job::gDt : 0.0f;
    float best = maxDist;
    for (int i = 0; i < kMaxCars; ++i) {
        if (!gCars[i].used) continue;
        const sb::V3 v = gCars[i].car.vel * lag;
        const Vec3 oi = {o.x - v.x, o.y - v.y, o.z - v.z};
        if (!rayHitsBox(oi, d, best, gBoxLo[i], gBoxHi[i])) continue;
        float t = sb::rayCar(gCars[i].car, sb::v3(oi.x, oi.y, oi.z), sb::v3(d.x, d.y, d.z), best);
        if (t >= 0 && t < best) best = t;
    }
    return best;
}

// Whether the body (eye at p, eye above the feet) is close to a car: walk then pushes it out of
// the car every frame, so a car driven into a standing player shoves them aside.
inline bool nearCar(Vec3 p, float eye) {
    sb::V3 lo = sb::v3(p.x - 0.6f, p.y - eye, p.z - 0.6f), hi = sb::v3(p.x + 0.6f, p.y + 0.2f, p.z + 0.6f);
    for (int i = 0; i < kMaxCars; ++i)
        if (gCars[i].used && boxesMeet(lo, hi, gBoxLo[i], gBoxHi[i])) return true;
    return false;
}

// The body pushed out to its radius from the cars at every height from the shins up. movement.h's
// pushOut starts above step height (kerbs must not shove the player): a bumper then slid under the
// player's feet, which stepped up onto it, the bonnet and the roof.
inline void pushFromCars(Vec3& p, float eye) {
    const float r = mv::kRadius, s = 0.70710678f;
    const float dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {s, s}, {s, -s}, {-s, s}, {-s, -s}};
    for (int iter = 0; iter < 3; ++iter) {
        float px = 0, pz = 0;
        for (float h = 0.15f;; h += 0.3f) {
            if (h > eye) h = eye;
            for (const auto& d : dirs) {
                float hit = rayCarsAhead(Vec3{p.x, p.y - eye + h, p.z}, Vec3{d[0], 0, d[1]}, r);
                if (hit < r) {
                    float push = r - hit;
                    if (d[0] * px < push * fabsf(d[0])) px = -d[0] * push;  // strongest push per axis
                    if (d[1] * pz < push * fabsf(d[1])) pz = -d[1] * push;
                }
            }
            if (h >= eye) break;
        }
        if (px == 0 && pz == 0) break;
        p.x += px;
        p.z += pz;
    }
}

// The spawn height for a car standing on ground at groundY: its lowest node or tyre 5 cm above it.
inline float restY(const sb::Def& d, float groundY) {
    float lowest = 1e30f;
    for (int k = 0; k < d.nNodes; ++k) lowest = fminf(lowest, d.nodes[k].pos[1]);
    for (int k = 0; k < d.nWheels; ++k) lowest = fminf(lowest, d.nodes[d.wheels[k].n1].pos[1] - d.wheels[k].radius);
    return groundY - lowest + 0.05f;
}

// Whether car ci fits at (x, z) facing yaw: it stands on the highest ground under its middle and
// wheels (searched down from searchTop), and nothing of the level is inside it above 12 cm over its
// tyres' bottom (a car spawned round a rock or a kerb has nodes inside them and tears itself apart).
// On a BeamNG map (v93) also none of its map's walls or props across it (mapBlocked).
// *at: where to spawn it.
inline bool fits(int ci, float x, float z, float yaw, float searchTop, sb::V3* at) {
    void* sc = gPhysScene;
    if (!sc || !loadDef(ci)) return false;
    const sb::Def& d = gDefs[ci];
    sb::V3 lo = sb::v3(1e30f, 1e30f, 1e30f), hi = sb::v3(-1e30f, -1e30f, -1e30f);
    for (int k = 0; k < d.nNodes; ++k) {
        const float* p = d.nodes[k].pos;
        lo = sb::v3(fminf(lo.x, p[0]), fminf(lo.y, p[1]), fminf(lo.z, p[2]));
        hi = sb::v3(fmaxf(hi.x, p[0]), fmaxf(hi.y, p[1]), fmaxf(hi.z, p[2]));
    }
    float lowest = 0.05f - restY(d, 0.0f);  // the tyres' bottom, car space
    sb::Q q = {0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)};
    float gy = -1e30f;
    for (int k = -1; k < d.nWheels; ++k) {
        sb::V3 l = k < 0 ? (lo + hi) * 0.5f : sb::v3(d.nodes[d.wheels[k].n1].pos[0], 0, d.nodes[d.wheels[k].n1].pos[2]);
        sb::V3 p = sb::v3(x, 0, z) + sb::qrot(q, sb::v3(l.x, 0, l.z));
        float down = ray(Vec3{p.x, searchTop, p.z}, Vec3{0, -1, 0}, 14.0f);
        if (down < 14.0f) gy = fmaxf(gy, searchTop - down);
    }
    gFitGround = gy;
    gFitInside = -1;
    if (gy < -1e29f) return false;
    *at = sb::v3(x, restY(d, gy), z);
    // the level over the car's box at that pose
    float org[3] = {1e30f, 1e30f, 1e30f}, top[3] = {-1e30f, -1e30f, -1e30f};
    for (int k = 0; k < 8; ++k) {
        sb::V3 w = *at + sb::qrot(q, sb::v3((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z));
        org[0] = fminf(org[0], w.x); org[1] = fminf(org[1], w.y); org[2] = fminf(org[2], w.z);
        top[0] = fmaxf(top[0], w.x); top[1] = fmaxf(top[1], w.y); top[2] = fmaxf(top[2], w.z);
    }
    const float cell = 0.1f;
    // not into another soft-body car (they are not in the level's grid)
    for (const Slot& o : gCars) {
        if (!o.used) continue;
        sb::V3 ol, oh;
        sb::bounds(o.car, &ol, &oh);
        if (ol.x < top[0] + 0.2f && oh.x > org[0] - 0.2f && ol.y < top[1] && oh.y > org[1] && ol.z < top[2] + 0.2f && oh.z > org[2] - 0.2f) return false;
    }
    int dims[3];
    for (int k = 0; k < 3; ++k) {
        org[k] = floorf(org[k] / cell) * cell;
        dims[k] = (int)ceilf((top[k] - org[k]) / cell) + 1;
        if (dims[k] < 1 || dims[k] > 200) return false;
    }
    size_t cells = (size_t)dims[0] * dims[1] * dims[2];
    uint16_t* g = (uint16_t*)calloc(cells, sizeof(uint16_t));
    if (!g) return false;
    static Grid tags;  // the check's own tags: the cars' grids are left alone
    sampleLevel(sc, org, dims, cell, g, tags);
    sb::Q qi = sb::qconj(q);
    int inside = 0;
    sb::V3 tw = sb::v3(0, 0, 0);
    for (int zc = 0; zc < dims[2] && !inside; ++zc)
        for (int yc = 0; yc < dims[1]; ++yc)
            for (int xc = 0; xc < dims[0]; ++xc) {
                if (!g[(size_t)xc + (size_t)dims[0] * ((size_t)yc + (size_t)dims[1] * zc)]) continue;
                sb::V3 l = sb::qrot(qi, sb::v3(org[0] + (xc + 0.5f) * cell, org[1] + (yc + 0.5f) * cell, org[2] + (zc + 0.5f) * cell) - *at);
                if (l.x > lo.x + 0.05f && l.x < hi.x - 0.05f && l.z > lo.z + 0.05f && l.z < hi.z - 0.05f && l.y > lowest + 0.12f && l.y < hi.y) {
                    ++inside;
                    tw = tw + sb::qrot(q, l);
                }
            }
    free(g);
    gFitInside = inside;
    gFitTowards = tw;
    if (inside) return false;
    // v93: a BeamNG map's walls, buildings and props (not in the level's voxels)
    if (bmapg::g.active) {
        static sb::V3* P;
        static int capP;
        if (capP < d.nNodes) {
            free(P);
            P = (sb::V3*)malloc(sizeof(sb::V3) * (size_t)d.nNodes);
            capP = P ? d.nNodes : 0;
        }
        if (!P) return false;
        sb::V3 rc = sb::v3(0, 0, 0);
        float m = 0;
        for (int k = 0; k < d.nNodes; ++k) {
            const sb::V3 p = sb::v3(d.nodes[k].pos[0], d.nodes[k].pos[1], d.nodes[k].pos[2]);
            P[k] = sb::qrot(q, p);
            rc = rc + p * d.nodes[k].mass;
            m += d.nodes[k].mass;
        }
        rc = m > 0 ? rc * (1.0f / m) : (lo + hi) * 0.5f;
        inside = mapBlocked(*at, P, d.nNodes, d.beams, d.nBeams, nullptr, sb::qrot(q, rc));
        gFitInside = inside;
    }
    return inside == 0;
}

// Spawns asked for since the last frame (outside the physics step, like drv::flushSpawns): the spot
// in front of the player, else a little further, nearer or to either side of it.
inline void flush(void* app) {
    int n = gNReq;
    gNReq = 0;
    for (int i = 0; i < n; ++i) {
        const Req& r = gReq[i];
        if (!loadDef(r.cat)) { say(gLoadErr); continue; }
        const float along[6] = {0, 1.5f, 0, 0, -0.8f, 3.0f}, side[6] = {0, 0, 1.6f, -1.6f, 0, 0};
        float searchTop = bodyFeet().y + 4.0f;
        sb::V3 at;
        bool ok = false;
        for (int k = 0; k < 6 && !ok; ++k) {
            if (along[k] > r.room) continue;
            float x = r.x + r.fx * along[k] - r.fz * side[k], z = r.z + r.fz * along[k] + r.fx * side[k];
            ok = fits(r.cat, x, z, r.yaw, searchTop, &at);
        }
        if (!ok) { say("No room in front of you"); continue; }
        int slot = spawn(app, r.cat, at, r.yaw);
        if (slot >= 0) say("");
    }
}

inline void explode(const Vec3& at, float size) {
    finish();
    for (Slot& s : gCars)
        if (s.used) sb::explode(s.car, sb::v3(at.x, at.y, at.z), size);
}

// ---- the Spawn panel ------------------------------------------------------------------------------
inline float carLength(int ci) {
    if (!loadDef(ci)) return 4.0f;
    const sb::Def& d = gDefs[ci];
    float lo = 1e30f, hi = -1e30f;
    for (int k = 0; k < d.nNodes; ++k) { lo = fminf(lo, d.nodes[k].pos[2]); hi = fmaxf(hi, d.nodes[k].pos[2]); }
    return hi - lo;
}
inline bool requestSpawn(int ci) {
    readCatalog();
    if (ci < 0 || ci >= gNCat) return false;
    if (gDriving()) { say("Get out of the car first"); return false; }
    if (!gActive || !gCam || !e_basis || gNReq >= 2) return false;
    int used = 0;
    for (Slot& s : gCars) used += s.used;
    if (used >= kMaxCars) { say("Too many soft-body cars (3)"); return false; }
    Vec3 feet = bodyFeet(), fwd = camFwd(gCam);
    Vec3 f = norm(Vec3{fwd.x, 0, fwd.z});
    if (len(f) < 0.5f) return false;
    float half = 0.5f * carLength(ci);
    Vec3 eye = {feet.x, feet.y + 1.2f, feet.z};
    float clear = ray(eye, f, 30.0f);
    float d = fminf(half + 3.0f, clear - half - 0.5f);
    if (d < 2.2f) { say("No room in front of you"); return false; }
    // sideways in front of the player: the car's forward (-Z) across the view, nose to the right
    float yaw = atan2f(-f.x, -f.z) - 1.5707963f;
    gReq[gNReq++] = {ci, feet.x + f.x * d, feet.z + f.z * d, f.x, f.z, yaw, clear - half - 0.5f - d};
    return true;
}
inline int catalogEntries(lua_State* L, int n) {
    readCatalog();
    char key[16];
    for (int i = 0; i < gNCat; ++i) {
        snprintf(key, sizeof key, "sb:%d", i);
        spawnEntry(L, ++n, key, gCat[i].name, "Soft-body car", "BeamNG", false);
    }
    return n;
}

// ---- the damage setting (the Spawn panel, assets/ui/spawn.lua; files/sb_damage.txt) ------------------
// Every car's beamDeform times sb::kDamageLow (BeamNG's values), kDamageNormal (the default) or kDamageHigh.
float gDamage = sb::kDamageNormal;
bool gDamageRead;
inline bool damagePath(char* out, size_t n) {
    char files[400];
    if (!modFilesDir(files, sizeof files)) return false;
    snprintf(out, n, "%s/sb_damage.txt", files);
    return true;
}
inline float damageClamp(float s) { return s < sb::kDamageHigh ? sb::kDamageHigh : (s > sb::kDamageLow ? sb::kDamageLow : s); }
inline float damage() {
    if (!gDamageRead) {
        gDamageRead = true;
        char p[500], t[32] = "";
        float s = 0;
        if (damagePath(p, sizeof p) && tdmod::readFile(p, t, sizeof t) && sscanf(t, "%f", &s) == 1 && s > 0) gDamage = damageClamp(s);
    }
    return gDamage;
}
// Saved, and applied to the cars already out as well as the next ones.
inline void setDamage(float s) {
    damage();
    gDamage = damageClamp(s);
    finish();
    for (Slot& sl : gCars)
        if (sl.used) sl.car.deformScale = gDamage;
    char p[500], t[32];
    int n = snprintf(t, sizeof t, "%.2f\n", gDamage);
    if (damagePath(p, sizeof p)) tdmod::writeFile(p, t, (size_t)n);
}
// FpCarDamage() -> the setting (sb::kDamageLow, kDamageNormal or kDamageHigh)
inline int luaDamage(lua_State* L) {
    l_pushnumber(L, damage());
    return 1;
}
// FpSetCarDamage(setting)
inline int luaSetDamage(lua_State* L) {
    setDamage((float)l_tonumber(L, 1));
    return 0;
}

// ---- the driving camera (the HUD's camera button; files/sb_camera.txt, v93) ------------------------
// gChaseMode: chase, far, near, and inside a soft-body car with a driver's eye (CAM1), kept between games.
bool gCamModeRead;
inline bool camModePath(char* out, size_t n) {
    char files[400];
    if (!modFilesDir(files, sizeof files)) return false;
    snprintf(out, n, "%s/sb_camera.txt", files);
    return true;
}
inline void camModeRead() {
    if (gCamModeRead) return;
    gCamModeRead = true;
    char p[500], t[16] = "";
    int m = 0;
    if (camModePath(p, sizeof p) && tdmod::readFile(p, t, sizeof t) && sscanf(t, "%d", &m) == 1 && m >= 0 && m <= 3) gChaseMode = m;
}
inline void setCamMode(int m) {
    gChaseMode = m < 0 || m > 3 ? 0 : m;
    char p[500], t[16];
    int n = snprintf(t, sizeof t, "%d\n", gChaseMode);
    if (camModePath(p, sizeof p)) tdmod::writeFile(p, t, (size_t)n);
}
// The driven soft-body car has a driver's eye (cars converted before v93 have none).
inline bool hasEye() { return gSbDrive >= 0 && gCars[gSbDrive].used && gCars[gSbDrive].car.d && gCars[gSbDrive].car.d->eyeCam >= 0; }
float gInsideDrawOff = -1;  // drawDeferred: the drawn view's distance from the drawn car's eye (m), -1 not inside

// ---- driving ---------------------------------------------------------------------------------------
// The car within reach of the player's feet (its node box, sideways), or -1.
inline int nearest(Vec3 feet, float reach) {
    int best = -1;
    float bd = reach;
    for (int i = 0; i < kMaxCars; ++i) {
        if (!gCars[i].used) continue;
        sb::V3 lo, hi;
        sb::bounds(gCars[i].car, &lo, &hi);
        float dx = fmaxf(0.0f, fmaxf(lo.x - feet.x, feet.x - hi.x));
        float dz = fmaxf(0.0f, fmaxf(lo.z - feet.z, feet.z - hi.z));
        float dy = fmaxf(0.0f, fmaxf(lo.y - feet.y - 1.0f, feet.y - hi.y - 1.0f));
        float dd = sqrtf(dx * dx + dz * dz + dy * dy);
        if (dd < bd) { bd = dd; best = i; }
    }
    return best;
}

inline void exitCar(void* cam) {
    Slot& s = gCars[gSbDrive];
    gSbDrive = -1;
    if (!s.used) return;
    const sb::Car& c = s.car;
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    sb::V3 side = sb::unit(sb::v3(-c.right.x, 0, -c.right.z));  // the driver's door: left
    float reach = 0.5f * (hi.x - lo.x + hi.z - lo.z) * 0.5f + 0.6f;
    Vec3 feet = {c.origin.x + side.x * reach, hi.y + 0.5f, c.origin.z + side.z * reach};
    float g = ray(feet, Vec3{0, -1, 0}, 6.0f);
    if (g < 6.0f) feet.y -= g;
    gEye = kStand;
    gBody = Vec3{feet.x, feet.y + kStand, feet.z};
    gVelY = 0;
    gViewOff = 0;
    camPos(cam) = gBody;
    gLastWritten = gBody;
    gBodyValid = true;
}

// A car's rest centre (mass-weighted, its own frame): where carInit puts the node frame's origin.
inline sb::V3 restCentre(const sb::Def& d) {
    sb::V3 rc = sb::v3(0, 0, 0);
    float m = 0;
    for (int k = 0; k < d.nNodes; ++k) {
        rc = rc + sb::v3(d.nodes[k].pos[0], d.nodes[k].pos[1], d.nodes[k].pos[2]) * d.nodes[k].mass;
        m += d.nodes[k].mass;
    }
    return m > 0 ? rc * (1.0f / m) : rc;
}
inline sb::V3 flatFwd(const sb::V3& fwd, const sb::V3& up) {
    sb::V3 f = sb::v3(fwd.x, 0, fwd.z);
    if (sb::len(f) < 0.2f) f = sb::v3(-up.x, 0, -up.z);  // nose up or down: its roof says where it faced
    if (sb::len(f) < 0.2f) f = sb::v3(0, 0, -1);
    return sb::unit(f);
}

// v93: where a new car of slot s's kind fits near where s's car stands (repairDriven, recoverDriven):
// there or up to a metre along or beside it, then 2-4 m round it, the side away from what blocked it
// there first (sb::placeTries; within 1 m above and 2 m below its lowest node: not onto a roof or down a
// drop), else its last clear spots, newest first. *at (fits' spawn point) and *yaw. False: nowhere.
inline bool findPlace(Slot& s, sb::V3* at, float* yaw) {
    const sb::Car& c = s.car;
    const int ci = s.cat;
    if (!loadDef(ci)) return false;
    const sb::V3 rc = restCentre(gDefs[ci]);
    // fits' spawn point for the node frame's origin at o facing yw (carInit's: o less the turned rest centre)
    auto base = [&](sb::V3 o, float yw, float* x, float* z) {
        sb::V3 off = sb::qrot(sb::Q{0, sinf(yw * 0.5f), 0, cosf(yw * 0.5f)}, rc);
        *x = o.x - off.x;
        *z = o.z - off.z;
    };
    const sb::V3 f = flatFwd(c.fwd, c.up);
    *yaw = atan2f(-f.x, -f.z);
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    float bx, bz;
    base(c.origin, *yaw, &bx, &bz);
    const bool was = s.used;
    s.used = false;  // fits keeps clear of the other cars, not of this one
    sb::V3 tries[7 + 36], towards = sb::v3(0, 0, 0);
    int n = sb::placeTries(f, towards, tries, 7);
    bool ok = false;
    for (int k = 0; k < n && !ok; ++k) {
        ok = fits(ci, bx + tries[k].x, bz + tries[k].z, *yaw, c.origin.y + 3.0f, at) && gFitGround < lo.y + 1.0f && gFitGround > lo.y - 2.0f;
        if (!ok && k == 0) towards = gFitTowards;
    }
    if (!ok) {
        n = sb::placeTries(f, towards, tries, 7 + 36);
        for (int k = 7; k < n && !ok; ++k)
            ok = fits(ci, bx + tries[k].x, bz + tries[k].z, *yaw, c.origin.y + 3.0f, at) && gFitGround < lo.y + 1.0f && gFitGround > lo.y - 2.0f;
    }
    for (int k = s.nClear - 1; k >= 0 && !ok; --k) {
        const Slot::Spot& p = s.clear[k];
        float yw = atan2f(-p.fwd.x, -p.fwd.z), x, z;
        base(p.origin, yw, &x, &z);
        if ((ok = fits(ci, x, z, yw, p.origin.y + 3.0f, at))) *yaw = yw;
    }
    s.used = was;
    return ok;
}

// v93: the driven car's clear spots (findPlace's last resort), from post after each step: every half
// second while it stands upright on three wheels or more, not hit for a second (a crash or another car),
// 1.5 m or more from the last one; the last 8 kept.
inline void noteClear(Slot& s, bool hit, double now) {
    const sb::Car& c = s.car;
    if (hit) s.hitAt = now;
    if (now - s.clearAt < 0.5 || now - s.hitAt < 1.0 || c.up.y < 0.9f || fabsf(c.speed) > 30.0f) return;
    int wheels = 0;
    for (int k = 0; k < c.d->nWheels; ++k) wheels += c.wContact[k] ? 1 : 0;
    if (wheels < (c.d->nWheels < 3 ? c.d->nWheels : 3)) return;
    s.clearAt = now;
    if (s.nClear && sb::len(c.origin - s.clear[s.nClear - 1].origin) < 1.5f) return;
    if (s.nClear == 8) { memmove(s.clear, s.clear + 1, sizeof(Slot::Spot) * 7); --s.nClear; }
    s.clear[s.nClear++] = Slot::Spot{c.origin, flatFwd(c.fwd, c.up)};
}

// The driving HUD's repair: the driven car replaced by a new one of its kind where it stands, facing its
// way, on the ground found there (fits); v93: else near it or where it last stood clear (findPlace). The
// old one stays when there is no room.
inline bool repairDriven() {
    if (gSbDrive < 0 || !gCars[gSbDrive].used) return false;
    Slot& s = gCars[gSbDrive];
    const int ci = s.cat;
    sb::V3 at;
    float yaw;
    if (!findPlace(s, &at, &yaw)) { say("No room to repair it here"); return false; }
    Slot::Spot keep[8];
    const int nKeep = s.nClear;
    memcpy(keep, s.clear, sizeof keep);
    freeSlot(s, false);
    int slot = spawn(gApp, ci, at, yaw);
    if (slot < 0) return false;
    gSbDrive = slot;
    gSbEngineOff = false;
    memcpy(gCars[slot].clear, keep, sizeof keep);  // the new car keeps the old one's clear spots
    gCars[slot].nClear = nKeep;
    return true;
}

// The driving HUD's recover: back on its wheels where it is, its damage kept (sb::upright). v93: on a
// BeamNG map, when that leaves it across a wall or prop (mapBlocked), moved where a repair would put a
// new one (findPlace), its lowest node 15 cm over the ground there. Returns the blocked count it was
// left with (0: clear).
inline int recoverDriven() {
    if (gSbDrive < 0 || !gCars[gSbDrive].used) return 0;
    finish();
    Slot& s = gCars[gSbDrive];
    sb::Car& c = s.car;
    sb::upright(c, 0.15f);
    auto check = [&]() {
        static sb::V3* P;
        static int capP;
        if (capP < c.n) {
            free(P);
            P = (sb::V3*)malloc(sizeof(sb::V3) * (size_t)c.n);
            capP = P ? c.n : 0;
        }
        if (!P) return 0;
        for (int k = 0; k < c.n; ++k) P[k] = sb::nodeL(c, k);
        return mapBlocked(c.anchor, P, c.n, c.d->beams, c.d->nBeams, c.broken, c.origin - c.anchor);
    };
    int bad = check();
    if (!bad) return 0;
    sb::V3 at;
    float yaw;
    if (!findPlace(s, &at, &yaw)) { say("No room to recover it here"); return bad; }
    sb::V3 f = sb::v3(-sinf(yaw), 0, -cosf(yaw));  // findPlace's yaw: a last clear spot may face elsewhere
    sb::upright(c, 0.15f, &f);
    const sb::V3 to = at + sb::qrot(sb::Q{0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)}, restCentre(gDefs[s.cat]));
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    sb::shift(c, sb::v3(to.x - c.origin.x, gFitGround + 0.15f - lo.y, to.z - c.origin.z));
    bad = check();
    LOG("soft-body car %d recovered off the map's walls to %.2f %.2f %.2f: %d still blocked", gSbDrive, c.origin.x, c.origin.y, c.origin.z, bad);
    return bad;
}

// Every frame from driveFrame: DRIVE / EXIT for soft-body cars and their controls. True when it
// handled the frame (the player is in a soft-body car).
inline bool driveFrame(void* cam, float lx, float ly, bool up, bool down, bool fast, double dt, bool* tap) {
    if (gSbDrive >= 0 && (!gCars[gSbDrive].used || gDead)) { if (gCars[gSbDrive].used) exitCar(cam); gSbDrive = -1; }
    if (gSbDrive < 0) {
        gNear = gDead || gUiCapture || drv::gDrive >= 0 ? -1 : nearest(bodyFeet(), 1.6f);
        if (!*tap || gNear < 0 || (drv::gNear >= 0)) return false;
        *tap = false;
        gSbDrive = gNear;
        drv::gSeat = 0;
        gThrottle = gSteer = gBrake = 0; gBrakeLamp = false;
        gSbEngineOff = false;
        gFireHeld = gFirePending = false;
        learnCamSigns(cam);
        const sb::Car& c = gCars[gSbDrive].car;
        drv::gLastHeading = atan2f(c.fwd.x, c.fwd.z);
        if (drv::gCamYawSign != 0 && e_basis) {
            Vec3 f = camFwd(cam);
            *camYawP(cam) += drv::wrapPi(drv::gLastHeading - atan2f(f.x, f.z)) * drv::gCamYawSign;
        }
        if (drv::gCamPitchSign != 0 && e_basis) *camPitchP(cam) += (-0.3f - camElevation(cam)) * drv::gCamPitchSign;
        gCamDist = 0;
        gLookAt = 0;
        finish();
        gCars[gSbDrive].car.asleep = false;
        gCars[gSbDrive].car.manual = false;  // the automatic gearbox again for whoever gets in
    } else if (*tap) {
        *tap = false;
        exitCar(cam);
        return false;
    }
    double now = nowSec();
    Vec3 eye = gLastWritten;
    float yaw0 = camYaw(cam), pitch0 = camPitch(cam);
    bool blocked = gUiCapture || gDead || gScriptPilot;
    if (!blocked) o_applyTouch(cam, 0, 0, false, false, false, lx, ly, dt);
    camPos(cam) = eye;
    if (camYaw(cam) != yaw0 || camPitch(cam) != pitch0) gLookAt = now;
    if (hudDriving()) { up = hudHeld(HUD_GAS); down = hudHeld(HUD_BRAKE); fast = hudHeld(HUD_HBRAKE); }
    if (hudTap(HUD_ENGINE) && !blocked) gSbEngineOff = !gSbEngineOff;
    // the gear + / -, recover (back on its wheels, damage kept) and repair (a new car where it stands)
    if (!blocked) {
        if (hudTap(HUD_UP)) { finish(); sb::shiftGear(gCars[gSbDrive].car, 1); }
        if (hudTap(HUD_DOWN)) { finish(); sb::shiftGear(gCars[gSbDrive].car, -1); }
        if (hudTap(HUD_RECOVER)) recoverDriven();
        if (hudTap(HUD_REPAIR) && repairDriven()) return true;
    }
    if (blocked) up = down = fast = false;
    float str = blocked ? 0.0f : steerInput();
    // the engine calls this twice a frame (touch, then gamepad): keep what came between physics steps
    static bool accUp, accDown, accFast;
    static float accStr;
    static double lastStep;
    if (lastStep != gSbStepAt) { accUp = accDown = accFast = false; accStr = 0; lastStep = gSbStepAt; }
    accUp |= up; accDown |= down; accFast |= fast;
    if (fabsf(str) > fabsf(accStr)) accStr = str;
    const sb::Car& c = gCars[gSbDrive].car;
    // GAS drives on; BRAKE slows, then backs up once stopped; STOP holds the brakes
    gThrottle = accUp ? 1.0f : 0.0f;
    gBrake = 0;
    if (accDown) {
        if (c.speed > 1.0f) gBrake = 1;
        else gThrottle = -1;
    }
    if (accUp && c.speed < -1.0f) { gThrottle = 0; gBrake = 1; }
    gStop = accFast;
    if (accFast) gBrake = 1;
    // BeamNG lights them while the brake is pressed, also stopped; only backing up (BRAKE as reverse) does not
    gBrakeLamp = gBrake > 0 || (accDown && c.speed > -0.5f);
    gSteer = accStr;
    gInputAt = now;
    return true;
}

// Chase camera after each physics step (as chaseCam does for the engine's cars). True when it placed it.
inline bool chaseCam(float dt) {
    void* cam = gCam;
    if (gSbDrive < 0 || !cam || !gActive || !gCars[gSbDrive].used) return false;
    float fdt = dt > 0 ? fminf(dt, 0.1f) : 0.0f;
    double now = nowSec();
    const sb::Car& c = gCars[gSbDrive].car;
    float heading = atan2f(c.fwd.x, c.fwd.z);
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
    // v93: inside, at the driver's eye (BeamNG's dash camera on the cab's nodes: it moves with the cab and
    // its crash damage). The view turns and tilts with the car; the finger looks round, at most 125 degrees
    // to either side and 50 down / 35 up from the car's nose, and it swings back ahead as in the chase view.
    sb::V3 eyeW;
    static float lastPitch;
    float pitchCar = asinf(fmaxf(-1.0f, fminf(1.0f, sb::unit(c.fwd).y)));
    if (gChaseMode == 3 && sb::eyeAt(c, &eyeW)) {
        if (e_basis && drv::gCamYawSign != 0) {
            Vec3 f = camFwd(cam);
            float rel = drv::wrapPi(atan2f(f.x, f.z) - heading), lim = 2.18f;
            if (fabsf(rel) > lim) *camYawP(cam) += (copysignf(lim, rel) - rel) * drv::gCamYawSign;
        }
        if (e_basis && drv::gCamPitchSign != 0) {
            if (gCamDist == 0) *camPitchP(cam) += (pitchCar - lastPitch) * drv::gCamPitchSign;  // tilts with the car
            float elev = camElevation(cam);
            if (elev < pitchCar - 0.87f) *camPitchP(cam) += (pitchCar - 0.87f - elev) * drv::gCamPitchSign;
            if (elev > pitchCar + 0.6f) *camPitchP(cam) += (pitchCar + 0.6f - elev) * drv::gCamPitchSign;
        }
        lastPitch = pitchCar;
        Vec3 eye = {eyeW.x, eyeW.y, eyeW.z};
        camPos(cam) = eye;
        gLastWritten = eye;
        gCamDist = 0;
        gEye = kStand;
        sb::V3 lo, hi;
        sb::bounds(c, &lo, &hi);
        gBody = Vec3{c.origin.x, lo.y + kStand, c.origin.z};
        gVelY = 0;
        gSpeed = fabsf(c.speed);
        gGrounded = true;
        return true;
    }
    lastPitch = pitchCar;
    if (e_basis && drv::gCamPitchSign != 0) {
        float elev = camElevation(cam);
        if (elev < -1.0f) *camPitchP(cam) += (-1.0f - elev) * drv::gCamPitchSign;
        if (elev > 0.3f) *camPitchP(cam) += (0.3f - elev) * drv::gCamPitchSign;
    }
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    Vec3 target = {c.origin.x, hi.y + 0.6f, c.origin.z};
    gCamTargetY = gCamDist <= 0 ? target.y : gCamTargetY + (target.y - gCamTargetY) * fminf(1.0f, fdt * 7.0f);
    target.y = gCamTargetY;
    float want = 6.5f * kChaseScale[gChaseMode];
    Vec3 f = e_basis ? camFwd(cam) : Vec3{0, 0, 1};
    Vec3 back = {-f.x, -f.y, -f.z};
    float hit = ray(target, back, want + 0.4f);
    if (hit < want + 0.4f) want = fmaxf(0.8f, hit - 0.4f);
    gCamDist = (gCamDist <= 0 || want < gCamDist) ? want : gCamDist + (want - gCamDist) * fminf(1.0f, fdt * 3.0f);
    Vec3 eye = {target.x + back.x * gCamDist, target.y + back.y * gCamDist, target.z + back.z * gCamDist};
    camPos(cam) = eye;
    gLastWritten = eye;
    gEye = kStand;
    gBody = Vec3{c.origin.x, lo.y + kStand, c.origin.z};
    gVelY = 0;
    gSpeed = fabsf(c.speed);
    gGrounded = true;
    return true;
}

// FpVehicle for a soft-body car: true when it answered (state, km/h, health).
inline bool vehicleState(const char** st, float* kmh, float* health) {
    int ci = gSbDrive >= 0 ? gSbDrive : (drv::gNear < 0 ? gNear : -1);
    if (ci < 0 || !gCars[ci].used) return false;
    const sb::Car& c = gCars[ci].car;
    *st = gSbDrive >= 0 ? "driving" : "near";
    *kmh = gSbDrive >= 0 ? fabsf(c.speed) * 3.6f : 0.0f;
    *health = carHealth(c);
    return true;
}

// Where a car is damaged, for the driving HUD's diagram (BeamNG's damage app): the body in six sections,
// the front, middle and rear thirds of its length each left and right (FL, FR, ML, MR, RL, RR), by their
// beams bent or broken (a broken one counting three times; 12 % of a section's beams reads as fully
// damaged), and each wheel by the beams holding its hub (half of them broken: broken off; any bent or
// broken: damaged; FL, FR, RL, RR). By their place at rest (the car's frame: forward -z, left -x).
inline void damageMap(const sb::Car& c, float zone[6], int wheel[4]) {
    const sb::Def& d = *c.d;
    sb::V3 mid = sb::v3(0, 0, 0);
    int nw = d.nWheels < sb::kMaxWheels ? d.nWheels : sb::kMaxWheels;
    for (int w = 0; w < nw; ++w) mid = mid + (c.restPos[d.wheels[w].n1] + c.restPos[d.wheels[w].n2]) * 0.5f;
    if (nw) mid = mid * (1.0f / nw);
    float zlo = 1e30f, zhi = -1e30f;
    for (int i = 0; i < d.nNodes; ++i) { zlo = fminf(zlo, c.restPos[i].z); zhi = fmaxf(zhi, c.restPos[i].z); }
    float third = (zhi - zlo) / 3.0f;
    auto section = [&](sb::V3 p) { return (p.z < zlo + third ? 0 : p.z > zhi - third ? 4 : 2) + (p.x > mid.x ? 1 : 0); };
    auto quarter = [&](sb::V3 p) { return (p.z > mid.z ? 2 : 0) + (p.x > mid.x ? 1 : 0); };
    float bad[6] = {}, tot[6] = {};
    int hubBeams[sb::kMaxWheels] = {}, hubBroken[sb::kMaxWheels] = {}, hubBent[sb::kMaxWheels] = {};
    for (int b = 0; b < d.nBeams; ++b) {
        if (c.broken[b] == 2) continue;  // springless rows, never part of the car (carInit)
        const sb::BeamDef& bd = d.beams[b];
        int q = section((c.restPos[bd.a] + c.restPos[bd.b]) * 0.5f);
        tot[q] += 1;
        bad[q] += c.broken[b] ? 3.0f : c.bent[b] ? 1.0f : 0.0f;
        for (int w = 0; w < nw; ++w) {
            const sb::WheelDef& wd = d.wheels[w];
            if (bd.a != wd.n1 && bd.a != wd.n2 && bd.b != wd.n1 && bd.b != wd.n2) continue;
            ++hubBeams[w];
            hubBroken[w] += c.broken[b] ? 1 : 0;
            hubBent[w] += c.bent[b] ? 1 : 0;
        }
    }
    for (int q = 0; q < 6; ++q) zone[q] = tot[q] > 0 ? fminf(1.0f, bad[q] / (0.12f * tot[q])) : 0.0f;
    for (int q = 0; q < 4; ++q) wheel[q] = 0;
    for (int w = 0; w < nw; ++w) {
        int st = hubBroken[w] > 0 && 2 * hubBroken[w] >= hubBeams[w] ? 2 : hubBroken[w] || hubBent[w] ? 1 : 0;
        int q = quarter((c.restPos[d.wheels[w].n1] + c.restPos[d.wheels[w].n2]) * 0.5f);
        if (st > wheel[q]) wheel[q] = st;
    }
}

// FpDriveInfo for the driven soft-body car: true when there is one.
inline bool driveInfo(DriveInfo& o) {
    if (gSbDrive < 0 || !gCars[gSbDrive].used) return false;
    Slot& s = gCars[gSbDrive];
    const sb::Car& c = s.car;
    const sb::Def& d = *c.d;
    o.kmh = fabsf(c.speed) * 3.6f;
    const sba::Engine& e = sba::gEng[gSbDrive];
    o.rpm = s.engineOn ? e.rpm * fminf(fmaxf(e.on, 0.0f), 1.0f) : 0.0f;  // as heard: rising as it catches
    o.maxRpm = d.maxRpm;
    o.redRpm = d.revLimit > 0 ? d.revLimit : d.maxRpm;
    if (c.gear <= 1) snprintf(o.gear, sizeof o.gear, "%s", c.gear == 0 ? "R" : "N");
    else snprintf(o.gear, sizeof o.gear, "%d", c.gear - 1);
    o.engine = s.engineOn;
    o.engineCtl = true;
    o.health = carHealth(c);
    o.handbrake = c.handbrake;
    o.manual = c.manual;
    o.soft = true;
    double now = nowSec();
    if (now - s.dmgAt > 0.25 || now < s.dmgAt) {
        damageMap(c, s.dmgZone, s.dmgWheel);
        s.dmgAt = now;
    }
    memcpy(o.zone, s.dmgZone, sizeof o.zone);
    memcpy(o.wheel, s.dmgWheel, sizeof o.wheel);
    // the gauges: the intake's vacuum with the throttle closed (-0.65 bar) easing to the air's pressure
    // at full throttle; the coolant towards 90 C while the engine runs (about 1.5 minutes), back towards
    // the air's 25 C while it is off; a full tank (the cars burn no fuel)
    float gdt = s.gaugeAt > 0 && now > s.gaugeAt ? (float)fmin(now - s.gaugeAt, 0.25) : 0.0f;
    s.gaugeAt = now;
    float want = s.engineOn ? -0.65f * (1.0f - fminf(fabsf(c.throttle), 1.0f)) : 0.0f;
    s.boost += (want - s.boost) * fminf(1.0f, gdt * 6.0f);
    float tgt = s.engineOn ? 90.0f : 25.0f, tau = s.engineOn ? 45.0f : 600.0f;
    s.coolant += (tgt - s.coolant) * fminf(1.0f, gdt / tau);
    o.boost = s.boost;
    o.temp = s.coolant;
    o.fuel = 1;
    return true;
}

// ---- the harness (fp_debug_mod "sb ...") -------------------------------------------------------------
inline const char* debugCommand(const char* cmd) {
    static char out[640];
    out[0] = 0;
    readCatalog();
    finish();  // the harness reads and changes the cars as they are
    if (!strncmp(cmd, "thread", 6)) {  // "thread [0|1]": the step on its worker (1, the default) or inline
        int on = 0;
        if (sscanf(cmd + 6, "%d", &on) == 1) job::gOn = on != 0;
        snprintf(out, sizeof out, "thread %d started %d failed %d step %.2f ms grid %.2f pose %.2f", job::gOn ? 1 : 0, job::gStarted ? 1 : 0,
                 job::gFailed ? 1 : 0, gStepMs, gGridMs, gPoseMs);
        return out;
    }
    // the lamps (v89): "lights n" (0 off, 1 low, 2 high beam) and "signal n" (0 off, 1 left, 2 right, 3 hazard),
    // the driving HUD's buttons; "lamptest i lights signal brake reverse" car i's electrics as if it were driven
    // (indicators steady; "lamptest i" alone: off again); "lamps [i]" what car i's lamps do
    if (!strncmp(cmd, "lights", 6) || !strncmp(cmd, "signal", 6)) {
        int v = 0;
        if (sscanf(cmd + 6, "%d", &v) == 1) {
            if (cmd[0] == 'l') {
                gLights = v < 0 ? 0 : v > 2 ? 2 : v;
            } else {
                gSignal = v < 0 ? 0 : v > 3 ? 3 : v;
                gSignalAt = nowSec();
            }
        }
        snprintf(out, sizeof out, "lights %d signal %d", gLights, gSignal);
        return out;
    }
    if (!strncmp(cmd, "lamptest", 8) || !strncmp(cmd, "lamps", 5)) {
        int i = gSbDrive >= 0 ? gSbDrive : 0;
        if (cmd[4] == 't') {
            int lights = 0, sig = 0, rev = 0;
            float br = 0;
            const int got = sscanf(cmd + 8, "%d %d %d %f %d", &i, &lights, &sig, &br, &rev);
            if (i >= 0 && i < kMaxCars && gCars[i].used) {
                Slot& s = gCars[i];
                s.lampTest = got >= 2;
                s.testLights = lights; s.testSignal = sig; s.testBrake = br; s.testReverse = rev != 0;
            }
        } else {
            sscanf(cmd + 5, "%d", &i);
        }
        if (!hasLamps(i)) {
            snprintf(out, sizeof out, "lamps: car %d has none", i);
            return out;
        }
        lampsFrame();
        const Slot& s = gCars[i];
        const sb::Def& d = *s.car.d;
        int lit[6] = {}, all[6] = {}, gone = 0;
        float top = 0;
        for (int l = 0; l < d.nLamp; ++l) {
            const int k = d.lamps[l].kind;
            ++all[k];
            lit[k] += s.lampLevel[l] > 0;
            top = fmaxf(top, s.lampLevel[l]);
        }
        for (int g = 0; g < d.nLampGroup; ++g) gone += s.lampGone[g];
        LampLight ll[8];
        const int nl = lampLights(i, ll, 8);
        int at = snprintf(out, sizeof out, "lamps %d groups %d gone %d dash %d/%d head %d/%d tail %d/%d reverse %d/%d signal %d/%d other %d/%d top %.2f lights %d",
                          d.nLamp, d.nLampGroup, gone, lit[sb::LAMP_DASH], all[sb::LAMP_DASH], lit[sb::LAMP_HEAD], all[sb::LAMP_HEAD],
                          lit[sb::LAMP_TAIL], all[sb::LAMP_TAIL], lit[sb::LAMP_REVERSE], all[sb::LAMP_REVERSE], lit[sb::LAMP_SIGNAL],
                          all[sb::LAMP_SIGNAL], lit[sb::LAMP_OTHER], all[sb::LAMP_OTHER], top, nl);
        for (int k = 0; k < nl && at > 0 && at < (int)sizeof out - 48; ++k)
            at += snprintf(out + at, sizeof out - at, " (%.2f %.2f %.2f r%.0f)", ll[k].at.x, ll[k].at.y, ll[k].at.z, ll[k].reach);
        return out;
    }
    if (!strncmp(cmd, "props", 5)) {  // v94: "props [i]": car i's props, each its function and value this frame
        int i = gSbDrive >= 0 ? gSbDrive : 0;
        sscanf(cmd + 5, "%d", &i);
        if (i < 0 || i >= kMaxCars || !gCars[i].used || !gCars[i].car.d) return "props: no such car";
        propsFrame();
        const Slot& s = gCars[i];
        const sb::Def& d = *s.car.d;
        int at = snprintf(out, sizeof out, "props %d lock %.0f", d.nProps, d.steerLock);
        for (int k = 0; k < d.nProps && at > 0 && at < (int)sizeof out - 40; ++k)
            at += snprintf(out + at, sizeof out - at, " | f%d %.2f %.1fdeg", d.props[k].func, s.propVal[k], s.propVal[k] * d.props[k].deg);
        return out;
    }
    if (!strncmp(cmd, "damage", 6)) {  // "damage [setting]": the damage setting, set when given
        float s = 0;
        if (sscanf(cmd + 6, "%f", &s) == 1) setDamage(s);
        int carsAt = 0;
        for (Slot& sl : gCars) carsAt += sl.used && sl.car.deformScale == damage();
        snprintf(out, sizeof out, "damage %.2f (%d cars at it)", damage(), carsAt);
        return out;
    }
    if (!strncmp(cmd, "spawn ", 6)) {
        char name[64];
        float x = 0, y = 0, z = 0, yaw = 0;
        int got = sscanf(cmd + 6, "%63s %f %f %f %f", name, &x, &y, &z, &yaw);
        int ci = -1;
        for (int i = 0; i < gNCat; ++i)
            if (strstr(gCat[i].file, name)) { ci = i; break; }
        if (ci < 0) { snprintf(out, sizeof out, "no car %s (%d in the catalog)", name, gNCat); return out; }
        if (got >= 4) {
            // y: about where the ground is (searched from 3 m above it); refused where it does not fit
            sb::V3 at;
            float yw = got >= 5 ? yaw : 0.0f;
            int s = fits(ci, x, z, yw, y + 3.0f, &at) ? spawn(gApp, ci, at, yw) : -2;
            snprintf(out, sizeof out, "spawn %s at %.1f %.1f %.1f: %s %d %s (ground %.2f, %d cells inside)", name, x, y, z, s == -2 ? "blocked" : "slot", s,
                     s == -1 ? gMsg : "", gFitGround, gFitInside);
        } else {
            bool ok = requestSpawn(ci);
            snprintf(out, sizeof out, "spawn %s in front: %s %s", name, ok ? "queued" : "refused", ok ? "" : gMsg);
        }
    } else if (!strncmp(cmd, "drive ", 6)) {  // "drive t s [b] [car]": the autopilot on car 0, or that car
        gAutoCar = 0;
        gAuto = sscanf(cmd + 6, "%f %f %f %d", &gAutoT, &gAutoS, &gAutoB, &gAutoCar) >= 2;
        if (gAutoCar < 0 || gAutoCar >= kMaxCars) gAutoCar = 0;
        snprintf(out, sizeof out, "autopilot %d: car %d throttle %.2f steer %.2f brake %.2f", gAuto, gAutoCar, gAutoT, gAutoS, gAutoB);
    } else if (!strncmp(cmd, "glass", 5)) {  // "glass [i]": car i's windows and lenses, gone or whole
        int i = atoi(cmd + 5);
        if (i < 0 || i >= kMaxCars || !gCars[i].used) { snprintf(out, sizeof out, "no car %d", i); return out; }
        const sb::Car& c = gCars[i].car;
        int n = snprintf(out, sizeof out, "glass car%d: %d groups", i, c.d->nDg);
        for (int g = 0; g < c.d->nDg && n < (int)sizeof out - 48; ++g) n += snprintf(out + n, sizeof out - n, " %s=%d", c.d->dg[g].name, c.dgOn[g]);
    } else if (!strncmp(cmd, "unlatch", 7) && (cmd[7] == 0 || cmd[7] == ' ')) {
        // v97: "unlatch [i] [m/s]": car i's door latches given way, as a hard hit leaves them, and each door turned
        // outward about its hinge line, its far edge at that speed (it swings on to its strap)
        int i = 0;
        float v = 0;
        if (cmd[7]) sscanf(cmd + 8, "%d %f", &i, &v);
        if (i < 0 || i >= kMaxCars || !gCars[i].used) { snprintf(out, sizeof out, "no car %d", i); return out; }
        finish();
        sb::Car& c = gCars[i].car;
        for (int k = 0; k < c.d->nBeams; ++k)
            if (c.d->beams[k].flags & sb::kBeamDoorLatch) sb::breakGroup(c, c.d->beams[k].group);
        int* comp = (int*)malloc(sizeof(int) * c.n);
        sb::DoorDesc dd[8];
        const int nd = comp ? sb::doorsOf(*c.d, comp, dd, 8) : 0;
        int flung = 0;
        for (int k = 0; k < nd && v > 0; ++k) {
            if (dd[k].axis[1] < 0 || dd[k].strapDoor < 0) continue;
            const sb::V3 a0 = sb::nodeP(c, dd[k].axis[0]), ax = sb::unit(sb::nodeP(c, dd[k].axis[1]) - a0);
            auto perp = [&](int n) { const sb::V3 r = sb::nodeP(c, n) - a0; return r - ax * sb::dot(r, ax); };
            const sb::V3 pe = perp(dd[k].strapDoor);
            const float edge = sb::len(pe);
            sb::V3 t = sb::cross(ax, pe) * (1.0f / fmaxf(edge, 1e-3f));
            const float side = sb::dot(a0 + pe - c.origin, c.right);  // the far edge's side of the car (+ right)
            if (sb::dot(t, c.right) * side < 0) t = t * -1.0f;          // outward: away from the car's middle
            for (int n = 0; n < c.n; ++n)
                if (comp[n] == k) {
                    const sb::V3 pn = perp(n);
                    const sb::V3 tn = sb::cross(ax, pn) * (sb::dot(sb::cross(ax, pe), t) > 0 ? 1.0f : -1.0f);  // the same turn, as far out as n is
                    const sb::V3 dv = tn * (v / fmaxf(edge, 1e-3f));
                    c.vx[n] += dv.x; c.vy[n] += dv.y; c.vz[n] += dv.z;
                    ++flung;
                }
        }
        free(comp);
        c.asleep = false;
        int open = 0;
        const int latches = sb::doorLatches(c, &open);
        snprintf(out, sizeof out, "unlatch car %d: doors %d/%d, %d doors' nodes turned out at %.1f m/s", i, open, latches, flung, v);
    } else if (!strncmp(cmd, "break ", 6)) {  // "break <group part> [i]": as if its beams had gone (sound, shards)
        char part[40] = "";
        int i = 0;
        sscanf(cmd + 6, "%39s %d", part, &i);
        if (i < 0 || i >= kMaxCars || !gCars[i].used) { snprintf(out, sizeof out, "no car %d", i); return out; }
        sb::Car& c = gCars[i].car;
        int hit = 0, lamps = 0;
        for (int g = 0; g < c.d->nDg; ++g) {
            if (c.dgOn[g] || !strstr(c.d->dg[g].name, part)) continue;
            for (int t = 0; t < c.d->nDgTrig; ++t)
                if (c.d->dgTrig[t].group == g) { c.broken[c.d->dgTrig[t].beam] = 1; break; }  // deformGroups() takes it next frame
            ++hit;
        }
        for (int g = 0; g < c.d->nLampGroup; ++g) {  // a lamp's own group (LMP1): lampsFrame() takes it next frame
            if (gCars[i].lampGone[g] || !strstr(c.d->lampGroupName[g], part)) continue;
            for (int t = 0; t < c.d->nLampTrig; ++t)
                if (c.d->lampTrig[t].group == g) { c.broken[c.d->lampTrig[t].beam] = 1; break; }
            ++lamps;
        }
        snprintf(out, sizeof out, "break %s: %d groups, %d lamp groups", part, hit, lamps);
    } else if (!strncmp(cmd, "audio", 5)) {  // "audio [ms] [file.wav]": the cars' mix rendered here (the harness has no audio device)
        int ms = 500;
        char file[200] = "";
        sscanf(cmd + 5, "%d %199s", &ms, file);
        int frames = (int)((int64_t)sba::kRate * (ms < 1 ? 1 : ms > 10000 ? 10000 : ms) / 1000);
        short* buf = (short*)calloc((size_t)frames * 2, sizeof(short));
        if (!buf) return "audio: out of memory";
        for (int at = 0; at < frames; at += 1024) {
            __atomic_store_n(&sba::gFade, 0, __ATOMIC_RELAXED);
            sba::mix(buf + 2 * at, frames - at < 1024 ? frames - at : 1024);
        }
        double s2[2] = {0, 0};
        int peak = 0;
        for (int k = 0; k < frames * 2; ++k) {
            s2[k & 1] += (double)buf[k] * buf[k];
            peak = abs(buf[k]) > peak ? abs(buf[k]) : peak;
        }
        int ready = 0, failed = 0, voices = 0, bands = 0;
        for (int k = 0; k < sba::gNPcm; ++k) ready += sba::ready(sba::gPcm[k]) == 1, failed += sba::ready(sba::gPcm[k]) < 0;
        for (const sba::Voice& v : sba::gVoice) voices += v.on;
        for (const sba::Engine& e : sba::gEng) bands += e.on > 0.01f ? e.nBands : 0;
        if (file[0]) {  // 16-bit stereo WAV
            FILE* f = fopen(file, "wb");
            if (f) {
                uint32_t data = (uint32_t)frames * 4, riff = 36 + data, fmt = 16, rate = sba::kRate, bps = sba::kRate * 4;
                uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
                fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
                fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&bps, 4, 1, f);
                fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
                fwrite(buf, 4, (size_t)frames, f);
                fclose(f);
            }
        }
        free(buf);
        const sba::Engine& e0 = sba::gEng[0];
        snprintf(out, sizeof out, "audio %d ms: rms %.0f %.0f peak %d, samples %d ready %d failed %d, voices %d, engine0 on %.2f rpm %.0f load %.2f bands %d, clipped %ld",
                 ms, sqrt(s2[0] / frames), sqrt(s2[1] / frames), peak, sba::gNPcm, ready, failed, voices, e0.on, e0.rpm, e0.load, bands, sba::gClipped);
    } else if (!strcmp(cmd, "auto off")) {
        gAuto = false;
        snprintf(out, sizeof out, "autopilot off");
    } else if (!strncmp(cmd, "dmg", 3)) {  // "dmg [car]": the driving HUD's damage diagram of a car
        int ci = 0;
        sscanf(cmd + 3, "%d", &ci);
        if (ci >= 0 && ci < kMaxCars && gCars[ci].used) {
            float z[6];
            int w[4];
            damageMap(gCars[ci].car, z, w);
            snprintf(out, sizeof out, "dmg %d: zone %.2f %.2f %.2f %.2f %.2f %.2f wheel %d %d %d %d bent %d broken %d", ci, z[0], z[1], z[2],
                     z[3], z[4], z[5], w[0], w[1], w[2], w[3], gCars[ci].car.beamsDeformed, gCars[ci].car.beamsBroken);
        } else {
            snprintf(out, sizeof out, "dmg: no car %d", ci);
        }
    } else if (!strcmp(cmd, "enter")) {
        int ci = -1;
        for (int i = 0; i < kMaxCars; ++i) if (gCars[i].used) { ci = i; break; }
        if (ci >= 0 && gCam) {
            gSbDrive = ci;
            drv::gSeat = 0;
            learnCamSigns(gCam);
            gCamDist = 0;
            drv::gLastHeading = atan2f(gCars[ci].car.fwd.x, gCars[ci].car.fwd.z);
        }
        snprintf(out, sizeof out, "enter: %d", ci);
    } else if (!strncmp(cmd, "cam", 3) && (cmd[3] == 0 || cmd[3] == ' ')) {  // "cam [mode]" (v93): the driving camera, 3 inside
        int m = -1;
        if (sscanf(cmd + 3, "%d", &m) == 1) setCamMode(m);
        sb::V3 e = sb::v3(0, 0, 0);
        bool eye = gSbDrive >= 0 && gCars[gSbDrive].used && sb::eyeAt(gCars[gSbDrive].car, &e);
        Vec3 p = gCam ? camPos(gCam) : Vec3{0, 0, 0};
        snprintf(out, sizeof out, "cam %d eye %d at %.3f %.3f %.3f camera %.3f %.3f %.3f drawn off %.3f", gChaseMode, eye ? 1 : 0, e.x, e.y, e.z, p.x, p.y, p.z,
                 gInsideDrawOff);
    } else if (!strcmp(cmd, "repair")) {  // v93: the driving HUD's repair, on the driven car
        int was = gSbDrive;
        bool ok = repairDriven();
        snprintf(out, sizeof out, "repair car %d: %s, now car %d (ground %.2f, %d blocked) %s", was, ok ? "done" : "refused", gSbDrive, gFitGround, gFitInside,
                 ok ? "" : gMsg);
    } else if (!strcmp(cmd, "recover")) {  // v93: the driving HUD's recover, on the driven car
        int bad = gSbDrive >= 0 ? recoverDriven() : -1;
        const sb::Car* c = gSbDrive >= 0 && gCars[gSbDrive].used ? &gCars[gSbDrive].car : nullptr;
        snprintf(out, sizeof out, "recover car %d: at %.2f %.2f %.2f up %.2f, %d blocked", gSbDrive, c ? c->origin.x : 0, c ? c->origin.y : 0, c ? c->origin.z : 0,
                 c ? c->up.y : 0, bad);
    } else if (!strncmp(cmd, "blocked", 7)) {  // "blocked [i]" (v93): car i's nodes and beams caught across a BeamNG map's walls (mapBlocked)
        int i = atoi(cmd + 7);
        if (i < 0 || i >= kMaxCars || !gCars[i].used) { snprintf(out, sizeof out, "no car %d", i); return out; }
        finish();
        const sb::Car& c = gCars[i].car;
        sb::V3* P = (sb::V3*)malloc(sizeof(sb::V3) * (size_t)c.n);
        if (!P) return "out of memory";
        for (int k = 0; k < c.n; ++k) P[k] = sb::nodeL(c, k);
        int bad = mapBlocked(c.anchor, P, c.n, c.d->beams, c.d->nBeams, c.broken, c.origin - c.anchor);
        free(P);
        snprintf(out, sizeof out, "blocked car %d: %d (map %d) clear spots %d", i, bad, bmapg::g.active ? 1 : 0, gCars[i].nClear);
    } else if (!strncmp(cmd, "boom ", 5)) {
        float x, y, z, s;
        if (sscanf(cmd + 5, "%f %f %f %f", &x, &y, &z, &s) == 4 && gApp) {
            Vec3 p = {x, y, z};
            explode(p, s);
            if (e_explode) e_explode(gApp, &p, s);
            snprintf(out, sizeof out, "boom %.1f at %.1f %.1f %.1f", s, x, y, z);
        }
    } else if (!strncmp(cmd, "boomat ", 7)) {  // "boomat i dx dy dz size": a blast beside car i
        int ci;
        float dx, dy, dz, sz;
        if (sscanf(cmd + 7, "%d %f %f %f %f", &ci, &dx, &dy, &dz, &sz) == 5 && ci >= 0 && ci < kMaxCars && gCars[ci].used && gApp) {
            sb::V3 o = gCars[ci].car.origin;
            Vec3 p = {o.x + dx, o.y + dy, o.z + dz};
            explode(p, sz);
            if (e_explode) e_explode(gApp, &p, sz);
            snprintf(out, sizeof out, "boom %.1f at %.1f %.1f %.1f", sz, p.x, p.y, p.z);
        }
    } else if (!strncmp(cmd, "dumpgrid ", 9)) {
        float lo[3], hi[3];
        char path[300];
        if (sscanf(cmd + 9, "%f %f %f %f %f %f %299s", lo, lo + 1, lo + 2, hi, hi + 1, hi + 2, path) == 7)
            snprintf(out, sizeof out, "dumpgrid %s: %s", path, dumpGrid(lo, hi, path) ? "written" : "failed");
    } else if (!strncmp(cmd, "stat", 4) && (cmd[4] == 0 || cmd[4] == ' ')) {
        int ci = cmd[4] ? atoi(cmd + 5) : 0;
        ci = ci >= 0 && ci < kMaxCars ? ci : 0;
        const Slot& s = gCars[ci];
        const sb::World& w = gGrids[ci].w;
        if (s.used) {
            const sb::Car& c = s.car;
            // the fastest node, and how many nodes sit inside the level (its last grid)
            int fast = 0, inside = 0;
            float v2max = 0;
            for (int k = 0; k < c.n; ++k) {
                float v2 = c.vx[k] * c.vx[k] + c.vy[k] * c.vy[k] + c.vz[k] * c.vz[k];
                if (v2 > v2max) { v2max = v2; fast = k; }
                int cc[3];
                if (w.cells && w.atP(sb::nodeP(c, k), cc)) ++inside;
            }
            sb::V3 blo, bhi;
            sb::bounds(c, &blo, &bhi);
            int n = snprintf(out, sizeof out, "car%d at %.2f %.2f %.2f heading %.1f speed %.1f km/h gear %d rpm %.0f bent %d broken %d plastic %.2f m asleep %d grid %.2f step %.2f pose %.2f ms drawn %d tris %d driven %d",
                             ci, c.origin.x, c.origin.y, c.origin.z, atan2f(c.fwd.x, c.fwd.z) * 57.29578f, c.speed * 3.6f, c.gear - 1, c.rpm, c.beamsDeformed,
                             c.beamsBroken, c.deformation, c.asleep, gGridMs, gStepMs, gPoseMs, sbgl::gDrawn, sbgl::gTris, gSbDrive == ci);
            if (n > 0 && n < (int)sizeof out)
                n += snprintf(out + n, sizeof out - n, " vmax %.1f node %d at %.2f %.2f %.2f inside %d steer %.2f carhits %d box %.2f %.2f %.2f %.2f %.2f %.2f torn %d",
                         sqrtf(v2max), fast, sb::nodeP(c, fast).x, sb::nodeP(c, fast).y, sb::nodeP(c, fast).z, inside, c.steerState, gCarHits[ci], blo.x, blo.y, blo.z, bhi.x, bhi.y, bhi.z,
                         sbgl::gTornHidden);
            int open = 0;
            const int latches = sb::doorLatches(c, &open);  // v97
            if (n > 0 && n < (int)sizeof out) snprintf(out + n, sizeof out - n, " doors %d/%d", open, latches);
        } else {
            snprintf(out, sizeof out, "no car %d (catalog %d)", ci, gNCat);
        }
    } else if (!strncmp(cmd, "face ", 5)) {  // "face x z": the player turns to look at (x, z), level
        float x, z;
        if (sscanf(cmd + 5, "%f %f", &x, &z) == 2 && gCam && e_basis) {
            learnCamSigns(gCam);
            Vec3 f = bodyFeet(), cf = camFwd(gCam);
            if (drv::gCamYawSign != 0) *camYawP(gCam) += drv::wrapPi(atan2f(x - f.x, z - f.z) - atan2f(cf.x, cf.z)) * drv::gCamYawSign;
            if (drv::gCamPitchSign != 0) *camPitchP(gCam) += -camElevation(gCam) * drv::gCamPitchSign;
            cf = camFwd(gCam);
            snprintf(out, sizeof out, "face %.2f %.2f: forward %.2f %.2f %.2f", x, z, cf.x, cf.y, cf.z);
        }
    } else if (!strcmp(cmd, "grid")) {
        // car 0's last collision grid: shapes in its box and read, solid cells, and the solid runs in
        // the column under its middle
        const Slot& s = gCars[0];
        const Grid& gr = gGrids[0];
        const sb::World& gWorld = gr.w;
        int n = snprintf(out, sizeof out, "grid shapes %d read %d solid %d dims %d %d %d org %.2f %.2f %.2f", gr.seen, gr.read,
                         gr.solid, gWorld.dims[0], gWorld.dims[1], gWorld.dims[2], gWorld.org[0], gWorld.org[1], gWorld.org[2]);
        if (s.used && gWorld.cells && n > 0 && n < (int)sizeof out) {
            sb::V3 o = s.car.origin;
            int cx = (int)floorf((o.x - gWorld.org[0]) / gWorld.cell), cz = (int)floorf((o.z - gWorld.org[2]) / gWorld.cell);
            n += snprintf(out + n, sizeof out - n, " column:");
            for (int y = 0, run = -1; y <= gWorld.dims[1] && n < (int)sizeof out - 16; ++y) {
                bool solid = y < gWorld.dims[1] && gWorld.at(cx, y, cz);
                if (solid && run < 0) run = y;
                if (!solid && run >= 0) {
                    n += snprintf(out + n, sizeof out - n, " %.2f-%.2f", gWorld.org[1] + run * gWorld.cell, gWorld.org[1] + y * gWorld.cell);
                    run = -1;
                }
            }
            // the engine's own ray down the same column, and what the grid's sampling reads at its hit
            if (e_raycast && ::gScene && gPhysScene) {
                Vec3 ro = {o.x, gWorld.org[1] + gWorld.dims[1] * gWorld.cell, o.z}, rd = {0, -1, 0};
                alignas(16) unsigned char hit[256] = {};
                *(int*)hit = -1;
                bool got = e_raycast(::gScene, &ro, &rd, 20.0f, hit);
                float dist;
                memcpy(&dist, hit + 4, 4);
                int hs = *(int*)hit;
                n += snprintf(out + n, sizeof out - n, " | ray %s y %.2f shape %d", got ? "hit" : "miss", ro.y - dist, hs);
                char* sh = got ? car::shape(gPhysScene, hs) : nullptr;
                if (sh && n < (int)sizeof out - 64) {
                    const int* sd = (const int*)(sh + car::kShDims);
                    float scale;
                    memcpy(&scale, sh + modrt::kShScale, 4);
                    sb::V3 sp;
                    sb::Q sq;
                    memcpy(&sp, sh, 12);
                    memcpy(&sq, sh + 0xc, 16);
                    const float* box = (const float*)(sh + car::kShAabb);
                    sb::V3 p = sb::v3(ro.x, ro.y - dist - 0.03f, ro.z);
                    sb::V3 l = sb::qrot(sb::qconj(sq), p - sp) * (1.0f / scale);
                    n += snprintf(out + n, sizeof out - n, " dims %d %d %d scale %.3f pos %.2f %.2f %.2f q %.2f %.2f %.2f %.2f box %.1f %.1f %.1f %.1f %.1f %.1f local %.1f %.1f %.1f nocol %d hid %d",
                                  sd[0], sd[1], sd[2], scale, sp.x, sp.y, sp.z, sq.x, sq.y, sq.z, sq.w, box[0], box[1], box[2], box[3], box[4], box[5],
                                  l.x, l.y, l.z, hs < (1 << 16) ? modrt::gNoColShape[hs] : -1, hs < (1 << 16) ? (int)modrt::gHidden[hs] : -1);
                }
            }
        }
    } else {
        snprintf(out, sizeof out, "sb commands: spawn <file> [x y z yaw], drive <t> <s> [b], auto off, enter, face x z, boom x y z size, boomat i dx dy dz size, stat [i], glass [i], break <group> [i], audio [ms] [wav], grid, dumpgrid");
    }
    LOG("sb %s -> %s", cmd, out);
    return out;
}

// ---- drawing (native/softbody_gl.h) ------------------------------------------------------------
inline void drawCars(bool forward, const float* vp, const float* stable, const float* old, const float* light) {
    bool any = false;
    for (int i = 0; i < kMaxCars; ++i) any = any || gCars[i].used;
    if (!any && !sbgl::gNDead) {
        sbgl::gDrawn = sbgl::gTris = 0;
        return;
    }
    sbgl::Frame f;
    sbgl::gInsideSlot = gChaseMode == 3 && hasEye() ? gSbDrive : -1;  // v93: the inside view's car
    if (!sbgl::begin(f, forward, vp, stable, old, light, gSwaps)) return;
    for (int i = 0; i < kMaxCars; ++i)
        if (gCars[i].used && gDefOk[gCars[i].cat]) {
            sbgl::setProps(i, gDefs[gCars[i].cat], gCars[i].propVal);  // v94: the steering wheel, the needles, the pedals
            sbgl::drawSlot(f, i, gCars[i].cat, gDefs[gCars[i].cat], gCars[i].car, hasLamps(i) ? gCars[i].lampLevel : nullptr);
        }
    sbgl::end(f);
}

// The cars into a shadow-map cascade (shadowmap_gl.h, before this frame's G-buffer pass).
inline void drawShadowCasters(const float* lightVp) {
    for (int i = 0; i < kMaxCars; ++i)
        if (gCars[i].used && gDefOk[gCars[i].cat]) sbgl::drawDepth(lightVp, i, gCars[i].cat, gDefs[gCars[i].cat], gCars[i].car, gSwaps);
}
// v95: the rain's cover map (rain_gl.h): only the cars standing still (under 1.5 m/s) keep the ground under them
// dry and the rain off; one on the move does neither
inline void drawCoverCasters(const float* vp) {
    for (int i = 0; i < kMaxCars; ++i)
        if (gCars[i].used && gDefOk[gCars[i].cat] && fabsf(gCars[i].car.speed) < 1.5f)
            sbgl::drawDepth(vp, i, gCars[i].cat, gDefs[gCars[i].cat], gCars[i].car, gSwaps);
}

// After VoxelRenderer::render: the G-buffer is bound with the world in it.
inline void drawDeferred(const void* cam, int w, int h, float fov, const void* stable, const void* old) {
    GLint fb = 0, db = GL_NONE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_DRAW_BUFFER0, &db);
    if (!fb || db == GL_NONE) return;  // not the G-buffer
    const Mat4Ret vp = h_viewProj(cam, w, h, fov);
    drawCars(false, vp.m, (const float*)stable, (const float*)old, nullptr);
    // v93: inside, how far the camera the cars were drawn with is from the driver's eye of the car as drawn
    // (the harness's "sb cam": the cab must not lag or lead the view)
    sb::V3 e;
    float ev[3];
    if (gChaseMode == 3 && gSbDrive >= 0 && gCars[gSbDrive].used && sb::eyeAt(gCars[gSbDrive].car, &e) && sbgl::eyeFromVp(vp.m, ev))
        gInsideDrawOff = sb::len(sb::v3(ev[0], ev[1], ev[2]) - e);
    else
        gInsideDrawOff = -1;
    const Mat4Ret sv = h_viewProjStable(cam, w, h, fov);
    memcpy(sbgl::gGbView, sv.m, sizeof sbgl::gGbView);
}

// Before the mesh renderer's particles: its scene target is bound, depth and all.
inline void drawForward(const void* vp, const void* light) {
    drawCars(true, (const float*)vp, (const float*)vp, (const float*)vp, (const float*)light);
}

}  // namespace sbg

// App::explode (hooked): blasts from the engine (bombs, fire, cars) kick the soft-body cars too.
typedef void (*ExplodeHookFn)(void* app, const Vec3* pos, float size);
ExplodeHookFn o_explode;
void h_explode(void* app, const Vec3* pos, float size) {
    if (pos) sbg::explode(*pos, size);
    o_explode(app, pos, size);
}
