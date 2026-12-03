// BeamNG maps in the running game (included by fp_shim.cpp inside its namespace, before
// softbody_glue.h): a map mod whose mod.json names map.mesh (map/level.bmap, game 40) has it loaded
// when its level loads, drawn by native/bmap_gl.h (the deferred G-buffer after the voxel world, or
// forward with the mesh renderer), and solid: the player's rays (fp_shim.cpp ray(), so standing,
// walls, steps, ceilings and the soft-body cars' spawn search) and the soft-body cars' nodes and tyres
// (bmap_sb.h, per car each frame). The map is never in the engine's scene: nothing the engine
// simulates (its bodies, debris, bombs) meets it, and nothing can damage it.
//
// The file stays mapped (mmap) while the level runs: its textures and meshes are read once for the
// GPU, its collision triangles and terrain every frame. Pause > Map sets the draw distance and the
// detail (bmap_view.txt in the game's files); the harness drives it with fp_debug_mod("bmap ...").
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>

#include "softbody.h"
#include "softbody_gl.h"
#include "bmap.h"
#include "bmap_sb.h"
#include "bmap_gl.h"

namespace sbg { inline void waitStep(); }  // softbody_glue.h: the cars' step on its worker reads the map's terrain

namespace bmapg {

const int kCars = 3;                   // sbg::kMaxCars (softbody_glue.h checks it)
const size_t kMaxFile = 256u << 20;    // tdmod's map/level.bmap limit (mods.h)
const int kScratch = 16384;            // triangles gathered round a car (Grid Map's densest box: ~4,100)

struct State {
    char next[600] = "";   // the mesh of the map mod the menu is starting (FpModWeather), or ""
    char path[600] = "";   // the loaded map's file
    void* mem = nullptr;
    size_t size = 0;
    bmap::Map map;
    bool active = false;
    unsigned gen = 0;      // loads (the renderer uploads once a load)
    char err[160] = "";
};
State g;
pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;  // loads against drawing (GL thread)
sb::MapStore gStore[kCars];
bmap::Tri* gScratch = nullptr;
bool gViewRead = false;

// ---- the player's view settings (Pause > Map: assets/ui/bmapview.lua) ----------------------------
inline bool viewPath(char* out, size_t n) {
    char files[400];
    if (!modFilesDir(files, sizeof files)) return false;
    snprintf(out, n, "%s/bmap_view.txt", files);
    return true;
}
inline void viewRead() {
    if (gViewRead) return;
    gViewRead = true;
    char p[500], t[64] = "";
    if (!viewPath(p, sizeof p) || !tdmod::readFile(p, t, sizeof t)) return;
    float d = 0, k = 0;
    if (sscanf(t, "%f %f", &d, &k) == 2 && d >= 100 && d <= 5000 && k >= 0.25f && k <= 4) {
        bmgl::gView.drawDist = d;
        bmgl::gView.detail = k;
    }
}
inline void viewSet(float dist, float detail) {
    viewRead();
    bmgl::gView.drawDist = dist < 100 ? 100 : (dist > 5000 ? 5000 : dist);
    bmgl::gView.detail = detail < 0.25f ? 0.25f : (detail > 4 ? 4 : detail);
    char p[500], t[64];
    int n = snprintf(t, sizeof t, "%.0f %.2f\n", bmgl::gView.drawDist, bmgl::gView.detail);
    if (viewPath(p, sizeof p)) tdmod::writeFile(p, t, (size_t)n);
}

// ---- loading -------------------------------------------------------------------------------------
inline void unloadLocked() {
    sbg::waitStep();  // not while a car's step reads it
    if (g.active) bmap::release(g.map);
    if (g.mem) munmap(g.mem, g.size);
    g.mem = nullptr;
    g.size = 0;
    g.active = false;
    g.path[0] = 0;
    ++g.gen;
}
inline void unload() {
    pthread_mutex_lock(&gLock);
    bool was = g.active;
    unloadLocked();
    pthread_mutex_unlock(&gLock);
    if (was) LOG("BeamNG map: unloaded");
}

// Maps and reads the .bmap at path (every count and index checked, bmap::read).
inline bool load(const char* path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(g.err, sizeof g.err, "cannot open the map's mesh");
        LOG("BeamNG map %s: cannot open it (errno %d)", path, errno);
        return false;
    }
    struct stat st;
    void* mem = MAP_FAILED;
    size_t size = 0;
    if (fstat(fd, &st) == 0 && st.st_size > 16 && (size_t)st.st_size <= kMaxFile) {
        size = (size_t)st.st_size;
        mem = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    close(fd);
    if (mem == MAP_FAILED) {
        snprintf(g.err, sizeof g.err, "the map's mesh cannot be read");
        LOG("BeamNG map %s: not mapped (%zu bytes)", path, size);
        return false;
    }
    double t0 = nowSec();
    bmap::Map m;
    char err[160] = "";
    if (!bmap::read((const uint8_t*)mem, size, m, err, sizeof err)) {
        munmap(mem, size);
        snprintf(g.err, sizeof g.err, "%s", err);
        LOG("BeamNG map %s: %s", path, err);
        return false;
    }
    double ms = (nowSec() - t0) * 1000.0;
    pthread_mutex_lock(&gLock);
    unloadLocked();
    g.map = m;
    g.mem = mem;
    g.size = size;
    g.active = true;
    g.err[0] = 0;
    snprintf(g.path, sizeof g.path, "%s", path);
    pthread_mutex_unlock(&gLock);
    LOG("BeamNG map %s: %.1f MB checked in %.0f ms: %u instances of %u shapes, %llu triangles at full detail, terrain %u x %u, %u + %u collision triangles",
        path, size / 1e6, ms, m.nInst, m.nShape, (unsigned long long)bmap::trianglesAtFullDetail(m), m.ter.n, m.ter.n, m.col.nLarge, m.col.nTri);
    return true;
}

// FpModWeather: the map mod about to start names a mesh (its full path), or "" for any other map.
inline void setNext(const char* path) { snprintf(g.next, sizeof g.next, "%s", path ? path : ""); }

// drv::applyLevel, at each level load: `mine` when it is the level FpModWeather announced (or its
// restart). Its mesh is loaded, or any other map's dropped.
inline void levelLoaded(bool mine) {
    if (mine && g.next[0]) {
        if (!g.active || strcmp(g.path, g.next)) load(g.next);
    } else if (g.active) {
        unload();
    }
}

// ---- collision -----------------------------------------------------------------------------------
// The nearest map surface along unit d within maxDist (maxDist: none).
inline float ray(Vec3 o, Vec3 d, float maxDist) {
    if (!g.active || !(maxDist > 0)) return maxDist;
    const float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
    return bmap::ray(g.map, oo, dd, maxDist);
}
// Soft-body car slot `slot`: the map's surfaces round it for this frame into w (none without a map).
inline void carWorld(int slot, const sb::Car& c, float dt, sb::World& w) {
    w.map = nullptr;
    if (!g.active || slot < 0 || slot >= kCars) return;
    if (!gScratch) gScratch = (bmap::Tri*)malloc(sizeof(bmap::Tri) * kScratch);
    if (!gScratch) return;
    bmsb::gather(g.map, c, dt, gStore[slot], w, gScratch, kScratch);
}
// Below this the player (respawn) and the soft-body cars (removed) left the world: the engine's
// limit, or under the map's lowest point.
inline float fallLimit(float def) { return g.active ? fminf(def, g.map.lowest - 40.0f) : def; }

// ---- drawing -------------------------------------------------------------------------------------
inline bool gpuHeld() { return bmgl::gGpu.ready || bmgl::gGpu.vao || bmgl::gGpu.failed; }

// After VoxelRenderer::render: the G-buffer is bound with the world in it.
inline void drawDeferred(const void* cam, int w, int h, float fov, const void* stable, const void* old) {
    if (!g.active && !gpuHeld()) return;
    GLint fb = 0, db = GL_NONE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_DRAW_BUFFER0, &db);
    if (!fb || db == GL_NONE) return;  // not the G-buffer
    pthread_mutex_lock(&gLock);
    if (g.active) {
        viewRead();
        const Mat4Ret vp = h_viewProj(cam, w, h, fov);
        bmgl::draw(g.map, g.gen, false, vp.m, (const float*)stable, (const float*)old, nullptr, gSwaps);
    } else {
        bmgl::forget();  // the map went: its GL objects with it, here on the GL thread
    }
    pthread_mutex_unlock(&gLock);
}

