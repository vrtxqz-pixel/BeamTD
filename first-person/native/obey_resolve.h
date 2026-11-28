// Obey builder: tdmod_obey.resolve (joints, ropes, water, locations against the shapes)
// and tdmod_obey.assemble + renumber + tdmod_scene.dump/validate (the entity tree, ids in
// file order, the scene bytes through zlib level 6).
#pragma once
#include "obey_conv.h"

namespace obey {

const double kDegToRad = M_PI / 180.0;  // math.radians

// ---- ShapeIndex / voxels_near ------------------------------------------------------------
// voxels_near(sh, p, r): *d = distance (m) to the nearest solid voxel, *count = solid
// voxels within r; *hit false when none is within r. Errors: math.floor of inf/NaN.
inline bool voxelsNear(PShape& sh, const double* p, double r, bool* hit, double* d, int64_t* count, Err& e) {
    *hit = false;
    *count = 0;
    double s = sh.scale, rt[9], dd[3] = {p[0] - sh.pos[0], p[1] - sh.pos[1], p[2] - sh.pos[2]}, l[3];
    tr3(sh.R, rt);
    mv3(rt, dd, l);
    for (int i = 0; i < 3; ++i) l[i] = l[i] / s;
    double rv = r / s, lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
        double f = 0, c = 0;
        if (!pyFloor(l[i] - rv, &f, e) || !pyCeil(l[i] + rv, &c, e)) return false;
        lo[i] = pyMax(0.0, f);
        hi[i] = pyMin((double)sh.dims[i], c);
    }
    if (lo[0] >= hi[0] || lo[1] >= hi[1] || lo[2] >= hi[2]) return true;
    if (!shapeOcc(sh)) return oom(e);
    int x0 = (int)lo[0], x1 = (int)hi[0], y0 = (int)lo[1], y1 = (int)hi[1], z0 = (int)lo[2], z1 = (int)hi[2];
    int dx = sh.dims[0], dy = sh.dims[1];
    double best = INFINITY;
    bool any = false;
    for (int z = z0; z < z1; ++z) {
        double ez = npMaximum(npMaximum(z - l[2], 0.0), l[2] - (z + 1));
        for (int y = y0; y < y1; ++y) {
            double ey = npMaximum(npMaximum(y - l[1], 0.0), l[1] - (y + 1));
            size_t row = ((size_t)z * dy + y) * dx;
            for (int x = x0; x < x1; ++x) {
                size_t j = row + x;
                if (!(sh.occ[j >> 6] >> (j & 63) & 1)) continue;
                double ex = npMaximum(npMaximum(x - l[0], 0.0), l[0] - (x + 1));
                double dist = sqrt(ex * ex + ey * ey + ez * ez);
                if (!any || dist < best) best = dist;
                any = true;
                if (dist <= rv) ++*count;
            }
        }
    }
    if (!*count) return true;
    *hit = true;
    *d = best * s;
    return true;
}

struct Near {
    double d;
    int i;
};
struct ShapeIndex {
    Conv* c;
    Vec<double> box;  // lo xyz, hi xyz per shape
    Vec<int32_t> big;
    // grid cell -> shape indices (chained entries)
    struct Cell {
        int64_t x, y, z;
        int32_t head, tail;
    };
    Vec<Cell> cells;
    Index cellIdx;
    Vec<int32_t> entShape, entNext;
    static uint64_t key(int64_t x, int64_t y, int64_t z) {
        uint64_t h = (uint64_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)y * 0xC2B2AE3D27D4EB4Full ^ (uint64_t)z * 0x165667B19E3779F9ull;
        return h ^ (h >> 29);
    }
    int findCell(int64_t x, int64_t y, int64_t z) const {
        return cellIdx.find(key(x, y, z), [&](int k) { const Cell& q = cells[(size_t)k]; return q.x == x && q.y == y && q.z == z; });
    }
    void release() {
        box.release();
        big.release();
        cells.release();
        cellIdx.release();
        entShape.release();
        entNext.release();
    }
};
const double kCellM = 8.0;
inline bool indexBuild(ShapeIndex& ix, Conv& c, Err& e) {
    ix.c = &c;
    if (!ix.box.resize(c.shapes.n * 6)) return oom(e);
    for (size_t i = 0; i < c.shapes.n; ++i) {
        const PShape& sh = c.shapes[i];
        double* lo = &ix.box[i * 6];
        double* hi = lo + 3;
        boxCorners(sh.pos, sh.R, sh.dims, sh.scale, lo, hi, true);
        double c0[3] = {0, 0, 0}, c1[3] = {0, 0, 0};
        for (int k = 0; k < 3; ++k)
            if (!pyFloor(lo[k] / kCellM, &c0[k], e)) return false;
        for (int k = 0; k < 3; ++k)
            if (!pyFloor(hi[k] / kCellM, &c1[k], e)) return false;
        double n = (c1[0] - c0[0] + 1) * (c1[1] - c0[1] + 1) * (c1[2] - c0[2] + 1);
        bool huge = false;  // beyond int64 cells: always checked (only absurd coordinates)
        for (int k = 0; k < 3; ++k) huge |= fabs(c0[k]) > 4e18 || fabs(c1[k]) > 4e18;
        if (n > 512 || huge) {
            if (!ix.big.push((int32_t)i)) return oom(e);
            continue;
        }
        for (int64_t x = (int64_t)c0[0]; x <= (int64_t)c1[0]; ++x)
            for (int64_t y = (int64_t)c0[1]; y <= (int64_t)c1[1]; ++y)
                for (int64_t z = (int64_t)c0[2]; z <= (int64_t)c1[2]; ++z) {
                    int k = ix.findCell(x, y, z);
                    if (k < 0) {
                        if (!ix.cells.push(ShapeIndex::Cell{x, y, z, -1, -1}) || !ix.cellIdx.add(ShapeIndex::key(x, y, z))) return oom(e);
                        k = (int)ix.cells.n - 1;
                    }
                    int32_t ent = (int32_t)ix.entShape.n;
                    if (!ix.entShape.push((int32_t)i) || !ix.entNext.push(-1)) return oom(e);
                    ShapeIndex::Cell& cl = ix.cells[(size_t)k];
                    if (cl.tail < 0) cl.head = ent; else ix.entNext[(size_t)cl.tail] = ent;
                    cl.tail = ent;
                }
    }
    return true;
}
// ShapeIndex.near(p, r): sorted by (distance, index)
inline bool indexNear(ShapeIndex& ix, const double* p, double r, Vec<Near>& out, Err& e) {
    out.clear();
    double c0[3] = {0, 0, 0}, c1[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k)
        if (!pyFloor((p[k] - r) / kCellM, &c0[k], e)) return false;
    for (int k = 0; k < 3; ++k)
        if (!pyFloor((p[k] + r) / kCellM, &c1[k], e)) return false;
    Vec<int32_t> cand;
    for (size_t k = 0; k < ix.big.n; ++k)
        if (!cand.push(ix.big[k])) return oom(e);
    double span = (c1[0] - c0[0] + 1) * (c1[1] - c0[1] + 1) * (c1[2] - c0[2] + 1);
    auto addCell = [&](const ShapeIndex::Cell& cl) {
        for (int32_t en = cl.head; en >= 0; en = ix.entNext[(size_t)en])
            if (!cand.push(ix.entShape[(size_t)en])) return false;
        return true;
    };
    if (span > (double)ix.cells.n) {
        for (size_t k = 0; k < ix.cells.n; ++k) {
            const ShapeIndex::Cell& cl = ix.cells[k];
            if (cl.x >= c0[0] && cl.x <= c1[0] && cl.y >= c0[1] && cl.y <= c1[1] && cl.z >= c0[2] && cl.z <= c1[2] && !addCell(cl)) {
                cand.release();
                return oom(e);
            }
        }
    } else {
        for (int64_t x = (int64_t)c0[0]; x <= (int64_t)c1[0]; ++x)
            for (int64_t y = (int64_t)c0[1]; y <= (int64_t)c1[1]; ++y)
                for (int64_t z = (int64_t)c0[2]; z <= (int64_t)c1[2]; ++z) {
                    int k = ix.findCell(x, y, z);
                    if (k >= 0 && !addCell(ix.cells[(size_t)k])) { cand.release(); return oom(e); }
                }
    }
    if (!sortStable(cand.p, cand.n, [](int32_t a, int32_t b) { return a < b; })) { cand.release(); return oom(e); }
    bool ok = true;
    for (size_t k = 0; k < cand.n && ok; ++k) {
        if (k && cand[k] == cand[k - 1]) continue;
        int i = cand[k];
        const double* lo = &ix.box[(size_t)i * 6];
        const double* hi = lo + 3;
        bool outside = false;
        for (int q = 0; q < 3; ++q) outside |= p[q] < lo[q] - r || p[q] > hi[q] + r;
        if (outside) continue;
        bool hit = false;
        double d = 0;
        int64_t n = 0;
        ok = voxelsNear(ix.c->shapes[(size_t)i], p, r, &hit, &d, &n, e);
        if (ok && hit && !out.push(Near{d, i})) ok = oom(e);
    }
    cand.release();
    if (ok && !sortStable(out.p, out.n, [](const Near& a, const Near& b) { return a.d < b.d || (a.d == b.d && a.i < b.i); }))
        ok = oom(e);
    return ok;
}

