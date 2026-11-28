// Soft-body cars in the running game (included by fp_shim.cpp inside its namespace, after
// h_readAsset): native/softbody.h's cars made of engine voxel shapes.
//
// A car is spawned from a .sbc (tools/beam_convert.py): bundled ones are listed in the APK's
// assets/softbody/cars.txt ("file.sbc|Name" per line) and read through the engine's own asset
// reader; the player's own sit in files/softbody/*.sbc. Its look is one static engine body holding
// a voxel shape per piece and per wheel, in the car's palette, made the way spawn mods make theirs
// (spawnDebrisBodies lending shape 0), kept out of collisions (skipPair), out of carving and out of
// the ray grid (moved away while the grid is rebuilt), and posed every frame from the nodes;
// pieces that dented are written back and re-uploaded (VoxelRenderer::uploadShape /
// Es2Scene::buildShape; 64-bit, unpacked voxel store). The world the car hits is a voxel grid
// sampled once a frame from the level's shapes around it; hard hits carve what they hit and push
// loose bodies. Driving uses the vehicle controls (GAS, BRAKE, STOP, < >) and a chase camera.
// Single player only: other phones do not see these cars.
#include "softbody.h"

namespace sbg {

typedef void (*UploadShapeFn)(void* renderer, const void* scene, int shape);
UploadShapeFn e_voxUpload;  // VoxelRenderer::uploadShape
UploadShapeFn e_es2Build;   // Es2Scene::buildShape

const int kMaxCars = 3, kMaxCat = 24;
struct Entry { char file[160]; char name[64]; bool asset; };
Entry gCat[kMaxCat];
int gNCat;
bool gCatDone;
sb::Def gDefs[kMaxCat];
bool gDefOk[kMaxCat];

struct Slot {
    bool used;
    int cat;
    sb::Car car;
    int* shape;     // pieces, then wheels (-1: a wheel without a shape)
    int nShape;
    int body;
    bool driven;
};
Slot gCars[kMaxCars];
const void* gScene;
uint8_t gOwn[1 << 16];
struct Req { int cat; float x, z, fx, fz, yaw, room; };  // room: how much further the view is clear
Req gReq[2];
int gNReq;
char gMsg[96] = "";
double gMsgAt = -1;
int gNear = -1;
// controls while driving (driveFrame), and the harness's autopilot ("sb drive")
float gThrottle, gSteer, gBrake;
bool gStop;
double gInputAt = -1;
bool gAuto;
float gAutoT, gAutoS, gAutoB;
// the world grid
uint16_t* gGrid;
size_t gGridCap;
sb::World gWorld;
int gGridShape[4096];
int gNGridShape;
double gStepMs, gGridMs, gPoseMs;
int gGridSeen, gGridRead, gGridSolid;  // the last grid: shapes in its box, of them read, solid cells
int gUploads;
float gFitGround;  // the last fit check: the ground it found, the level cells inside the car (-1: none checked)
int gFitInside;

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
    if (!gDefOk[ci]) LOG("soft-body car %s: %s", gCat[ci].file, data ? err : "cannot read it");
    free(data);
    return gDefOk[ci];
}

// ---- engine shapes ---------------------------------------------------------------------------------
inline void* physics() { return drv::gPhys ? drv::gPhys : gPhysLast; }

inline void setPose(char* sh, sb::V3 p, sb::Q q, const int* dims, float scale) {
    memcpy(sh, &p, 12);
    memcpy(sh + 0xc, &q, 16);
    // world box for culling: the grid's 8 corners
    sb::V3 lo = sb::v3(1e30f, 1e30f, 1e30f), hi = sb::v3(-1e30f, -1e30f, -1e30f);
    for (int k = 0; k < 8; ++k) {
        sb::V3 c = sb::v3((k & 1) ? dims[0] * scale : 0, (k & 2) ? dims[1] * scale : 0, (k & 4) ? dims[2] * scale : 0);
        sb::V3 w = p + sb::qrot(q, c);
        lo = sb::v3(fminf(lo.x, w.x), fminf(lo.y, w.y), fminf(lo.z, w.z));
        hi = sb::v3(fmaxf(hi.x, w.x), fmaxf(hi.y, w.y), fmaxf(hi.z, w.z));
    }
    float* box = (float*)(sh + car::kShAabb);
    memcpy(box, &lo, 12);
    memcpy(box + 3, &hi, 12);
}

