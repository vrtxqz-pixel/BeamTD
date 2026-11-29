// Spawn mods (spawnmods.h): one prefab of a mod ZIP built for spawning at runtime. The
// same builder as Workshop maps (obey_build.h runScene: the XML walk, VOX, voxboxes,
// holes, joints, lights) in spawn mode: the mod's own 0.1 m voxels, no safety floor, and
// each entity's tags, name and <script> kept for the script host. The result stays in
// memory (Prefab); the shim turns it into engine bodies, shapes, joints and lights.
// Engine independent; tools/prefab_cli.cpp prints a build on the desktop.
#pragma once
#include "obey_build.h"

namespace obey {

struct Prefab {
    Source src;
    Conv* c = nullptr;
    Meta meta;
    Err err = {};
    char xml[200] = "";
    char modDir[200] = "";  // the prefab's mod folder inside the ZIP ("" = the root)
};

inline void prefabFree(Prefab& p) {
    if (p.c) {
        convFree(*p.c);
        xfree(p.c);
        p.c = nullptr;
    }
    metaFree(p.meta);
    sourceClose(p.src);
}

// Builds `xml` (a spawn.txt file: "MOD/kvn.xml") of the spawn mod ZIP at zipPath.
inline bool prefabBuild(const char* zipPath, const char* xml, Prefab& p, size_t budget = 256u << 20) {
    memReset(budget, nullptr);
    p.err = Err();
    const char* name = (!strncmp(xml, "MOD/", 4) || !strncmp(xml, "mod/", 4)) ? xml + 4 : xml;
    snprintf(p.xml, sizeof p.xml, "%s", name);
    if (!sourceOpen(p.src, zipPath, p.err)) return false;
    p.c = (Conv*)xcalloc(sizeof(Conv));
    if (!p.c) return oom(p.err);
    Conv& c = *p.c;
    c.src = &p.src;
    c.step = c.gstep = 1;
    c.cell = 0.1;
    c.layers = "";
    c.err = &p.err;
    c.floorPi = c.vbPi = -1;
    c.meta = &p.meta;
    c.prefab = true;
    for (int i = 0; i < 3; ++i) { c.bounds[0][i] = INFINITY; c.bounds[1][i] = -INFINITY; }
    if (!c.bodies.push(BodyRec())) return oom(p.err);  // body 0: the static world
    bool ok = !mem().over && runScene(c, p.xml);
    if (!ok && mem().over) snprintf(p.err.msg, sizeof p.err.msg, "the item needs more than %zu MB to build", budget >> 20);
    return ok;
}

// The bounding box of the built shapes (world = the prefab's own frame), from the voxel grids.
inline void prefabBounds(const Prefab& p, double lo[3], double hi[3]) {
    for (int k = 0; k < 3; ++k) { lo[k] = INFINITY; hi[k] = -INFINITY; }
    const Conv& c = *p.c;
    for (size_t i = 0; i < c.shapes.n; ++i) {
        const PShape& s = c.shapes[i];
        for (int corner = 0; corner < 8; ++corner) {
            double l[3] = {(corner & 1) ? s.dims[0] * s.scale : 0, (corner & 2) ? s.dims[1] * s.scale : 0, (corner & 4) ? s.dims[2] * s.scale : 0};
            for (int k = 0; k < 3; ++k) {
                double w = s.pos[k] + s.R[k * 3 + 0] * l[0] + s.R[k * 3 + 1] * l[1] + s.R[k * 3 + 2] * l[2];
                if (w < lo[k]) lo[k] = w;
                if (w > hi[k]) hi[k] = w;
            }
        }
    }
}

}  // namespace obey