// ---- resolve --------------------------------------------------------------------------------
inline uint8_t bodyKind(const Conv& c, int b) { return b ? c.bodies[(size_t)b].kind : (uint8_t)kKindNone; }

// "<joint> with an unreadable attribute (%s)" % str(e)[:60]
inline bool unreadable(Conv& c, const char* kind, Err& e) {
    if (mem().over || e.cancelled) { *c.err = e; return false; }
    Str m = S(e.msg);
    size_t n = u8prefix(m, 60);
    return issuef(c, "omitted", "<%s> with an unreadable attribute (%.*s)", kind, (int)n, e.msg) || oom(*c.err);
}

inline bool resolveJoint(Conv& c, ShapeIndex& ix, const RawJoint& j, Vec<Near>& near, Err& e) {
    const char* type = aget(j.attrs, "type");
    Str ts = pyStrip(S(truthy(type) ? type : "ball"));
    int jt = 0;
    {
        char* low = lowerAscii(ts);
        if (!low) return oom(e);
        if (!strcmp(low, "ball")) jt = kBall;
        else if (!strcmp(low, "hinge")) jt = kHinge;
        else if (!strcmp(low, "prismatic")) jt = kPrismatic;
        xfree(low);
    }
    if (!jt) {
        char t[256], rep[300];
        size_t n = u8prefix(ts, 20);
        snprintf(t, sizeof t, "%.*s", (int)n, ts.p);
        lowerUtf8(t);
        pyRepr(t, rep, sizeof rep);
        return issuef(c, "omitted", "joint of unknown type %s", rep) || oom(e);
    }
    double size;
    if (!nums(aget(j.attrs, "size"), 1, 0.1, &size, e)) return false;
    if (!(size > 0)) size = 0.1;
    if (!indexNear(ix, j.t, size, near, e)) return false;
    if (!near.n) return issue(c, "omitted", "joint with no shape within its size (nothing to join)") || oom(e);
    int first = j.hasParent ? j.first : 0, last = j.hasParent ? j.last : 0;
    int A = near[0].i;
    for (size_t k = 0; k < near.n; ++k)
        if (first <= near[k].i && near[k].i < last) { A = near[k].i; break; }
    int ba = c.shapes[(size_t)A].body, B = -1;
    for (size_t k = 0; k < near.n && B < 0; ++k)
        if (c.shapes[(size_t)near[k].i].body != ba) B = near[k].i;
    int bb = B >= 0 ? c.shapes[(size_t)B].body : 0;
    if (bodyKind(c, ba) == kKindWheel || bodyKind(c, bb) == kKindWheel)
        return issue(c, "omitted", "joint on a vehicle wheel (the game's car code turns the wheels)") || oom(e);
    if (!ba && !bb) return issue(c, "omitted", "joint on fixed shapes only (nothing moves)") || oom(e);
    if (B < 0 && !issue(c, "approximation", "joint with one shape: held to the world")) return oom(e);
    JointEnt je;
    if (!nums(aget(j.attrs, "limits"), 2, 0.0, je.lim, e)) return false;
    if (jt != kPrismatic)
        for (int k = 0; k < 2; ++k) je.lim[k] = je.lim[k] * kDegToRad;
    je.type = jt;
    je.A = A;
    je.B = B;
    memcpy(je.p, j.t, sizeof je.p);
    je.axis[0] = j.R[2];
    je.axis[1] = j.R[5];
    je.axis[2] = j.R[8];
    je.collide = isTrue(aget(j.attrs, "collide"));
    je.size = size;
    if (!nums(aget(j.attrs, "rotstrength"), 1, 0.5, &je.rotStrength, e) || !nums(aget(j.attrs, "rotspring"), 1, 0.5, &je.rotSpring, e))
        return false;
    return c.joints.push(je) || oom(e);
}

inline bool resolveRope(Conv& c, ShapeIndex& ix, const RawRope& rp, Vec<Near>& near, Err& e) {
    if (rp.nends != 2) return issue(c, "omitted", "rope without exactly two end <location>s") || oom(e);
    RopeEnt r;
    int ends[2];
    for (int k = 0; k < 2; ++k) {
        if (!indexNear(ix, rp.ends[k], 0.1, near, e)) return false;
        ends[k] = near.n ? near[0].i : -1;
    }
    double slack;
    if (!nums(aget(rp.attrs, "slack"), 1, 0.0, &slack, e)) return false;
    r.length = pyMax(0.05, pyDist(rp.ends[0], rp.ends[1]) + slack);
    double kc = 0;
    if (!pyCeil(r.length / 0.4, &kc, e)) return false;
    r.knots = (int)pyMin(256, pyMax(10, kc + 1));
    double col[4] = {0.0, 0.0, 0.0, 1.0};
    if (truthy(aget(rp.attrs, "color")) && !nums(aget(rp.attrs, "color"), 3, 0.0, col, e)) return false;
    for (int k = 0; k < 4; ++k) r.color[k] = pyMin(1.0, pyMax(0.0, col[k]));
    if (!nums(aget(rp.attrs, "strength"), 1, 1.0, &r.strength, e) || !nums(aget(rp.attrs, "maxstretch"), 1, 0.0, &r.maxstretch, e))
        return false;
    r.A = ends[0];
    r.B = ends[1];
    memcpy(r.ends, rp.ends, sizeof r.ends);
    if (!c.ropes.push(r)) return oom(e);
    if (ends[0] < 0 || ends[1] < 0) return issue(c, "approximation", "rope end with no shape at it: held to the world") || oom(e);
    return true;
}

// tdmod_obey._water_box: a <water> without an outline is Teardown's box water; the engine only
// knows outlines (it skips one of under 3 points), so the box becomes a square in the water's
// XZ plane: its size centred on its position (inferred), or without a size every shape of the
// map and kWaterMarginM more (New York mini's sea, Boeing 737's ocean). *hx = 0: none.
const double kWaterMarginM = 100;
inline bool waterBox(Conv& c, const RawWater& w, double* hx, double* hz, Err& e) {
    *hx = *hz = 0;
    const char* type = aget(w.attrs, "type");
    if (!strcmp(truthy(type) ? type : "box", "polygon")) return issue(c, "omitted", "polygon water with fewer than 3 <vertex>") || oom(e);
    const char* size = aget(w.attrs, "size");
    if (truthy(size)) {
        double s[2];
        if (!nums(size, 2, 0.0, s, e)) return false;
        if (!(s[0] > 0 && s[1] > 0)) return issue(c, "omitted", "water box without a positive size") || oom(e);
        if (!issue(c, "approximation", "water box: its size centred on its position (inferred)")) return oom(e);
        *hx = s[0] / 2;
        *hz = s[1] / 2;
        return true;
    }
    double r = 0;
    if (c.bounds[0][0] <= c.bounds[1][0])
        for (int i = 0; i < 2; ++i)
            for (int k = 0; k < 2; ++k) {
                double dx = c.bounds[i][0] - w.t[0], dz = c.bounds[k][2] - w.t[2];
                r = pyMax(r, sqrt(dx * dx + dz * dz));
            }
    *hx = *hz = ceil(r) + kWaterMarginM;
    return issue(c, "approximation", "water without an outline or size covers the whole map (the PC game's default box)") || oom(e);
}

