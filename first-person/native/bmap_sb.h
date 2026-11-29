// A BeamNG mesh map (native/bmap.h) as the soft-body cars' world (native/softbody.h): the map's
// triangles round a car gathered once a frame into its MapStore, and the terrain's height query.
// Engine independent: native/bmap_glue.h uses it in the game, tools/test_softbody.cpp on the desktop.
#pragma once
#include "bmap.h"
#include "softbody.h"

namespace bmsb {

inline bool ground(const void* ctx, float x, float z, float* y, sb::V3* n) {
    float nv[3];
    if (!bmap::height(*(const bmap::Map*)ctx, x, z, y, nv)) return false;
    *n = sb::v3(nv[0], nv[1], nv[2]);
    return true;
}

// The box the car can reach this frame, as the voxel grid's (softbody_glue.h buildGrid).
inline void reach(const sb::Car& c, float dt, sb::V3* lo, sb::V3* hi) {
    sb::bounds(c, lo, hi);
    float m = 0.7f + fabsf(c.speed) * fminf(dt, 0.1f) * 1.5f;
    *lo = *lo - sb::v3(m, m, m);
    *hi = *hi + sb::v3(m, m, m);
}

// Fills st from the map round car c (scratch: cap triangles) and points w at it; *full when the box
// held more triangles than fitted (the nearest ones are not chosen: a car-sized box holds a few
// hundred, Grid Map's densest a few thousand).
inline bool gather(const bmap::Map& m, const sb::Car& c, float dt, sb::MapStore& st, sb::World& w, bmap::Tri* scratch, int cap, bool* full = nullptr) {
    sb::V3 lo, hi;
    reach(c, dt, &lo, &hi);
    const float l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
    bool over = false;
    int n = bmap::trisInBox(m, l, h, scratch, cap, &over);
    if (full) *full = over;
    bool ok = sb::buildMapSurf(st, lo, hi, n, [&](int i, float* v, bool* ter) {
        memcpy(v, scratch[i].v, 36);
        *ter = scratch[i].terrain;
    });
    st.s.ctx = &m;
    st.s.ground = m.ter.n ? ground : nullptr;
    if (st.s.ground && st.s.terTop < -1e29f) {
        // no terrain triangle in the box (a hole, or outside it): nodes still ask, in case they are under it
        st.s.terTop = hi.y;
    }
    w.map = &st.s;
    return ok;
}

}  // namespace bmsb
