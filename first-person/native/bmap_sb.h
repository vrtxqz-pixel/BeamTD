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
inline void reach(const sb::Car& c, float dt, sb::V3* lo, sb::V3* hi, int* stray = nullptr) {
    sb::bodyBounds(c, lo, hi, stray);  // v94: the nodes still with the car
    float m = 0.7f + fabsf(c.speed) * fminf(dt, 0.1f) * 1.5f;
    *lo = *lo - sb::v3(m, m, m);
    *hi = *hi + sb::v3(m, m, m);
}

// Fills st from the map round car c (scratch: cap triangles) and points w at it; *full when the box
// held more triangles than fitted (the nearest ones are not chosen: a car-sized box holds a few
// hundred, Grid Map's densest a few thousand).
inline bool gather(const bmap::Map& m, const sb::Car& c, float dt, sb::MapStore& st, sb::World& w, bmap::Tri* scratch, int cap, bool* full = nullptr) {
    sb::V3 lo, hi;
    int stray = 0;
    reach(c, dt, &lo, &hi, &stray);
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
    if (stray && st.s.ground)  // v94: a piece left outside the box still meets the terrain under it
        for (int i = 0; i < c.n; ++i) {
            const sb::V3 p = sb::nodeP(c, i);
            if (p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y && p.z >= lo.z && p.z <= hi.z) continue;
            float gh;
            sb::V3 tn;
            if (st.s.ground(st.s.ctx, p.x, p.z, &gh, &tn)) st.s.terTop = fmaxf(st.s.terTop, gh + 0.5f);
        }
    w.map = &st.s;
    return ok;
}

// Whether segment a -> b (relative to sh) crosses a mesh triangle of s (not the terrain): the
// crossing sb::mapNode stops a node at.
inline bool segHit(const sb::MapSurf& s, sb::V3 sh, sb::V3 a, sb::V3 b) {
    if (!s.nTri) return false;
    int c0[3], c1[3];
    const float pa[3] = {a.x + sh.x, a.y + sh.y, a.z + sh.z}, pb[3] = {b.x + sh.x, b.y + sh.y, b.z + sh.z};
    for (int k = 0; k < 3; ++k) {
        c0[k] = (int)floorf((fminf(pa[k], pb[k]) - s.org[k]) / s.cell);
        c1[k] = (int)floorf((fmaxf(pa[k], pb[k]) - s.org[k]) / s.cell);
        if (c1[k] < 0 || c0[k] >= s.dims[k]) return false;
        if (c0[k] < 0) c0[k] = 0;
        if (c1[k] >= s.dims[k]) c1[k] = s.dims[k] - 1;
    }
    for (int z = c0[2]; z <= c1[2]; ++z)
        for (int y = c0[1]; y <= c1[1]; ++y)
            for (int x = c0[0]; x <= c1[0]; ++x) {
                int bi = x + s.dims[0] * (y + s.dims[1] * z);
                for (int k = s.start[bi]; k < s.start[bi + 1]; ++k) {
                    const sb::MapTri& t = s.tri[s.list[k]];
                    if (t.terrain) continue;
                    const sb::V3 oa = sb::offFrom(a, sh, t.a), ob = sb::offFrom(b, sh, t.a);
                    float so = sb::dot(oa, t.n), sp = sb::dot(ob, t.n);
                    if ((so >= 0) == (sp >= 0)) continue;
                    if (sb::inMapTri(t, oa + (ob - oa) * (so / (so - sp)))) return true;
                }
            }
    return false;
}

// v93: whether a car put down with its nodes at P[0..n) (relative to sh) would be caught in the map.
// Nodes meet mesh triangles only by crossing them, so a car placed across a wall (the repair after a
// crash into one) stays stuck in it. Blocked: a segment from the car's centre to a node, or a beam
// (skip[i] set: left out, e.g. broken), crosses a mesh triangle, or a node is over 25 cm under the
// terrain. *towards (optional): the summed direction from the centre to what blocks it. Returns how
// many segments and nodes are blocked (0: clear).
inline int blocked(const bmap::Map& m, sb::MapStore& st, bmap::Tri* scratch, int cap, sb::V3 sh, const sb::V3* P, int n,
                   const sb::BeamDef* beams, int nb, const uint8_t* skip, sb::V3 centre, sb::V3* towards = nullptr) {
    if (towards) *towards = sb::v3(0, 0, 0);
    if (n <= 0) return 0;
    sb::V3 lo = centre, hi = centre;
    for (int k = 0; k < n; ++k) {
        lo = sb::v3(fminf(lo.x, P[k].x), fminf(lo.y, P[k].y), fminf(lo.z, P[k].z));
        hi = sb::v3(fmaxf(hi.x, P[k].x), fmaxf(hi.y, P[k].y), fmaxf(hi.z, P[k].z));
    }
    lo = lo + sh - sb::v3(0.2f, 0.2f, 0.2f);
    hi = hi + sh + sb::v3(0.2f, 0.2f, 0.2f);
    const float l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
    int nt = bmap::trisInBox(m, l, h, scratch, cap);
    sb::buildMapSurf(st, lo, hi, nt, [&](int i, float* v, bool* ter) {
        memcpy(v, scratch[i].v, 36);
        *ter = scratch[i].terrain;
    });
    const sb::MapSurf& s = st.s;
    int bad = 0;
    sb::V3 dir = sb::v3(0, 0, 0);
    for (int k = 0; k < n; ++k) {
        bool b = segHit(s, sh, centre, P[k]);
        if (!b && m.ter.n) {
            float y;
            const sb::V3 w = P[k] + sh;
            b = bmap::height(m, w.x, w.z, &y) && w.y < y - 0.25f;
        }
        if (b) { ++bad; dir = dir + (P[k] - centre); }
    }
    for (int i = 0; i < nb; ++i) {
        if ((skip && skip[i]) || beams[i].a >= n || beams[i].b >= n) continue;
        if (segHit(s, sh, P[beams[i].a], P[beams[i].b])) { ++bad; dir = dir + ((P[beams[i].a] + P[beams[i].b]) * 0.5f - centre); }
    }
    if (towards) *towards = dir;
    return bad;
}

}  // namespace bmsb