inline bool resolveWater(Conv& c, const RawWater& w, Err& e) {
    const double* verts = w.verts;
    int nverts = w.nverts;
    double box[8];
    if (nverts < 3) {
        double hx, hz;
        if (!waterBox(c, w, &hx, &hz, e)) return false;
        if (hx <= 0) return true;
        const double sq[8] = {-hx, -hz, hx, -hz, hx, hz, -hx, hz};
        memcpy(box, sq, sizeof box);
        verts = box;
        nverts = 4;
    }
    if (nverts > kMaxWaterVertices) return issuef(c, "omitted", "water outline over %d vertices", kMaxWaterVertices) || oom(e);
    static const char* const keys[5] = {"depth", "wave", "ripple", "motion", "foam"};
    static const double dflt[5] = {10.0, 0.5, 1.0, 0.5, 0.5};
    WaterEnt we;
    for (int k = 0; k < 5; ++k)
        if (!nums(aget(w.attrs, keys[k]), 1, dflt[k], &we.f[k], e)) return false;
    we.f[4] = pyMin(1.0, pyMax(0.0, we.f[4]));
    memcpy(we.t, w.t, sizeof we.t);
    memcpy(we.R, w.R, sizeof we.R);
    we.verts = (double*)xmalloc(sizeof(double) * 2 * (size_t)nverts);
    if (!we.verts) return oom(e);
    memcpy(we.verts, verts, sizeof(double) * 2 * (size_t)nverts);
    we.nverts = nverts;
    if (!c.waters.push(we)) { xfree(we.verts); return oom(e); }
    if (truthy(aget(w.attrs, "color")) || truthy(aget(w.attrs, "visibility")))
        return issue(c, "approximation", "water colour and visibility: the engine has no such field (game default water)") || oom(e);
    return true;
}

// parse_tags / ascii_name
inline bool parseTags(const char* s, Tag2** out, int* n) {
    *out = nullptr;
    *n = 0;
    Vec<Tag2> v;
    bool ok = true;
    pySplit(S(s), [&](Str tok) {
        Tag2 t;
        size_t kl = 0, vl = 0;
        const uint8_t *p = (const uint8_t*)tok.p, *end = p + tok.n;
        bool val = false;
        while (p < end) {
            uint32_t ch = u8next(p, end);
            if (!val && ch == '=') { val = true; continue; }
            if (ch > 32 && ch < 127) {
                if (!val && kl < 64) t.k[kl++] = (char)ch;
                else if (val && vl < 64) t.v[vl++] = (char)ch;
            }
        }
        t.k[kl] = 0;
        t.v[vl] = 0;
        if (kl && v.n < 255 && !v.push(t)) ok = false;
        return ok;
    });
    if (!ok) { v.release(); return false; }
    *out = v.p;
    *n = (int)v.n;
    return true;
}
inline void asciiName(const char* s, char* out) {
    size_t k = 0;
    const uint8_t *p = (const uint8_t*)(s ? s : ""), *end = p + strlen((const char*)p);
    while (p < end && k < 64) {
        uint32_t ch = u8next(p, end);
        if (ch > 31 && ch < 127) out[k++] = (char)ch;
    }
    out[k] = 0;
}

inline bool resolveLocation(Conv& c, const RawLoc& l, Vec<int32_t>& vpIdx) {
    Err& e = *c.err;
    Tag2* tags;
    int nt;
    if (!parseTags(l.tags, &tags, &nt)) return oom(e);
    if (!l.vehicle) {
        LocEnt le;
        memcpy(le.t, l.t, sizeof le.t);
        memcpy(le.R, l.R, sizeof le.R);
        le.tags = tags;
        le.ntags = nt;
        asciiName(l.name, le.name);
        if (!c.locs.push(le)) { xfree(tags); return oom(e); }
        return true;
    }
    int32_t& vi = vpIdx[(size_t)l.vehicle];
    if (vi < 0) {
        VPoints vp;
        memset((void*)&vp, 0, sizeof vp);
        vp.vehicle = l.vehicle;
        if (!c.vpoints.push(vp)) { xfree(tags); return oom(e); }
        vi = (int32_t)c.vpoints.n - 1;
    }
    VPoints& pts = c.vpoints[(size_t)vi];
    const BodyRec& vb = c.bodies[(size_t)l.vehicle];
    auto has = [&](const char* k) {
        for (int i = 0; i < nt; ++i)
            if (!strcmp(tags[i].k, k)) return true;
        return false;
    };
    bool used = false, ok = true;
    static const char* const names[4] = {"camera", "player", "exit", "propeller"};
    for (int k = 0; k < 4; ++k)
        if (has(names[k]) && !pts.has[k]) {
            toLocal(vb.t, vb.R, l.t, pts.pt[k]);
            pts.has[k] = true;
            used = true;
        }
    if (has("exhaust")) {
        Exhaust ex;
        double rt[9], m[9];
        toLocal(vb.t, vb.R, l.t, ex.p);
        tr3(vb.R, rt);
        mul3(rt, l.R, m);
        quatFromMatrix(m, ex.q);
        ok = pts.exhaust.push(ex);
        used = true;
    }
    if (ok && has("vital")) {
        Vital v;
        v.body = l.body ? l.body : l.vehicle;
        memcpy(v.p, l.t, sizeof v.p);
        ok = pts.vital.push(v);
        used = true;
    }
    if (ok && !used) {
        char j[512];
        size_t k = 0;
        for (int i = 0; i < nt && k < 64; ++i) {
            if (i) j[k++] = ' ';
            size_t n = strlen(tags[i].k);
            memcpy(j + k, tags[i].k, n);
            k += n;
        }
        j[k < 30 ? k : 30] = 0;
        ok = issuef(c, "omitted", "vehicle location for scripts only (%s)", j[0] ? j : "no tags");
    }
    xfree(tags);
    return ok || oom(e);
}

// tdmod_obey._light: the shape a <light> belongs to - one of its enclosing <vox>'s with a solid
// voxel within kLightReach, else any shape it is inside, else none (-1: fixed, unbreakable).
// The engine then switches it off when its voxel or shape breaks and moves it with the body.
const double kLightReach = 0.5;
inline bool resolveLight(ShapeIndex& ix, LightRec& l, Vec<Near>& near, Err& e) {
    l.shape = -1;
    if (!indexNear(ix, l.t, kLightReach, near, e)) return false;
    int first = l.hasParent ? l.first : 0, last = l.hasParent ? l.last : 0;
    for (size_t k = 0; k < near.n && l.shape < 0; ++k)
        if (first <= near[k].i && near[k].i < last) l.shape = near[k].i;
    for (size_t k = 0; k < near.n && l.shape < 0; ++k)
        if (near[k].d == 0.0) l.shape = near[k].i;
    return true;
}