// One engine shape with these voxels at this pose, on its own new body (spawnDebrisBodies), in
// palette pal at voxel size scale. Returns the shape index (-1 on failure) and its body.
inline int makeShape(void* sc, const uint8_t* vox, const int* dims, sb::V3 p, sb::Q q, float scale, int pal, int* bodyOut) {
    const car::Api& a = drv::gApi;
    size_t cells = (size_t)dims[0] * dims[1] * dims[2];
    int64_t count = 0;
    for (size_t k = 0; k < cells; ++k) count += vox[k] != 0;
    if (!count) {
        // an empty piece still gets a shape (it may fill when the car bends): one voxel in the middle
        static uint8_t one[1] = {0};
        (void)one;
    }
    uint8_t* copy = (uint8_t*)malloc(cells ? cells : 1);
    if (!copy) return -1;
    memcpy(copy, vox, cells);
    if (!count) { copy[cells / 2] = 1; count = 1; }
    char* src = car::shape(sc, 0);
    unsigned char saved[0x30];
    memcpy(saved, src, 0x30);
    memcpy(src, &p, 12);
    memcpy(src + 0xc, &q, 16);
    memcpy(src + modrt::kShScale, &scale, 4);
    memcpy(src + modrt::kShPal, &pal, 4);
    alignas(16) unsigned char piece[0x40] = {};
    *(int*)piece = 0;
    memcpy(piece + car::kPcDims, dims, 12);
    unsigned char* vv[3] = {copy, copy + cells, copy + cells};
    memcpy(piece + car::kPcVox, vv, sizeof vv);
    memcpy(piece + car::kPcCount, &count, 8);
    unsigned char* pv[3] = {piece, piece + car::kPieceSz, piece + car::kPieceSz};
    car::IntVec outS, outB;
    a.spawnDebris(sc, pv, &outS, &outB);
    memcpy(car::shape(sc, 0), saved, 0x30);
    free(copy);
    int si = -1;
    if (outS.n() == 1 && outB.n() == 1) { si = outS.b[0]; *bodyOut = outB.b[0]; }
    if (outS.b) a.freeMem(outS.b);
    if (outB.b) a.freeMem(outB.b);
    return si;
}

inline void hideShape(void* sc, int si) {
    char* sh = car::shape(sc, si);
    if (!sh) return;
    sb::V3 far = sb::v3(0, -20000, 0);
    int one[3] = {1, 1, 1};
    setPose(sh, far, sb::Q{0, 0, 0, 1}, one, 0.1f);
    if (gApp && !*((unsigned char*)gApp + drv::kAppUseEs2) && modrt::e_retireShape) modrt::e_retireShape((char*)gApp + drv::kAppVoxR, si);
}

inline void freeSlot(Slot& s, bool hide) {
    void* sc = gPhysScene;
    if (hide && sc == gScene)
        for (int i = 0; i < s.nShape; ++i)
            if (s.shape[i] >= 0) hideShape(sc, s.shape[i]);
    for (int i = 0; i < s.nShape; ++i)
        if (s.shape[i] >= 0 && s.shape[i] < (1 << 16)) gOwn[s.shape[i]] = 0;
    if (s.driven && gSbDrive >= 0) gSbDrive = -1;
    free(s.shape);
    sb::carFree(s.car);
    s = Slot();
}

