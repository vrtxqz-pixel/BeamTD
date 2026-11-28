// A built prefab (spawn_prefab.h) placed in the world: bodies, shapes, joints and lights made
// through a Builder (the engine in fp_shim.cpp, a fake on the desktop), registered with the
// script host with their tags, and the prefab's <script>s started in its hierarchy - what PC
// Teardown's Spawn() and the spawn menu do. Engine independent; tools/test_script_host.cpp.
#pragma once
#include "script_host.h"
#include "spawn_prefab.h"

namespace sh {

// One shape of a new body: pose in the body, voxel dims, RLE voxels (scene format, x fastest,
// then y, then z), the scene-file palette (256 x 34 bytes), voxel size.
struct ShapeIn {
    Xf local;
    int dims[3];
    const uint8_t* rle;
    size_t rleLen;
    const uint8_t* palette;
    double scale, density;
    bool collide, unbreakable, visible;
};
struct Builder {
    void* ud;
    // a new body at t (dynamic or static) holding n shapes (the engine makes a body from its
    // shapes); returns the body's engine index (-1 on failure), outShapes[i] each shape's (-1 if not made)
    int (*makeBody)(void* ud, Xf t, bool dynamic, int n, const ShapeIn* shapes, int* outShapes);
    // a joint between engine shapes a and b (-1: the world) at world point p with axis;
    // returns its engine index, -1 if none
    int (*makeJoint)(void* ud, int type, int a, int b, V3 p, V3 axis, bool collide, double size, const double lim[2], double rotStrength,
                     double rotSpring);
    // everything made: hand the new bodies/shapes to physics and the renderer
    void (*finish)(void* ud);
};

inline Xf xfOf(const double* t, const double* R) {
    double q[4];
    obey::quatFromMatrix(R, q);
    return Xf{v3(t[0], t[1], t[2]), Q4{q[0], q[1], q[2], q[3]}};
}

struct Placed {
    int handles[1024];
    int n;
    int scripts[obey::kMaxLights > 0 ? 32 : 32];
    int nscripts;
    char err[200];
};

// Places prefab p of mod `mod` with its own frame at `at`. parentScript: the script that called
// Spawn (its hierarchy then holds the new entities too), 0 for the spawn menu.
inline bool place(Host& h, const Builder& bld, obey::Prefab& p, const char* mod, Xf at, int parentScript, Placed& out) {
    memset(&out, 0, sizeof out);
    obey::Conv& c = *p.c;
    obey::Meta& m = p.meta;
    // scripts first, so entities can name them (meta script k -> host script)
    int scriptOf[64] = {0};
    for (size_t k = 0; k < m.scripts.n && k < 64; ++k) {
        int parent = m.scripts[k].parent > 0 && m.scripts[k].parent <= 64 ? scriptOf[m.scripts[k].parent - 1] : parentScript;
        scriptOf[k] = scriptCreate(h, mod, m.scripts[k].file, parent);
        if (scriptOf[k] && out.nscripts < 32) out.scripts[out.nscripts++] = scriptOf[k];
    }
    auto scr = [&](int s) { return s > 0 && s <= 64 && scriptOf[s - 1] ? scriptOf[s - 1] : parentScript; };
    auto keep = [&](int handle) { if (handle && out.n < 1024) out.handles[out.n++] = handle; };
    // bodies with their shapes (body 0 is the static world: its shapes get one static body of their own)
    int bodyIdx[4096];
    size_t nb = c.bodies.n < 4096 ? c.bodies.n : 4096;
    for (size_t i = 0; i < nb; ++i) bodyIdx[i] = -1;
    int* shapeHandle = (int*)calloc(c.shapes.n ? c.shapes.n : 1, sizeof(int));
    int* shapeIdx = (int*)malloc((c.shapes.n ? c.shapes.n : 1) * sizeof(int));
    ShapeIn* in = (ShapeIn*)malloc((c.shapes.n ? c.shapes.n : 1) * sizeof(ShapeIn));
    int* of = (int*)malloc((c.shapes.n ? c.shapes.n : 1) * sizeof(int));
    int* made = (int*)malloc((c.shapes.n ? c.shapes.n : 1) * sizeof(int));
    if (!shapeHandle || !shapeIdx || !in || !of || !made) {
        free(shapeHandle); free(shapeIdx); free(in); free(of); free(made);
        snprintf(out.err, sizeof out.err, "out of memory");
        return false;
    }
    for (size_t i = 0; i < c.shapes.n; ++i) shapeIdx[i] = -1;
    for (size_t b = 0; b < nb; ++b) {
        Xf bxf = compose(at, b == 0 ? kIdentity : xfOf(c.bodies[b].t, c.bodies[b].R));
        int n = 0;
        for (size_t i = 0; i < c.shapes.n; ++i) {
            const obey::PShape& sp = c.shapes[i];
            if (sp.body != (int)b) continue;
            const obey::EntMeta* em = i < m.shapes.n ? &m.shapes[i] : nullptr;
            Ent probe;
            memset(&probe, 0, sizeof probe);
            tagsParse(probe, em ? em->tags : nullptr);
            ShapeIn& si = in[n];
            si.local = relative(bxf, compose(at, xfOf(sp.pos, sp.R)));
            memcpy(si.dims, sp.dims, sizeof si.dims);
            si.rle = sp.rle;
            si.rleLen = sp.rleLen;
            si.palette = c.palettes[(size_t)sp.pi];
            si.scale = sp.scale;
            si.density = sp.density;
            si.collide = !sp.noCollide;
            si.unbreakable = sp.unbreakable || tagFind(probe, "unbreakable");
            si.visible = !tagFind(probe, "invisible");
            of[n++] = (int)i;
        }
        if (!n) continue;
        bodyIdx[b] = bld.makeBody(bld.ud, bxf, b != 0, n, in, made);
        if (bodyIdx[b] < 0) { snprintf(out.err, sizeof out.err, "no room for more objects"); continue; }
        const obey::EntMeta* bm = b < m.bodies.n ? &m.bodies[b] : nullptr;
        keep(addEnt(h, kBody, bodyIdx[b], bm ? scr(bm->script) : parentScript, bm ? bm->tags : nullptr));
        for (int k = 0; k < n; ++k) {
            int i = of[k];
            shapeIdx[i] = made[k];
            if (made[k] < 0) continue;
            const obey::EntMeta* em = (size_t)i < m.shapes.n ? &m.shapes[(size_t)i] : nullptr;
            shapeHandle[i] = addEnt(h, kShape, made[k], em ? scr(em->script) : parentScript, em ? em->tags : nullptr);
            keep(shapeHandle[i]);
        }
    }
    free(in); free(of); free(made);
    // joints
    for (size_t i = 0; i < c.joints.n; ++i) {
        const obey::JointEnt& j = c.joints[i];
        int a = j.A >= 0 && (size_t)j.A < c.shapes.n ? shapeIdx[j.A] : -1;
        int b = j.B >= 0 && (size_t)j.B < c.shapes.n ? shapeIdx[j.B] : -1;
        if (a < 0) continue;
        V3 pw = add(at.p, rotate(at.q, v3(j.p[0], j.p[1], j.p[2])));
        V3 ax = rotate(at.q, v3(j.axis[0], j.axis[1], j.axis[2]));
        int ji = bld.makeJoint(bld.ud, j.type, a, b, pw, ax, j.collide, j.size, j.lim, j.rotStrength, j.rotSpring);
        int raw = i < m.jointRaw.n ? m.jointRaw[i] : -1;
        const obey::EntMeta* em = raw >= 0 && (size_t)raw < m.rawJoints.n ? &m.rawJoints[(size_t)raw] : nullptr;
        int jh = addEnt(h, kJoint, ji, em ? scr(em->script) : parentScript, em ? em->tags : nullptr);
        if (jh) {
            h.ents[jh - 1].a = shapeHandle[j.A];
            h.ents[jh - 1].b = j.B >= 0 ? shapeHandle[j.B] : 0;
            h.ents[jh - 1].jtype = j.type;
        }
        keep(jh);
    }
    // lights: on their shape, else on the body they were made in (scale 0: markers the scripts read)
    for (size_t i = 0; i < c.lights.n; ++i) {
        const obey::LightRec& l = c.lights[i];
        const obey::EntMeta* em = i < m.lights.n ? &m.lights[i] : nullptr;
        int parent = 0;
        Xf parentXf = kIdentity;
        if (l.shape >= 0 && (size_t)l.shape < c.shapes.n && shapeHandle[l.shape]) {
            parent = shapeHandle[l.shape];
        } else if (em && em->body > 0 && (size_t)em->body < nb && bodyIdx[em->body] >= 0) {
            parent = handleOf(h, kBody, bodyIdx[em->body]);
        }
        if (parent) parentXf = entTransform(h, h.ents[parent - 1]);
        Xf world = compose(at, Xf{v3(l.t[0], l.t[1], l.t[2]), Q4{l.q[0], l.q[1], l.q[2], l.q[3]}});
        int lh = addEnt(h, kLight, (int)i, em ? scr(em->script) : parentScript, em ? em->tags : nullptr);
        if (lh) {
            h.ents[lh - 1].parent = parent;
            h.ents[lh - 1].local = parent ? relative(parentXf, world) : world;
        }
        keep(lh);
    }
    free(shapeHandle);
    free(shapeIdx);
    bld.finish(bld.ud);
    for (int k = 0; k < out.nscripts; ++k) scriptStart(h, out.scripts[k]);
    return out.n > 0;
}

// Where a spawned item goes: the prefab's own frame moved so the bottom of its shapes rests at
// `ground` (PC Teardown's spawn menu puts items on the surface you aim at), turned by yaw.
inline Xf spawnFrame(const obey::Prefab& p, V3 ground, double yawRad) {
    double lo[3], hi[3];
    obey::prefabBounds(p, lo, hi);
    V3 centre = v3(0.5 * (lo[0] + hi[0]), lo[1], 0.5 * (lo[2] + hi[2]));
    Q4 q = {0, sin(yawRad / 2), 0, cos(yawRad / 2)};
    V3 off = rotate(q, centre);
    return Xf{sub(add(ground, v3(0, 0.02, 0)), off), q};
}

}  // namespace sh