inline bool resolveAll(Conv& c) {
    Err& err = *c.err;
    setStage(c.prog, kResolving, (int64_t)(c.rawJoints.n + c.rawRopes.n + c.rawWaters.n));
    ShapeIndex ix;
    if (!indexBuild(ix, c, err)) { ix.release(); return false; }
    Vec<Near> near;
    bool ok = true;
    int64_t done = 0;
    for (size_t i = 0; ok && i < c.rawJoints.n; ++i) {
        Err e = Err();
        size_t nj = c.joints.n;
        if (!resolveJoint(c, ix, c.rawJoints[i], near, e)) ok = unreadable(c, "joint", e);
        for (size_t k = nj; ok && c.meta && k < c.joints.n; ++k)
            if (!c.meta->jointRaw.push((int32_t)i)) ok = oom(err);
        setDone(c.prog, ++done);
        if (cancelled(c.prog)) ok = cancelErr(err);
    }
    for (size_t i = 0; ok && i < c.rawRopes.n; ++i) {
        Err e = Err();
        if (!resolveRope(c, ix, c.rawRopes[i], near, e)) ok = unreadable(c, "rope", e);
        setDone(c.prog, ++done);
        if (cancelled(c.prog)) ok = cancelErr(err);
    }
    for (size_t i = 0; ok && i < c.rawWaters.n; ++i) {
        Err e = Err();
        if (!resolveWater(c, c.rawWaters[i], e)) ok = unreadable(c, "water", e);
        setDone(c.prog, ++done);
    }
    for (size_t i = 0; ok && i < c.lights.n; ++i) ok = resolveLight(ix, c.lights[i], near, err);
    near.release();
    ix.release();
    if (!ok) return false;
    Vec<int32_t> vpIdx;
    if (!vpIdx.resize(c.bodies.n)) return oom(err);
    for (size_t i = 0; i < vpIdx.n; ++i) vpIdx[i] = -1;
    for (size_t i = 0; ok && i < c.rawLocs.n; ++i) ok = resolveLocation(c, c.rawLocs[i], vpIdx);
    vpIdx.release();
    occFreeAll(c);
    return ok;
}

// ---- assemble ---------------------------------------------------------------------------------
enum { kEStatic, kEBody, kEShape, kELight, kEWheel, kEVehicle, kEJoint, kERope, kEWater, kELoc };
struct Ent {
    uint8_t kind;
    int64_t oldId;
    int ref;  // body / shape / light / wheel / vehicle / joint / rope / water / location index
    int first, last, next;
    int nkids;
    int64_t newId;
};
struct WheelRec {
    int64_t vehicle, vehicleBody, body, shape;
    double pos[3], rot[4], steer, drive, travel[2], radius, width, extraA, extraB;
};
struct VitalRec {
    int64_t body;
    double pos[3];
    int64_t count;
};
struct VehRec {
    int64_t body;
    double pos[3], rot[4];
    Vec<int64_t> wheels, refs;
    double f[10];  // VEHICLE values in order: topspeed spring damping acceleration strength friction antispin steerassist antiroll difflock
    double top, reverse;
    char sound[65];
    double pitch, pts[4][3];
    int64_t voxels;
    Vec<Exhaust> exhausts;
    Vec<VitalRec> vitals;
    double bounds;
};
struct Tree {
    Vec<Ent> ents;
    Vec<int32_t> roots;
    Vec<uint8_t> bodyPay;   // 56 per body entity (by ref)
    Vec<uint8_t> shapeHdr;  // 66 per shape
    Vec<uint8_t> lightPay;  // 108 per light
    Vec<WheelRec> wheels;
    Vec<VehRec> vehicles;
    Vec<int64_t> remap;     // old id -> new id (-1: not in the tree)
    int64_t count;          // entities
    void release() {
        ents.release();
        roots.release();
        bodyPay.release();
        shapeHdr.release();
        lightPay.release();
        wheels.release();
        for (size_t i = 0; i < vehicles.n; ++i) {
            vehicles[i].wheels.release();
            vehicles[i].refs.release();
            vehicles[i].exhausts.release();
            vehicles[i].vitals.release();
        }
        vehicles.release();
        remap.release();
    }
};
inline int newEnt(Tree& t, uint8_t kind, int64_t oldId, int ref) {
    Ent e{kind, oldId, ref, -1, -1, -1, 0, 0};
    if (!t.ents.push(e)) return -1;
    return (int)t.ents.n - 1;
}
inline void addKid(Tree& t, int parent, int kid) {
    Ent& p = t.ents[(size_t)parent];
    if (p.last < 0) p.first = kid; else t.ents[(size_t)p.last].next = kid;
    p.last = kid;
    p.nkids++;
}
inline void frameOf(const Conv& c, int b, const double** t, const double** R) {
    static const double zero[3] = {0.0, 0.0, 0.0};
    if (!b) { *t = zero; *R = kI3d; return; }
    *t = c.bodies[(size_t)b].t;
    *R = c.bodies[(size_t)b].R;
}

struct Asm {
    Conv& c;
    Tree& t;
    Vec<Vec<int32_t>> groups;  // shape indices per body
    int64_t counts[7];         // vehicles wheels joints ropes waters locations loose
    Vec<int32_t> shapeEnt;     // converter shape -> its entity in the tree (-1: not placed)
};
inline void asmFree(Asm& a) {
    for (size_t i = 0; i < a.groups.n; ++i) a.groups[i].release();
    a.groups.release();
    a.shapeEnt.release();
}
// body_entity(k): a dynamic body holding its shapes
inline int bodyEntity(Asm& a, int k) {
    Conv& c = a.c;
    Err& e = *c.err;
    const BodyRec& b = c.bodies[(size_t)k];
    size_t at = a.t.bodyPay.n;
    if (!a.t.bodyPay.resize(at + kBodySize)) { oom(e); return -1; }
    double q[4];
    quatFromMatrix(b.R, q);
    if (!dynamicBody(b.t, q, b.kind == kKindWheel, a.t.bodyPay.p + at, e)) return -1;
    int en = newEnt(a.t, kEBody, k + 1, (int)(at / kBodySize));
    if (en < 0) { oom(e); return -1; }
    const Vec<int32_t>& g = a.groups[(size_t)k];
    for (size_t i = 0; i < g.n; ++i) {
        int s = newEnt(a.t, kEShape, (int64_t)c.bodies.n + 1 + g[i], g[i]);
        if (s < 0) { oom(e); return -1; }
        addKid(a.t, en, s);
        a.shapeEnt[(size_t)g[i]] = s;
    }
    return en;
}