inline int spawn(void* app, int ci, sb::V3 at, float yaw) {
    void* sc = gPhysScene;
    void* phys = physics();
    const car::Api& a = drv::gApi;
    if (!sc || !phys || !app || !a.spawnDebris || !a.addBody || !a.freeMem || !a.gridBuild || !car::shape(sc, 0)) { say("Not in a level"); return -1; }
    if (!loadDef(ci)) { say("That car could not be read"); return -1; }
    if (gScene != sc) {
        for (Slot& s : gCars) if (s.used) freeSlot(s, false);
        gScene = sc;
    }
    int slot = -1;
    for (int i = 0; i < kMaxCars; ++i) if (!gCars[i].used) { slot = i; break; }
    if (slot < 0) { say("Too many soft-body cars (3)"); return -1; }
    Slot& s = gCars[slot];
    s = Slot();
    const sb::Def& d = gDefs[ci];
    if (!sb::carInit(s.car, d, at, yaw)) { say("Out of memory"); return -1; }
    sb::visuals(s.car);
    s.nShape = d.nPieces + d.nWheels;
    s.shape = (int*)malloc(sizeof(int) * (size_t)s.nShape);
    if (!s.shape) { sb::carFree(s.car); s = Slot(); say("Out of memory"); return -1; }
    int pal = modrt::palette(d.palette);
    if (pal < 0) { freeSlot(s, false); say("No palette left for the car"); return -1; }
    int mainBody = -1;
    int made[4096];
    int nMade = 0;
    for (int i = 0; i < s.nShape; ++i) {
        s.shape[i] = -1;
        int body = -1, si = -1;
        if (i < d.nPieces) {
            const sb::PieceState& ps = s.car.piece[i];
            si = makeShape(sc, ps.vox, d.pieces[i].dims, ps.pos, ps.q, d.voxel, pal, &body);
        } else {
            int w = i - d.nPieces;
            if (d.wheels[w].shape < 0) continue;
            si = makeShape(sc, d.wshape[w].vox, d.wshape[w].dims, s.car.wPos[w], s.car.wQ[w], d.voxel, pal, &body);
        }
        if (si < 0) continue;
        s.shape[i] = si;
        char* shp = car::shape(sc, si);
        float dens = 1.0f;
        memcpy(shp + modrt::kShDensity, &dens, 4);
        shp[modrt::kShNoCarve] = 1;  // App::carve and damageScene skip it
        if (si < (1 << 16)) { modrt::gNoColShape[si] = 1; gOwn[si] = 1; }
        if (mainBody < 0) {
            mainBody = body;
            car::body(sc, body)[modrt::kBodyDyn] = 0;
        } else {
            char* b = car::body(sc, mainBody);
            int* slotp = (int*)modrt::evecGrow(modrt::evec(b, modrt::kBodyShapes), sizeof(int));
            if (slotp) *slotp = si;
            *(int*)(shp + car::kShBody) = mainBody;
            modrt::EVec* ov = modrt::evec(car::body(sc, body), modrt::kBodyShapes);
            ov->e = ov->b;
            car::body(sc, body)[modrt::kBodyDyn] = 0;
        }
        if (nMade < 4096) made[nMade++] = si;
    }
    if (mainBody < 0) { freeSlot(s, false); say("The car has no shapes"); return -1; }
    s.body = mainBody;
    a.addBody(phys, sc, mainBody);
    // out of the ray grid: rebuilt with the car's shapes far away, then put back
    for (int k = 0; k < nMade; ++k) {
        char* sh = car::shape(sc, made[k]);
        sb::V3 far = sb::v3(0, -20000, 0);
        int one[3] = {1, 1, 1};
        setPose(sh, far, sb::Q{0, 0, 0, 1}, one, 0.1f);
    }
    a.gridBuild((char*)sc + car::kSdGrid, sc, 8.0f);
    for (int i = 0; i < s.nShape; ++i) {
        if (s.shape[i] < 0) continue;
        char* sh = car::shape(sc, s.shape[i]);
        if (i < d.nPieces) setPose(sh, s.car.piece[i].pos, s.car.piece[i].q, d.pieces[i].dims, d.voxel);
        else setPose(sh, s.car.wPos[i - d.nPieces], s.car.wQ[i - d.nPieces], d.wshape[i - d.nPieces].dims, d.voxel);
    }
    modrt::uploadPalettes();
    const int* sv[3] = {made, made + nMade, made + nMade};
    bool es2 = *((unsigned char*)app + drv::kAppUseEs2) != 0;
    if (es2 && drv::e_es2AddShapes) drv::e_es2AddShapes((char*)app + drv::kAppEs2, sc, sv);
    if (!es2 && drv::e_voxAddShapes) drv::e_voxAddShapes((char*)app + drv::kAppVoxR, sc, sv);
    s.used = true;
    s.cat = ci;
    LOG("soft-body car %s spawned: %d shapes, %d nodes, %d beams", d.name, nMade, d.nNodes, d.nBeams);
    return slot;
}

