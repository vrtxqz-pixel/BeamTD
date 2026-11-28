// Obey builder: tdmod_pack.Converter in obey mode - the XML walk, VOX models, voxboxes,
// lights, the standard heightmap terrain, the safety floor and snow (see obey_build.h).
// Memory: each shape's voxels are RLE-encoded as soon as the shape is final; the dense
// grids of the Python exist one at a time (snow and joint lookups decode them again).
#pragma once
#include "obey_mem.h"
#include "obey_zip.h"
#include "obey_xml.h"
#include "obey_png.h"
#include "obey_py.h"
#include "obey_vox.h"
#include "obey_scene.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace obey {

// Cells and model voxels one build may process (about 2^31: piece sides and cell counts stay
// within int). The engine holds about 2 bytes per cell (Vida Hospital, 1.28 billion: 2.5 GB).
const int64_t kLimWork = 2047 * kMib;
const int kGameVersion = 39;
const double kSnowRgb[3] = {0.88, 0.90, 0.93};

// ---- small helpers -------------------------------------------------------------------------
inline uint64_t hashBytes(const void* d, size_t n, uint64_t h = 1469598103934665603ull) {
    const uint8_t* p = (const uint8_t*)d;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
// Open-addressing index over items stored elsewhere (by item number).
struct Index {
    Vec<int32_t> slots;
    Vec<uint64_t> hashes;  // per item
    template <class Eq>
    int find(uint64_t h, Eq eq) const {
        if (!slots.n) return -1;
        size_t mask = slots.n - 1;
        for (size_t at = h & mask; slots[at] >= 0; at = (at + 1) & mask)
            if (hashes[(size_t)slots[at]] == h && eq(slots[at])) return slots[at];
        return -1;
    }
    bool add(uint64_t h) {  // the next item number
        int32_t item = (int32_t)hashes.n;
        if (!hashes.push(h)) return false;
        if (hashes.n * 2 > slots.n) {
            size_t ns = slots.n ? slots.n * 2 : 64;
            slots.release();
            if (!slots.resize(ns)) return false;
            for (size_t i = 0; i < ns; ++i) slots[i] = -1;
            for (size_t i = 0; i < hashes.n; ++i) {
                size_t at = hashes[i] & (ns - 1);
                while (slots[at] >= 0) at = (at + 1) & (ns - 1);
                slots[at] = (int32_t)i;
            }
            return true;
        }
        size_t mask = slots.n - 1, at = h & mask;
        while (slots[at] >= 0) at = (at + 1) & mask;
        slots[at] = item;
        return true;
    }
    void release() { slots.release(); hashes.release(); }
};

// dict(e.attrib), kept after the XML document is freed
struct Attrs {
    int n;
    char** k;
    char** v;
};
inline Attrs* attrsCopy(const XNode* e) {
    Attrs* a = (Attrs*)xcalloc(sizeof(Attrs));
    if (!a) return nullptr;
    a->k = (char**)xcalloc(sizeof(char*) * (size_t)(e->nattrs + 1));
    a->v = (char**)xcalloc(sizeof(char*) * (size_t)(e->nattrs + 1));
    if (!a->k || !a->v) { xfree(a->k); xfree(a->v); xfree(a); return nullptr; }
    for (int i = 0; i < e->nattrs; ++i) {
        a->k[i] = xstrdup(e->attrs[i].key);
        a->v[i] = xstrdup(e->attrs[i].val);
        a->n = i + 1;
        if (!a->k[i] || !a->v[i]) return a;  // caller checks mem().over
    }
    return a;
}
inline void attrsFree(Attrs* a) {
    if (!a) return;
    for (int i = 0; i < a->n; ++i) { xfree(a->k[i]); xfree(a->v[i]); }
    xfree(a->k);
    xfree(a->v);
    xfree(a);
}
inline const char* aget(const Attrs* a, const char* key) {
    for (int i = 0; a && i < a->n; ++i)
        if (a->k[i] && !strcmp(a->k[i], key)) return a->v[i];
    return nullptr;
}
// {k.lower(): v}[word]: the last attribute whose lower-cased name is the ASCII word
inline const char* agetLower(const Attrs* a, const char* word) {
    const char* r = nullptr;
    for (int i = 0; a && i < a->n; ++i)
        if (a->k[i] && lowerEq(a->k[i], word)) r = a->v[i];
    return r;
}
inline bool truthy(const char* s) { return s && *s; }
inline bool isTrue(const char* s) { return s && (!strcmp(s, "true") || !strcmp(s, "1")); }

// Teardown layers: an entity with layer="a" loads only when layer a is on, one with
// layer="-a" only when it is off. active: the layers the level starts with (StartLevel's
// third argument, Options::layers; none by default). Same rule as tdmod_pack.py layer_loaded.
inline bool layerOn(const char* active, Str name) {
    bool on = false;
    pySplit(S(active), [&](Str a) {
        on = a.n == name.n && !memcmp(a.p, name.p, a.n);
        return !on;
    });
    return on;
}
inline bool layerLoaded(const char* spec, const char* active) {
    bool plain = false, loaded = false, off = false;
    pySplit(S(spec), [&](Str tok) {
        if (tok.p[0] == '-') {
            off = layerOn(active, Str{tok.p + 1, tok.n - 1});
            return !off;
        }
        plain = true;
        loaded = loaded || layerOn(active, tok);
        return true;
    });
    return !off && (loaded || !plain);
}

// ---- the converter's state ----------------------------------------------------------------------
enum { kKindNone, kKindProp, kKindBody, kKindVehicle, kKindWheel };

struct PShape {
    double pos[3], R[9];
    int dims[3];
    double scale;
    int pi, body;
    bool ground, floor, unbreakable;
    bool noCollide;  // Teardown's collide="false" (shape flags without Physical)
    double density;  // the header float at +33 (xml_density)
    uint8_t* rle;
    size_t rleLen;
    uint64_t* occ;  // occupancy bits, decoded on demand (voxels_near)
    int scope;      // hole scope (carveHoles)
};
// Teardown's hole material: one volume of hole cells (pushVox, carveHoles)
struct HoleRec {
    uint8_t* cells;  // 1: a hole cell, (dz, dy, dx)
    int dims[3];
    double pos[3], R[9], scale;
    int scope;
    size_t made;  // shapes made before it: the only ones it cuts
};
struct BodyRec {
    double t[3], R[9];
    uint8_t kind;
    bool chassis;
    int vehicle;  // "vehicle" (0 = none)
    int parent;   // "parent" of a wheel (0 = none)
    Attrs* attrs;
};
struct LightRec {
    double t[3], q[4], col[3], R[9];
    bool hasParent;  // inside a <vox>/<voxbox>: its shapes first..last, as for joints
    int first, last;
    int shape;       // resolveLight: the shape it belongs to, -1 none
};
struct RawJoint {
    double t[3], R[9];
    Attrs* attrs;
    bool hasParent;
    int first, last;
};
struct RawRope {
    double ends[2][3];
    int nends;
    Attrs* attrs;
};
struct RawWater {
    double t[3], R[9];
    Attrs* attrs;
    double* verts;  // 2 per vertex
    int nverts;
};
struct RawLoc {
    double t[3], R[9];
    char* tags;
    char* name;
    bool hasName;
    int vehicle, body;
};
struct Issue {
    char* kind;
    char* msg;
    int64_t count;
};
struct TagCount {
    char* tag;
    int64_t count;
};
struct Terrain {
    char* gen;
    char sha[65];
    char* img;
    int w, h;
    double hscale, fx, fz, lo, hi;
    int tiles;
};
struct VoxCache {
    char* name;
    Vox* v;
};
struct HmPal {
    char* kind[7];
    double rgb[7][3];
    int pi;
};
struct VbEntry {  // voxbox_entry: a voxbox's own colour and material
    int mt;
    double rgb[3];
    int pi, idx;
};
struct Tag2 {
    char k[65], v[65];
};
// resolved entities (tdmod_obey.resolve)
struct JointEnt {
    int type, A, B;  // B = -1: none
    double p[3], axis[3];
    bool collide;
    double size, rotStrength, rotSpring, lim[2];
};
struct RopeEnt {
    int A, B;  // -1: none
    double ends[2][3];
    double length;
    int knots;
    double color[4], strength, maxstretch;
};
struct WaterEnt {
    double t[3], R[9], f[5];
    double* verts;
    int nverts;
};
struct LocEnt {
    double t[3], R[9];
    Tag2* tags;
    int ntags;
    char name[65];
};
struct Exhaust {
    double p[3], q[4];
};
struct Vital {
    int body;
    double p[3];
};
struct VPoints {
    int vehicle;
    bool has[4];  // camera, player, exit, propeller
    double pt[4][3];
    Vec<Exhaust> exhaust;
    Vec<Vital> vital;
};

// Spawn mode (spawn_prefab.h): what the mod's scripts look up - each entity's tags and name and
// the <script> it sits in (1-based, 0 = none) - kept beside the build, never written to a scene.
struct EntMeta {
    char* tags;
    char* name;
    int script;
    double scale;  // <light scale>: 0 = a marker the scripts read, not a lamp
    int body;      // the body being walked when it was made (0 = the static world)
};
struct ScriptRec {
    char* file;    // MOD/kvn.lua; nullptr: a <script> without a file (groups entities only)
    Attrs* attrs;  // its attributes (param0="key=value", ...)
    double t[3], R[9];
    int parent;    // the enclosing script (1-based, 0 = none)
};
struct Meta {
    Vec<EntMeta> shapes, bodies, lights, rawJoints, locs;
    Vec<ScriptRec> scripts;
    Vec<int32_t> jointRaw;  // resolved joint -> its raw joint
};
struct Conv {
    Source* src;
    DataPacks* data;       // the player's PC game data for BUILT-IN/ paths, or null
    Vec<char*> dataUsed;   // BUILT-IN/ names found in it (Source.data_used)
    Index dataUsedIdx;
    Progress* prog;
    int step, gstep;
    double cell;
    Vec<VoxCache> vox;
    Index voxIdx;
    Vec<uint8_t*> palettes;
    Index palIdx;  // vox palettes by bytes (pal_shared)
    Vec<int32_t> palIdxPi;
    Vec<PShape> shapes;
    Vec<LightRec> lights;
    Vec<Issue> issues;
    Index issueIdx;
    Vec<TagCount> counts;
    Index countIdx;
    double bounds[2][3];
    int64_t work;
    int64_t nodes;
    bool hasSpawn;
    const char* layers;  // Options::layers
    // Teardown's hole material (pushVox, carveHoles); scope 0 is the world, each <body>,
    // <vehicle>, <wheel> and prop <vox> starts its own
    Vec<HoleRec> holes;
    int holeScope, scopes;
    bool holeDone;  // carveHoles ran on holes: the report's "holes" is not null
    int64_t holeVolumes, holeRemoved, holeEmptied;
    double spawnPos[3], spawnR[9];
    Vec<BodyRec> bodies;
    int curBody;
    bool curUnbreakable;
    bool curNoCollide;  // the shape element being built has collide="false"
    XAttr* props;       // Teardown's group properties in scope, in order (inheritProps); keys owned by the
    int nProps;         // walk level that added them
    Attrs* env;
    Vec<Terrain> terrain;
    Vec<HmPal> hmPi;
    int floorPi, vbPi, vbUsed;
    Vec<VbEntry> vbEntries;
    bool hasFloor;
    double floorTop, floorThick, floorBounds[4];
    int floorTiles;
    int groundShapes;
    Vec<RawJoint> rawJoints;
    Vec<RawRope> rawRopes;
    Vec<RawWater> rawWaters;
    Vec<RawLoc> rawLocs;
    bool hasParentShapes;
    int psFirst, psLast;
    int curVehicle;
    // resolve
    Vec<JointEnt> joints;
    Vec<RopeEnt> ropes;
    Vec<WaterEnt> waters;
    Vec<LocEnt> locs;
    Vec<VPoints> vpoints;
    // snow report
    bool snowRan;
    int64_t snowVoxels, snowTouched, snowTilted, snowExtended;
    struct Reused {
        int pi, idx;
        int64_t n;
    };
    Vec<Reused> snowReused;
    int64_t obeyCounts[7];  // vehicles wheels joints ropes waters locations loose
    Err* err;  // the build's error (fatal ones propagate)
    Meta* meta;     // spawn mode only (nullptr for maps)
    int curScript;  // the <script> being walked (1-based, 0 = none)
    bool prefab;    // spawn mode: no safety floor
};

inline bool oom(Err& e) { return fatal(e, "out of memory"); }

inline bool issue(Conv& c, const char* kind, const char* msg) {
    uint64_t h = hashBytes(msg, strlen(msg), hashBytes(kind, strlen(kind) + 1));
    int i = c.issueIdx.find(h, [&](int k) { return !strcmp(c.issues[(size_t)k].kind, kind) && !strcmp(c.issues[(size_t)k].msg, msg); });
    if (i >= 0) {
        c.issues[(size_t)i].count++;
        return true;
    }
    Issue is{xstrdup(kind), xstrdup(msg), 1};
    if (!is.kind || !is.msg || !c.issues.push(is) || !c.issueIdx.add(h)) { xfree(is.kind); xfree(is.msg); return false; }
    return true;
}
inline bool issuef(Conv& c, const char* kind, const char* fmt, ...) {
    char buf[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    return issue(c, kind, buf);
}
// self.issues[key] = n (sets, not adds)
inline bool countTag(Conv& c, const char* tag) {
    uint64_t h = hashBytes(tag, strlen(tag));
    int i = c.countIdx.find(h, [&](int k) { return !strcmp(c.counts[(size_t)k].tag, tag); });
    if (i >= 0) { c.counts[(size_t)i].count++; return true; }
    TagCount t{xstrdup(tag), 1};
    if (!t.tag || !c.counts.push(t) || !c.countIdx.add(h)) { xfree(t.tag); return false; }
    return true;
}

// ---- palettes ------------------------------------------------------------------------------
inline int tdMaterial(int i) {
    static const int rows[][3] = {{1, 8, 1}, {9, 24, 9}, {25, 40, 8}, {41, 56, 7}, {57, 72, 2}, {73, 104, 3}, {105, 120, 4},
                                  {121, 136, 5}, {137, 152, 6}, {153, 168, 10}, {169, 176, 11}, {177, 184, 12}, {185, 192, 13},
                                  {225, 240, 14}};
    for (auto& r : rows)
        if (r[0] <= i && i <= r[1]) return r[2];
    return 4;
}
inline uint8_t* newPalette() {
    uint8_t* p = (uint8_t*)xmalloc((size_t)tpl::kPaletteSize);
    if (p) memcpy(p, tpl::kPalette, (size_t)tpl::kPaletteSize);
    return p;
}
inline bool rgbaPalette(const Vox* v, uint8_t* pal, Err& e) {
    for (int i = 1; i < 256; ++i) {
        const VMat& m = v->mats[i];
        bool glass = vsIs(m.type, "_glass"), emit = vsIs(m.type, "_emit");
        double alpha = 1.0, em = 0.0;
        if (glass) {
            double x = 0.5;
            if (!m.alpha.set || pyFloat(Str{m.alpha.p, m.alpha.n}, &x)) alpha = pyMax(0.15, pyMin(0.8, 1 - x));
        }
        if (emit) {
            double a = 1.0, f = 1.0;
            bool ok = !m.emit.set || pyFloat(Str{m.emit.p, m.emit.n}, &a);
            ok = ok && (!m.flux.set || pyFloat(Str{m.flux.p, m.flux.n}, &f));
            if (ok) em = pyMin(8.0, a * pyMax(1.0, f));
        }
        double rgb[3];
        for (int k = 0; k < 3; ++k) rgb[k] = (double)v->rgba[(i - 1) * 4 + k] / 255;
        int mt = tdMaterial(i);
        if (mt == 1 && !glass) alpha = 0.5;
        if (!makeMaterial(rgb, alpha, em, mt, pal + i * 34, e)) return false;
    }
    memset(pal, 0, 34);
    return true;
}
inline bool addPalette(Conv& c, uint8_t* pal, const char* fatalMsg, int* pi) {
    if ((int)c.palettes.n >= kMaxPalettes) { xfree(pal); return fatal(*c.err, fatalMsg, kMaxPalettes); }
    if (!c.palettes.push(pal)) { xfree(pal); return oom(*c.err); }
    *pi = (int)c.palettes.n - 1;
    return true;
}

// ---- shapes ---------------------------------------------------------------------------------
inline void boxCorners(const double* pos, const double* R, const int* dims, double scale, double* lo, double* hi, bool init) {
    if (init) for (int i = 0; i < 3; ++i) { lo[i] = INFINITY; hi[i] = -INFINITY; }
    for (int k = 0; k < 8; ++k) {
        double q[3], pp[3];
        for (int i = 0; i < 3; ++i) q[i] = (k >> i) & 1 ? dims[i] * scale : 0.0;
        mv3(R, q, pp);
        add3(pos, pp, pp);
        for (int i = 0; i < 3; ++i) {
            lo[i] = pyMin(lo[i], pp[i]);
            hi[i] = pyMax(hi[i], pp[i]);
        }
    }
}
// push(): rle is taken over
inline bool pushShape(Conv& c, uint8_t* rle, size_t rleLen, const int* dims, const double* pos, const double* R, int pi, double scale,
                      bool ground = false, bool isFloor = false, double density = 1.0) {
    if ((int)c.shapes.n >= kMaxShapes) {
        xfree(rle);
        return fatal(*c.err, "scene shape limit of %d exceeded: use a coarser --voxel size or a smaller map", kMaxShapes);
    }
    PShape s;
    memcpy(s.pos, pos, sizeof s.pos);
    memcpy(s.R, R, sizeof s.R);
    memcpy(s.dims, dims, sizeof s.dims);
    s.scale = scale;
    s.pi = pi;
    s.body = c.curBody;
    s.ground = ground;
    s.floor = isFloor;
    s.unbreakable = c.curUnbreakable;
    s.noCollide = c.curNoCollide;
    s.density = density;
    s.rle = rle;
    s.rleLen = rleLen;
    s.occ = nullptr;
    s.scope = c.holeScope;
    if (!c.shapes.push(s)) { xfree(rle); return oom(*c.err); }
    boxCorners(pos, R, dims, scale, c.bounds[0], c.bounds[1], false);
    return true;
}
// push() of a dense (dz, dy, dx) grid
inline bool pushDense(Conv& c, const uint8_t* d, const int* dims, const double* pos, const double* R, int pi, double scale,
                      bool ground = false, double density = 1.0) {
    uint8_t* rle;
    size_t n;
    if (!rleEncode(d, (size_t)dims[0] * dims[1] * dims[2], &rle, &n)) return oom(*c.err);
    return pushShape(c, rle, n, dims, pos, R, pi, scale, ground, false, density);
}

// push_vox(): a shape drawn with a .vox palette. Palette index 255 is Teardown's hole material,
// and brush="hole" (hole) makes the whole volume one: those voxels are never solid, and
// carveHoles cuts what they cover out of the shapes of their scope made before them, as PC
// Teardown does when a map loads (door and window models open the walls built before them;
// the frame, window or prop door that follows stays whole). Clears the hole voxels of d.
const int kHoleIndex = 255;
inline bool pushVox(Conv& c, uint8_t* d, const int* dims, const double* pos, const double* R, int pi, double scale,
                    double density, bool hole) {
    size_t n = (size_t)dims[0] * dims[1] * dims[2];
    bool any = false, solid = false;
    for (size_t k = 0; k < n && !any; ++k) any = hole ? d[k] != 0 : d[k] == kHoleIndex;
    if (any) {
        if ((int)c.holes.n >= kMaxShapes) return fatal(*c.err, "scene hole limit of %d exceeded", kMaxShapes);
        HoleRec h;
        // a volume that is hole throughout (a brush="hole" box, or a piece of a big one) keeps no cells
        bool full = hole;
        for (size_t k = 0; k < n && full; ++k) full = d[k] != 0;
        h.cells = full ? nullptr : (uint8_t*)xmalloc(n);
        if (!full && !h.cells) return oom(*c.err);
        for (size_t k = 0; k < n; ++k) {
            bool cut = hole ? d[k] != 0 : d[k] == kHoleIndex;
            if (h.cells) h.cells[k] = cut;
            if (cut) d[k] = 0;
        }
        memcpy(h.dims, dims, sizeof h.dims);
        memcpy(h.pos, pos, sizeof h.pos);
        memcpy(h.R, R, sizeof h.R);
        h.scale = scale;
        h.scope = c.holeScope;
        h.made = c.shapes.n;
        if (!c.holes.push(h)) { xfree(h.cells); return oom(*c.err); }
    }
    for (size_t k = 0; k < n && !solid; ++k) solid = d[k] != 0;
    return !solid || pushDense(c, d, dims, pos, R, pi, scale, false, density);
}

// carve_holes(): every voxel of a shape made before a hole, in its scope, whose centre lies in one of the hole's
// cells is removed; shapes left empty are dropped (joints keep their own shapes). The same
// arithmetic as tdmod_pack.py, voxel by voxel; which pairs are looked at does not matter.
inline bool carveHoles(Conv& c) {
    if (!c.holes.n) return true;
    Err& e = *c.err;
    size_t ns = c.shapes.n, nh = c.holes.n;
    double* hb = (double*)xmalloc(sizeof(double) * 6 * (nh ? nh : 1));
    uint8_t* d = nullptr;
    size_t dCap = 0;
    bool ok = hb != nullptr || oom(e);
    for (size_t h = 0; ok && h < nh; ++h) boxCorners(c.holes[h].pos, c.holes[h].R, c.holes[h].dims, c.holes[h].scale, hb + 6 * h, hb + 6 * h + 3, true);
    int64_t removed = 0;
    for (size_t i = 0; ok && i < ns; ++i) {
        PShape& sh = c.shapes[i];
        double slo[3], shi[3];
        boxCorners(sh.pos, sh.R, sh.dims, sh.scale, slo, shi, true);
        size_t n = (size_t)sh.dims[0] * sh.dims[1] * sh.dims[2];
        bool decoded = false, changed = false;
        for (size_t h = 0; ok && h < nh; ++h) {
            const HoleRec& H = c.holes[h];
            const double *lo = hb + 6 * h, *hi = lo + 3;
            if (i >= H.made || H.scope != sh.scope || shi[0] < lo[0] || slo[0] > hi[0] || shi[1] < lo[1] || slo[1] > hi[1] || shi[2] < lo[2] || slo[2] > hi[2])
                continue;
            // the part of the shape's grid that can hold centres in the hole's box (one cell spare)
            const double *R = sh.R, *p = sh.pos, *HR = H.R, *hp = H.pos;
            double t = sh.scale, hs = H.scale, mn[3] = {INFINITY, INFINITY, INFINITY}, mx[3] = {-INFINITY, -INFINITY, -INFINITY};
            for (int k = 0; k < 8; ++k) {
                double q[3] = {(k & 4) ? hi[0] : lo[0], (k & 2) ? hi[1] : lo[1], (k & 1) ? hi[2] : lo[2]};
                for (int a = 0; a < 3; ++a) {
                    double v = (R[a] * (q[0] - p[0]) + R[3 + a] * (q[1] - p[1]) + R[6 + a] * (q[2] - p[2])) / t;
                    mn[a] = v < mn[a] ? v : mn[a];
                    mx[a] = v > mx[a] ? v : mx[a];
                }
            }
            int64_t r0[3], r1[3];
            bool empty = false;
            for (int a = 0; a < 3; ++a) {
                double f0 = floor(mn[a]) - 1, f1 = ceil(mx[a]) + 1;
                r0[a] = f0 < 0 ? 0 : f0 > sh.dims[a] ? sh.dims[a] : (int64_t)f0;
                r1[a] = f1 > sh.dims[a] ? sh.dims[a] : f1 < 0 ? 0 : (int64_t)f1;
                empty = empty || r1[a] <= r0[a];
            }
            if (empty) continue;
            if (!decoded) {
                if (n > dCap) {
                    xfree(d);
                    d = (uint8_t*)xmalloc(n);
                    dCap = d ? n : 0;
                    if (!d) { ok = oom(e); break; }
                }
                rleDecode(sh.rle, sh.rleLen, d);
                decoded = true;
            }
            const int64_t dx = sh.dims[0], dy = sh.dims[1];
            const int64_t hd0 = H.dims[0], hd1 = H.dims[1], hd2 = H.dims[2];
            for (int64_t z = r0[2]; z < r1[2]; ++z)
                for (int64_t y = r0[1]; y < r1[1]; ++y)
                    for (int64_t x = r0[0]; x < r1[0]; ++x) {
                        uint8_t& v = d[(size_t)((z * dy + y) * dx + x)];
                        if (!v) continue;
                        double cx = ((double)x + 0.5) * t, cy = ((double)y + 0.5) * t, cz = ((double)z + 0.5) * t;
                        double wx = (p[0] + (R[0] * cx + R[1] * cy + R[2] * cz)) - hp[0];
                        double wy = (p[1] + (R[3] * cx + R[4] * cy + R[5] * cz)) - hp[1];
                        double wz = (p[2] + (R[6] * cx + R[7] * cy + R[8] * cz)) - hp[2];
                        double fx = floor((HR[0] * wx + HR[3] * wy + HR[6] * wz) / hs);
                        double fy = floor((HR[1] * wx + HR[4] * wy + HR[7] * wz) / hs);
                        double fz = floor((HR[2] * wx + HR[5] * wy + HR[8] * wz) / hs);
                        if (!(fx >= 0 && fx < hd0 && fy >= 0 && fy < hd1 && fz >= 0 && fz < hd2)) continue;
                        if (H.cells && !H.cells[(size_t)((((int64_t)fz * hd1) + (int64_t)fy) * hd0 + (int64_t)fx)]) continue;
                        v = 0;
                        ++removed;
                        changed = true;
                    }
            if (cancelled(c.prog)) ok = cancelErr(e);
        }
        if (ok && changed) {
            uint8_t* rle;
            size_t rn;
            if (!rleEncode(d, n, &rle, &rn)) { ok = oom(e); break; }
            xfree(sh.rle);
            sh.rle = rle;
            sh.rleLen = rn;
            xfree(sh.occ);
            sh.occ = nullptr;
        }
    }
    xfree(d);
    xfree(hb);
    // drop the shapes left empty; joints keep pointing at their own shapes
    size_t keep = 0, dropped = 0;
    int* before = ok ? (int*)xmalloc(sizeof(int) * (ns + 1)) : nullptr;
    if (ok && !before) ok = oom(e);
    for (size_t i = 0; ok && i < ns; ++i) {
        before[i] = (int)keep;
        PShape& sh = c.shapes[i];
        bool any = false;
        for (size_t k = 1; k < sh.rleLen && !any; k += 2) any = sh.rle[k] != 0;
        if (!any) {
            xfree(sh.rle);
            xfree(sh.occ);
            ++dropped;
            continue;
        }
        c.shapes[keep++] = sh;
    }
    if (ok) {
        before[ns] = (int)keep;
        c.shapes.n = keep;
        for (size_t j = 0; dropped && j < c.rawJoints.n; ++j)
            if (c.rawJoints[j].hasParent) {
                c.rawJoints[j].first = before[c.rawJoints[j].first];
                c.rawJoints[j].last = before[c.rawJoints[j].last];
            }
        for (size_t j = 0; dropped && j < c.lights.n; ++j)
            if (c.lights[j].hasParent) {
                c.lights[j].first = before[c.lights[j].first];
                c.lights[j].last = before[c.lights[j].last];
            }
    }
    xfree(before);
    c.holeDone = true;
    c.holeVolumes = (int64_t)nh;
    c.holeRemoved = removed;
    c.holeEmptied = (int64_t)dropped;
    for (size_t h = 0; h < nh; ++h) xfree(c.holes[h].cells);
    c.holes.n = 0;
    return ok;
}
// xml_density: a shape's density attribute (mass per voxel, 1 by default); not positive: 1
inline bool xmlDensity(const XNode* el, double* d, Err& e) {
    if (!nums(xattr(el, "density"), 1, 1.0, d, e)) return false;
    if (!(*d > 0)) *d = 1.0;
    return true;
}

// Source.read: only a missing entry is a ConvertError; zipfile's errors (bad CRC, sizes,
// streams) are crashes in Python, so they end the build here too. A BUILT-IN/ name the mod does
// not hold comes from the player's data packs, counted against this build's read budget.
inline bool readEntry(Conv& c, const char* name, Bytes& out, Err& e) {
    out.release();
    if (c.data && !strncmp(name, "BUILT-IN/", 9) && sourceFind(*c.src, name) < 0) {
        int pack = -1, idx = dataFind(*c.data, name + 9, &pack);
        if (idx >= 0) {
            bool ok = sourceRead(c.data->src[pack], idx, out, e);
            if (ok) {
                c.src->readTotal += out.n;
                if (c.src->readTotal > kLimTotalRead) ok = fatal(e, "read budget of 768 MiB exceeded");
            }
            if (!ok) {
                out.release();
                e.fatal = true;
            }
            return ok;
        }
    }
    if (!sourceReadName(*c.src, name, out, e)) {
        out.release();
        if (mem().over || strncmp(e.msg, "missing file ", 13)) e.fatal = true;
        return false;
    }
    return true;
}

// vox_source(name)
inline Vox* voxSource(Conv& c, const char* name, Err& e) {
    uint64_t h = hashBytes(name, strlen(name));
    int i = c.voxIdx.find(h, [&](int k) { return !strcmp(c.vox[(size_t)k].name, name); });
    if (i >= 0) return c.vox[(size_t)i].v;
    Bytes b;
    if (!readEntry(c, name, b, e)) return nullptr;
    Vox* v = parseVox(b.p, b.n, e, c.prog);
    b.release();
    if (!v) { if (mem().over || e.cancelled) e.fatal = true; return nullptr; }
    uint8_t* pal = newPalette();
    if (!pal) { voxFree(v); oom(e); return nullptr; }
    if (!rgbaPalette(v, pal, e)) { xfree(pal); voxFree(v); return nullptr; }
    uint64_t ph = hashBytes(pal, (size_t)tpl::kPaletteSize);
    int k = c.palIdx.find(ph, [&](int j) { return !memcmp(c.palettes[(size_t)c.palIdxPi[(size_t)j]], pal, (size_t)tpl::kPaletteSize); });
    int pi;
    if (k >= 0) {
        pi = c.palIdxPi[(size_t)k];
        xfree(pal);
    } else {
        if (!addPalette(c, pal, "palette limit of %d exceeded", &pi)) { voxFree(v); e = *c.err; return nullptr; }
        if (!c.palIdxPi.push(pi) || !c.palIdx.add(ph)) { voxFree(v); oom(e); return nullptr; }
    }
    v->pi = pi;
    if (v->frozen && !issue(c, "approximation", "VOX animation frozen at first frame")) { voxFree(v); oom(e); return nullptr; }
    VoxCache vc{xstrdup(name), v};
    if (!vc.name || !c.vox.push(vc) || !c.voxIdx.add(h)) { xfree(vc.name); voxFree(v); oom(e); return nullptr; }
    return v;
}

// Source.builtin: BUILT-IN/<rest> from the player's data packs: "BUILT-IN/" + the cleaned rest
// in out, or false (none holds it, or no packs).
inline bool builtinRef(Conv& c, const char* rest, char* out, size_t n, Err& e) {
    if (!c.data) return false;
    size_t rl = strlen(rest);
    char* clean = (char*)xmalloc(rl + 1);
    if (!clean) return oom(e);
    Err ignore = Err();
    int pack = -1;
    bool ok = cleanPath(rest, clean, rl + 1, ignore) && 9 + strlen(clean) < n && dataFind(*c.data, clean, &pack) >= 0;
    if (ok) {
        snprintf(out, n, "BUILT-IN/%s", clean);
        uint64_t h = hashBytes(out, strlen(out));
        if (c.dataUsedIdx.find(h, [&](int k) { return !strcmp(c.dataUsed[(size_t)k], out); }) < 0) {
            char* s = xstrdup(out);
            if (!s || !c.dataUsed.push(s) || !c.dataUsedIdx.add(h)) {
                xfree(s);
                xfree(clean);
                return oom(e);
            }
        }
    }
    xfree(clean);
    return ok;
}

inline bool resolveRef(Conv& c, const char* ref, const char* ctx, const char* ld, const char* md, char* out, size_t n, Err& e) {
    // Teardown's own files: only the player's imported data has them (tdmod_pack.py Source.resolve)
    if (ref && !strncasecmp(ref, "BUILT-IN/", 9)) {
        if (builtinRef(c, ref + 9, out, n, e)) return true;
        if (mem().over) { e.fatal = true; return false; }
        return fail(e, "missing asset (probably desktop game data): %s", ref);
    }
    if (ref && *ref && strncmp(ref, "LEVEL/", 6) && strncmp(ref, "MOD/", 4) && !strncmp(ctx, "BUILT-IN/", 9) && strrchr(ctx, '/')) {
        // in a file of Teardown's own data: next to it, then from the data root
        size_t pl = (size_t)(strrchr(ctx, '/') - ctx) + 1 - 9, rl = strlen(ref);
        char* cand = (char*)xmalloc(pl + rl + 1);
        if (!cand) return oom(e);
        memcpy(cand, ctx + 9, pl);
        memcpy(cand + pl, ref, rl + 1);
        bool ok = builtinRef(c, cand, out, n, e) || builtinRef(c, ref, out, n, e);
        xfree(cand);
        if (ok) return true;
        if (mem().over) { e.fatal = true; return false; }
        return fail(e, "missing asset (probably desktop game data): %s", ref);
    }
    if (!sourceResolve(*c.src, ref, ctx, ld, md, out, n, e)) {
        if (mem().over) e.fatal = true;
        return false;
    }
    return true;
}

// convert_vox
inline bool convertVox(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                       Err& e) {
    char ref[1024];
    if (!resolveRef(c, xattr(el, "file"), ctx, ld, md, ref, sizeof ref, e)) return false;
    Vox* v = voxSource(c, ref, e);
    if (!v) return false;
    const char* name = xattr(el, "object");
    Vec<VInst> ins;
    Vec<Orient> ori;
    bool ok = voxInstances(v, name, ins, e);
    if (!ok && mem().over) e.fatal = true;
    for (size_t k = 0; ok && k < ins.n; ++k) {
        const VModel* m = voxModel(v, ins[k].model, e);
        Orient o;
        ok = m && oriented(*m, ins[k], o, e) && (ori.push(o) || oom(e));
    }
    PyNum pivot[3] = {pnI(0), pnI(0), pnI(0)};
    if (ok && name && *name && ori.n) {
        // A named object stands on the box its voxels fill, not the model's declared size: the
        // Boeing 737's cockpit shell (127 wide, 96 filled) and tail fin then sit on the centre line.
        PyNum lo[3], hi[3];
        bool any = false;
        for (size_t k = 0; ok && k < ins.n; ++k) {
            const VModel* m = voxModel(v, ins[k].model, e);
            if (!m) { ok = false; break; }
            if (m->count == 0) continue;
            int64_t mn[3], mx[3];
            if (!voxExtent(*m, ori[k], mn, mx, e, c.prog)) { ok = false; break; }
            for (int i = 0; i < 3; ++i) {
                PyNum a = pnAdd(ori[k].corner[i], pnI(mn[i])), b = pnAdd(ori[k].corner[i], pnI(mx[i] + 1));
                if (!any) { lo[i] = a; hi[i] = b; continue; }
                if (pnLess(a, lo[i])) lo[i] = a;
                if (pnLess(hi[i], b)) hi[i] = b;
            }
            any = true;
        }
        if (ok && any) {
            // -(lo + hi) / 2 negates first: an int 0 stays +0.0
            pivot[0] = pnF(pnNeg(pnAdd(lo[0], hi[0])).f() / 2);
            pivot[1] = pnNeg(lo[1]);
            pivot[2] = pnF(pnNeg(pnAdd(lo[2], hi[2])).f() / 2);
        }
    }
    double sc = 1.0;
    const char* scs = xattr(el, "scale");
    if (ok && scs && !pyFloat(scs, &sc)) {
        char rep[200];
        pyRepr(scs, rep, sizeof rep);
        ok = fatal(e, "could not convert string to float: %s", rep);
    }
    if (ok && !(0 < sc && sc <= 100)) ok = fail(e, "unsupported VOX scale");
    for (size_t k = 0; ok && k < ins.n; ++k) {
        const VModel* m = voxModel(v, ins[k].model, e);
        if (!m) { ok = false; break; }
        // over the budget the model is left out (an issue), as big volumes are: the rest still builds
        if (c.work + m->count > kLimWork) { ok = fail(e, "conversion work budget exceeded"); break; }
        c.work += m->count;
        Dense g;
        bool empty;
        if (!voxGeometry(*m, ori[k], c.step, g, &empty, e, c.prog)) { ok = false; break; }
        if (empty) continue;
        double local[3], pos[3];
        for (int i = 0; i < 3; ++i) local[i] = pnAdd(pnAdd(ori[k].corner[i], pivot[i]), pnI(g.offset[i])).f() * 0.1 * sc;
        mv3(R, local, pos);
        add3(t, pos, pos);
        double dens;
        if (!xmlDensity(el, &dens, e)) { xfree(g.d); ok = false; break; }
        ok = pushVox(c, g.d, g.dims, pos, R, v->pi, c.step * 0.1 * sc, dens, false);
        xfree(g.d);
        if (!ok) e = *c.err;
        if (cancelled(c.prog)) { ok = cancelErr(e); break; }
    }
    ins.release();
    ori.release();
    return ok;
}

// voxbox_entry: (palette, index) of an unbrushed voxbox's or voxagon's own colour and material,
// palettes of 255 entries shared in order of first use. No colour: white; no known material: plaster.
inline bool voxboxEntry(Conv& c, const XNode* el, int* pi, int* idx, Err& e) {
    static const char* const names[] = {"glass", "wood", "masonry", "plaster", "metal", "heavymetal", "rock",
                                        "dirt", "foliage", "plastic", "hardmetal", "hardmasonry", "ice"};
    const char* mat = xattr(el, "material");
    int mt = 0;
    for (int j = 0; mat && j < 13 && !mt; ++j)
        if (!strcmp(mat, names[j])) mt = j + 1;
    if (!mt) {
        mt = 4;
        if (!issue(c, "approximation", "voxbox without a known material is plaster")) return oom(e);
    }
    double rgb[3];
    if (!nums(xattr(el, "color"), 3, 1.0, rgb, e)) return false;
    for (int k = 0; k < 3; ++k) rgb[k] = pyMin(1.0, pyMax(0.0, rgb[k]));
    for (size_t i = 0; i < c.vbEntries.n; ++i) {
        const VbEntry& v = c.vbEntries[i];
        if (v.mt == mt && v.rgb[0] == rgb[0] && v.rgb[1] == rgb[1] && v.rgb[2] == rgb[2]) {
            *pi = v.pi;
            *idx = v.idx;
            return true;
        }
    }
    if (c.vbPi < 0 || c.vbUsed == 255) {
        uint8_t* p = newPalette();
        if (!p) return oom(e);
        if (!addPalette(c, p, "palette limit of %d exceeded", &c.vbPi)) { e = *c.err; return false; }
        c.vbUsed = 0;
    }
    int k = ++c.vbUsed;
    if (!makeMaterial(rgb, mt == 1 ? 0.5 : 1.0, 0.0, mt, c.palettes[(size_t)c.vbPi] + k * 34, e)) return false;
    VbEntry ne;
    ne.mt = mt;
    memcpy(ne.rgb, rgb, sizeof ne.rgb);
    ne.pi = c.vbPi;
    ne.idx = k;
    if (!c.vbEntries.push(ne)) return oom(e);
    *pi = ne.pi;
    *idx = k;
    return true;
}

// brush(): a voxbox's or voxagon's brush as an oriented grid, and its palette
inline bool brushGrid(Conv& c, const XNode* el, const char* ctx, const char* ld, const char* md, const char* what, Dense& g, int* pi,
                      Err& e) {
    char name[1024];
    if (!resolveRef(c, xattr(el, "brush"), ctx, ld, md, name, sizeof name, e)) return false;
    Vox* v = voxSource(c, name, e);
    if (!v) return false;
    Vec<VInst> ii;
    if (!voxInstances(v, xattr(el, "object"), ii, e)) { ii.release(); if (mem().over) e.fatal = true; return false; }
    if (ii.n != 1) { ii.release(); return fail(e, "multi-model %s brush is not supported", what); }
    const VModel* m = voxModel(v, ii[0].model, e);
    Orient o;
    bool ok = m && oriented(*m, ii[0], o, e);
    ii.release();
    if (!ok) return false;
    bool empty;
    if (!voxGeometry(*m, o, 1, g, &empty, e)) return false;
    if (empty) return fail(e, "empty %s brush", what);
    *pi = v->pi;
    return true;
}
// the brush repeated over a (dz, dy, dx) grid from its corner, every step-th brush voxel; off:
// where the grid starts in the whole volume (a piece of one, chunks())
inline void tileBrush(const Dense& g, const int* dims, int step, uint8_t* d, const int* off = nullptr) {
    static const int zero[3] = {0, 0, 0};
    if (!off) off = zero;
    int bx = g.dims[0], by = g.dims[1], bz = g.dims[2];
    for (int z = 0; z < dims[2]; ++z)
        for (int y = 0; y < dims[1]; ++y) {
            int64_t zs = ((int64_t)(off[2] + z) * step) % bz, ys = ((int64_t)(off[1] + y) * step) % by;
            for (int x = 0; x < dims[0]; ++x)
                d[((size_t)z * dims[1] + y) * dims[0] + x] = g.d[((size_t)zs * by + ys) * bx + ((int64_t)(off[0] + x) * step) % bx];
        }
}

// chunks(): a voxbox, voxagon or built-in voxscript shape of more than kLimDense cells is built
// in pieces of at most kChunk cells a side (z, y, x order), within the work budget; the game
// makes it one shape. fn(o, d) gets each piece's start and size.
const int kChunk = 256;
const double kLimVoxboxSide = 100000;  // voxels; a longer voxbox side is refused as invalid
template <class F>
inline bool forChunks(const int* dims, F fn) {
    if ((int64_t)dims[0] * dims[1] * dims[2] <= kLimDense) {
        static const int zero[3] = {0, 0, 0};
        return fn(zero, dims);
    }
    for (int z0 = 0; z0 < dims[2]; z0 += kChunk)
        for (int y0 = 0; y0 < dims[1]; y0 += kChunk)
            for (int x0 = 0; x0 < dims[0]; x0 += kChunk) {
                int o[3] = {x0, y0, z0};
                int d[3] = {dims[0] - x0 < kChunk ? dims[0] - x0 : kChunk, dims[1] - y0 < kChunk ? dims[1] - y0 : kChunk,
                            dims[2] - z0 < kChunk ? dims[2] - z0 : kChunk};
                if (!fn(o, d)) return false;
            }
    return true;
}
// where a piece starts: t itself for the first, else t + R * (o * cell)
inline void chunkPos(const double* t, const double* R, const int* o, double cell, double* at) {
    if (!o[0] && !o[1] && !o[2]) { memcpy(at, t, 3 * sizeof(double)); return; }
    double v[3] = {o[0] * cell, o[1] * cell, o[2] * cell}, w[3];
    mv3(R, v, w);
    add3(t, w, at);
}
// big_work(): counts vol cells of work; a volume over kLimDense cells is left out when it would
// take the build past its work budget
inline bool bigWork(Conv& c, int64_t vol, const char* what, Err& e) {
    if (vol > kLimDense && c.work + vol > kLimWork) return fail(e, "%s too large for the build's work budget", what);
    c.work += vol;
    return true;
}

// convert_box
inline bool convertBox(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                       Err& e) {
    double size[3];
    if (!nums(xattr(el, "size"), 3, 0.0, size, e)) return false;
    for (int i = 0; i < 3; ++i)
        if (size[i] < 0 || size[i] > kLimVoxboxSide) return fail(e, "invalid voxbox dimensions");
    int64_t isz[3] = {(int64_t)size[0], (int64_t)size[1], (int64_t)size[2]};
    if (isz[0] < 1 || isz[1] < 1 || isz[2] < 1) return true;
    int dims[3];
    for (int i = 0; i < 3; ++i) dims[i] = (int)-floordiv(-isz[i], c.step);
    if (!bigWork(c, (int64_t)dims[0] * dims[1] * dims[2], "voxbox", e)) return false;
    double cell = c.step * 0.1;
    int pi = 0, idx = 0;
    const char* brush = xattr(el, "brush");
    bool brushed = truthy(brush), hole = brushed && !strcmp(brush, "hole");  // Teardown's built-in hole brush
    Dense g;
    g.d = nullptr;
    if (brushed && !hole) {
        if (!brushGrid(c, el, ctx, ld, md, "voxbox", g, &pi, e)) return false;
        if (!issue(c, "approximation", "voxbox brushes are tiled; desktop stretch/offset semantics are not reproduced")) { xfree(g.d); return oom(e); }
    } else if (!brushed) {
        if (!voxboxEntry(c, el, &pi, &idx, e)) return false;
    }
    double dens = 1.0;
    if (!hole && !xmlDensity(el, &dens, e)) { xfree(g.d); return false; }
    bool ok = forChunks(dims, [&](const int* o, const int* d) {
        size_t n = (size_t)d[0] * d[1] * d[2];
        uint8_t* v = (uint8_t*)xmalloc(n);
        if (!v) return oom(e);
        double at[3];
        chunkPos(t, R, o, cell, at);
        bool r;
        if (hole) {
            memset(v, 1, n);
            r = pushVox(c, v, d, at, R, 0, cell, 1.0, true);
        } else if (brushed) {
            tileBrush(g, d, c.step, v, o);
            r = pushVox(c, v, d, at, R, pi, cell, dens, false);
        } else {
            memset(v, idx, n);
            r = pushDense(c, v, d, at, R, pi, cell, false, dens);
        }
        xfree(v);
        if (!r) e = *c.err;
        return r;
    });
    xfree(g.d);
    return ok;
}

// convert_voxagon: a polygon of <vertex pos="u v"> (metres, the local x-z plane) extruded
// `extrude` voxels along local y (negative: downwards), filled like a voxbox in the cells
// whose centre is inside the polygon (even-odd).
inline bool convertVoxagon(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                           Err& e) {
    const char* axis = xattr(el, "axis");
    if (truthy(axis) && strcmp(axis, "y")) {
        if (!issue(c, "omitted", "voxagon extruded along x or z")) return oom(e);
        return true;
    }
    Vec<double> pts;  // u, v pairs
    for (int k = 0; k < el->nkids; ++k) {
        if (strcmp(el->kids[k]->tag, "vertex")) continue;
        double p[2];
        if (!nums(xattr(el->kids[k], "pos"), 2, 0.0, p, e)) { pts.release(); return false; }
        if (!pts.push(p[0]) || !pts.push(p[1])) { pts.release(); return oom(e); }
    }
    size_t n = pts.n / 2;
    if (n < 3) {
        pts.release();
        if (!issue(c, "omitted", "voxagon with fewer than 3 vertices")) return oom(e);
        return true;
    }
    double umin = pts[0], umax = pts[0], vmin = pts[1], vmax = pts[1];
    for (size_t a = 0; a < n; ++a) {
        if (fabs(pts[2 * a]) > 1e9 || fabs(pts[2 * a + 1]) > 1e9) { pts.release(); return fail(e, "invalid voxagon vertex"); }
        umin = pyMin(umin, pts[2 * a]);
        umax = pyMax(umax, pts[2 * a]);
        vmin = pyMin(vmin, pts[2 * a + 1]);
        vmax = pyMax(vmax, pts[2 * a + 1]);
    }
    double ex;
    if (!nums(xattr(el, "extrude"), 1, 1.0, &ex, e)) { pts.release(); return false; }
    int64_t ext = fabs(ex) < 10001.0 ? (int64_t)ex : 10001;
    if (ext == 0 || ext > 10000 || ext < -10000) { pts.release(); return fail(e, "invalid voxagon extrude"); }
    int step = c.step;
    double cell = step * 0.1;
    int64_t ny = -floordiv(-(ext < 0 ? -ext : ext), step);
    double y0 = ext > 0 ? 0.0 : (double)(-ny) * cell;
    int64_t i0 = (int64_t)floor(umin / cell), i1 = (int64_t)ceil(umax / cell);
    int64_t k0 = (int64_t)floor(vmin / cell), k1 = (int64_t)ceil(vmax / cell);
    int64_t nu = i1 - i0, nv = k1 - k0;
    if (nu < 1 || nv < 1) { pts.release(); return true; }
    // nu * ny * nv over the work budget, without overflowing: big_work leaves it out
    if (nu > kLimWork || nv > kLimWork || nu * nv > kLimWork / ny) { pts.release(); return fail(e, "voxagon too large for the build's work budget"); }
    int64_t vol = nu * ny * nv;
    if (!bigWork(c, vol, "voxagon", e)) { pts.release(); return false; }
    int dims[3] = {(int)nu, (int)ny, (int)nv};
    const char* brush = xattr(el, "brush");
    bool brushed = truthy(brush), holeBrush = brushed && !strcmp(brush, "hole");  // Teardown's built-in hole brush
    int pi = 0, idx = 0;
    bool loaded = false;  // the brush or own colour, taken where a voxagon of one piece takes it
    double dens = 1.0;
    Dense g;
    g.d = nullptr;
    bool ok = forChunks(dims, [&](const int* o, const int* d) {
        size_t area = (size_t)d[0] * d[2];
        uint8_t* in = (uint8_t*)xmalloc(area);
        if (!in) return oom(e);
        bool any = false;
        for (int k = 0; k < d[2]; ++k) {
            double V = ((double)(k0 + o[2] + k) + 0.5) * cell;
            for (int i = 0; i < d[0]; ++i) {
                double U = ((double)(i0 + o[0] + i) + 0.5) * cell;
                bool inside = false;
                for (size_t a = 0; a < n; ++a) {
                    size_t b = (a + 1) % n;
                    double x1 = pts[2 * a], z1 = pts[2 * a + 1], x2 = pts[2 * b], z2 = pts[2 * b + 1];
                    if ((z1 > V) != (z2 > V) && U < (x2 - x1) * (V - z1) / (z2 - z1) + x1) inside = !inside;
                }
                in[(size_t)k * d[0] + i] = inside;
                any = any || inside;
            }
        }
        if (!any) { xfree(in); return true; }
        if (!loaded) {
            loaded = true;
            if (brushed && !holeBrush) {
                if (!brushGrid(c, el, ctx, ld, md, "voxagon", g, &pi, e)) { xfree(in); return false; }
                if (!issue(c, "approximation", "voxagon brushes are tiled like voxbox brushes")) { xfree(in); return oom(e); }
            } else if (!brushed && !voxboxEntry(c, el, &pi, &idx, e)) {
                xfree(in);
                return false;
            }
            if (!holeBrush && !xmlDensity(el, &dens, e)) { xfree(in); return false; }
        }
        size_t nvol = area * d[1];
        uint8_t* v = (uint8_t*)xmalloc(nvol);
        if (!v) { xfree(in); return oom(e); }
        if (holeBrush)
            memset(v, 1, nvol);
        else if (brushed)
            tileBrush(g, d, step, v, o);
        else
            memset(v, idx, nvol);
        for (int k = 0; k < d[2]; ++k)
            for (int j = 0; j < d[1]; ++j)
                for (int i = 0; i < d[0]; ++i)
                    if (!in[(size_t)k * d[0] + i]) v[((size_t)k * d[1] + j) * d[0] + i] = 0;
        xfree(in);
        double local[3] = {(double)(i0 + o[0]) * cell, o[1] ? y0 + o[1] * cell : y0, (double)(k0 + o[2]) * cell}, pos[3];
        mv3(R, local, pos);
        add3(t, pos, pos);
        bool r = brushed ? pushVox(c, v, d, pos, R, pi, cell, dens, holeBrush) : pushDense(c, v, d, pos, R, pi, cell, false, dens);
        xfree(v);
        if (!r) e = *c.err;
        return r;
    });
    pts.release();
    xfree(g.d);
    return ok;
}

inline bool convertLight(Conv& c, const XNode* el, const double* R, const double* t, Err& e) {
    const char* type = xattr(el, "type");
    if (truthy(type) && strcmp(type, "sphere")) return issuef(c, "omitted", "non-sphere light (%s)", type) || oom(e);
    if ((int)c.lights.n >= kMaxLights) return issuef(c, "omitted", "lights beyond the mobile cap of %d", kMaxLights) || oom(e);
    LightRec l;
    memcpy(l.t, t, sizeof l.t);
    memcpy(l.R, R, sizeof l.R);
    quatFromMatrix(R, l.q);
    l.hasParent = c.hasParentShapes;
    l.first = c.psFirst;
    l.last = c.psLast;
    l.shape = -1;
    if (!nums(xattr(el, "color"), 3, 1.0, l.col, e)) return false;
    return c.lights.push(l) || oom(e);
}

// ---- terrain (the standard heightmap voxscript) ---------------------------------------------------
// One line of text as code points.
struct Cps {
    Vec<uint32_t> c;
};
// GetColor parameters of a heightmap script and the variables they set (std_heightmap colours)
struct HmColor {
    char* name;
    int n;
    double v[4];
};
struct HmVar {
    char* name;
    char* color;  // the GetColor parameter
    int comp;
};
struct HmParse {
    // defaults: file (str or None), scale/tilesize/hollow (int digits)
    bool has[4];
    bool isNone[4];
    char* val[4];   // String value, or the int's decimal digits (ASCII)
    double num[4];  // float(int)
    int order[4], norder;
    int edge;       // std_heightmap edge: 1 when the tiles run to the last pixel (kHmBodyEdge)
    Vec<char*> fallbacks;  // std_heightmap fallbacks: images the multiplayer form loads after `file`
    bool hasMat[7];
    char* matKind[7];
    double matRgb[7][3];
    // CreateMaterial arguments: a number, or a variable set by GetColor (matArgName)
    int matArgs[7];
    char* matArgName[7][8];
    const char* matColor[7][3];  // r, g, b from a GetColor parameter (nullptr: a number)
    int matComp[7][3];
    Vec<HmColor> colors;
    Vec<HmVar> vars;
};
inline void hmFree(HmParse& h) {
    for (int i = 0; i < 4; ++i) xfree(h.val[i]);
    for (int i = 0; i < 7; ++i) {
        xfree(h.matKind[i]);
        for (int k = 0; k < 8; ++k) xfree(h.matArgName[i][k]);
    }
    for (size_t i = 0; i < h.colors.n; ++i) xfree(h.colors[i].name);
    for (size_t i = 0; i < h.vars.n; ++i) { xfree(h.vars[i].name); xfree(h.vars[i].color); }
    for (size_t i = 0; i < h.fallbacks.n; ++i) xfree(h.fallbacks[i]);
    h.colors.release();
    h.vars.release();
    h.fallbacks.release();
}
inline const HmColor* hmColor(const HmParse& h, const char* name) {
    for (size_t i = h.colors.n; i-- > 0;)
        if (!strcmp(h.colors[i].name, name)) return &h.colors[i];
    return nullptr;
}
inline const HmVar* hmVar(const HmParse& h, const char* name) {
    for (size_t i = h.vars.n; i-- > 0;)
        if (!strcmp(h.vars[i].name, name)) return &h.vars[i];
    return nullptr;
}
inline bool luaNameStart(uint32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
// tdmod_pack _LUA_TOKEN: [A-Za-z_]\w* | \d[\w.]* | a one-line "..." or '...' | any other non-space
struct LuaTok {
    size_t a, b;
};
inline bool luaTokens(const Vec<uint32_t>& t, Vec<LuaTok>& out) {
    size_t i = 0, n = t.n;
    while (i < n) {
        uint32_t c = t[i];
        if (pySpace(c)) { ++i; continue; }
        size_t a = i++;
        if (luaNameStart(c)) {
            while (i < n && pyWord(t[i])) ++i;
        } else if (pyDigit(c) >= 0) {
            while (i < n && (pyWord(t[i]) || t[i] == '.')) ++i;
        } else if (c == '"' || c == '\'') {
            size_t j = a + 1;
            bool closed = false;
            while (j < n && t[j] != '\n') {
                if (t[j] == c) { closed = true; break; }
                if (t[j] == '\\') {
                    if (j + 1 >= n || t[j + 1] == '\n') break;
                    j += 2;
                    continue;
                }
                ++j;
            }
            if (closed) i = j + 1;
        }
        if (!out.push(LuaTok{a, i})) return false;
    }
    return true;
}
inline bool luaTokIs(const Vec<uint32_t>& t, const LuaTok& k, const char* w) {
    size_t n = strlen(w);
    if (k.b - k.a != n) return false;
    for (size_t i = 0; i < n; ++i)
        if (t[k.a + i] != (uint32_t)(unsigned char)w[i]) return false;
    return true;
}
inline bool luaTokSame(const Vec<uint32_t>& t, const LuaTok& x, const LuaTok& y) {
    return x.b - x.a == y.b - y.a && !memcmp(t.p + x.a, t.p + y.a, (x.b - x.a) * sizeof(uint32_t));
}
inline bool luaOpens(const Vec<uint32_t>& t, const LuaTok& k) {
    return luaTokIs(t, k, "function") || luaTokIs(t, k, "if") || luaTokIs(t, k, "do");
}
// _unused_functions + their removal: drops the top-level `function NAME(...) ... end` blocks
// that nothing else names (nothing when a block does not close). Read as text, never run.
inline bool dropUnusedFunctions(Vec<uint32_t>& text, Err& e) {
    Vec<LuaTok> tk;
    Vec<size_t> blocks;  // name token, first token, last token
    if (!luaTokens(text, tk)) { tk.release(); return oom(e); }
    bool ok = true, closed = true;
    int depth = 0;
    for (size_t i = 0; ok && i < tk.n;) {
        if (depth == 0 && luaTokIs(text, tk[i], "function") && i + 1 < tk.n && luaNameStart(text[tk[i + 1].a])) {
            int d = 0;
            size_t j = i;
            for (; j < tk.n; ++j) {
                d += luaOpens(text, tk[j]);
                d -= luaTokIs(text, tk[j], "end");
                if (d == 0) break;
            }
            if (j == tk.n) { closed = false; break; }
            ok = (blocks.push(i + 1) && blocks.push(i) && blocks.push(j)) || oom(e);
            i = j + 1;
            continue;
        }
        depth += luaOpens(text, tk[i]);
        depth -= luaTokIs(text, tk[i], "end");
        ++i;
    }
    if (ok && closed && blocks.n) {
        // keep: every code point outside the dropped blocks' spans
        uint8_t* drop = (uint8_t*)xcalloc(text.n ? text.n : 1);
        if (!drop) ok = oom(e);
        for (size_t q = 0; ok && q < blocks.n; q += 3) {
            const LuaTok& name = tk[blocks[q]];
            size_t a = blocks[q + 1], b = blocks[q + 2];
            if (luaTokIs(text, name, "init")) continue;
            bool used = false;
            for (size_t k = 0; k < tk.n && !used; ++k)
                used = (k < a || k > b) && luaTokSame(text, tk[k], name);
            if (!used) memset(drop + tk[a].a, 1, tk[b].b - tk[a].a);
        }
        size_t w = 0;
        for (size_t i = 0; ok && i < text.n; ++i)
            if (!drop[i]) text[w++] = text[i];
        if (ok) text.n = w;
        xfree(drop);
    }
    tk.release();
    blocks.release();
    return ok;
}
const char* const kHmMats[7] = {"matRock", "matDirt", "matGrass1", "matGrass2", "matTarmac", "matTarmacTrack", "matTarmacLine"};
const char* const kHmBody =
    "function init() LoadImage(file) w,h = GetImageSize() local maxSize = tileSize local y0 = 0 "
    "while y0 < h-1 do local y1 = y0 + maxSize if y1 > h-1 then y1 = h-1 end local x0 = 0 "
    "while x0 < w-1 do local x1 = x0 + maxSize if x1 > w-1 then x1 = w-1 end Vox(x0, 0, y0) "
    "Heightmap(x0, y0, x1, y1, heightScale, hollow==0) x0 = x1 end y0 = y1 end end";
// _HM_BODIES[1]: the same tiles to the last pixel (New York mini MODERN's script/ground.lua)
const char* const kHmBodyEdge =
    "function init() LoadImage(file) w,h = GetImageSize() local maxSize = tileSize local y0 = 0 "
    "while y0 < h do local y1 = y0 + maxSize if y1 > h then y1 = h end local x0 = 0 "
    "while x0 < w do local x1 = x0 + maxSize if x1 > w then x1 = w end Vox(x0, 0, y0) "
    "Heightmap(x0, y0, x1, y1, heightScale, hollow==0) x0 = x1 end y0 = y1 end end";

inline char* cpsToUtf8(const uint32_t* c, size_t n) {
    char* s = (char*)xmalloc(n * 4 + 1);
    if (!s) return nullptr;
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) k += (size_t)u8put(c[i], s + k);
    s[k] = 0;
    return s;
}
// A tiny matcher for the two regexes of std_heightmap (re with str patterns: Unicode \s \d \w).
struct Rx {
    const uint32_t* c;
    size_t n, i;
    void ws() { while (i < n && pySpace(c[i])) ++i; }
    bool lit(const char* s) {
        size_t k = 0;
        while (s[k]) {
            if (i + k >= n || c[i + k] != (uint32_t)(unsigned char)s[k]) return false;
            ++k;
        }
        i += k;
        return true;
    }
    bool word(size_t* a, size_t* b) {
        *a = i;
        while (i < n && pyWord(c[i])) ++i;
        *b = i;
        return *b > *a;
    }
    bool eqAscii(size_t a, size_t b, const char* s) {
        size_t k = 0;
        for (; a + k < b; ++k)
            if (!s[k] || c[a + k] != (uint32_t)(unsigned char)s[k]) return false;
        return !s[k];
    }
};
// float()/int() of a regex group, Python's ValueError/OverflowError as crashes
inline bool groupFloat(const uint32_t* c, size_t a, size_t b, double* out, Err& e) {
    char* s = cpsToUtf8(c + a, b - a);
    if (!s) return oom(e);
    bool ok = pyFloat(s, out);
    if (!ok) {
        char rep[200];
        pyRepr(s, rep, sizeof rep);
        fatal(e, "could not convert string to float: %s", rep);
    }
    xfree(s);
    return ok;
}

// _hm_canon: the multiplayer form of the heightmap script (AVF Vehicles MP's voxscript/ground.lua)
// as the plain one, on the whitespace-normalised body (code points; the regexes are ASCII-only).
const char* const kHmHead = "function init() LoadImage(file) w,h = GetImageSize()";
inline bool hmNameChar(uint32_t c) { return luaNameStart(c) || (c >= '0' && c <= '9'); }
inline bool hmDigit(const Vec<uint32_t>& s, size_t i) { return i < s.n && s[i] >= '0' && s[i] <= '9'; }
// s starts with the ASCII text t at i: i moves past it
inline bool hmLit(const Vec<uint32_t>& s, size_t& i, const char* t) {
    size_t j = i;
    for (; *t; ++t, ++j)
        if (j >= s.n || s[j] != (uint32_t)(unsigned char)*t) return false;
    i = j;
    return true;
}
inline void hmSp(const Vec<uint32_t>& s, size_t& i) {
    if (i < s.n && s[i] == ' ') ++i;
}
inline bool hmName(const Vec<uint32_t>& s, size_t& i) {  // [A-Za-z_][A-Za-z0-9_]*
    if (i >= s.n || !luaNameStart(s[i])) return false;
    while (++i < s.n && hmNameChar(s[i])) {}
    return true;
}
inline bool hmStr(const Vec<uint32_t>& s, size_t& i) {  // "[^"\\]*"
    if (i >= s.n || s[i] != '"') return false;
    size_t j = i + 1;
    while (j < s.n && s[j] != '"' && s[j] != '\\') ++j;
    if (j >= s.n || s[j] != '"') return false;
    i = j + 1;
    return true;
}
// _HM_TERM: tostring( ?NAME ?) | "..." | NAME | [0-9]+(\.[0-9]+)?
inline bool hmTerm(const Vec<uint32_t>& s, size_t& i) {
    size_t j = i;
    if (hmLit(s, j, "tostring(")) {
        hmSp(s, j);
        if (hmName(s, j)) {
            hmSp(s, j);
            if (hmLit(s, j, ")")) { i = j; return true; }
        }
    }
    if (hmStr(s, i) || hmName(s, i)) return true;
    if (!hmDigit(s, i)) return false;
    while (hmDigit(s, i)) ++i;
    if (i < s.n && s[i] == '.' && hmDigit(s, i + 1))
        for (++i; hmDigit(s, i); ++i) {}
    return true;
}
// _HM_DEBUG at i: (?<![A-Za-z0-9_.:])DebugPrint\( ?TERM(?: ?\.\. ?TERM)* ?\)
inline bool hmDebugAt(const Vec<uint32_t>& s, size_t& i) {
    if (i > 0 && (hmNameChar(s[i - 1]) || s[i - 1] == '.' || s[i - 1] == ':')) return false;
    size_t j = i;
    if (!hmLit(s, j, "DebugPrint(")) return false;
    hmSp(s, j);
    if (!hmTerm(s, j)) return false;
    for (;;) {
        size_t k = j;
        hmSp(s, k);
        if (!hmLit(s, k, "..")) break;
        hmSp(s, k);
        if (!hmTerm(s, k)) break;
        j = k;
    }
    hmSp(s, j);
    if (!hmLit(s, j, ")")) return false;
    i = j;
    return true;
}
// " ".join(s.split())
inline bool hmSplitJoin(const uint32_t* s, size_t n, Vec<uint32_t>& out) {
    out.clear();
    for (size_t i = 0; i < n;) {
        if (pySpace(s[i])) { ++i; continue; }
        if (out.n && !out.push(' ')) return false;
        while (i < n && !pySpace(s[i]))
            if (!out.push(s[i++])) return false;
    }
    return true;
}
inline bool hmPushAscii(Vec<uint32_t>& out, const char* t) {
    for (; *t; ++t)
        if (!out.push((uint32_t)(unsigned char)*t)) return false;
    return true;
}
// _hm_canon(" ".join(" ".join(rest).split())) into body; the fallback images into h.fallbacks
inline bool hmCanon(const Vec<uint32_t>& rest, Vec<uint32_t>& body, HmParse& h, Err& e) {
    Vec<uint32_t> t, u;
    bool ok = hmSplitJoin(rest.p, rest.n, t);
    // _HM_DEBUG.sub("", body), split and joined again
    for (size_t i = 0; ok && i < t.n;) {
        size_t j = i;
        if (hmDebugAt(t, j)) { i = j; continue; }
        ok = u.push(t[i++]);
    }
    if (ok) ok = hmSplitJoin(u.p, u.n, body);
    // _HM_WRAP.fullmatch: (local )?function NAME() MID end function init() NAME() end, NAME not init
    if (ok) {
        size_t i = 0, a = 0, b = 0;
        hmLit(body, i, "local ");
        bool m = hmLit(body, i, "function ");
        if (m) { a = i; m = hmName(body, i); b = i; }
        if (m) m = hmLit(body, i, "() ");
        const size_t sl = strlen(" end function init() ") + (b - a) + strlen("() end");
        size_t k = body.n - sl;
        if (m) m = body.n >= sl && k >= i && hmLit(body, k, " end function init() ");
        for (size_t q = a; m && q < b; ++q) m = body[k++] == body[q];
        if (m) m = hmLit(body, k, "() end") && k == body.n;
        if (m) {
            size_t q = a;
            m = !hmLit(body, q, "init") || q != b;
        }
        if (m) {
            u.clear();
            ok = hmPushAscii(u, "function init() ");
            for (size_t q = i; ok && q < body.n - sl; ++q) ok = u.push(body[q]);
            if (ok) ok = hmPushAscii(u, " end");
            if (ok) {
                body.clear();
                for (size_t q = 0; ok && q < u.n; ++q) ok = body.push(u[q]);
            }
        }
    }
    // the images tried after `file` (_HM_FALLBACK), then the return when none gave a size (_HM_GUARD)
    size_t i = 0;
    if (ok && hmLit(body, i, kHmHead)) {
        const size_t head = i;
        for (;;) {
            size_t k = i;
            if (!hmLit(body, k, " if w == 0 or h == 0 then LoadImage(")) break;
            const size_t s0 = k;
            if (!hmStr(body, k) || !hmLit(body, k, ") w,h = GetImageSize() end")) break;
            const size_t s1 = k - strlen(") w,h = GetImageSize() end");
            char* fb = cpsToUtf8(body.p + s0 + 1, s1 - s0 - 2);
            if (!fb || !h.fallbacks.push(fb)) { xfree(fb); ok = false; break; }
            i = k;
        }
        if (ok) hmLit(body, i, " if w == 0 or h == 0 then return end");
        if (ok) {
            size_t w = head;
            for (size_t q = i; q < body.n; ++q) body[w++] = body[q];
            body.n = w;
        }
    }
    t.release();
    u.release();
    return ok || oom(e);
}
// std_heightmap(script): false + e for a crash; *std = false when it is not the standard script.
inline bool stdHeightmap(const uint8_t* script, size_t len, HmParse& h, bool* std, Err& e) {
    memset((void*)&h, 0, sizeof h);
    *std = false;
    // decode, drop \r, drop "--" comments, split lines
    Vec<uint32_t> text;
    const uint8_t* p = script;
    while (p < script + len) {
        uint32_t cp = u8next(p, script + len);
        if (cp != '\r' && !text.push(cp)) { text.release(); return oom(e); }
    }
    {
        size_t k = 0;
        for (size_t i = 0; i < text.n;) {
            if (text[i] == '-' && i + 1 < text.n && text[i + 1] == '-') {
                while (i < text.n && text[i] != '\n') ++i;
                continue;
            }
            text[k++] = text[i++];
        }
        text.n = k;
    }
    if (!dropUnusedFunctions(text, e)) { text.release(); return false; }
    static const char* const vars[4][3] = {{"file", "String", "file"}, {"heightScale", "Int", "scale"},
                                           {"tileSize", "Int", "tilesize"}, {"hollow", "Int", "hollow"}};
    Vec<uint32_t> rest;  // the remaining lines joined by spaces
    bool ok = true, firstRest = true;
    size_t ls = 0;
    while (ok && ls <= text.n) {
        size_t le = ls;
        while (le < text.n && text[le] != '\n') ++le;
        const uint32_t* L = text.p + ls;
        size_t n = le - ls;
        bool used = false;
        if (ls == 0) {  // _HM_VERSION.fullmatch(lines[0]): Teardown's script version line, not Lua
            size_t i = 0;
            while (i < n && (L[i] == ' ' || L[i] == '\t')) ++i;
            static const char kV[] = "#version";
            size_t k = 0;
            while (k < 8 && i < n && L[i] == (uint32_t)kV[k]) { ++i; ++k; }
            size_t s0 = i;
            while (k == 8 && i < n && (L[i] == ' ' || L[i] == '\t')) ++i;
            size_t d0 = i;
            while (i < n && L[i] >= '0' && L[i] <= '9') ++i;
            size_t d1 = i;
            while (i < n && (L[i] == ' ' || L[i] == '\t')) ++i;
            used = k == 8 && d0 > s0 && d1 > d0 && i == n;
        }
        // _HM_PARAM
        if (!used) {
            Rx r{L, n, 0};
            size_t a1, b1, a3, b3, a4 = 0, b4 = 0, a5 = 0, b5 = 0;
            bool isStr = false, g4 = false;
            r.ws();
            bool m = r.word(&a1, &b1);
            if (m) { r.ws(); m = r.lit("="); }
            if (m) { r.ws(); m = r.lit("Get"); }
            if (m) { isStr = r.lit("String"); m = isStr || r.lit("Int"); }
            if (m) m = r.lit("(");
            if (m) { r.ws(); m = r.lit("\""); }
            if (m) m = r.word(&a3, &b3) && r.lit("\"");
            if (m) { r.ws(); m = r.lit(","); }
            if (m) {
                r.ws();
                if (r.lit("\"")) {
                    a4 = r.i;
                    while (r.i < n && r.c[r.i] != '"') ++r.i;
                    b4 = r.i;
                    m = r.lit("\"");
                    g4 = true;
                } else {
                    a5 = r.i;
                    if (r.i < n && r.c[r.i] == '-') ++r.i;
                    size_t d0 = r.i;
                    while (r.i < n && pyDigit(r.c[r.i]) >= 0) ++r.i;
                    b5 = r.i;
                    m = r.i > d0;
                }
            }
            if (m) {
                r.ws();
                size_t save = r.i;
                bool opt = r.lit(",");
                if (opt) {
                    r.ws();
                    opt = r.lit("\"");
                    if (opt) {
                        while (r.i < n && r.c[r.i] != '"') ++r.i;
                        opt = r.lit("\"");
                    }
                    if (opt) r.ws();
                }
                if (!opt) r.i = save;
                m = r.lit(")");
            }
            if (m) { r.ws(); m = r.i == n; }
            if (m) {
                for (int v = 0; v < 4 && !used; ++v) {
                    if (!r.eqAscii(a1, b1, vars[v][0]) || strcmp(isStr ? "String" : "Int", vars[v][1]) || !r.eqAscii(a3, b3, vars[v][2]))
                        continue;
                    used = true;
                    xfree(h.val[v]);
                    h.val[v] = nullptr;
                    h.isNone[v] = false;
                    if (!h.has[v]) { h.has[v] = true; h.order[h.norder++] = v; }
                    if (isStr) {
                        if (g4) { h.val[v] = cpsToUtf8(L + a4, b4 - a4); if (!h.val[v]) ok = oom(e); }
                        else h.isNone[v] = true;  // m.group(4) is None
                    } else if (!g4) {
                        // int(): Unicode digits, the 4300-digit limit; float(int) later
                        size_t nd = b5 - a5 - (L[a5] == '-' ? 1 : 0);
                        if (nd > 4300) {
                            ok = fatal(e, "Exceeds the limit (4300 digits) for integer string conversion: value has %zu digits; use "
                                          "sys.set_int_max_str_digits() to increase the limit", nd);
                            break;
                        }
                        char* s = (char*)xmalloc(b5 - a5 + 1);
                        if (!s) { ok = oom(e); break; }
                        size_t k = 0;
                        for (size_t q = a5; q < b5; ++q) s[k++] = L[q] == '-' ? '-' : (char)('0' + pyDigit(L[q]));
                        s[k] = 0;
                        h.val[v] = s;
                        h.num[v] = strtod(s, nullptr);
                    } else {
                        ok = fatal(e, "int() argument must be a string, a bytes-like object or a real number, not 'NoneType'");
                    }
                }
            }
        }
        // _HM_COLOR: r1,g1,b1 = GetColor("1_Rock", 0.3, 0.3, 0.3)
        if (ok && !used) {
            Rx r{L, n, 0};
            size_t an[4], bn[4], pa = 0, pb = 0, g3a = 0, g3b = 0;
            int na = 0, reps = 0;
            r.ws();
            bool m = r.word(&an[0], &bn[0]);
            if (m) {
                na = 1;
                while (na < 4) {
                    size_t save = r.i;
                    r.ws();
                    if (!r.lit(",")) { r.i = save; break; }
                    r.ws();
                    if (!r.word(&an[na], &bn[na])) { r.i = save; break; }
                    ++na;
                }
                r.ws();
                m = r.lit("=");
            }
            if (m) { r.ws(); m = r.lit("GetColor("); }
            if (m) { r.ws(); m = r.lit("\""); }
            if (m) m = r.word(&pa, &pb) && r.lit("\"");
            if (m) {
                r.ws();
                g3a = r.i;
                for (;;) {
                    size_t save = r.i;
                    if (reps == 4 || !r.lit(",")) { r.i = save; break; }
                    r.ws();
                    if (r.i < n && r.c[r.i] == '-') ++r.i;
                    size_t d0 = r.i;
                    while (r.i < n && (pyDigit(r.c[r.i]) >= 0 || r.c[r.i] == '.')) ++r.i;
                    if (r.i == d0) { r.i = save; break; }
                    r.ws();
                    ++reps;
                }
                g3b = r.i;
                m = reps >= 3 && r.lit(")");
            }
            if (m) { r.ws(); m = r.i == n; }
            if (m) {
                used = true;
                HmColor col = HmColor();
                for (size_t q = g3a; ok && q < g3b;) {
                    size_t s0 = q + 1, s1 = s0;
                    while (s1 < g3b && L[s1] != ',') ++s1;
                    double x;
                    ok = groupFloat(L, s0, s1, &x, e);
                    if (ok && col.n < 4) col.v[col.n++] = x;
                    q = s1;
                }
                if (ok) {
                    col.name = cpsToUtf8(L + pa, pb - pa);
                    ok = (col.name && h.colors.push(col)) || (xfree(col.name), oom(e));
                }
                for (int k = 0; ok && k < na; ++k) {
                    HmVar hv = HmVar();
                    hv.name = cpsToUtf8(L + an[k], bn[k] - an[k]);
                    hv.color = cpsToUtf8(L + pa, pb - pa);
                    hv.comp = k;
                    ok = (hv.name && hv.color && h.vars.push(hv)) || (xfree(hv.name), xfree(hv.color), oom(e));
                }
            }
        }
        // _HM_MAT
        if (ok && !used) {
            Rx r{L, n, 0};
            size_t a1, b1, a2, b2;
            r.ws();
            bool m = r.lit("mat");
            a1 = r.i - (m ? 3 : 0);
            if (m) { size_t x, y; m = r.word(&x, &y); b1 = y; }
            if (m) { r.ws(); m = r.lit("="); }
            if (m) { r.ws(); m = r.lit("CreateMaterial("); }
            if (m) { r.ws(); m = r.lit("\""); }
            if (m) m = r.word(&a2, &b2) && r.lit("\"");
            size_t g3a = 0, g3b = 0;
            int reps = 0;
            if (m) {
                r.ws();
                g3a = r.i;
                for (;;) {
                    size_t save = r.i;
                    if (reps == 8 || !r.lit(",")) { r.i = save; break; }
                    r.ws();
                    size_t s = r.i;
                    if (r.i < n && r.c[r.i] == '-') ++r.i;
                    size_t d0 = r.i;
                    while (r.i < n && (pyDigit(r.c[r.i]) >= 0 || r.c[r.i] == '.')) ++r.i;
                    if (r.i == d0) {  // or a variable name: [A-Za-z_]\w*
                        r.i = s;
                        if (r.i < n && luaNameStart(r.c[r.i])) {
                            ++r.i;
                            while (r.i < n && pyWord(r.c[r.i])) ++r.i;
                        } else {
                            r.i = save;
                            break;
                        }
                    }
                    r.ws();
                    ++reps;
                }
                g3b = r.i;
                m = reps >= 3 && r.lit(")");
            }
            if (m) { r.ws(); m = r.i == n; }
            int which = -1;
            for (int k = 0; m && k < 7 && which < 0; ++k)
                if (r.eqAscii(a1, b1, kHmMats[k])) which = k;
            if (m && which >= 0) {
                used = true;
                // [x.strip() if it starts a name else float(x) for x in group(3).split(",")[1:]]
                double v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
                char* names[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
                int nv = 0;
                size_t q = g3a;
                while (ok && q < g3b) {
                    size_t s0 = q + 1, s1 = s0;  // after the ','
                    while (s1 < g3b && L[s1] != ',') ++s1;
                    size_t t0 = s0, t1 = s1;
                    while (t0 < t1 && pySpace(L[t0])) ++t0;
                    while (t1 > t0 && pySpace(L[t1 - 1])) --t1;
                    if (t0 < t1 && luaNameStart(L[t0])) {
                        if (nv < 8) {
                            names[nv] = cpsToUtf8(L + t0, t1 - t0);
                            if (!names[nv]) ok = oom(e);
                            ++nv;
                        }
                    } else {
                        double x;
                        ok = groupFloat(L, s0, s1, &x, e);
                        if (ok && nv < 8) v[nv++] = x;
                    }
                    q = s1;
                }
                if (ok) {
                    xfree(h.matKind[which]);
                    h.matKind[which] = cpsToUtf8(L + a2, b2 - a2);
                    if (!h.matKind[which]) ok = oom(e);
                    h.hasMat[which] = true;
                    for (int k = 0; k < 8; ++k) {
                        xfree(h.matArgName[which][k]);
                        h.matArgName[which][k] = names[k];
                        names[k] = nullptr;
                    }
                    h.matArgs[which] = nv;
                    for (int k = 0; k < 3; ++k) h.matRgb[which][k] = v[k];
                }
                for (int k = 0; k < 8; ++k) xfree(names[k]);
            }
        }
        if (ok && !used) {
            if (!firstRest) ok = rest.push(' ') || oom(e);
            firstRest = false;
            for (size_t k = 0; ok && k < n; ++k) ok = rest.push(L[k]) || oom(e);
        }
        ls = le + 1;
    }
    bool body = false;
    Vec<uint32_t> canon;
    if (ok) ok = hmCanon(rest, canon, h, e);
    if (ok) {
        // _hm_canon(" ".join(" ".join(rest).split())) in _HM_BODIES; h.edge = its index
        for (int b = 0; b < 2 && !body; ++b) {
            size_t i = 0;
            body = hmLit(canon, i, b ? kHmBodyEdge : kHmBody) && i == canon.n;
            h.edge = b;
        }
    }
    canon.release();
    text.release();
    rest.release();
    if (!ok) { hmFree(h); return false; }
    int nmats = 0;
    for (int k = 0; k < 7; ++k) nmats += h.hasMat[k];
    // file, scale and tilesize must be read; hollow may not be (hollow==0 is then false)
    *std = body && h.has[0] && h.has[1] && h.has[2] && nmats == 7;
    for (int v = 0; v < 4 && *std; ++v)
        if (h.has[v] && h.isNone[v]) *std = false;
    // a variable in CreateMaterial must be set by a GetColor line (and r, g, b by one of its values)
    for (int w = 0; w < 7 && *std; ++w)
        for (int k = 0; k < h.matArgs[w] && *std; ++k) {
            const char* nm = h.matArgName[w][k];
            if (!nm) continue;
            const HmVar* hv = hmVar(h, nm);
            const HmColor* col = hv ? hmColor(h, hv->color) : nullptr;
            if (!col || (k < 3 && hv->comp >= col->n)) {
                *std = false;
            } else if (k < 3) {
                h.matColor[w][k] = hv->color;
                h.matComp[w][k] = hv->comp;
            }
        }
    return true;
}

inline bool heightmapPalette(Conv& c, const HmParse& hm, int* pi) {
    for (size_t i = 0; i < c.hmPi.n; ++i) {
        const HmPal& p = c.hmPi[i];
        bool same = true;
        for (int k = 0; k < 7 && same; ++k)
            same = !strcmp(p.kind[k], hm.matKind[k]) && p.rgb[k][0] == hm.matRgb[k][0] && p.rgb[k][1] == hm.matRgb[k][1] &&
                   p.rgb[k][2] == hm.matRgb[k][2];
        if (same) { *pi = p.pi; return true; }
    }
    if ((int)c.palettes.n >= kMaxPalettes) return fatal(*c.err, "terrain palette would exceed %d palettes", kMaxPalettes);
    uint8_t* pal = newPalette();
    if (!pal) return oom(*c.err);
    for (int i = 1; i < 256; ++i) {
        int k = i < 8 ? (i <= 1 ? 0 : i - 1) : 0;  // ("matRock",) + _HM_MATS
        const char* kind = hm.matKind[k];
        static const char* const names[] = {"glass", "wood", "masonry", "plaster", "metal", "heavymetal", "rock",
                                            "dirt", "foliage", "plastic", "hardmetal", "hardmasonry", "ice"};
        int mt = !strcmp(kind, "unphysical") ? 8 : 4;
        for (int j = 0; j < 13; ++j)
            if (!strcmp(kind, names[j])) mt = j + 1;
        if (!makeMaterial(hm.matRgb[k], 1.0, 0.0, mt, pal + i * 34, *c.err)) { xfree(pal); return false; }
    }
    int idx;
    if (!addPalette(c, pal, "terrain palette would exceed %d palettes", &idx)) return false;
    HmPal hp;
    memset((void*)&hp, 0, sizeof hp);
    for (int k = 0; k < 7; ++k) {
        hp.kind[k] = xstrdup(hm.matKind[k]);
        if (!hp.kind[k]) return oom(*c.err);
        memcpy(hp.rgb[k], hm.matRgb[k], sizeof hp.rgb[k]);
    }
    hp.pi = idx;
    if (!c.hmPi.push(hp)) return oom(*c.err);
    *pi = idx;
    return true;
}

// Heightmap image: obey mode reads PNGs of up to 8 bits per channel only
// (tdmod_pack._obey_heightmap_image does the same in Python).
inline bool heightmapImage(Conv& c, const char* imgRef, const Bytes& raw, Image& im, Err& e) {
    if (!isPng(raw.p, raw.n)) return fail(e, "heightmap %s is not a PNG image", imgRef);
    if (raw.n < 33 || memcmp(raw.p + 12, "IHDR", 4) || be32(raw.p + 8) != 13)
        return fail(e, "heightmap %s: unreadable PNG image", imgRef);
    uint64_t w = be32(raw.p + 16), h = be32(raw.p + 20);
    if (raw.p[24] == 16) return fail(e, "heightmap %s is a 16-bit PNG: only 8-bit and lower PNGs are supported", imgRef);
    if (w < 2 || h < 2 || w * h > 32ull * 1024 * 1024) return fatal(e, "heightmap dimensions exceed limit");
    Err pe = Err();
    if (!pngDecode(raw.p, raw.n, im, pe, 32ull * 1024 * 1024, c.prog)) {
        imageFree(im);
        if (pe.cancelled) return cancelErr(e);
        if (mem().over) return oom(e);
        return fail(e, "heightmap %s: unreadable PNG image", imgRef);
    }
    if ((uint64_t)im.w != w || (uint64_t)im.h != h) {
        imageFree(im);
        return fail(e, "heightmap %s: unreadable PNG image", imgRef);
    }
    (void)c;
    return true;
}

// The heightmap image `file` (resolved from ctx) decoded into im; imgRef gets its reference.
inline bool hmImage(Conv& c, const char* file, const char* ctx, const char* ld, const char* md, char* imgRef, size_t n, Image& im,
                    Err& e) {
    if (!resolveRef(c, file, ctx, ld, md, imgRef, n, e)) return false;
    Bytes raw;
    if (!readEntry(c, imgRef, raw, e)) return false;
    bool ok = heightmapImage(c, imgRef, raw, im, e);
    raw.release();
    return ok;
}

inline bool heightmap(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                      Err& e) {
    char ref[1024], imgRef[1024];
    if (!resolveRef(c, xattr(el, "file"), ctx, ld, md, ref, sizeof ref, e)) return false;
    Bytes script;
    if (!readEntry(c, ref, script, e)) return false;
    uint8_t dg[32];
    char digest[65];
    sha256(script.p, script.n, dg);
    hexOf(dg, 32, digest);
    HmParse hm;
    bool std = false;
    bool ok = stdHeightmap(script.p, script.n, hm, &std, e);
    script.release();
    if (!ok) return false;
    if (!std) {
        hmFree(hm);
        return fail(e, "terrain script %s (sha256 %.12s) is not the PC game's standard heightmap script; its Lua is never run, so this "
                       "terrain is omitted", ref, digest);
    }
    const XNode* par = nullptr;
    for (int k = 0; k < el->nkids && !par; ++k)
        if (!strcmp(el->kids[k]->tag, "parameters")) par = el->kids[k];
    static const char* const keys[4] = {"file", "scale", "tilesize", "hollow"};
    const char* over[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int v = 0; v < 4; ++v)
        if (par) over[v] = xattr(par, keys[v]);
    // GetColor parameters: the voxscript's <parameters> value (nums(value, 4)), else the
    // script's default; every parameter is read, in the order the script first names it
    for (size_t i = 0; i < hm.colors.n; ++i) {
        bool seen = false;
        for (size_t k = 0; k < i && !seen; ++k) seen = !strcmp(hm.colors[k].name, hm.colors[i].name);
        const char* xv = par && !seen ? xattr(par, hm.colors[i].name) : nullptr;
        double v4[4];
        if (xv && !nums(xv, 4, 0.0, v4, e)) { hmFree(hm); return false; }
    }
    for (int w = 0; w < 7; ++w)
        for (int k = 0; k < 3; ++k) {
            const char* cn = hm.matColor[w][k];
            if (!cn) continue;
            const char* xv = par ? xattr(par, cn) : nullptr;
            double v4[4];
            if (xv && !nums(xv, 4, 0.0, v4, e)) { hmFree(hm); return false; }
            hm.matRgb[w][k] = xv ? v4[hm.matComp[w][k]] : hmColor(hm, cn)->v[hm.matComp[w][k]];
        }
    const char* file = over[0] ? over[0] : hm.val[0];
    const char* imgCtx = over[0] ? ctx : ref;
    Image im;
    ok = hmImage(c, file, imgCtx, ld, md, imgRef, sizeof imgRef, im, e);
    if (!ok && !e.fatal && !e.cancelled && !mem().over && hm.fallbacks.n) {
        // the multiplayer form's fallback images, in order, relative to the script like its
        // default image; none loads: the first image's error
        Err first = e;
        for (size_t k = 0; k < hm.fallbacks.n && !ok; ++k) {
            ok = hmImage(c, hm.fallbacks[k], ref, ld, md, imgRef, sizeof imgRef, im, e);
            if (!ok && (e.fatal || e.cancelled || mem().over)) break;
        }
        if (!ok && !e.fatal && !e.cancelled && !mem().over) e = first;
    }
    if (!ok) { hmFree(hm); return false; }
    double scale;
    if (over[1]) {
        if (!pyFloat(over[1], &scale)) {
            char rep[200];
            pyRepr(over[1], rep, sizeof rep);
            imageFree(im);
            hmFree(hm);
            return fail(e, "heightmap scale %s is not a number", rep);
        }
    } else {
        scale = hm.num[1];
        if (isinf(scale)) { imageFree(im); hmFree(hm); return fatal(e, "int too large to convert to float"); }
    }
    if (!(0 < scale && scale <= 1024)) { imageFree(im); hmFree(hm); return fail(e, "unsupported terrain height scale"); }
    int step = c.gstep, w = im.w, h = im.h;
    double cell = step * 0.1;
    const int edge = hm.edge;  // tiles to the last pixel: one more column and row
    int64_t nx = -floordiv(-(int64_t)(w - 1 + edge), step), nz = -floordiv(-(int64_t)(h - 1 + edge), step);
    const int base = 2;
    int pi = 0;
    if (!heightmapPalette(c, hm, &pi)) { e = *c.err; imageFree(im); hmFree(hm); return false; }
    int tiles = 0;
    double lo = INFINITY, hi = -INFINITY;
    int crust = 2;
    {
        double cr = ceil(2.0 / cell);
        if (cr > 2) crust = (int)cr;
    }
    int64_t* heights = (int64_t*)xmalloc(sizeof(int64_t) * 128 * 128);
    uint8_t* mats = (uint8_t*)xmalloc(128 * 128);
    if (!heights || !mats) { xfree(heights); xfree(mats); imageFree(im); hmFree(hm); return oom(e); }
    for (int64_t z0 = 0; ok && z0 < nz; z0 += 128)
        for (int64_t x0 = 0; ok && x0 < nx; x0 += 128) {
            int dx = (int)(nx - x0 < 128 ? nx - x0 : 128), dz = (int)(nz - z0 < 128 ? nz - z0 : 128);
            int64_t hmin = INT64_MAX, hmax = INT64_MIN;
            for (int z = 0; z < dz; ++z) {
                int64_t iz = (z0 + z) * step + step / 2;
                if (iz > h - 2 + edge) iz = h - 2 + edge;
                for (int x = 0; x < dx; ++x) {
                    int64_t ix = (x0 + x) * step + step / 2;
                    if (ix > w - 2 + edge) ix = w - 2 + edge;
                    const uint8_t* px = im.rgb + ((size_t)iz * (size_t)w + (size_t)ix) * 3;
                    double hv = floor((double)px[0] * scale / 255);
                    double hc = ceil((2.0 / 0.1 + hv) / step);
                    int64_t hh = (int64_t)npMaximum(1.0, hc);
                    heights[z * dx + x] = hh;
                    if (hh < hmin) hmin = hh;
                    if (hh > hmax) hmax = hh;
                    uint32_t hsh = ((uint32_t)iz * 73856093u) ^ ((uint32_t)ix * 19349663u);
                    uint8_t m = 2;
                    if (px[1] > ((hsh >> 8) & 255)) m = 3;
                    if (m == 3 && ((hsh >> 16) & 1) == 1) m = 4;
                    if (px[2] > 0) m = 5;
                    if (px[2] == 20) m = 6;
                    if (px[2] == 10) m = 7;
                    mats[z * dx + x] = m;
                }
            }
            int64_t y0 = hmin - crust > 0 ? hmin - crust : 0, dy = hmax - y0;
            if ((int64_t)dx * dy * dz > kLimDense) { ok = fatal(e, "terrain tile grid exceeds limit"); break; }
            c.work += (int64_t)dx * dy * dz;
            uint8_t* d = (uint8_t*)xcalloc((size_t)(dx * dy * dz));
            if (!d) { ok = oom(e); break; }
            for (int z = 0; z < dz; ++z)
                for (int x = 0; x < dx; ++x) {
                    int64_t top = heights[z * dx + x];
                    for (int64_t y = top - crust; y < top; ++y) {
                        if (y < y0 || y >= y0 + dy) continue;
                        d[((size_t)z * (size_t)dy + (size_t)(y - y0)) * (size_t)dx + (size_t)x] = y == top - 1 ? mats[z * dx + x] : 1;
                    }
                }
            lo = pyMin(lo, -base + (double)hmin * cell);
            hi = pyMax(hi, -base + (double)hmax * cell);
            double q[3] = {(double)x0 * cell, -base + (double)y0 * cell, (double)z0 * cell}, pos[3];
            mv3(R, q, pos);
            add3(t, pos, pos);
            int dims[3] = {dx, (int)dy, dz};
            ok = pushDense(c, d, dims, pos, R, pi, cell, true);
            xfree(d);
            if (!ok) { e = *c.err; break; }
            c.groundShapes++;
            tiles++;
            if (cancelled(c.prog)) ok = cancelErr(e);
        }
    xfree(heights);
    xfree(mats);
    if (ok) {
        Terrain tr;
        memset((void*)&tr, 0, sizeof tr);
        tr.gen = xstrdup(ref);
        memcpy(tr.sha, digest, sizeof tr.sha);
        tr.img = xstrdup(imgRef);
        tr.w = w;
        tr.h = h;
        tr.hscale = scale;
        tr.fx = (double)nx * cell;
        tr.fz = (double)nz * cell;
        tr.lo = lo;
        tr.hi = hi;
        tr.tiles = tiles;
        ok = (tr.gen && tr.img && c.terrain.push(tr)) || oom(e);
        ok = ok && (issue(c, "approximation",
                          "standard heightmap script built as solid terrain with the mod's materials (red = height, green = grass "
                          "colour, blue = roads; grass tufts become grass-coloured ground); its Lua is not run") ||
                    oom(e));
    }
    imageFree(im);
    hmFree(hm);
    return ok;
}

// ---- the XML walk ----------------------------------------------------------------------------
struct Chain {
    const char* name;
    const Chain* up;
};
inline bool inChain(const Chain* c, const char* n) {
    for (; c; c = c->up)
        if (!strcmp(c->name, n)) return true;
    return false;
}

// rot="x y z" in degrees, as Teardown's QuatEuler: about Y first, then Z, then X
// ("NASA standard aeroplane"), so R = Ry * Rz * Rx.
inline void eulerR(const double* v, double* out) {
    double x = v[0] * M_PI / 180, y = v[1] * M_PI / 180, z = v[2] * M_PI / 180;
    double cx = cos(x), sx = sin(x), cy = cos(y), sy = sin(y), cz = cos(z), sz = sin(z);
    double Rz[9] = {cz, -sz, 0, sz, cz, 0, 0, 0, 1}, Ry[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy}, Rx[9] = {1, 0, 0, 0, cx, -sx, 0, sx, cx};
    double m[9];
    mul3(Ry, Rz, m);
    mul3(m, Rx, out);
}

// ---- Teardown's built-in voxscripts ---------------------------------------------------------
// walls.lua, floor.lua, roof.lua and foundation.lua of PC Teardown's data/voxscript (used as
// BUILT-IN/voxscript/NAME.lua), redrawn call for call as tdmod_pack.py's VoxScript, vs_walls,
// vs_floor, vs_roof and vs_foundation do; the rules the voxscript API page leaves open are noted
// there. No Lua runs.
const int64_t kLimVsShape = 64 * kMib;  // cells of one shape before it is cropped
const int64_t kLimVsOps = 1000000;      // Box calls of one script
struct VsBrush {
    bool ok, local;
    int s[3];
    int64_t d[3];  // the brush voxel at p is s * (p - origin - d), wrapped
    int dims[3];
    uint8_t* grid;  // dims[2] x dims[1] x dims[0]
    char* key;      // resolved file "\n" object: brushes of one source share palette slots
    int pi;
    bool used[256];
};
struct VsHandle {  // Material(): kind 0 draws empty voxels, 1 a CreateMaterial, 2 a brush
    int kind, brush, mt;
    double rgb[3];
};
struct VsBox {
    int64_t a[6];
    int kind, slot, brush, lut;
    int s[3];
    int64_t d[3];
};
struct VsShape {
    int64_t at[3];
    double rot[3];
    size_t first;  // its boxes: [first, the next shape's first)
};
struct VsMatSlot {
    int mt, slot;
    double rgb[3];
};
struct VsLut {
    const char* key;
    uint8_t lut[256];
};
struct VScript {
    Conv* c = nullptr;
    const XNode* par = nullptr;
    const char *ctx = nullptr, *ld = nullptr, *md = nullptr;
    Err* e = nullptr;
    Vec<VsBrush> brushes;
    Vec<VsShape> shapes;
    Vec<VsBox> boxes;
    Vec<VsMatSlot> mats;
    Vec<VsLut> luts;
    VsHandle cur = {0, 0, 0, {0, 0, 0}};
    uint8_t entries[254][34];  // palette entries of slots 1, 2, ...
    int nentries = 0;
    int64_t nboxes = 0;
};
#define VS_TRY(x) \
    do {                  \
        if (!(x)) return false; \
    } while (0)

inline void vsFree(VScript& vs) {
    for (size_t i = 0; i < vs.brushes.n; ++i) {
        xfree(vs.brushes[i].grid);
        xfree(vs.brushes[i].key);
    }
    vs.brushes.release();
    vs.shapes.release();
    vs.boxes.release();
    vs.mats.release();
    vs.luts.release();
}
// GetInt: the parameter's values as whole numbers, the defaults for values it does not give
inline bool vsInts(VScript& vs, const char* name, int n, const int64_t* defs, int64_t* out) {
    const char* s = vs.par ? xattr(vs.par, name) : nullptr;
    if (!s) {
        for (int i = 0; i < n; ++i) out[i] = defs[i];
        return true;
    }
    int given = 0;
    pySplit(S(s), [&](Str) {
        ++given;
        return true;
    });
    double v[8];
    if (!nums(s, n, 0.0, v, *vs.e)) return false;
    for (int i = 0; i < n; ++i)
        if (fabs(v[i]) > 1e6) return fail(*vs.e, "voxscript parameter %s is out of range", name);
    for (int i = 0; i < n; ++i) out[i] = i < given ? (int64_t)v[i] : defs[i];
    return true;
}
inline const char* vsString(VScript& vs, const char* name, const char* def) {
    const char* s = vs.par ? xattr(vs.par, name) : nullptr;
    return s ? s : def;
}
inline bool vsBool(VScript& vs, const char* name, bool def) {
    const char* s = vs.par ? xattr(vs.par, name) : nullptr;
    return s ? isTrue(s) : def;
}
inline VsHandle vsMaterial(const char* type, double r, double g, double b) {
    static const char* const names[] = {"glass", "wood", "masonry", "plaster", "metal", "heavymetal", "rock",
                                        "dirt", "foliage", "plastic", "hardmetal", "hardmasonry", "ice"};
    VsHandle h = {1, 0, 4, {pyMin(1.0, pyMax(0.0, r)), pyMin(1.0, pyMax(0.0, g)), pyMin(1.0, pyMax(0.0, b))}};
    for (int j = 0; j < 13; ++j)
        if (!strcmp(type, names[j])) h.mt = j + 1;
    return h;
}
// brush_grid(): a brush's voxels over its whole model size, oriented like a placed .vox
inline bool vsBrushGrid(const VModel& m, const Orient& o, uint8_t** out, Err& e) {
    const int* dims = o.dims;
    if (dims[0] < 1 || dims[1] < 1 || dims[2] < 1 || (int64_t)dims[0] * dims[1] * dims[2] > kLimDense)
        return fail(e, "brush size is not supported");
    for (int64_t k = 0; k < m.count; ++k)
        for (int i = 0; i < 3; ++i) {
            int64_t q = m.pts[4 * k + o.axes[i]];
            if (o.sign[i] <= 0) q = dims[i] - 1 - q;
            if (q < 0 || q >= dims[i]) return fail(e, "brush voxel outside its model");
        }
    uint8_t* g = (uint8_t*)xcalloc((size_t)dims[0] * dims[1] * dims[2]);
    if (!g) return oom(e);
    for (int64_t k = m.count - 1; k >= 0; --k) {  // written last to first: the first voxel at a place wins
        int64_t q[3];
        for (int i = 0; i < 3; ++i) {
            q[i] = m.pts[4 * k + o.axes[i]];
            if (o.sign[i] <= 0) q[i] = dims[i] - 1 - q[i];
        }
        g[(size_t)((q[2] * dims[1] + q[1]) * dims[0] + q[0])] = m.pts[4 * k + 3];
    }
    *out = g;
    return true;
}
// CreateBrush(path[:object], local); one whose file cannot be used draws nothing, size 0 0 0
inline bool vsCreateBrush(VScript& vs, const char* path, bool local, VsHandle* h) {
    Conv& c = *vs.c;
    VsBrush b;
    memset((void*)&b, 0, sizeof b);
    b.local = local;
    b.s[0] = b.s[1] = b.s[2] = 1;
    *h = {2, (int)vs.brushes.n, 0, {0, 0, 0}};
    char file[1024], name[1024];
    const char* obj = nullptr;
    size_t fl = strlen(path);
    const char* colon = strrchr(path, ':');
    if (colon && !strchr(colon + 1, '/')) {
        fl = (size_t)(colon - path);
        obj = colon[1] ? colon + 1 : nullptr;
    }
    Err be;
    memset((void*)&be, 0, sizeof be);
    bool ok = fl < sizeof file || fail(be, "missing file reference");
    Vox* v = nullptr;
    const VModel* m = nullptr;
    Orient o = Orient();
    if (ok) {
        memcpy(file, path, fl);
        file[fl] = 0;
        ok = resolveRef(c, file, vs.ctx, vs.ld, vs.md, name, sizeof name, be) && (v = voxSource(c, name, be)) != nullptr;
    }
    if (ok) {
        Vec<VInst> ii;
        ok = voxInstances(v, obj, ii, be);
        if (ok && ii.n != 1) ok = fail(be, "multi-model brush is not supported");
        if (ok) ok = (m = voxModel(v, ii[0].model, be)) != nullptr && oriented(*m, ii[0], o, be);
        ii.release();
    }
    if (ok) ok = vsBrushGrid(*m, o, &b.grid, be);
    if (!ok) {
        if (be.fatal || be.cancelled || mem().over) {
            if (!be.fatal && !be.cancelled) oom(be);
            *vs.e = be;
            return false;
        }
        if (!issuef(c, "omitted", "<voxscript>: brush left out: %s", be.msg)) return oom(*vs.e);
        return vs.brushes.push(b) || oom(*vs.e);
    }
    size_t kl = strlen(name) + (obj ? strlen(obj) : 0) + 2;
    b.key = (char*)xmalloc(kl);
    if (!b.key) { xfree(b.grid); return oom(*vs.e); }
    snprintf(b.key, kl, "%s\n%s", name, obj ? obj : "");
    b.ok = true;
    memcpy(b.dims, o.dims, sizeof b.dims);
    b.pi = v->pi;
    size_t n = (size_t)b.dims[0] * b.dims[1] * b.dims[2];
    for (size_t k = 0; k < n; ++k) b.used[b.grid[k]] = true;
    if (!vs.brushes.push(b)) { xfree(b.grid); xfree(b.key); return oom(*vs.e); }
    return true;
}
// FlipBrush and TranslateBrush act in the brush's own frame, in call order
inline void vsFlip(VScript& vs, const VsHandle& h, const char* axes) {
    VsBrush& b = vs.brushes[(size_t)h.brush];
    for (int i = 0; i < 3; ++i)
        if (strchr(axes, "xyz"[i])) {
            b.d[i] -= b.s[i];
            b.s[i] = -b.s[i];
        }
}
inline void vsTranslate(VScript& vs, const VsHandle& h, int64_t x, int64_t y, int64_t z) {
    VsBrush& b = vs.brushes[(size_t)h.brush];
    int64_t v[3] = {x, y, z};
    for (int i = 0; i < 3; ++i) b.d[i] += b.s[i] * v[i];
}
inline void vsBrushSize(VScript& vs, const VsHandle& h, int64_t* out) {
    const VsBrush& b = vs.brushes[(size_t)h.brush];
    for (int i = 0; i < 3; ++i) out[i] = b.ok ? b.dims[i] : 0;
}
inline bool vsVox(VScript& vs, int64_t x, int64_t y, int64_t z, double rx, double ry, double rz) {
    VsShape s = {{x, y, z}, {rx, ry, rz}, vs.boxes.n};
    return vs.shapes.push(s) || oom(*vs.e);
}
inline bool vsNewSlot(VScript& vs, const uint8_t* entry, int* slot) {
    if (vs.nentries >= 254) return fail(*vs.e, "voxscript draws with more than 254 colours");
    memcpy(vs.entries[vs.nentries++], entry, 34);
    *slot = vs.nentries;
    return true;
}
// Box: ends exclusive; nothing when an end is not past its start
inline bool vsBox(VScript& vs, int64_t x0, int64_t y0, int64_t z0, int64_t x1, int64_t y1, int64_t z1) {
    if (!vs.shapes.n) return fail(*vs.e, "voxscript Box before Vox");
    if (++vs.nboxes > kLimVsOps) return fail(*vs.e, "voxscript draws too many boxes");
    const VsHandle& m = vs.cur;
    if (x1 <= x0 || y1 <= y0 || z1 <= z0 || (m.kind == 2 && !vs.brushes[(size_t)m.brush].ok)) return true;
    VsBox b;
    memset((void*)&b, 0, sizeof b);
    int64_t a[6] = {x0, y0, z0, x1, y1, z1};
    memcpy(b.a, a, sizeof b.a);
    b.kind = m.kind;
    if (m.kind == 1) {
        b.slot = -1;
        for (size_t i = 0; i < vs.mats.n && b.slot < 0; ++i) {
            const VsMatSlot& s = vs.mats[i];
            if (s.mt == m.mt && s.rgb[0] == m.rgb[0] && s.rgb[1] == m.rgb[1] && s.rgb[2] == m.rgb[2]) b.slot = s.slot;
        }
        if (b.slot < 0) {
            uint8_t ent[34];
            if (!makeMaterial(m.rgb, m.mt == 1 ? 0.5 : 1.0, 0.0, m.mt, ent, *vs.e) || !vsNewSlot(vs, ent, &b.slot)) return false;
            VsMatSlot s = {m.mt, b.slot, {m.rgb[0], m.rgb[1], m.rgb[2]}};
            if (!vs.mats.push(s)) return oom(*vs.e);
        }
    } else if (m.kind == 2) {
        const VsBrush& br = vs.brushes[(size_t)m.brush];
        b.brush = m.brush;
        b.lut = -1;
        for (size_t i = 0; i < vs.luts.n && b.lut < 0; ++i)
            if (!strcmp(vs.luts[i].key, br.key)) b.lut = (int)i;
        if (b.lut < 0) {
            VsLut L;
            L.key = br.key;
            memset(L.lut, 0, sizeof L.lut);
            L.lut[kHoleIndex] = kHoleIndex;
            for (int i = 1; i < kHoleIndex; ++i) {
                int slot = 0;
                if (!br.used[i]) continue;
                if (!vsNewSlot(vs, vs.c->palettes[(size_t)br.pi] + i * 34, &slot)) return false;
                L.lut[i] = (uint8_t)slot;
            }
            if (!vs.luts.push(L)) return oom(*vs.e);
            b.lut = (int)vs.luts.n - 1;
        }
        memcpy(b.s, br.s, sizeof b.s);
        memcpy(b.d, br.d, sizeof b.d);
    }
    return vs.boxes.push(b) || oom(*vs.e);
}
// finish(): each shape's boxes drawn, cropped to its voxels and added to the scene
inline bool vsFinish(VScript& vs, const double* R, const double* t) {
    Conv& c = *vs.c;
    Err& e = *vs.e;
    int step = c.step;
    double cell = step * 0.1;
    int pi = -1;
    for (size_t si = 0; si < vs.shapes.n; ++si) {
        const VsShape& sh = vs.shapes[si];
        size_t first = sh.first, last = si + 1 < vs.shapes.n ? vs.shapes[si + 1].first : vs.boxes.n;
        if (first == last) continue;
        int64_t lo[3], dm[3];
        for (int i = 0; i < 3; ++i) {
            int64_t a = vs.boxes[first].a[i], b = vs.boxes[first].a[3 + i];
            for (size_t k = first + 1; k < last; ++k) {
                if (vs.boxes[k].a[i] < a) a = vs.boxes[k].a[i];
                if (vs.boxes[k].a[3 + i] > b) b = vs.boxes[k].a[3 + i];
            }
            lo[i] = a;
            dm[i] = b - a;
        }
        if (dm[0] > kLimVsShape || dm[1] > kLimVsShape || dm[2] > kLimVsShape || dm[0] * dm[1] > kLimVsShape / dm[2])
            return fail(e, "voxscript shape is too large");
        int64_t vol = dm[0] * dm[1] * dm[2];
        if (!bigWork(c, vol, "voxscript shape", e)) return false;
        uint8_t* d = (uint8_t*)xcalloc((size_t)vol);
        int64_t* ix = (int64_t*)xmalloc((size_t)(dm[0] + dm[1] + dm[2]) * sizeof(int64_t));
        if (!d || !ix) { xfree(d); xfree(ix); return oom(e); }
        for (size_t k = first; k < last; ++k) {
            const VsBox& b = vs.boxes[k];
            int64_t n[3] = {b.a[3] - b.a[0], b.a[4] - b.a[1], b.a[5] - b.a[2]};
            int64_t *ixx = ix, *ixy = ix + n[0], *ixz = ix + n[0] + n[1];
            const VsBrush* br = b.kind == 2 ? &vs.brushes[(size_t)b.brush] : nullptr;
            if (br) {
                int64_t* arr[3] = {ixx, ixy, ixz};
                for (int i = 0; i < 3; ++i) {
                    int64_t org = br->local ? b.a[i] : 0;
                    for (int64_t p = b.a[i]; p < b.a[3 + i]; ++p) {
                        int64_t q = (b.s[i] * (p - org - b.d[i])) % br->dims[i];
                        arr[i][p - b.a[i]] = q < 0 ? q + br->dims[i] : q;
                    }
                }
            }
            const uint8_t* lut = br ? vs.luts[(size_t)b.lut].lut : nullptr;
            uint8_t fill = b.kind == 1 ? (uint8_t)b.slot : 0;
            for (int64_t z = 0; z < n[2]; ++z)
                for (int64_t y = 0; y < n[1]; ++y) {
                    uint8_t* row = d + ((size_t)(b.a[2] - lo[2] + z) * dm[1] + (size_t)(b.a[1] - lo[1] + y)) * dm[0] + (size_t)(b.a[0] - lo[0]);
                    if (!br) {
                        memset(row, fill, (size_t)n[0]);
                        continue;
                    }
                    const uint8_t* g = br->grid + ((size_t)ixz[z] * br->dims[1] + (size_t)ixy[y]) * br->dims[0];
                    for (int64_t x = 0; x < n[0]; ++x) row[x] = lut[g[ixx[x]]];
                }
        }
        xfree(ix);
        int64_t c0[3] = {INT64_MAX, INT64_MAX, INT64_MAX}, c1[3] = {-1, -1, -1};
        for (int64_t z = 0; z < dm[2]; ++z)
            for (int64_t y = 0; y < dm[1]; ++y)
                for (int64_t x = 0; x < dm[0]; ++x)
                    if (d[((size_t)z * dm[1] + y) * dm[0] + x]) {
                        int64_t p[3] = {x, y, z};
                        for (int i = 0; i < 3; ++i) {
                            if (p[i] < c0[i]) c0[i] = p[i];
                            if (p[i] > c1[i]) c1[i] = p[i];
                        }
                    }
        if (c1[0] < 0) { xfree(d); continue; }
        int64_t cd[3] = {c1[0] - c0[0] + 1, c1[1] - c0[1] + 1, c1[2] - c0[2] + 1};
        int od[3] = {(int)-floordiv(-cd[0], step), (int)-floordiv(-cd[1], step), (int)-floordiv(-cd[2], step)};
        uint8_t* out = (uint8_t*)xcalloc((size_t)od[0] * od[1] * od[2]);
        if (!out) { xfree(d); return oom(e); }
        for (int64_t z = 0; z < cd[2]; ++z)  // the first voxel of a cell, in z, y, x order, wins
            for (int64_t y = 0; y < cd[1]; ++y)
                for (int64_t x = 0; x < cd[0]; ++x) {
                    uint8_t v = d[((size_t)(c0[2] + z) * dm[1] + (size_t)(c0[1] + y)) * dm[0] + (size_t)(c0[0] + x)];
                    uint8_t& o = out[((size_t)(z / step) * od[1] + (size_t)(y / step)) * od[0] + (size_t)(x / step)];
                    if (v && !o) o = v;
                }
        xfree(d);
        if (pi < 0) {
            uint8_t* pal = newPalette();
            if (!pal) { xfree(out); return oom(e); }
            for (int k = 0; k < vs.nentries; ++k) memcpy(pal + (k + 1) * 34, vs.entries[k], 34);
            uint64_t ph = hashBytes(pal, (size_t)tpl::kPaletteSize);
            int k = c.palIdx.find(ph, [&](int j) { return !memcmp(c.palettes[(size_t)c.palIdxPi[(size_t)j]], pal, (size_t)tpl::kPaletteSize); });
            if (k >= 0) {
                pi = c.palIdxPi[(size_t)k];
                xfree(pal);
            } else {
                if (!addPalette(c, pal, "palette limit of %d exceeded", &pi)) { xfree(out); e = *c.err; return false; }
                if (!c.palIdxPi.push(pi) || !c.palIdx.add(ph)) { xfree(out); return oom(e); }
            }
        }
        double Rv[9], Rs[9], v[3] = {sh.at[0] * 0.1, sh.at[1] * 0.1, sh.at[2] * 0.1}, w[3], origin[3], pos[3];
        eulerR(sh.rot, Rv);
        mul3(R, Rv, Rs);
        mv3(R, v, w);
        add3(t, w, origin);
        double corner[3] = {(lo[0] + c0[0]) * 0.1, (lo[1] + c0[1]) * 0.1, (lo[2] + c0[2]) * 0.1};
        mv3(Rs, corner, w);
        add3(origin, w, pos);
        bool ok = forChunks(od, [&](const int* o, const int* dd) {
            uint8_t* part = (uint8_t*)xmalloc((size_t)dd[0] * dd[1] * dd[2]);
            if (!part) return oom(e);
            for (int z = 0; z < dd[2]; ++z)
                for (int y = 0; y < dd[1]; ++y)
                    memcpy(part + ((size_t)z * dd[1] + y) * dd[0], out + ((size_t)(o[2] + z) * od[1] + (size_t)(o[1] + y)) * od[0] + o[0],
                           (size_t)dd[0]);
            double at[3];
            chunkPos(pos, Rs, o, cell, at);
            bool r = pushVox(c, part, dd, at, Rs, pi, cell, 1.0, false);
            xfree(part);
            if (!r) e = *c.err;
            return r;
        });
        xfree(out);
        if (!ok) return false;
    }
    return true;
}

inline bool vsWalls(VScript& vs) {
    static const int64_t d3[3] = {100, 30, 100}, d1[1] = {1}, d2[2] = {0, 0};
    int64_t size[3], oo, io, th[2], bs[3];
    VS_TRY(vsInts(vs, "size", 3, d3, size));
    const char* wall = vsString(vs, "type", "BUILT-IN/brush/outerwall/brick.vox");
    const char* corner = vsString(vs, "corner", "");
    const char* outside = vsString(vs, "outside", "");
    const char* inside = vsString(vs, "inside", "");
    VS_TRY(vsInts(vs, "outsideOffset", 1, d1, &oo));
    VS_TRY(vsInts(vs, "insideOffset", 1, d1, &io));
    VS_TRY(vsInts(vs, "thickness", 2, d2, th));
    int64_t sx = size[0], sy = size[1], sz = size[2], ti = th[0], to = th[1], outsideT = 0, insideT = 0;
    VsHandle wallMat = {}, c1 = {}, c2 = {}, outsideMat = {}, insideMat = {};
    VS_TRY(vsCreateBrush(vs, wall, false, &wallMat));
    vsBrushSize(vs, wallMat, bs);
    int64_t thickness = bs[2];
    if (*corner) {
        VS_TRY(vsCreateBrush(vs, corner, true, &c1));
        VS_TRY(vsCreateBrush(vs, corner, true, &c2));
        vsFlip(vs, c2, "x");
    }
    if (*outside) {
        VS_TRY(vsCreateBrush(vs, outside, true, &outsideMat));
        vsBrushSize(vs, outsideMat, bs);
        outsideT = ti == 0 ? bs[2] : to;
    }
    if (*inside) {
        VS_TRY(vsCreateBrush(vs, inside, true, &insideMat));
        vsBrushSize(vs, insideMat, bs);
        insideT = to == 0 ? bs[2] : ti;
    }
    int64_t t = thickness, ct = thickness + 1;
    auto side = [&](int64_t len, bool corners) -> bool {
        vs.cur = wallMat;
        for (int64_t i = 0; i < thickness; ++i) VS_TRY(vsBox(vs, i, 0, i, len - i, sy, i + 1));
        if (*outside) {
            vs.cur = outsideMat;
            VS_TRY(vsBox(vs, 0, 0, -outsideT + oo, len, sy, oo));
        }
        if (*inside) {
            vs.cur = insideMat;
            VS_TRY(vsBox(vs, thickness, 0, thickness - io, len - thickness, sy, thickness - io + insideT));
        }
        if (*corner && corners) {
            vs.cur = c1;
            VS_TRY(vsBox(vs, -1, 0, -1, ct - 1, sy, t));
            vs.cur = c2;
            VS_TRY(vsBox(vs, len - ct + 1, 0, -1, len + 1, sy, t));
        }
        return true;
    };
    VS_TRY(vsVox(vs, 0, 0, 0, 0, 0, 0));
    VS_TRY(side(sx, true));
    VS_TRY(vsVox(vs, sx, 0, 0, 0, -90, 0));
    VS_TRY(side(sz, false));
    VS_TRY(vsVox(vs, sx, 0, sz, 0, 180, 0));
    VS_TRY(side(sx, true));
    VS_TRY(vsVox(vs, 0, 0, sz, 0, 90, 0));
    return side(sz, false);
}
inline bool vsFloor(VScript& vs) {
    static const int64_t d3[3] = {100, 30, 100};
    int64_t size[3];
    VS_TRY(vsInts(vs, "size", 3, d3, size));
    const char* flor = vsString(vs, "floor", "BUILT-IN/brush/floor/wood_hardwood.vox");
    const char* roof = vsString(vs, "roof", "BUILT-IN/brush/innerroof/wood_panel.vox");
    const char* middle = vsString(vs, "middle", "");
    VsHandle mid = {}, fl = {}, rf = {};
    if (*middle)
        VS_TRY(vsCreateBrush(vs, middle, false, &mid));
    else
        mid = vsMaterial("masonry", 0.7, 0.7, 0.7);
    VS_TRY(vsCreateBrush(vs, flor, false, &fl));
    VS_TRY(vsCreateBrush(vs, roof, false, &rf));
    int64_t sx = size[0], sy = size[1], sz = size[2];
    VS_TRY(vsVox(vs, 0, 0, 0, 0, 0, 0));
    vs.cur = rf;
    VS_TRY(vsBox(vs, 0, 0, 0, sx, 2, sz));
    vs.cur = mid;
    VS_TRY(vsBox(vs, 0, 2, 0, sx, sy - 1, sz));
    vs.cur = fl;
    return vsBox(vs, 0, sy - 1, 0, sx, sy, sz);
}
inline bool vsFoundation(VScript& vs) {
    static const int64_t d3[3] = {100, 30, 100}, d1[1] = {2};
    int64_t size[3], stp;
    VS_TRY(vsInts(vs, "size", 3, d3, size));
    const char* flor = vsString(vs, "floor", "BUILT-IN/brush/floor/concrete_wet_gray.vox");
    VS_TRY(vsInts(vs, "step", 1, d1, &stp));
    VsHandle rock = vsMaterial("rock", 0.3, 0.3, 0.3), concrete = vsMaterial("masonry", 0.4, 0.4, 0.4), fl = {};
    VS_TRY(vsCreateBrush(vs, flor, false, &fl));
    int64_t sx = size[0], sy = size[1], sz = size[2], t = 2;
    VS_TRY(vsVox(vs, 0, 0, 0, 0, 0, 0));
    vs.cur = concrete;
    VS_TRY(vsBox(vs, 1, 0, 1, sx - 1, sy, sz - 1));
    vs.cur = rock;
    for (int64_t i = 0; i < sy; ++i)
        VS_TRY(vsBox(vs, 1 + i * stp + 2, i, 1 + i * stp + 2, sx - 1 - i * stp - 2, i + 1, sz - 1 - i * stp - 2));
    vs.cur = fl;
    return vsBox(vs, t, sy - 1, t, sx - t, sy, sz - t);
}
inline bool vsRoofDraw(VScript& vs, int64_t sx, int64_t sy, int64_t sz, int64_t oo, bool frame, const int64_t* ex, int64_t* height) {
    const char* wall = vsString(vs, "type", "BUILT-IN/brush/outerwall/brick.vox");
    const char* outside = vsString(vs, "outside", "");
    const char* inside = vsString(vs, "inside", "");
    const char* roofBrush = vsString(vs, "roof", "");
    int64_t e0 = ex[0], e1 = ex[1], e2 = ex[2], e3 = ex[3], bs[3], outsideT = 0;
    VsHandle wallMat = {}, outsideMat = {}, insideMat = {}, roof = {};
    VS_TRY(vsCreateBrush(vs, wall, false, &wallMat));
    vsBrushSize(vs, wallMat, bs);
    int64_t thickness = bs[2];
    if (*outside) {
        VS_TRY(vsCreateBrush(vs, outside, false, &outsideMat));
        vsBrushSize(vs, outsideMat, bs);
        outsideT = bs[2];
    }
    if (*inside) VS_TRY(vsCreateBrush(vs, inside, false, &insideMat));
    if (*roofBrush)
        VS_TRY(vsCreateBrush(vs, roofBrush, false, &roof));
    else
        roof = vsMaterial("plaster", 0.4, 0.4, 0.4);
    VsHandle wood = vsMaterial("wood", .4, .3, .2), lakt = vsMaterial("wood", .4, .3, .2);
    int64_t t = thickness;
    for (int64_t x = 0; x <= sx; ++x) height[x] = (int64_t)floor((double)x / ((double)sx * 0.5) * (double)sy);
    // Lua's "for x=sx/2, sx": with an odd sx its keys are never whole, so the rising side stays
    if (sx % 2 == 0)
        for (int64_t x = sx / 2; x <= sx; ++x) height[x] = (int64_t)floor((1.0 - ((double)x - (double)sx * 0.5) / ((double)sx * 0.5)) * (double)sy);
    VS_TRY(vsVox(vs, 0, 0, 0, 0, 0, 0));
    vs.cur = wallMat;
    for (int64_t x = 0; x <= sx; ++x) VS_TRY(vsBox(vs, x, 0, 0, x + 1, height[x], t));
    vsTranslate(vs, wallMat, 0, 0, sz - t);
    vsFlip(vs, wallMat, "z");
    for (int64_t x = 0; x <= sx; ++x) VS_TRY(vsBox(vs, x, 0, sz - t, x + 1, height[x], sz));
    if (*outside) {
        vs.cur = outsideMat;
        for (int64_t x = 0; x <= sx; ++x) {
            VS_TRY(vsBox(vs, x, 0, oo - outsideT, x + 1, height[x], oo));
            VS_TRY(vsBox(vs, x, 0, sz - oo, x + 1, height[x], sz + outsideT - oo));
        }
    }
    if (*inside) {
        vs.cur = insideMat;
        for (int64_t x = 0; x <= sx; ++x) {
            VS_TRY(vsBox(vs, x, 0, t - 1, x + 1, height[x], t));
            VS_TRY(vsBox(vs, x, 0, sz - t, x + 1, height[x], sz - t + 1));
        }
    }
    vs.cur = roof;
    for (int64_t x = 0; x <= sx; ++x) VS_TRY(vsBox(vs, x, height[x], -e0, x + 1, height[x] + 2, sz + e1));
    VS_TRY(vsBox(vs, -e2, -1, -e0, 0, 1, sz + e1));
    VS_TRY(vsBox(vs, sx, -1, -e0, sx + e3, 1, sz + e1));
    vs.cur = lakt;
    for (int64_t x = 0; x <= sx; x += 6) VS_TRY(vsBox(vs, x, height[x] - 1, -e0 + 1, x + 1, height[x], sz + e1 - 1));
    vs.cur = wood;
    if (frame)
        for (int64_t z = 2; z <= sz - t - 2; z += 12) {
            for (int64_t x = 0; x <= sx - t; ++x) VS_TRY(vsBox(vs, x, height[x] - 3, z, x + 1, height[x] - 1, z + 2));
            VS_TRY(vsBox(vs, t, -3, z, sx - t, -1, z + 2));
            int64_t xs[2] = {(int64_t)floor((double)sx * 0.3), (int64_t)floor((double)sx * 0.7)};
            for (int k = 0; k < 2; ++k) VS_TRY(vsBox(vs, xs[k], -1, z, xs[k] + 2, height[xs[k]] - 3, z + 2));
        }
    return true;
}
inline bool vsRoof(VScript& vs) {
    static const int64_t d3[3] = {100, 30, 100}, d1[1] = {1}, d4[4] = {4, 4, 4, 4};
    int64_t size[3], oo, io, ex[4];
    VS_TRY(vsInts(vs, "size", 3, d3, size));
    VS_TRY(vsInts(vs, "outsideOffset", 1, d1, &oo));
    VS_TRY(vsInts(vs, "insideOffset", 1, d1, &io));  // read by the script, not used
    bool frame = vsBool(vs, "Framework", true);
    VS_TRY(vsInts(vs, "extension", 4, d4, ex));
    if (size[0] < 1) return fail(*vs.e, "roof size %lld: the script divides by it", (long long)size[0]);
    int64_t* height = (int64_t*)xmalloc((size_t)(size[0] + 1) * sizeof(int64_t));
    if (!height) return oom(*vs.e);
    bool ok = vsRoofDraw(vs, size[0], size[1], size[2], oo, frame, ex, height);
    xfree(height);
    return ok;
}

// BUILT-IN/voxscript/NAME.lua (any case) of the four above, else nullptr (builtin_voxscript)
inline const char* builtinVoxscript(const char* ref) {
    static const char* const names[4] = {"walls", "floor", "roof", "foundation"};
    if (!ref) return nullptr;
    for (const char* p = ref; *p; ++p)
        if ((unsigned char)*p >= 0x80) return nullptr;
    for (int k = 0; k < 4; ++k) {
        char want[64];
        snprintf(want, sizeof want, "built-in/voxscript/%s.lua", names[k]);
        size_t n = strlen(want), i = 0;
        if (strlen(ref) != n) continue;
        while (i < n && (ref[i] >= 'A' && ref[i] <= 'Z' ? ref[i] - 'A' + 'a' : ref[i]) == want[i]) ++i;
        if (i == n) return names[k];
    }
    return nullptr;
}
// voxscript(): Teardown's built-in building scripts drawn natively, or the standard heightmap
inline bool voxscript(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                      Err& e) {
    const char* kind = builtinVoxscript(xattr(el, "file"));
    if (!kind) return heightmap(c, el, R, t, ctx, ld, md, e);
    if (!issuef(c, "approximation", "BUILT-IN/voxscript/%s.lua drawn natively from the PC game's own script (no Lua runs)", kind)) return oom(e);
    VScript vs;
    vs.c = &c;
    vs.ctx = ctx;
    vs.ld = ld;
    vs.md = md;
    vs.e = &e;
    for (int k = 0; k < el->nkids && !vs.par; ++k)
        if (!strcmp(el->kids[k]->tag, "parameters")) vs.par = el->kids[k];
    bool ok = !strcmp(kind, "walls") ? vsWalls(vs) : !strcmp(kind, "floor") ? vsFloor(vs) : !strcmp(kind, "roof") ? vsRoof(vs) : vsFoundation(vs);
    ok = ok && vsFinish(vs, R, t);
    vsFree(vs);
    return ok;
}

inline bool newDynamicBody(Conv& c, const double* t, const double* R, uint8_t kind) {
    BodyRec b;
    memset((void*)&b, 0, sizeof b);
    memcpy(b.t, t, sizeof b.t);
    memcpy(b.R, R, sizeof b.R);
    b.kind = kind;
    if (!c.bodies.push(b)) return oom(*c.err);
    c.curBody = (int)c.bodies.n - 1;
    return true;
}

bool walk(Conv& c, const XNode* e, const double* R, const double* t, const char* ctx, const char* ld, const char* md, const Chain* chain,
          int depth, bool placed);

// run(fn): a ConvertError becomes an omission; Fatal and crashes propagate
inline bool runStep(Conv& c, const char* tag, bool ok, Err& e) {
    if (ok) return true;
    if (e.fatal || mem().over) {
        if (!e.fatal) oom(e);
        *c.err = e;
        return false;
    }
    if (!issuef(c, "omitted", "<%s>: %s", tag, e.msg)) return oom(*c.err);
    return true;
}

inline bool instance(Conv& c, const XNode* el, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                     const Chain* chain, int depth, Err& e) {
    char p[1024];
    if (!resolveRef(c, xattr(el, "file"), ctx, ld, md, p, sizeof p, e)) return false;
    if (inChain(chain, p)) return fail(e, "cyclic prefab reference");
    Bytes raw;
    if (!readEntry(c, p, raw, e)) return false;
    XDoc doc;
    bool ok = xmlParse(raw.p, raw.n, p, doc, e);
    raw.release();
    if (!ok) { if (mem().over) e.fatal = true; return false; }
    if (doc.replaced && !issuef(c, "approximation", "invalid UTF-8 replaced in %s", p)) { xmlFree(doc); return oom(e); }
    Chain ch{p, chain};
    if (!strcmp(doc.root->tag, "prefab")) {
        for (int k = 0; ok && k < doc.root->nkids; ++k) ok = walk(c, doc.root->kids[k], R, t, p, ld, md, &ch, depth + 2, true);
    } else {
        ok = walk(c, doc.root, R, t, p, ld, md, &ch, depth + 1, false);
    }
    xmlFree(doc);
    if (!ok) { e = *c.err; e.fatal = true; }
    return ok;
}

inline bool metaPut(Vec<EntMeta>& v, size_t idx, const XNode* e, int script) {
    while (v.n <= idx) {
        EntMeta z;
        memset((void*)&z, 0, sizeof z);
        z.scale = 1;
        if (!v.push(z)) return false;
    }
    EntMeta& m = v[idx];
    const char* tg = xattr(e, "tags");
    const char* nm = xattr(e, "name");
    xfree(m.tags);
    xfree(m.name);
    m.tags = tg ? xstrdup(tg) : nullptr;
    m.name = nm ? xstrdup(nm) : nullptr;
    m.script = script;
    const char* sc = xattr(e, "scale");
    if (sc) m.scale = atof(sc);
    return (!tg || m.tags) && (!nm || m.name);
}
inline void metaFree(Meta& m) {
    Vec<EntMeta>* all[] = {&m.shapes, &m.bodies, &m.lights, &m.rawJoints, &m.locs};
    for (Vec<EntMeta>* v : all) {
        for (size_t i = 0; i < v->n; ++i) { xfree((*v)[i].tags); xfree((*v)[i].name); }
        v->release();
    }
    for (size_t i = 0; i < m.scripts.n; ++i) { xfree(m.scripts[i].file); attrsFree(m.scripts[i].attrs); }
    m.scripts.release();
    m.jointRaw.release();
}

inline bool walkInner(Conv& c, const XNode* e, const double* R0, const double* t0, const char* ctx, const char* ld, const char* md,
                      const Chain* chain, int depth, bool placed) {
    const size_t nb0 = c.bodies.n, nl0 = c.lights.n, nj0 = c.rawJoints.n, nloc0 = c.rawLocs.n;
    c.nodes++;
    if ((c.nodes & 63) == 0) {
        setDone(c.prog, c.nodes);
        if (cancelled(c.prog)) return cancelErr(*c.err);
    }
    if (depth > 160 || c.nodes > 150000) return fatal(*c.err, "XML recursion/node limit exceeded");
    const char* tag = e->tag;
    if (!strcmp(tag, "vertex") || !strcmp(tag, "boundary") || !strcmp(tag, "parameters") || !strcmp(tag, "parameter")) return true;
    if (!countTag(c, tag)) return oom(*c.err);
    if (isTrue(xattr(e, "hidden"))) return true;
    if (!layerLoaded(xattr(e, "layer"), c.layers)) {
        if (!issue(c, "omitted", "entity in a layer that is off when the map starts")) return oom(*c.err);
        return true;
    }
    double rr[9], tt[3] = {0.0, 0.0, 0.0};
    if (placed) {
        memcpy(rr, kI3d, sizeof rr);
    } else {
        Err te = Err();
        double ang[3];
        if (!nums(xattr(e, "rot"), 3, 0.0, ang, te) || !nums(xattr(e, "pos"), 3, 0.0, tt, te))
            return issuef(c, "omitted", "invalid transform on <%s>: %s", tag, te.msg) || oom(*c.err);
        eulerR(ang, rr);
    }
    double t[3], R[9], mv[3];
    mv3(R0, tt, mv);
    add3(t0, mv, t);
    mul3(R0, rr, R);
    {
        bool unb = false;
        pySplit(S(xattr(e, "tags")), [&](Str tok) {
            size_t k = 0;
            while (k < tok.n && tok.p[k] != '=') ++k;
            if (k == 11 && !memcmp(tok.p, "unbreakable", 11)) unb = true;
            return !unb;
        });
        if (unb) c.curUnbreakable = true;
    }
    if (!strcmp(tag, "vox") || !strcmp(tag, "voxbox") || !strcmp(tag, "voxagon") || !strcmp(tag, "voxscript")) {
        // Teardown's collide="false" on a shape element: its shapes are not physical (shape flags
        // without Physical, 0x10); the shim keeps them out of collisions (native/scene_meta.h).
        const char* col = xattr(e, "collide");
        c.curNoCollide = col && (!strcmp(col, "false") || !strcmp(col, "0"));
    }
    bool isBody = !strcmp(tag, "body"), isVox = !strcmp(tag, "vox"), isVehicle = !strcmp(tag, "vehicle"), isWheel = !strcmp(tag, "wheel");
    // hole scope: a hole cuts the shapes of its own body (Teardown's world body when it is in
    // none), so the prop door that hangs in a door frame's hole is left whole
    if (isBody || isVehicle || isWheel || (isVox && isTrue(xattr(e, "prop")))) c.holeScope = ++c.scopes;
    BodyRec* cur = c.curBody ? &c.bodies[(size_t)c.curBody] : nullptr;
    if (isBody && cur && cur->kind == kKindVehicle && !cur->chassis) {
        cur->chassis = true;
    } else if (isBody && (isTrue(xattr(e, "dynamic")) || c.curVehicle)) {
        if (!newDynamicBody(c, t, R, kKindBody)) return false;
        if (c.curVehicle) c.bodies[(size_t)c.curBody].vehicle = c.curVehicle;
    } else if (isBody) {
        c.curBody = 0;
    } else if (isVehicle && c.curBody == 0) {
        if (!newDynamicBody(c, t, R, kKindVehicle)) return false;
        BodyRec& b = c.bodies[(size_t)c.curBody];
        b.attrs = attrsCopy(e);
        if (!b.attrs || mem().over) return oom(*c.err);
        c.curVehicle = c.curBody;
    } else if (isVox && isTrue(xattr(e, "prop"))) {
        int vehicle = c.curVehicle;
        if (!newDynamicBody(c, t, R, kKindProp)) return false;
        if (vehicle) c.bodies[(size_t)c.curBody].vehicle = vehicle;
    } else if (isWheel && c.curBody && c.bodies[(size_t)c.curBody].kind == kKindVehicle) {
        int parent = c.curBody;
        if (!newDynamicBody(c, t, R, kKindWheel)) return false;
        BodyRec& b = c.bodies[(size_t)c.curBody];
        b.parent = parent;
        b.attrs = attrsCopy(e);
        if (!b.attrs || mem().over) return oom(*c.err);
    }
    int first = (int)c.shapes.n;
    Err se = Err();
    if (isVox) {
        if (!runStep(c, tag, convertVox(c, e, R, t, ctx, ld, md, se), se)) return false;
        c.hasParentShapes = true;
        c.psFirst = first;
        c.psLast = (int)c.shapes.n;
    } else if (!strcmp(tag, "voxbox")) {
        if (!runStep(c, tag, convertBox(c, e, R, t, ctx, ld, md, se), se)) return false;
        c.hasParentShapes = true;
        c.psFirst = first;
        c.psLast = (int)c.shapes.n;
    } else if (!strcmp(tag, "voxagon")) {
        if (!runStep(c, tag, convertVoxagon(c, e, R, t, ctx, ld, md, se), se)) return false;
        c.hasParentShapes = true;
        c.psFirst = first;
        c.psLast = (int)c.shapes.n;
    } else if (!strcmp(tag, "instance")) {
        return runStep(c, tag, instance(c, e, R, t, ctx, ld, md, chain, depth, se), se);
    } else if (!strcmp(tag, "spawnpoint") && !c.hasSpawn) {
        c.hasSpawn = true;
        memcpy(c.spawnPos, t, sizeof c.spawnPos);
        memcpy(c.spawnR, R, sizeof c.spawnR);
    } else if (!strcmp(tag, "spawnpoint")) {
        if (!issue(c, "omitted", "extra <spawnpoint> (the game starts at the first one)")) return oom(*c.err);
    } else if (!strcmp(tag, "light")) {
        if (!runStep(c, tag, convertLight(c, e, R, t, se), se)) return false;
    } else if (!strcmp(tag, "voxscript")) {
        if (!runStep(c, tag, voxscript(c, e, R, t, ctx, ld, md, se), se)) return false;
    } else if (!strcmp(tag, "joint")) {
        RawJoint j;
        memcpy(j.t, t, sizeof j.t);
        memcpy(j.R, R, sizeof j.R);
        j.attrs = attrsCopy(e);
        j.hasParent = c.hasParentShapes;
        j.first = c.psFirst;
        j.last = c.psLast;
        if (!j.attrs || mem().over || !c.rawJoints.push(j)) { attrsFree(j.attrs); return oom(*c.err); }
    } else if (!strcmp(tag, "rope")) {
        RawRope rp;
        memset((void*)&rp, 0, sizeof rp);
        bool ok = true;
        for (int k = 0; ok && k < e->nkids; ++k) {
            if (strcmp(e->kids[k]->tag, "location")) continue;
            double q[3], w[3];
            ok = nums(xattr(e->kids[k], "pos"), 3, 0.0, q, se);
            if (!ok) break;
            mv3(R, q, w);
            add3(t, w, w);
            if (rp.nends < 2) memcpy(rp.ends[rp.nends], w, sizeof w);
            rp.nends++;
        }
        if (ok) {
            rp.attrs = attrsCopy(e);
            if (!rp.attrs || mem().over || !c.rawRopes.push(rp)) { attrsFree(rp.attrs); return oom(*c.err); }
        }
        return runStep(c, tag, ok, se);
    } else if (!strcmp(tag, "water")) {
        RawWater w;
        memset((void*)&w, 0, sizeof w);
        int nv = 0;
        for (int k = 0; k < e->nkids; ++k) nv += !strcmp(e->kids[k]->tag, "vertex");
        bool ok = true;
        w.verts = (double*)xmalloc(sizeof(double) * 2 * (size_t)(nv ? nv : 1));
        if (!w.verts) return oom(*c.err);
        for (int k = 0; ok && k < e->nkids; ++k)
            if (!strcmp(e->kids[k]->tag, "vertex")) ok = nums(xattr(e->kids[k], "pos"), 2, 0.0, w.verts + 2 * w.nverts++, se);
        if (ok) {
            memcpy(w.t, t, sizeof w.t);
            memcpy(w.R, R, sizeof w.R);
            w.attrs = attrsCopy(e);
            if (!w.attrs || mem().over || !c.rawWaters.push(w)) { attrsFree(w.attrs); xfree(w.verts); return oom(*c.err); }
        } else {
            xfree(w.verts);
        }
        if (!runStep(c, tag, ok, se)) return false;
    } else if (!strcmp(tag, "location")) {
        RawLoc l;
        memset((void*)&l, 0, sizeof l);
        memcpy(l.t, t, sizeof l.t);
        memcpy(l.R, R, sizeof l.R);
        const char* tg = xattr(e, "tags");
        const char* nm = xattr(e, "name");
        l.tags = tg ? xstrdup(tg) : nullptr;
        l.name = nm ? xstrdup(nm) : nullptr;
        l.vehicle = c.curVehicle;
        l.body = c.curBody;
        if ((tg && !l.tags) || (nm && !l.name) || !c.rawLocs.push(l)) { xfree(l.tags); xfree(l.name); return oom(*c.err); }
    } else if (isVehicle && c.curVehicle) {
        if (!issue(c, "approximation", "<vehicle>: engine vehicle and wheels, driven by the game's car code (its own suspension "
                                       "and steering, not the mod's values; up to 32 wheels per car)"))
            return oom(*c.err);
    } else if (isBody || (isWheel && c.curBody && c.bodies[(size_t)c.curBody].kind == kKindWheel)) {
        // obey mode: bodies as the XML says; wheels are reported with their vehicle
    } else if (!strcmp(tag, "rig") || !strcmp(tag, "screen") || !strcmp(tag, "trigger") ||
               !strcmp(tag, "sound") || !strcmp(tag, "vehicle_sound")) {
        if (!issuef(c, "omitted", "unsupported <%s> entity", tag)) return oom(*c.err);
    } else if (!strcmp(tag, "script") && c.meta) {
        const char* f = xattr(e, "file");
        ScriptRec sr;
        memset((void*)&sr, 0, sizeof sr);
        sr.file = truthy(f) ? xstrdup(f) : nullptr;
        sr.attrs = attrsCopy(e);
        memcpy(sr.t, t, sizeof sr.t);
        memcpy(sr.R, R, sizeof sr.R);
        sr.parent = c.curScript;
        if ((truthy(f) && !sr.file) || !sr.attrs || mem().over || !c.meta->scripts.push(sr)) { xfree(sr.file); attrsFree(sr.attrs); return oom(*c.err); }
        c.curScript = (int)c.meta->scripts.n;
    } else if (!strcmp(tag, "script")) {
        const char* f = xattr(e, "file");
        if (!issuef(c, "omitted", "Lua script not run: %s", truthy(f) ? f : "inline script")) return oom(*c.err);
    } else if (isVehicle) {
        if (!issue(c, "approximation", "<vehicle> is one loose rigid body (doors, hood and other jointed parts do not move); drivable with 3 to 6 wheels"))
            return oom(*c.err);
    } else if (isWheel || !strcmp(tag, "compound")) {
        if (!issuef(c, "flattened", "<%s> is part of its body: no joints or spinning", tag)) return oom(*c.err);
    } else if (!strcmp(tag, "environment")) {
        attrsFree(c.env);
        c.env = attrsCopy(e);
        if (!c.env || mem().over) return oom(*c.err);
    } else if (strcmp(tag, "scene") && strcmp(tag, "group") && strcmp(tag, "prefab") && strcmp(tag, "location") && strcmp(tag, "body")) {
        if (!issuef(c, "omitted", "unknown XML entity <%s>", tag)) return oom(*c.err);
    }
    if (c.meta) {
        Meta& m = *c.meta;
        int sc = c.curScript;
        bool ok = true;
        for (size_t i = (size_t)first; ok && i < c.shapes.n; ++i) ok = metaPut(m.shapes, i, e, sc);
        for (size_t i = nb0; ok && i < c.bodies.n; ++i) ok = metaPut(m.bodies, i, e, sc);
        for (size_t i = nl0; ok && i < c.lights.n; ++i) ok = metaPut(m.lights, i, e, sc);
        for (size_t i = nl0; ok && i < c.lights.n; ++i) m.lights[i].body = c.curBody;
        for (size_t i = nj0; ok && i < c.rawJoints.n; ++i) ok = metaPut(m.rawJoints, i, e, sc);
        for (size_t i = nloc0; ok && i < c.rawLocs.n; ++i) ok = metaPut(m.locs, i, e, sc);
        if (!ok) return oom(*c.err);
    }
    for (int k = 0; k < e->nkids; ++k)
        if (!walk(c, e->kids[k], R, t, ctx, ld, md, chain, depth + 1, false)) return false;
    return true;
}

// prop0="key=value", prop1, ...: the attribute name's number ("prop007" is 7), then the value.
inline bool propAttr(const char* k) {
    if (strncmp(k, "prop", 4) || !k[4]) return false;
    for (const char* p = k + 4; *p; ++p)
        if (*p < '0' || *p > '9') return false;
    return true;
}
inline bool propBefore(const XAttr& a, const XAttr& b) {
    const char *x = a.key + 4, *y = b.key + 4;
    while (*x == '0' && x[1]) ++x;
    while (*y == '0' && y[1]) ++y;
    const size_t nx = strlen(x), ny = strlen(y);
    if (nx != ny) return nx < ny;
    const int d = strcmp(x, y);
    return d ? d < 0 : strcmp(a.val, b.val) < 0;
}
inline bool propInherited(const XNode* e, const char* key) {
    return !xattr(e, key) && !(!strcmp(e->tag, "group") && (!strcmp(key, "pos") || !strcmp(key, "rot")));
}

// Teardown's group properties (tdmod_pack.py inherit_props): what an element does not set itself
// it takes from the nearest group's prop0="key=value" (prop1, ... in order, the later wins); a group
// takes no pos or rot from them. `use` is `e`, or `tmp` with the inherited attributes appended
// (`grown`); the element's own properties join c.props for what lies below it (`own`, keys in
// `keys`). The caller frees grown, own and keys (propsFree) and restores c.props.
inline bool inheritProps(Conv& c, const XNode* e, XNode& tmp, const XNode*& use, XAttr*& grown, XAttr*& own, char**& keys, int& nKeys) {
    use = e;
    int miss = 0;
    for (int i = 0; i < c.nProps; ++i) miss += propInherited(e, c.props[i].key);
    if (miss) {
        grown = (XAttr*)xmalloc(sizeof(XAttr) * (size_t)(e->nattrs + miss));
        if (!grown) return oom(*c.err);
        if (e->nattrs) memcpy(grown, e->attrs, sizeof(XAttr) * (size_t)e->nattrs);
        int n = e->nattrs;
        for (int i = 0; i < c.nProps; ++i)
            if (propInherited(e, c.props[i].key)) grown[n++] = c.props[i];
        tmp = *e;
        tmp.attrs = grown;
        tmp.nattrs = n;
        use = &tmp;
    }
    int nOwn = 0;
    for (int i = 0; i < e->nattrs; ++i) nOwn += propAttr(e->attrs[i].key);
    if (!nOwn) return true;
    XAttr* mine = (XAttr*)xmalloc(sizeof(XAttr) * (size_t)nOwn);
    own = (XAttr*)xmalloc(sizeof(XAttr) * (size_t)(c.nProps + nOwn));
    keys = (char**)xmalloc(sizeof(char*) * (size_t)nOwn);
    if (!mine || !own || !keys) { xfree(mine); return oom(*c.err); }
    int m = 0;
    for (int i = 0; i < e->nattrs; ++i)
        if (propAttr(e->attrs[i].key)) {
            int at = m++;
            while (at > 0 && propBefore(e->attrs[i], mine[at - 1])) { mine[at] = mine[at - 1]; --at; }
            mine[at] = e->attrs[i];
        }
    if (c.nProps) memcpy(own, c.props, sizeof(XAttr) * (size_t)c.nProps);
    int n = c.nProps;
    for (int i = 0; i < m; ++i) {
        const char* eq = strchr(mine[i].val, '=');
        if (!eq || eq == mine[i].val) continue;
        const size_t kl = (size_t)(eq - mine[i].val);
        int at = 0;
        while (at < n && !(strlen(own[at].key) == kl && !strncmp(own[at].key, mine[i].val, kl))) ++at;
        if (at < n) { own[at].val = eq + 1; continue; }
        char* k = xstrndup(mine[i].val, kl);
        if (!k) { xfree(mine); return oom(*c.err); }
        keys[nKeys++] = k;
        own[n++] = XAttr{k, eq + 1};
    }
    xfree(mine);
    c.props = own;
    c.nProps = n;
    return true;
}
inline void propsFree(XAttr* grown, XAttr* own, char** keys, int nKeys) {
    for (int i = 0; i < nKeys; ++i) xfree(keys[i]);
    xfree(keys);
    xfree(own);
    xfree(grown);
}

inline bool walk(Conv& c, const XNode* e, const double* R, const double* t, const char* ctx, const char* ld, const char* md,
                 const Chain* chain, int depth, bool placed) {
    int sb = c.curBody, sv = c.curVehicle, sf = c.psFirst, sl = c.psLast, sh = c.holeScope, ss = c.curScript;
    bool su = c.curUnbreakable, sp = c.hasParentShapes, sn = c.curNoCollide;
    XAttr* sProps = c.props;
    int snProps = c.nProps;
    XNode tmp;
    const XNode* use = e;
    XAttr *grown = nullptr, *own = nullptr;
    char** keys = nullptr;
    int nKeys = 0;
    bool ok = inheritProps(c, e, tmp, use, grown, own, keys, nKeys) && walkInner(c, use, R, t, ctx, ld, md, chain, depth, placed);
    propsFree(grown, own, keys, nKeys);
    c.props = sProps;
    c.nProps = snProps;
    c.curBody = sb;
    c.curVehicle = sv;
    c.psFirst = sf;
    c.psLast = sl;
    c.curUnbreakable = su;
    c.hasParentShapes = sp;
    c.curNoCollide = sn;
    c.holeScope = sh;
    c.curScript = ss;
    return ok;
}

// ---- safety floor -------------------------------------------------------------------------------
inline bool floorPalette(Conv& c, int* pi) {
    if (c.floorPi < 0) {
        if ((int)c.palettes.n >= kMaxPalettes) return fatal(*c.err, "safety floor palette would exceed %d palettes", kMaxPalettes);
        uint8_t* pal = newPalette();
        if (!pal) return oom(*c.err);
        static const double colors[5][3] = {{0, 0, 0}, {.40, .42, .45}, {.78, .82, .85}, {.34, .37, .40}, {.23, .25, .28}};
        for (int i = 1; i < 256; ++i)
            if (!makeMaterial(colors[i <= 4 ? i : 1], 1.0, 0.0, 4, pal + i * 34, *c.err)) { xfree(pal); return false; }
        if (!addPalette(c, pal, "safety floor palette would exceed %d palettes", &c.floorPi)) return false;
    }
    *pi = c.floorPi;
    return true;
}
// RLE of a grid where every voxel is v
inline bool rleFill(int64_t count, uint8_t v, uint8_t** out, size_t* len) {
    size_t pairs = (size_t)((count + 255) / 256);
    uint8_t* o = (uint8_t*)xmalloc(pairs * 2);
    if (!o) return false;
    for (size_t i = 0; i < pairs; ++i) {
        int64_t run = i + 1 < pairs ? 256 : count - (int64_t)(pairs - 1) * 256;
        o[2 * i] = (uint8_t)(run - 1);
        o[2 * i + 1] = v;
    }
    *out = o;
    *len = pairs * 2;
    return true;
}
inline bool safetyFloor(Conv& c) {
    Err& e = *c.err;
    double* lo = c.bounds[0];
    double* hi = c.bounds[1];
    double cell = pyMax(0.4, c.cell);
    const double margin = 8;
    double fx = 0, fz = 0, nx = 0, nz = 0, ft = 0, dyf = 0;
    if (!pyFloor((lo[0] - margin) / cell, &fx, e) || !pyFloor((lo[2] - margin) / cell, &fz, e) ||
        !pyCeil((hi[0] - lo[0] + margin * 2) / cell, &nx, e) || !pyCeil((hi[2] - lo[2] + margin * 2) / cell, &nz, e) ||
        !pyFloor((lo[1] - 1) / cell, &ft, e) || !pyCeil(2 / cell, &dyf, e))
        return false;
    double x0 = fx * cell, z0 = fz * cell, top = ft * cell;
    int dy = (int)dyf;
    int pi = 0;
    if (!floorPalette(c, &pi)) return false;
    int tiles = 0;
    for (double z = 0; z < nz; z += 256)
        for (double x = 0; x < nx; x += 256) {
            int dx = (int)pyMin(256, nx - x), dz = (int)pyMin(256, nz - z);
            int dims[3] = {dx, dy, dz};
            double pos[3] = {x0 + x * cell, top - dy * cell, z0 + z * cell};
            uint8_t* rle;
            size_t n;
            if ((int)c.shapes.n < kMaxShapes && !rleFill((int64_t)dx * dy * dz, 4, &rle, &n)) return oom(e);
            if ((int)c.shapes.n >= kMaxShapes) { rle = nullptr; n = 0; }
            if (!pushShape(c, rle, n, dims, pos, kI3d, pi, cell, true, true)) return false;
            c.groundShapes++;
            tiles++;
        }
    c.hasFloor = true;
    c.floorTiles = tiles;
    c.floorTop = top;
    c.floorThick = dy * cell;
    c.floorBounds[0] = x0;
    c.floorBounds[1] = z0;
    c.floorBounds[2] = x0 + nx * cell;
    c.floorBounds[3] = z0 + nz * cell;
    return true;
}

// ---- voxels on demand ---------------------------------------------------------------------------
inline size_t shapeVolume(const PShape& s) { return (size_t)s.dims[0] * s.dims[1] * s.dims[2]; }
inline bool shapeDense(const PShape& s, uint8_t** out) {
    uint8_t* d = (uint8_t*)xmalloc(shapeVolume(s) ? shapeVolume(s) : 1);
    if (!d) return false;
    rleDecode(s.rle, s.rleLen, d);
    *out = d;
    return true;
}
inline bool shapeOcc(PShape& s) {
    if (s.occ) return true;
    size_t vol = shapeVolume(s);
    s.occ = (uint64_t*)xcalloc((vol + 63) / 64 * 8 + 8);
    if (!s.occ) return false;
    size_t k = 0;
    for (size_t i = 0; i + 1 < s.rleLen; i += 2) {
        size_t c = (size_t)s.rle[i] + 1;
        if (s.rle[i + 1])
            for (size_t j = k; j < k + c; ++j) s.occ[j >> 6] |= 1ull << (j & 63);
        k += c;
    }
    return true;
}
inline void occFreeAll(Conv& c) {
    for (size_t i = 0; i < c.shapes.n; ++i) { xfree(c.shapes[i].occ); c.shapes[i].occ = nullptr; }
}
inline int64_t countNonzero(const PShape& s) {
    int64_t n = 0;
    for (size_t i = 0; i + 1 < s.rleLen; i += 2)
        if (s.rle[i + 1]) n += (int64_t)s.rle[i] + 1;
    return n;
}

// ---- snow --------------------------------------------------------------------------------------
inline bool bakeSnow(Conv& c) {
    Err& e = *c.err;
    c.snowRan = true;
    // usage per palette, in order of first use
    Vec<int> order;
    Vec<int64_t> usage;  // 256 per entry of order
    Vec<int> slot;       // palette -> index into order (-1)
    if (!slot.resize(c.palettes.n)) return oom(e);
    for (size_t i = 0; i < slot.n; ++i) slot[i] = -1;
    for (size_t i = 0; i < c.shapes.n; ++i) {
        const PShape& s = c.shapes[i];
        int& o = slot[(size_t)s.pi];
        if (o < 0) {
            o = (int)order.n;
            if (!order.push(s.pi) || !usage.resize(usage.n + 256)) return oom(e);
        }
        int64_t* u = usage.p + (size_t)o * 256;
        for (size_t k = 0; k + 1 < s.rleLen; k += 2) u[s.rle[k + 1]] += (int64_t)s.rle[k] + 1;
    }
    Vec<int> snowIdx;
    if (!snowIdx.resize(c.palettes.n)) return oom(e);
    uint8_t snowMat[34];
    if (!makeMaterial(kSnowRgb, 1.0, 0.0, 4, snowMat, e)) return false;
    for (size_t o = 0; o < order.n; ++o) {
        int pi = order[o];
        const int64_t* u = usage.p + o * 256;
        int idx = -1;
        for (int i = 1; i < 256 && idx < 0; ++i)
            if (u[i] == 0) idx = i;
        if (idx < 0) {
            idx = 1;
            for (int i = 2; i < 256; ++i)
                if (u[i] < u[idx]) idx = i;
            if (!c.snowReused.push(Conv::Reused{pi, idx, u[idx]})) return oom(e);
        }
        snowIdx[(size_t)pi] = idx;
        memcpy(c.palettes[(size_t)pi] + idx * 34, snowMat, 34);
        c.snowExtended++;
    }
    double g = c.cell;
    double* lo = c.bounds[0];
    double* hi = c.bounds[1];
    double fx = 0, fz = 0, cx = 0, cz = 0;
    if (!pyFloor(lo[0] / g, &fx, e) || !pyFloor(lo[2] / g, &fz, e) || !pyCeil((hi[0] - lo[0]) / g, &cx, e) ||
        !pyCeil((hi[2] - lo[2]) / g, &cz, e))
        return false;
    double gx0 = fx - 1, gz0 = fz - 1, ncxd = cx + 4, nczd = cz + 4;
    bool ok = true;
    if (ncxd * nczd > 96.0 * 1024 * 1024) {
        ok = issue(c, "omitted", "snow baking skipped: map footprint is too large for the column grid") || oom(e);
        order.release(); usage.release(); slot.release(); snowIdx.release();
        return ok;
    }
    int64_t ncx = (int64_t)ncxd, ncz = (int64_t)nczd;
    float* H = (float*)xmalloc(sizeof(float) * (size_t)(ncx * ncz));
    Vec<uint8_t> nonsnow;  // 256 per palette
    if (!H || !nonsnow.resize(c.palettes.n * 256)) { xfree(H); return oom(e); }
    for (int64_t i = 0; i < ncx * ncz; ++i) H[i] = (float)-1e9;
    for (size_t o = 0; o < order.n; ++o) {
        const uint8_t* pal = c.palettes[(size_t)order[o]];
        for (int i = 1; i < 256; ++i)
            nonsnow[(size_t)order[o] * 256 + i] = f32At(pal + i * 34 + 13) >= 0.999 && f32At(pal + i * 34 + 29) <= 0.0;
    }
    float tolF = (float)(g * 0.5);
    setStage(c.prog, kSnow, (int64_t)c.shapes.n * 2);
    for (int pass = 0; ok && pass < 2; ++pass) {
        for (size_t si = 0; ok && si < c.shapes.n; ++si) {
            setDone(c.prog, (int64_t)(pass * c.shapes.n + si));
            if (cancelled(c.prog)) { ok = cancelErr(e); break; }
            PShape& s = c.shapes[si];
            if (s.floor) continue;
            if (fabs(s.R[4]) < 0.999) {
                if (!pass) c.snowTilted++;
                continue;
            }
            uint8_t* d;
            if (!shapeDense(s, &d)) { ok = oom(e); break; }
            int dx = s.dims[0], dy = s.dims[1], dz = s.dims[2];
            int64_t n = 0;
            bool up = s.R[4] > 0;
            for (int z = 0; z < dz; ++z) {
                double lz = (z + 0.5) * s.scale;
                for (int x = 0; x < dx; ++x) {
                    // has / top: the highest (R[4] > 0) or lowest solid voxel of the column
                    int top = -1;
                    if (up) {
                        for (int y = dy - 1; y >= 0 && top < 0; --y)
                            if (d[((size_t)z * dy + y) * dx + x]) top = y;
                    } else {
                        for (int y = 0; y < dy && top < 0; ++y)
                            if (d[((size_t)z * dy + y) * dx + x]) top = y;
                    }
                    if (top < 0) continue;
                    double ytop = up ? s.pos[1] + (top + 1) * s.scale * s.R[4] : s.pos[1] + top * s.scale * s.R[4];
                    double lx = (x + 0.5) * s.scale;
                    double wx = s.pos[0] + s.R[0] * lx + s.R[2] * lz;
                    double wz = s.pos[2] + s.R[6] * lx + s.R[8] * lz;
                    double ix = floor(wx / g) - gx0, iz = floor(wz / g) - gz0;
                    if (!(ix >= 0 && ix < (double)ncx && iz >= 0 && iz < (double)ncz)) continue;
                    float& cellH = H[(int64_t)iz * ncx + (int64_t)ix];
                    if (!pass) {
                        cellH = npMaximumF(cellH, (float)ytop);
                        continue;
                    }
                    volatile float thr = cellH - tolF;
                    if (!(ytop >= (double)thr)) continue;
                    uint8_t& vox = d[((size_t)z * dy + top) * dx + x];
                    if (!nonsnow[(size_t)s.pi * 256 + vox]) continue;
                    vox = (uint8_t)snowIdx[(size_t)s.pi];
                    n++;
                }
            }
            if (pass && n) {
                uint8_t* rle;
                size_t len;
                if (!rleEncode(d, shapeVolume(s), &rle, &len)) { xfree(d); ok = oom(e); break; }
                xfree(s.rle);
                s.rle = rle;
                s.rleLen = len;
                c.snowVoxels += n;
                c.snowTouched++;
            }
            xfree(d);
        }
    }
    xfree(H);
    nonsnow.release();
    for (size_t i = 0; ok && i < c.snowReused.n; ++i)
        ok = issuef(c, "approximation", "snow: palette %d had no free index, index %d reused (%lld voxels recoloured)", c.snowReused[i].pi,
                    c.snowReused[i].idx, (long long)c.snowReused[i].n) || oom(e);
    if (ok && c.snowTilted) ok = issuef(c, "approximation", "snow: %lld tilted shapes got no snow", (long long)c.snowTilted) || oom(e);
    order.release();
    usage.release();
    slot.release();
    snowIdx.release();
    return ok;
}

}  // namespace obey