inline bool assemble(Conv& c, Tree& t) {
    Err& e = *c.err;
    setStage(c.prog, kAssembling, (int64_t)c.shapes.n);
    Asm a{c, t, Vec<Vec<int32_t>>(), {0, 0, 0, 0, 0, 0, 0}, Vec<int32_t>()};
    size_t nb = c.bodies.n;
    int64_t sid0 = (int64_t)nb + 1;
    int64_t nid = (int64_t)nb + 1 + (int64_t)c.shapes.n;
    if (!a.groups.resize(nb) || !t.shapeHdr.resize(c.shapes.n * kShapeHdrSize) || !a.shapeEnt.resize(c.shapes.n)) { asmFree(a); return oom(e); }
    for (size_t i = 0; i < a.shapeEnt.n; ++i) a.shapeEnt[i] = -1;
    Vec<int32_t> firstShape;
    if (!firstShape.resize(nb)) { asmFree(a); return oom(e); }
    for (size_t i = 0; i < nb; ++i) firstShape[i] = -1;
    for (size_t i = 0; i < c.shapes.n; ++i) {
        const PShape& sh = c.shapes[i];
        double pos[3], R[9], q[4];
        memcpy(pos, sh.pos, sizeof pos);
        memcpy(R, sh.R, sizeof R);
        if (sh.body) {
            const double *bt, *bR;
            frameOf(c, sh.body, &bt, &bR);
            double rt[9];
            toLocal(bt, bR, sh.pos, pos);
            tr3(bR, rt);
            mul3(rt, sh.R, R);
        }
        quatFromMatrix(R, q);
        if (!shapeHeader(pos, q, (uint32_t)sh.pi, sh.density, sh.noCollide, t.shapeHdr.p + i * kShapeHdrSize, e)) { asmFree(a); firstShape.release(); return false; }
        if (!a.groups[(size_t)sh.body].push((int32_t)i)) { asmFree(a); firstShape.release(); return oom(e); }
        if (firstShape[(size_t)sh.body] < 0) firstShape[(size_t)sh.body] = (int32_t)i;
    }
    bool ok = true;
    // vehicles, their parts and wheels
    Vec<uint8_t> inVehicle;
    Vec<int32_t> vroots;
    ok = inVehicle.resize(nb) || oom(e);
    int root0 = ok ? newEnt(t, kEStatic, 1, 0) : -1;
    if (ok && (root0 < 0 || !t.roots.push(root0))) ok = oom(e);
    for (size_t i = 0; ok && i < a.groups[0].n; ++i) {
        int s = newEnt(t, kEShape, sid0 + a.groups[0][i], a.groups[0][i]);
        if (s < 0) { ok = oom(e); break; }
        addKid(t, root0, s);
        a.shapeEnt[(size_t)a.groups[0][i]] = s;
    }
    Vec<int32_t> vpIdx;
    if (ok && !vpIdx.resize(nb)) ok = oom(e);
    for (size_t i = 0; ok && i < vpIdx.n; ++i) vpIdx[i] = -1;
    for (size_t i = 0; ok && i < c.vpoints.n; ++i) vpIdx[(size_t)c.vpoints[i].vehicle] = (int32_t)i;
    for (size_t v = 1; ok && v < nb; ++v) {
        if (c.bodies[v].kind != kKindVehicle) continue;
        if (cancelled(c.prog)) { ok = cancelErr(e); break; }
        if (!a.groups[v].n) {
            ok = issue(c, "omitted", "vehicle without chassis shapes (its other bodies stay loose)") || oom(e);
            continue;
        }
        Vec<int32_t> parts, wheels;
        for (size_t k = 1; ok && k < nb; ++k) {
            if (c.bodies[k].vehicle == (int)v && a.groups[k].n) ok = parts.push((int32_t)k) || oom(e);
            if (ok && c.bodies[k].kind == kKindWheel && c.bodies[k].parent == (int)v && a.groups[k].n) ok = wheels.push((int32_t)k) || oom(e);
        }
        inVehicle[v] = 1;
        for (size_t k = 0; k < parts.n; ++k) inVehicle[(size_t)parts[k]] = 1;
        for (size_t k = 0; k < wheels.n; ++k) inVehicle[(size_t)wheels[k]] = 1;
        int64_t vid = nid++;
        int chassis = ok ? bodyEntity(a, (int)v) : -1;
        if (chassis < 0) ok = false;
        const BodyRec& vb = c.bodies[v];
        VehRec vr;
        memset((void*)&vr, 0, sizeof vr);
        for (size_t wi = 0; ok && wi < wheels.n; ++wi) {
            int w = wheels[wi];
            int64_t wid = nid++;
            const PShape& sh = c.shapes[(size_t)firstShape[(size_t)w]];
            const BodyRec& wb = c.bodies[(size_t)w];
            WheelRec wr;
            toLocal(vb.t, vb.R, wb.t, wr.pos);
            double width = sh.dims[0] * sh.scale;
            const char* travel = aget(wb.attrs, "travel");
            if (truthy(travel)) ok = nums(travel, 2, 0.0, wr.travel, e);
            else { wr.travel[0] = -0.1; wr.travel[1] = 0.1; }
            double rt[9], m[9];
            tr3(vb.R, rt);
            mul3(rt, wb.R, m);
            quatFromMatrix(m, wr.rot);
            ok = ok && nums(aget(wb.attrs, "steer"), 1, 0.0, &wr.steer, e) && nums(aget(wb.attrs, "drive"), 1, 0.0, &wr.drive, e);
            if (!ok) { e.fatal = true; break; }
            wr.vehicle = vid;
            wr.vehicleBody = (int64_t)v + 1;
            wr.body = w + 1;
            wr.shape = sid0 + firstShape[(size_t)w];
            wr.radius = sh.dims[1] * sh.scale / 2;
            wr.width = width;
            wr.extraA = copysign(width, wr.pos[0]);
            wr.extraB = -wr.pos[1];
            int wbody = bodyEntity(a, w);
            int we = wbody >= 0 ? newEnt(t, kEWheel, wid, (int)t.wheels.n) : -1;
            if (wbody < 0 || we < 0 || !t.wheels.push(wr) || !vr.wheels.push(wid)) {
                if (!e.msg[0]) oom(e);
                ok = false;
                break;
            }
            addKid(t, we, wbody);
            addKid(t, chassis, we);
        }
        static const char* const vkeys[10] = {"topspeed", "spring", "damping", "acceleration", "strength", "friction", "antispin",
                                              "steerassist", "antiroll", "difflock"};
        static const double vdef[10] = {70.0, 1.0, 1.0, 1.0, 1.0, 1.3, 0.0, 0.0, 0.0, 0.0};
        for (int k = 0; ok && k < 10; ++k)
            if (!nums(aget(vb.attrs, vkeys[k]), 1, vdef[k], &vr.f[k], e)) { e.fatal = true; ok = false; }
        // sound: (va.get("sound") or "").split()
        Str snd[2] = {{"", 0}, {"", 0}};
        int nsnd = 0;
        pySplit(S(aget(vb.attrs, "sound")), [&](Str tok) { if (nsnd < 2) snd[nsnd] = tok; ++nsnd; return nsnd < 2; });
        int vp = vpIdx[v];
        // bounds over the chassis and part shapes, in the vehicle's frame
        double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        bool anyShape = false;
        for (size_t pk = 0; ok && pk <= parts.n; ++pk) {
            int k = pk == 0 ? (int)v : parts[pk - 1];
            for (size_t si = 0; si < c.shapes.n; ++si) {
                const PShape& sh = c.shapes[si];
                if (sh.body != k) continue;
                anyShape = true;
                for (int cc = 0; cc < 8; ++cc) {
                    double q[3], d[3], w[3], pl[3];
                    for (int i = 0; i < 3; ++i) q[i] = (cc >> i) & 1 ? sh.dims[i] * sh.scale : 0.0;
                    mv3(sh.R, q, d);
                    for (int i = 0; i < 3; ++i) w[i] = sh.pos[i] + d[i];
                    toLocal(vb.t, vb.R, w, pl);
                    for (int i = 0; i < 3; ++i) {
                        lo[i] = pyMin(lo[i], pl[i]);
                        hi[i] = pyMax(hi[i], pl[i]);
                    }
                }
            }
        }
        for (size_t si = 0; ok && si < c.shapes.n; ++si)
            if (c.shapes[si].body == (int)v) vr.voxels += countNonzero(c.shapes[si]);
        if (ok && vp >= 0) {
            const VPoints& pts = c.vpoints[(size_t)vp];
            for (size_t k = 0; ok && k < pts.vital.n; ++k) {
                const Vital& vt = pts.vital[k];
                int64_t n = 0;
                for (size_t si = 0; ok && si < c.shapes.n; ++si) {
                    if (c.shapes[si].body != vt.body) continue;
                    bool hit = false;
                    double d = 0;
                    int64_t cnt = 0;
                    ok = voxelsNear(c.shapes[si], vt.p, 0.5, &hit, &d, &cnt, e);
                    if (!ok) e.fatal = true;
                    n += cnt;
                }
                VitalRec r;
                r.body = vt.body + 1;
                const double *bt, *bR;
                frameOf(c, vt.body, &bt, &bR);
                toLocal(bt, bR, vt.p, r.pos);
                r.count = n;
                ok = ok && (vr.vitals.push(r) || oom(e));
            }
            for (size_t k = 0; ok && k < pts.exhaust.n; ++k) ok = vr.exhausts.push(pts.exhaust[k]) || oom(e);
            for (int k = 0; k < 4; ++k)
                if (pts.has[k]) memcpy(vr.pts[k], pts.pt[k], sizeof vr.pts[k]);
        }
        occFreeAll(c);
        if (ok) {
            vr.top = vr.f[0] / 3.6;
            vr.reverse = pyMin(vr.top, 30.0 / 3.6);
            char* sd = nullptr;
            if (nsnd) { sd = xstrndup(snd[0].p, snd[0].n); if (!sd) ok = oom(e); }
            asciiName(sd ? sd : "", vr.sound);
            xfree(sd);
            vr.pitch = 1.0;
            if (ok && nsnd > 1) {
                if (!nums(snd[1], true, 1, 1.0, &vr.pitch, e)) { e.fatal = true; ok = false; }
            }
            vr.body = (int64_t)v + 1;
            memcpy(vr.pos, vb.t, sizeof vr.pos);
            quatFromMatrix(vb.R, vr.rot);
            ok = ok && (vr.refs.push((int64_t)v + 1) || oom(e));
            for (size_t k = 0; ok && k < parts.n; ++k) ok = vr.refs.push((int64_t)parts[k] + 1) || oom(e);
            vr.bounds = anyShape ? pyDist(lo, hi) : 0.0;
        }
        int ve = -1;
        if (ok) {
            ve = newEnt(t, kEVehicle, vid, (int)t.vehicles.n);
            if (ve < 0 || !t.vehicles.push(vr)) ok = oom(e);
        }
        if (ok) {
            addKid(t, ve, chassis);
            for (size_t k = 0; ok && k < parts.n; ++k) {
                int pe = bodyEntity(a, parts[k]);
                if (pe < 0) ok = false; else addKid(t, ve, pe);
            }
            ok = ok && (vroots.push(ve) || oom(e));
            a.counts[0]++;
            a.counts[1] += (int64_t)wheels.n;
        } else {
            vr.wheels.release(); vr.refs.release(); vr.exhausts.release(); vr.vitals.release();
        }
        parts.release();
        wheels.release();
    }
    for (size_t k = 1; ok && k < nb; ++k) {
        if (!a.groups[k].n || inVehicle[k] || c.bodies[k].kind == kKindWheel) continue;
        int be = bodyEntity(a, (int)k);
        if (be < 0 || !t.roots.push(be)) {
            if (!e.msg[0]) oom(e);
            ok = false;
            break;
        }
        a.counts[6]++;
    }
    for (size_t k = 0; ok && k < vroots.n; ++k) ok = t.roots.push(vroots[k]) || oom(e);
    if (ok && !t.lightPay.resize(c.lights.n * kLightSize)) ok = oom(e);
    for (size_t i = 0; ok && i < c.lights.n; ++i) {
        const LightRec& l = c.lights[i];
        int se = l.shape >= 0 ? a.shapeEnt[(size_t)l.shape] : -1;
        double pos[3], q[4];
        memcpy(pos, l.t, sizeof pos);
        memcpy(q, l.q, sizeof q);
        int b = se >= 0 ? c.shapes[(size_t)l.shape].body : 0;
        if (b) {  // a child of its shape, positioned in that shape's body frame like the shape
            const double *bt, *bR;
            frameOf(c, b, &bt, &bR);
            double rt[9], R[9];
            toLocal(bt, bR, l.t, pos);
            tr3(bR, rt);
            mul3(rt, l.R, R);
            quatFromMatrix(R, q);
        }
        ok = lightPayload(pos, q, l.col, t.lightPay.p + i * kLightSize, e);
        int le = ok ? newEnt(t, kELight, nid++, (int)i) : -1;
        if (ok && le < 0) ok = oom(e);
        else if (ok && se >= 0) addKid(t, se, le);
        else if (ok && !t.roots.push(le)) ok = oom(e);
    }
    for (size_t i = 0; ok && i < c.joints.n; ++i) {
        int je = newEnt(t, kEJoint, nid++, (int)i);
        if (je < 0 || !t.roots.push(je)) ok = oom(e);
        a.counts[2]++;
    }
    for (size_t i = 0; ok && i < c.ropes.n; ++i) {
        int re = newEnt(t, kERope, nid++, (int)i);
        if (re < 0 || !t.roots.push(re)) ok = oom(e);
        a.counts[3]++;
    }
    for (size_t i = 0; ok && i < c.waters.n; ++i) {
        int we = newEnt(t, kEWater, nid++, (int)i);
        if (we < 0 || !t.roots.push(we)) ok = oom(e);
        a.counts[4]++;
    }
    for (size_t i = 0; ok && i < c.locs.n; ++i) {
        int le = newEnt(t, kELoc, nid++, (int)i);
        if (le < 0 || !t.roots.push(le)) ok = oom(e);
        a.counts[5]++;
    }
    inVehicle.release();
    vroots.release();
    vpIdx.release();
    firstShape.release();
    asmFree(a);
    if (!ok) return false;
    // renumber: ids in file order (preorder)
    if (!t.remap.resize((size_t)nid + 1)) return oom(e);
    for (size_t i = 0; i < t.remap.n; ++i) t.remap[i] = -1;
    t.remap[0] = 0;
    int64_t n = 0;
    Vec<int32_t> stack;
    for (size_t r = t.roots.n; r-- > 0;)
        if (!stack.push(t.roots[r])) return oom(e);
    Vec<int32_t> order;  // preorder
    while (stack.n) {
        int en = stack[--stack.n];
        Ent& x = t.ents[(size_t)en];
        x.newId = ++n;
        t.remap[(size_t)x.oldId] = n;
        if (!order.push(en)) { stack.release(); return oom(e); }
        // children go on the stack last-first
        size_t mark = stack.n;
        for (int k = x.first; k >= 0; k = t.ents[(size_t)k].next)
            if (!stack.push(k)) { stack.release(); order.release(); return oom(e); }
        for (size_t i = mark, j = stack.n; j > i + 1; ++i) {
            --j;
            int32_t tmp = stack[i];
            stack[i] = stack[j];
            stack[j] = tmp;
        }
    }
    stack.release();
    t.count = n;
    // KeyError for ids not in the tree, in renumber's order
    auto need = [&](int64_t old) {
        if (old < 0 || (size_t)old >= t.remap.n || t.remap[(size_t)old] < 0) return fatal(e, "%lld", (long long)old);
        return true;
    };
    for (size_t k = 0; ok && k < order.n; ++k) {
        const Ent& x = t.ents[(size_t)order[k]];
        if (x.kind == kEJoint) {
            const JointEnt& j = c.joints[(size_t)x.ref];
            ok = need(sid0 + j.A) && need(j.B >= 0 ? sid0 + j.B : 0);
        } else if (x.kind == kERope) {
            const RopeEnt& r = c.ropes[(size_t)x.ref];
            ok = need(r.A >= 0 ? sid0 + r.A : 0) && need(r.B >= 0 ? sid0 + r.B : 0);
        } else if (x.kind == kEWheel) {
            const WheelRec& w = t.wheels[(size_t)x.ref];
            ok = need(w.vehicle) && need(w.vehicleBody) && need(w.body) && need(w.shape);
        } else if (x.kind == kEVehicle) {
            const VehRec& v = t.vehicles[(size_t)x.ref];
            ok = need(v.body);
            for (size_t i = 0; ok && i < v.wheels.n; ++i) ok = need(v.wheels[i]);
            for (size_t i = 0; ok && i < v.refs.n; ++i) ok = need(v.refs[i]);
            for (size_t i = 0; ok && i < v.vitals.n; ++i) ok = need(v.vitals[i].body);
        }
    }
    order.release();
    for (int k = 0; k < 7; ++k) c.obeyCounts[k] = a.counts[k];
    return ok;
}