// ---- the world around a car ---------------------------------------------------------------------------
// The level's shapes (not the cars', hidden or non-colliding ones) sampled into grid, zeroed by the
// caller: a cell is solid when its centre is in a solid voxel, tagged with the shape (gGridShape).
inline void sampleLevel(void* sc, const float* org, const int* dims, float cell, uint16_t* grid) {
    float glo[3] = {org[0], org[1], org[2]}, ghi[3] = {org[0] + dims[0] * cell, org[1] + dims[1] * cell, org[2] + dims[2] * cell};
    car::Span shapes = car::span(sc, car::kSdShapes);
    size_t ns = shapes.n(car::kShapeSz);
    const car::Api& a = drv::gApi;
    for (size_t si = 0; si < ns; ++si) {
        if (si < (1u << 16) && (gOwn[si] || modrt::gNoColShape[si] || modrt::gHidden[si])) continue;
        char* sh = shapes.b + si * car::kShapeSz;
        const float* box = (const float*)(sh + car::kShAabb);
        if (box[3] < glo[0] || box[0] > ghi[0] || box[4] < glo[1] || box[1] > ghi[1] || box[5] < glo[2] || box[2] > ghi[2]) continue;
        ++gGridSeen;
        const int* sd = (const int*)(sh + car::kShDims);
        float scale;
        memcpy(&scale, sh + modrt::kShScale, 4);
        if (sd[0] < 1 || sd[1] < 1 || sd[2] < 1 || !(scale > 0.001f)) continue;
        alignas(16) unsigned char scope[64] = {};
        if (a.voxScope) a.voxScope(scope, sh);
        car::Span vox = car::span(sh, car::kShVox);
        size_t nv = (size_t)sd[0] * sd[1] * sd[2];
        if (vox.n(1) == nv) {
            ++gGridRead;
            uint16_t tag = gNGridShape < 4096 ? (uint16_t)(++gNGridShape) : 0xFFFF;
            if (tag != 0xFFFF) gGridShape[tag - 1] = (int)si;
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
                        if (vb[(size_t)lx + (size_t)sd[0] * ((size_t)ly + (size_t)sd[1] * lz)]) { grid[gi] = tag; ++gGridSolid; }
                    }
        }
        if (a.voxScopeEnd) a.voxScopeEnd(scope);
    }
}

inline void buildGrid(const sb::Car& c, float dt) {
    void* sc = gPhysScene;
    gWorld.cells = nullptr;
    gNGridShape = 0;
    gGridSeen = gGridRead = gGridSolid = 0;
    if (!sc) return;
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    float m = 0.7f + fabsf(c.speed) * fminf(dt, 0.1f) * 1.5f;
    const float cell = 0.1f;
    float org[3] = {floorf((lo.x - m) / cell) * cell, floorf((lo.y - m) / cell) * cell, floorf((lo.z - m) / cell) * cell};
    int dims[3] = {(int)ceilf((hi.x + m - org[0]) / cell), (int)ceilf((hi.y + m - org[1]) / cell), (int)ceilf((hi.z + m - org[2]) / cell)};
    for (int k = 0; k < 3; ++k) dims[k] = dims[k] < 1 ? 1 : (dims[k] > 160 ? 160 : dims[k]);
    size_t cells = (size_t)dims[0] * dims[1] * dims[2];
    if (cells > gGridCap) {
        free(gGrid);
        gGrid = (uint16_t*)malloc(cells * sizeof(uint16_t));
        gGridCap = gGrid ? cells : 0;
        if (!gGrid) return;
    }
    memset(gGrid, 0, cells * sizeof(uint16_t));
    sampleLevel(sc, org, dims, cell, gGrid);
    memcpy(gWorld.org, org, sizeof org);
    memcpy(gWorld.dims, dims, sizeof dims);
    gWorld.cell = cell;
    gWorld.cells = gGrid;
    gWorld.friction = 1.0f;
    gWorld.gravity = 9.81f;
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
        sampleLevel(sc, org, dims, cell, g);
        ok = fwrite("SBGRID1", 1, 8, f) == 8 && fwrite(org, 4, 3, f) == 3 && fwrite(&cell, 4, 1, f) == 1 && fwrite(dims, 4, 3, f) == 3 &&
             fwrite(g, sizeof(uint16_t), cells, f) == cells;
    }
    if (f) fclose(f);
    free(g);
    gNGridShape = 0;  // the tags were for this box
    return ok;
}

