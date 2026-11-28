// Prints what native/spawn_prefab.h builds from one prefab of a spawn mod ZIP: shapes,
// bodies, lights, joints and scripts with their tags - what the script host sees.
// Run: build/test/prefab_cli <mod.zip> MOD/kvn.xml
#include "../native/spawn_prefab.h"

using namespace obey;

static const char* str(const char* s) { return s ? s : ""; }

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: prefab_cli <mod.zip> <MOD/file.xml>\n"); return 2; }
    Prefab p;
    if (!prefabBuild(argv[1], argv[2], p)) { printf("failed: %s\n", p.err.msg); prefabFree(p); return 1; }
    Conv& c = *p.c;
    double lo[3], hi[3];
    prefabBounds(p, lo, hi);
    printf("%s: %zu shapes, %zu bodies, %zu palettes, %zu lights, %zu joints, %zu scripts, %zu locations\n", argv[2], c.shapes.n, c.bodies.n - 1,
           c.palettes.n, c.lights.n, c.joints.n, p.meta.scripts.n, c.rawLocs.n);
    printf("bounds %.3f %.3f %.3f .. %.3f %.3f %.3f\n", lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    for (size_t i = 0; i < p.meta.scripts.n; ++i) printf("script %zu: %s (parent %d)\n", i + 1, p.meta.scripts[i].file ? p.meta.scripts[i].file : "(none)", p.meta.scripts[i].parent);
    for (size_t i = 1; i < c.bodies.n; ++i) {
        const EntMeta* m = i < p.meta.bodies.n ? &p.meta.bodies[i] : nullptr;
        printf("body %zu: pos %.3f %.3f %.3f kind %d tags '%s' script %d\n", i, c.bodies[i].t[0], c.bodies[i].t[1], c.bodies[i].t[2], c.bodies[i].kind,
               m ? str(m->tags) : "", m ? m->script : 0);
    }
    for (size_t i = 0; i < c.shapes.n; ++i) {
        const PShape& s = c.shapes[i];
        const EntMeta* m = i < p.meta.shapes.n ? &p.meta.shapes[i] : nullptr;
        printf("shape %zu: body %d dims %d %d %d scale %.3f pal %d pos %.3f %.3f %.3f%s tags '%s' script %d\n", i, s.body, s.dims[0], s.dims[1], s.dims[2],
               s.scale, s.pi, s.pos[0], s.pos[1], s.pos[2], s.noCollide ? " nocollide" : "", m ? str(m->tags) : "", m ? m->script : 0);
    }
    for (size_t i = 0; i < c.lights.n; ++i) {
        const EntMeta* m = i < p.meta.lights.n ? &p.meta.lights[i] : nullptr;
        printf("light %zu: body %d pos %.3f %.3f %.3f shape %d scale %.2f tags '%s' script %d\n", i, m ? m->body : -1, c.lights[i].t[0], c.lights[i].t[1], c.lights[i].t[2],
               c.lights[i].shape, m ? m->scale : 1.0, m ? str(m->tags) : "", m ? m->script : 0);
    }
    for (size_t i = 0; i < c.joints.n; ++i) {
        int raw = i < p.meta.jointRaw.n ? p.meta.jointRaw[i] : -1;
        const EntMeta* m = raw >= 0 && (size_t)raw < p.meta.rawJoints.n ? &p.meta.rawJoints[(size_t)raw] : nullptr;
        printf("joint %zu: type %d shapes %d %d at %.3f %.3f %.3f tags '%s'\n", i, c.joints[i].type, c.joints[i].A, c.joints[i].B, c.joints[i].p[0],
               c.joints[i].p[1], c.joints[i].p[2], m ? str(m->tags) : "");
    }
    for (size_t i = 0; i < c.issues.n; ++i) printf("issue %s: %s (x%lld)\n", c.issues[i].kind, c.issues[i].msg, (long long)c.issues[i].count);
    prefabFree(p);
    return 0;
}