// ---- writing the scene -------------------------------------------------------------------------
struct Hdr {
    uint8_t pre[104];
    const char* sky;
    uint8_t mid[130];
    double poly[4][2];
};
struct SceneW {
    Out* o;
    Err packErr;    // first error while packing (Python raises it in dump)
    bool packBad;
    Err valErr;     // first problem validate() reports
    bool valBad;
    char where[192];
    void val(const char* fmt, const char* field) {
        if (valBad) return;
        snprintf(valErr.msg, sizeof valErr.msg, fmt, where, field);
        valBad = true;
    }
    void f32(const char* field, double x) {
        uint8_t b[4] = {0, 0, 0, 0};
        if (!packBad && !packF32(x, b, packErr)) packBad = true;
        if (!isfinite(f32At(b))) val("%s %s is not a finite number", field);
        o->add(b, 4);
    }
    void vec(const char* field, const double* v, int n) {
        uint8_t b[16];
        bool fin = true;
        for (int i = 0; i < n; ++i) {
            memset(b + 4 * i, 0, 4);
            if (!packBad && !packF32(v[i], b + 4 * i, packErr)) packBad = true;
            fin &= isfinite(f32At(b + 4 * i)) != 0;
        }
        if (!fin) val("%s %s is not a finite number", field);
        o->add(b, (size_t)(4 * n));
    }
    void u8(uint8_t v) { o->u8(v); }
    void u32(uint32_t v) { o->u32(v); }
    void list(size_t n) {
        if (n > (size_t)kMaxList && !packBad) {
            snprintf(packErr.msg, sizeof packErr.msg, "a list of %zu items is over the engine's %d", n, kMaxList);
            packErr.fatal = true;
            packBad = true;
        }
        o->u32((uint32_t)n);
    }
};