// ---- every physics step --------------------------------------------------------------------------------
inline void writeShapes(Slot& s, void* sc) {
    const sb::Def& d = *s.car.d;
    bool es2 = gApp && *((unsigned char*)gApp + drv::kAppUseEs2) != 0;
    bool canWrite = car::k64 && e_storeModeNow && e_storeModeNow() == 0 && (es2 ? e_es2Build != nullptr : e_voxUpload != nullptr);
    const car::Api& a = drv::gApi;
    for (int i = 0; i < s.nShape; ++i) {
        int si = s.shape[i];
        char* sh = si >= 0 ? car::shape(sc, si) : nullptr;
        if (!sh) continue;
        if (i < d.nPieces) {
            sb::PieceState& ps = s.car.piece[i];
            setPose(sh, ps.pos, ps.q, d.pieces[i].dims, d.voxel);
            if (ps.dirty && canWrite && gUploads < 24) {
                const int* dims = d.pieces[i].dims;
                size_t cells = (size_t)dims[0] * dims[1] * dims[2];
                alignas(16) unsigned char scope[64] = {};
                if (a.voxScope) a.voxScope(scope, sh);
                car::Span v = car::span(sh, car::kShVox);
                if (v.n(1) == cells) {
                    memcpy(v.b, ps.vox, cells);
                    if (!ps.count) v.b[cells / 2] = 1;  // never an empty shape
                    int64_t cnt = ps.count ? ps.count : 1;
                    memcpy(sh + modrt::kShCount, &cnt, 8);
                    ps.dirty = false;
                    ++gUploads;
                }
                if (a.voxScopeEnd) a.voxScopeEnd(scope);
                if (!ps.dirty) {
                    if (es2) e_es2Build((char*)gApp + drv::kAppEs2, sc, si);
                    else e_voxUpload((char*)gApp + drv::kAppVoxR, sc, si);
                }
            } else if (!canWrite) {
                ps.dirty = false;  // drawn as the rigid pieces only
            }
        } else {
            int w = i - d.nPieces;
            setPose(sh, s.car.wPos[w], s.car.wQ[w], d.wshape[w].dims, d.voxel);
        }
    }
}

inline void impacts(Slot& s, void* sc, void* phys) {
    sb::Impact im[sb::kMaxImpacts];
    int n = sb::takeImpacts(s.car, im, sb::kMaxImpacts);
    for (int i = 0; i < n; ++i) {
        const sb::Impact& ip = im[i];
        int si = ip.who >= 1 && ip.who <= gNGridShape ? gGridShape[ip.who - 1] : -1;
        char* sh = si >= 0 ? car::shape(sc, si) : nullptr;
        int body = sh ? *(const int*)(sh + car::kShBody) : -1;
        char* b = body >= 0 ? car::body(sc, body) : nullptr;
        // a loose body takes the push
        if (b && b[modrt::kBodyDyn] && drv::gApi.impulse) {
            car::V3 at = car::v3(ip.at.x, ip.at.y, ip.at.z);
            car::V3 j = car::v3(-ip.normal.x * ip.mass * ip.speed, -ip.normal.y * ip.mass * ip.speed, -ip.normal.z * ip.mass * ip.speed);
            drv::gApi.impulse(phys, sc, body, &at, &j, 20.0f);
            if (drv::gApi.wake) drv::gApi.wake(phys, body);
        }
        // hard hits break what they hit (queued: carved once a frame outside the step)
        if (ip.speed > 9.0f && drv::gNHits < 8) {
            float r = fminf(0.2f + 0.025f * (ip.speed - 9.0f), 0.55f);
            car::V3 at = car::v3(ip.at.x - ip.normal.x * 0.12f, ip.at.y - ip.normal.y * 0.12f, ip.at.z - ip.normal.z * 0.12f);
            bool close = false;
            for (int k = 0; k < drv::gNHits && !close; ++k) close = car::length(car::sub(drv::gHits[k].at, at)) < r;
            if (!close) drv::gHits[drv::gNHits++] = {at, r};
        }
    }
}