// Before the mesh renderer's particles: its scene target is bound, depth and all.
inline void drawForward(const void* vp, const void* light) {
    if (!g.active && !gpuHeld()) return;
    pthread_mutex_lock(&gLock);
    if (g.active) {
        viewRead();
        bmgl::draw(g.map, g.gen, true, (const float*)vp, (const float*)vp, (const float*)vp, (const float*)light, gSwaps);
    } else {
        bmgl::forget();
    }
    pthread_mutex_unlock(&gLock);
}

// ---- the harness: fp_debug_mod("bmap ...") ---------------------------------------------------
inline const char* debugCommand(const char* cmd) {
    static char out[400];
    float a[7];
    if (!strcmp(cmd, "stat")) {
        const bmgl::Stats& s = bmgl::gStats;
        snprintf(out, sizeof out, "map %s gen %u inst %d tris %d draws %d chunks %d tertris %d upload %.0f dist %.0f detail %.2f gpu %d err %s",
                 g.active ? g.path : "none", g.gen, s.inst, s.tris, s.draws, s.chunks, s.terTris, s.uploadMs, bmgl::gView.drawDist, bmgl::gView.detail,
                 bmgl::gGpu.ready ? 1 : 0, g.err[0] ? g.err : "-");
    } else if (!strncmp(cmd, "load ", 5)) {
        bool ok = load(cmd + 5);
        snprintf(out, sizeof out, "%s", ok ? "loaded" : g.err);
    } else if (!strcmp(cmd, "unload")) {
        unload();
        snprintf(out, sizeof out, "unloaded");
    } else if (sscanf(cmd, "view %f %f", &a[0], &a[1]) == 2) {
        viewSet(a[0], a[1]);
        snprintf(out, sizeof out, "dist %.0f detail %.2f", bmgl::gView.drawDist, bmgl::gView.detail);
    } else if (sscanf(cmd, "ray %f %f %f %f %f %f %f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6]) >= 6) {
        float l = sqrtf(a[3] * a[3] + a[4] * a[4] + a[5] * a[5]);
        Vec3 d = {a[3] / l, a[4] / l, a[5] / l};
        float max = a[6] > 0 ? a[6] : 100;
        snprintf(out, sizeof out, "%.3f", ray(Vec3{a[0], a[1], a[2]}, d, max));
    } else if (sscanf(cmd, "ground %f %f", &a[0], &a[1]) == 2) {
        float y = 0, n[3];
        bool ok = g.active && bmap::height(g.map, a[0], a[1], &y, n);
        snprintf(out, sizeof out, ok ? "%.3f" : "none", y);
    } else if (!strcmp(cmd, "spawn")) {
        if (g.active && g.map.nSpawn) {
            const bmap::Spawn& s = g.map.spawn[g.map.defSpawn];
            snprintf(out, sizeof out, "%.2f %.2f %.2f %.3f %s", s.pos[0], s.pos[1], s.pos[2], s.yaw, s.name);
        } else {
            snprintf(out, sizeof out, "none");
        }
    } else {
        snprintf(out, sizeof out, "unknown: stat, load <file>, unload, view <m> <detail>, ray x y z dx dy dz [max], ground x z, spawn");
    }
    LOG("bmap %s -> %s", cmd, out);
    return out;
}

// ---- Pause > Map (assets/ui/bmapview.lua) ----------------------------------------------------
// FpMapView() -> nil without a map, else draw distance (m), detail (0.25 .. 4; the panel offers 0.5, 1, 2)
inline int luaGet(lua_State* L) {
    if (!g.active) { l_pushnil(L); return 1; }
    viewRead();
    l_pushnumber(L, bmgl::gView.drawDist);
    l_pushnumber(L, bmgl::gView.detail);
    return 2;
}
// FpSetMapView(draw distance, detail)
inline int luaSet(lua_State* L) {
    viewSet((float)l_tonumber(L, 1), (float)l_tonumber(L, 2));
    return 0;
}

}  // namespace bmapg