inline void writeEntity(SceneW& w, const Conv& c, const Tree& t, const Ent& x) {
    Out& o = *w.o;
    int64_t sid0 = (int64_t)c.bodies.n + 1;
    auto rid = [&](int64_t old) { return (uint32_t)t.remap[(size_t)old]; };
    uint8_t type = x.kind == kEStatic || x.kind == kEBody ? kTBody
                 : x.kind == kEShape ? kTShape
                 : x.kind == kELight ? kTLight
                 : x.kind == kEWheel ? kTWheel
                 : x.kind == kEVehicle ? kTVehicle
                 : x.kind == kEWater ? kTWater
                 : x.kind == kELoc ? kTLocation : kTJoint;
    o.u8(type);
    o.u32((uint32_t)x.newId);
    snprintf(w.where, sizeof w.where, "%s %lld", typeName(type), (long long)x.newId);
    if (x.kind == kEShape && (c.shapes[(size_t)x.ref].ground || c.shapes[(size_t)x.ref].unbreakable)) {
        o.u8(1);
        o.cstr("unbreakable");
        o.cstr("");
    } else if (x.kind == kELoc) {
        const LocEnt& l = c.locs[(size_t)x.ref];
        o.u8((uint8_t)l.ntags);
        for (int i = 0; i < l.ntags; ++i) { o.cstr(l.tags[i].k); o.cstr(l.tags[i].v); }
    } else {
        o.u8(0);
    }
    o.cstr(x.kind == kELoc ? c.locs[(size_t)x.ref].name : "");
    double z3[3] = {0.0, 0.0, 0.0}, q0[4] = {0.0, 0.0, 0.0, 1.0};
    switch (x.kind) {
        case kEStatic: o.add(tpl::kBody, kBodySize); break;
        case kEBody: o.add(t.bodyPay.p + (size_t)x.ref * kBodySize, kBodySize); break;
        case kELight: o.add(t.lightPay.p + (size_t)x.ref * kLightSize, kLightSize); break;
        case kEShape: {
            const PShape& s = c.shapes[(size_t)x.ref];
            const uint8_t* h = t.shapeHdr.p + (size_t)x.ref * kShapeHdrSize;
            o.add(h, kShapeHdrSize);
            bool fin = true;
            for (int i = 0; i < 7; ++i) fin &= isfinite(f32At(h + 1 + 4 * i)) != 0;
            if (!fin && !w.valBad) { snprintf(w.valErr.msg, sizeof w.valErr.msg, "shape %lld has a non-finite transform", (long long)x.newId); w.valBad = true; }
            o.u8(1);
            o.u32((uint32_t)s.dims[0]);
            o.u32((uint32_t)s.dims[1]);
            o.u32((uint32_t)s.dims[2]);
            o.u32((uint32_t)s.rleLen);
            o.add(s.rle, s.rleLen);
            o.u32((uint32_t)s.pi);
            uint8_t b[4];
            Err ignore = Err();
            if (!packF32(s.scale, b, ignore) && !w.packBad) { w.packErr = ignore; w.packBad = true; }
            o.add(b, 4);
            static const uint8_t tail[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
            o.add(tail, 8);
            break;
        }
        case kEWheel: {
            const WheelRec& r = t.wheels[(size_t)x.ref];
            w.u8(1);
            w.u32(rid(r.vehicle)); w.u32(rid(r.vehicleBody)); w.u32(rid(r.body)); w.u32(rid(r.shape));
            w.vec("pos", r.pos, 3); w.vec("rot", r.rot, 4); w.vec("pos2", z3, 3); w.vec("rot2", q0, 4);
            w.f32("steer", r.steer); w.f32("drive", r.drive); w.f32("travel_min", r.travel[0]); w.f32("travel_max", r.travel[1]);
            w.f32("radius", r.radius); w.f32("width", r.width); w.f32("angular_speed", 0.0);
            w.f32("extra_a", r.extraA); w.f32("extra_b", r.extraB);
            break;
        }
        case kEVehicle: {
            const VehRec& v = t.vehicles[(size_t)x.ref];
            w.u8(0);
            w.u32(rid(v.body));
            w.vec("pos", v.pos, 3); w.vec("rot", v.rot, 4); w.vec("pos2", z3, 3); w.vec("rot2", q0, 4);
            w.list(v.wheels.n);
            for (size_t i = 0; i < v.wheels.n; ++i) w.u32(rid(v.wheels[i]));
            w.f32("topspeed", v.top); w.f32("reverse_speed", v.reverse); w.f32("spring", v.f[1]); w.f32("damping", v.f[2]);
            w.f32("acceleration", v.f[3]); w.f32("strength", v.f[4]); w.f32("friction", v.f[5]); w.f32("max_steer", 30 * kDegToRad);
            w.u8(0);
            w.f32("antispin", v.f[6]); w.f32("steerassist", v.f[7]); w.f32("assist_multiplier", 1.5); w.f32("antiroll", v.f[8]);
            o.cstr(v.sound);
            w.f32("sound_pitch", v.pitch);
            w.vec("camera", v.pts[0], 3); w.vec("player", v.pts[1], 3); w.vec("exit", v.pts[2], 3); w.vec("propeller", v.pts[3], 3);
            w.f32("difflock", v.f[9]); w.f32("health", 1.0);
            w.u32((uint32_t)v.voxels);
            w.list(v.refs.n);
            for (size_t i = 0; i < v.refs.n; ++i) w.u32(rid(v.refs[i]));
            w.list(v.exhausts.n);
            char base[192];
            snprintf(base, sizeof base, "%s", w.where);
            snprintf(w.where, sizeof w.where, "%.150s exhausts", base);
            for (size_t i = 0; i < v.exhausts.n; ++i) { w.vec("pos", v.exhausts[i].p, 3); w.vec("rot", v.exhausts[i].q, 4); }
            snprintf(w.where, sizeof w.where, "%.150s vitals", base);
            w.list(v.vitals.n);
            for (size_t i = 0; i < v.vitals.n; ++i) {
                w.u32(rid(v.vitals[i].body));
                w.vec("pos", v.vitals[i].pos, 3);
                w.f32("radius", 0.5);
                w.u32((uint32_t)v.vitals[i].count);
            }
            snprintf(w.where, sizeof w.where, "%s", base);
            w.f32("bounds", v.bounds);
            break;
        }
        case kEJoint: {
            const JointEnt& j = c.joints[(size_t)x.ref];
            int ba = c.shapes[(size_t)j.A].body, bb = j.B >= 0 ? c.shapes[(size_t)j.B].body : 0;
            const double *ta, *Ra, *tb, *Rb;
            frameOf(c, ba, &ta, &Ra);
            frameOf(c, bb, &tb, &Rb);
            double pa[3], pb[3], aa[3] = {0, 0, 0}, ab[3] = {0, 0, 0}, rt[9], qa[4], qb[4], hr[4];
            toLocal(ta, Ra, j.p, pa);
            toLocal(tb, Rb, j.p, pb);
            if (j.type != kBall) {
                tr3(Ra, rt);
                mv3(rt, j.axis, aa);
                tr3(Rb, rt);
                mv3(rt, j.axis, ab);
            }
            quatFromMatrix(Ra, qa);
            quatFromMatrix(Rb, qb);
            // qmul(conj(qa), qb)
            double ax = -qa[0], ay = -qa[1], az = -qa[2], aw = qa[3], bx = qb[0], by = qb[1], bz = qb[2], bw = qb[3];
            hr[0] = aw * bx + ax * bw + ay * bz - az * by;
            hr[1] = aw * by - ax * bz + ay * bw + az * bx;
            hr[2] = aw * bz + ax * by - ay * bx + az * bw;
            hr[3] = aw * bw - ax * bx - ay * by - az * bz;
            w.u32((uint32_t)j.type);
            w.u32(rid(sid0 + j.A));
            w.u32(j.B >= 0 ? rid(sid0 + j.B) : 0);
            w.vec("pos_a", pa, 3); w.vec("pos_b", pb, 3); w.vec("axis_a", aa, 3); w.vec("axis_b", ab, 3);
            w.u8(1);
            w.u8(j.collide ? 1 : 0);
            w.f32("rot_strength", j.rotStrength); w.f32("rot_spring", j.rotSpring); w.vec("hinge_rot", hr, 4);
            w.f32("limit_min", j.lim[0]); w.f32("limit_max", j.lim[1]); w.f32("max_velocity", 0.0); w.f32("strength", 0.0);
            w.f32("size", j.size);
            break;
        }
        case kERope: {
            const RopeEnt& r = c.ropes[(size_t)x.ref];
            double pe[2][3];
            for (int k = 0; k < 2; ++k) {
                int end = k ? r.B : r.A;
                int b = end >= 0 ? c.shapes[(size_t)end].body : 0;
                const double *bt, *bR;
                frameOf(c, b, &bt, &bR);
                toLocal(bt, bR, r.ends[k], pe[k]);
            }
            w.u32(kRope);
            w.u32(r.A >= 0 ? rid(sid0 + r.A) : 0);
            w.u32(r.B >= 0 ? rid(sid0 + r.B) : 0);
            w.vec("pos_a", pe[0], 3); w.vec("pos_b", pe[1], 3); w.vec("axis_a", z3, 3); w.vec("axis_b", z3, 3);
            w.u8(1);
            w.u8(1);
            w.f32("rot_strength", 0.5); w.f32("rot_spring", 0.5); w.vec("hinge_rot", q0, 4);
            w.f32("limit_min", 0.0); w.f32("limit_max", 0.0); w.f32("max_velocity", 0.0); w.f32("strength", 0.0); w.f32("size", 0.2);
            w.vec("color", r.color, 4);
            w.f32("rope_unused", 0.0); w.f32("rope_strength", r.strength); w.f32("rope_maxstretch", r.maxstretch);
            w.f32("rope_length", r.length); w.f32("segment_length", r.length / (r.knots - 1));
            w.u8(60);
            w.list((size_t)r.knots);
            char base[192];
            snprintf(base, sizeof base, "%s", w.where);
            snprintf(w.where, sizeof w.where, "%.150s knots", base);
            for (int k = 0; k < r.knots; ++k) {
                double p[3];
                for (int i = 0; i < 3; ++i) p[i] = r.ends[0][i] + (r.ends[1][i] - r.ends[0][i]) * k / (r.knots - 1);
                w.vec("pos", p, 3);
                w.vec("old_pos", p, 3);
            }
            snprintf(w.where, sizeof w.where, "%s", base);
            break;
        }
        case kEWater: {
            const WaterEnt& wt = c.waters[(size_t)x.ref];
            double q[4];
            quatFromMatrix(wt.R, q);
            w.u8(0);
            w.vec("pos", wt.t, 3);
            w.vec("rot", q, 4);
            w.f32("depth", wt.f[0]); w.f32("wave", wt.f[1]); w.f32("ripple", wt.f[2]); w.f32("motion", wt.f[3]); w.f32("foam", wt.f[4]);
            w.list((size_t)wt.nverts);
            for (int i = 0; i < wt.nverts; ++i) w.vec("vertices", wt.verts + 2 * i, 2);
            break;
        }
        case kELoc: {
            const LocEnt& l = c.locs[(size_t)x.ref];
            double q[4];
            quatFromMatrix(l.R, q);
            w.u8(1);
            w.vec("pos", l.t, 3);
            w.vec("rot", q, 4);
            break;
        }
    }
    o.u32((uint32_t)x.nkids);
    if (x.nkids > kMaxList && !w.valBad) {
        snprintf(w.valErr.msg, sizeof w.valErr.msg, "entity %lld claims %d children", (long long)x.newId, x.nkids);
        w.valBad = true;
    }
}

// Scene.pack, streamed: preorder with sentinels.
inline void writeScene(SceneW& w, const Conv& c, const Tree& t, const Hdr& h) {
    Out& o = *w.o;
    o.add(h.pre, 104);
    o.cstr(h.sky);
    o.add(h.mid, 130);
    o.cstr(tpl::kHeadAmbience);
    o.add(tpl::kHeadVolume, 4);
    o.u32(4);
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 2; ++k) {
            uint8_t b[4] = {0, 0, 0, 0};
            if (!w.packBad && !packF32(h.poly[i][k], b, w.packErr)) w.packBad = true;
            o.add(b, 4);
        }
    o.add(tpl::kHeadTail, 34);
    {
        bool fin = true;
        for (int i = 0; i < 26; ++i) fin &= isfinite(f32At(h.pre + 4 * i)) != 0;
        fin &= isfinite(f32At(tpl::kHeadVolume)) != 0;
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 2; ++k) fin &= isfinite((float)h.poly[i][k]) != 0;
        if (!fin && !w.valBad) { snprintf(w.valErr.msg, sizeof w.valErr.msg, "header contains a non-finite number"); w.valBad = true; }
    }
    o.u32((uint32_t)c.palettes.n);
    for (size_t i = 0; i < c.palettes.n; ++i) o.add(c.palettes[i], (size_t)tpl::kPaletteSize);
    o.add(tpl::kRegistry, sizeof tpl::kRegistry);
    o.u32((uint32_t)t.roots.n);
    if (t.roots.n > (size_t)kMaxList && !w.valBad) {
        snprintf(w.valErr.msg, sizeof w.valErr.msg, "scene claims %zu root entities", t.roots.n);
        w.valBad = true;
    }
    // iterative preorder with sentinels after each subtree
    struct Frame { int ent; int kid; };
    Vec<Frame> st;
    for (size_t r = 0; r < t.roots.n && o.ok && !o.cancel; ++r) {
        if (!st.push(Frame{t.roots[r], -2})) { o.ok = false; break; }
        while (st.n && o.ok) {
            Frame& f = st.back();
            const Ent& x = t.ents[(size_t)f.ent];
            if (f.kid == -2) {
                writeEntity(w, c, t, x);
                f.kid = x.first;
            } else {
                f.kid = t.ents[(size_t)f.kid].next;
            }
            if (f.kid >= 0) {  // the child next; this frame resumes at the child's next sibling
                if (!st.push(Frame{f.kid, -2})) { o.ok = false; break; }
                continue;
            }
            o.u32(kSentinel);
            st.n--;
        }
    }
    st.release();
}

}  // namespace obey