inline void frame(void* phys, void* sc, float dt) {
    if (!sc) return;
    if (gScene && sc != gScene) {
        for (Slot& s : gCars) if (s.used) freeSlot(s, false);
        gScene = nullptr;
    }
    gUploads = 0;
    double now = nowSec();
    for (int i = 0; i < kMaxCars; ++i) {
        Slot& s = gCars[i];
        if (!s.used) continue;
        sb::Car& c = s.car;
        s.driven = gSbDrive == i;
        if (gAuto && i == 0) {
            c.throttle = gAutoT; c.steer = gAutoS; c.brake = gAutoB; c.handbrake = false;
        } else if (s.driven && now - gInputAt < 0.3) {
            c.throttle = carHealth(c) > 0 ? gThrottle : 0.0f; c.steer = gSteer; c.brake = gBrake; c.handbrake = gStop;  // a wreck does not drive
        } else {
            c.throttle = 0; c.steer = 0; c.brake = s.driven ? 1.0f : 0.0f; c.handbrake = true;
        }
        double t0 = nowSec();
        if (!c.asleep || c.throttle != 0 || !c.handbrake) buildGrid(c, dt);
        double t1 = nowSec();
        sb::step(c, gWorld, dt);
        double t2 = nowSec();
        if (c.dead) {
            say("The soft-body car fell apart");
            LOG("soft-body car %d blew up numerically: removed", i);
            freeSlot(s, true);
            continue;
        }
        sb::visuals(c);
        writeShapes(s, sc);
        impacts(s, sc, phys);
        double t3 = nowSec();
        gGridMs = (t1 - t0) * 1000;
        gStepMs = (t2 - t1) * 1000;
        gPoseMs = (t3 - t2) * 1000;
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
    sampleLevel(sc, org, dims, cell, g);
    gNGridShape = 0;
    sb::Q qi = sb::qconj(q);
    int inside = 0;
    for (int zc = 0; zc < dims[2] && !inside; ++zc)
        for (int yc = 0; yc < dims[1]; ++yc)
            for (int xc = 0; xc < dims[0]; ++xc) {
                if (!g[(size_t)xc + (size_t)dims[0] * ((size_t)yc + (size_t)dims[1] * zc)]) continue;
                sb::V3 l = sb::qrot(qi, sb::v3(org[0] + (xc + 0.5f) * cell, org[1] + (yc + 0.5f) * cell, org[2] + (zc + 0.5f) * cell) - *at);
                if (l.x > lo.x + 0.05f && l.x < hi.x - 0.05f && l.z > lo.z + 0.05f && l.z < hi.z - 0.05f && l.y > lowest + 0.12f && l.y < hi.y) ++inside;
            }
    free(g);
    gFitInside = inside;
    return inside == 0;
}

// Spawns asked for since the last frame (outside the physics step, like drv::flushSpawns): the spot
// in front of the player, else a little further, nearer or to either side of it.
inline void flush(void* app) {
    int n = gNReq;
    gNReq = 0;
    for (int i = 0; i < n; ++i) {
        const Req& r = gReq[i];
        if (!loadDef(r.cat)) { say("That car could not be read"); continue; }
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
        gThrottle = gSteer = gBrake = 0;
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
        gCars[gSbDrive].car.asleep = false;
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
    if (blocked) up = down = fast = false;
    float str = blocked ? 0.0f : (gRouter.held(BTN_RIGHT) ? 1.0f : 0.0f) - (gRouter.held(BTN_LEFT) ? 1.0f : 0.0f);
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
    float want = 6.5f;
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

// ---- the harness (fp_debug_mod "sb ...") -------------------------------------------------------------
inline const char* debugCommand(const char* cmd) {
    static char out[640];
    out[0] = 0;
    readCatalog();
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
    } else if (!strncmp(cmd, "drive ", 6)) {
        gAuto = sscanf(cmd + 6, "%f %f %f", &gAutoT, &gAutoS, &gAutoB) >= 2;
        snprintf(out, sizeof out, "autopilot %d: throttle %.2f steer %.2f brake %.2f", gAuto, gAutoT, gAutoS, gAutoB);
    } else if (!strcmp(cmd, "auto off")) {
        gAuto = false;
        snprintf(out, sizeof out, "autopilot off");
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
        const Slot& s = gCars[ci >= 0 && ci < kMaxCars ? ci : 0];
        if (s.used) {
            const sb::Car& c = s.car;
            // the fastest node, and how many nodes sit inside the level (last grid)
            int fast = 0, inside = 0;
            float v2max = 0;
            for (int k = 0; k < c.n; ++k) {
                float v2 = c.vx[k] * c.vx[k] + c.vy[k] * c.vy[k] + c.vz[k] * c.vz[k];
                if (v2 > v2max) { v2max = v2; fast = k; }
                int cc[3];
                if (gWorld.cells && gWorld.atP(sb::nodeP(c, k), cc)) ++inside;
            }
            int n = snprintf(out, sizeof out, "car%d at %.2f %.2f %.2f heading %.1f speed %.1f km/h gear %d rpm %.0f bent %d broken %d plastic %.2f m asleep %d grid %.2f step %.2f pose %.2f ms uploads %d driven %d",
                             ci, c.origin.x, c.origin.y, c.origin.z, atan2f(c.fwd.x, c.fwd.z) * 57.29578f, c.speed * 3.6f, c.gear - 1, c.rpm, c.beamsDeformed,
                             c.beamsBroken, c.deformation, c.asleep, gGridMs, gStepMs, gPoseMs, gUploads, gSbDrive == ci);
            if (n > 0 && n < (int)sizeof out)
                snprintf(out + n, sizeof out - n, " vmax %.1f node %d at %.2f %.2f %.2f inside %d", sqrtf(v2max), fast, c.x[fast], c.y[fast], c.z[fast], inside);
        } else {
            snprintf(out, sizeof out, "no car (catalog %d)", gNCat);
        }
    } else if (!strcmp(cmd, "grid")) {
        // the last collision grid: shapes in its box and read, solid cells, and the solid runs in
        // the column under car 0's middle
        const Slot& s = gCars[0];
        int n = snprintf(out, sizeof out, "grid shapes %d read %d solid %d dims %d %d %d org %.2f %.2f %.2f", gGridSeen, gGridRead,
                         gGridSolid, gWorld.dims[0], gWorld.dims[1], gWorld.dims[2], gWorld.org[0], gWorld.org[1], gWorld.org[2]);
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
                    n += snprintf(out + n, sizeof out - n, " dims %d %d %d scale %.3f pos %.2f %.2f %.2f q %.2f %.2f %.2f %.2f box %.1f %.1f %.1f %.1f %.1f %.1f local %.1f %.1f %.1f own %d nocol %d hid %d",
                                  sd[0], sd[1], sd[2], scale, sp.x, sp.y, sp.z, sq.x, sq.y, sq.z, sq.w, box[0], box[1], box[2], box[3], box[4], box[5],
                                  l.x, l.y, l.z, hs < (1 << 16) ? gOwn[hs] : -1, hs < (1 << 16) ? modrt::gNoColShape[hs] : -1, hs < (1 << 16) ? (int)modrt::gHidden[hs] : -1);
                }
            }
        }
    } else {
        snprintf(out, sizeof out, "sb commands: spawn <file> [x y z yaw], drive <t> <s> [b], auto off, enter, boom x y z size, stat");
    }
    LOG("sb %s -> %s", cmd, out);
    return out;
}

}  // namespace sbg

// App::explode (hooked): blasts from the engine (bombs, fire, cars) kick the soft-body cars too.
typedef void (*ExplodeHookFn)(void* app, const Vec3* pos, float size);
ExplodeHookFn o_explode;
void h_explode(void* app, const Vec3* pos, float size) {
    if (pos) sbg::explode(*pos, size);
    o_explode(app, pos, size);
}
