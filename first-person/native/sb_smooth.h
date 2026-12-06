// Softer crash creases on the soft-body cars, for drawing only (included by native/softbody_gl.h after
// native/softbody.h). In a hard crash neighbouring nodes end up far apart and the mesh bound to them
// (sb::skinVertex) creases and spikes between them. Before the nodes go to the GPU, each node whose
// beams have bent for good is pulled towards where its rest shape puts it among its unbroken beam
// neighbours as they are now, a share by how bent it is: local spikes and folds relax, the dent as a
// whole stays. Nodes whose beams have not bent (the suspension moving, the steering, a car merely
// driving) and the wheel hubs are never moved, and the physics' own nodes are left as they are.
#pragma once

namespace sbs {

struct Params {
    float strain0 = 0.005f, strain1 = 0.05f;  // permanent change of a beam's length: none .. full smoothing
    float pull = 0.4f;                        // share of the way to the rest-shape position, a pass
    int passes = 2;
    float maxMove = 0.06f;                    // m a pass, at most
    bool local = true;                        // the rest shape turned as each node's neighbours turned (else as the car)
};

// The rotation nearest a (3 x 3, rows), into r: Newton's iteration for the polar factor. false when a is
// near singular or folded over (a reflection), and r is then left alone.
inline bool polar(const float a[3][3], float r[3][3]) {
    float x[3][3], nrm = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) nrm += a[i][j] * a[i][j];
    if (!(nrm > 1e-20f)) return false;
    nrm = 1.0f / sqrtf(nrm);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) x[i][j] = a[i][j] * nrm * 1.7320508f;
    for (int it = 0; it < 12; ++it) {
        // x <- (x + x^-T) / 2
        float c00 = x[1][1] * x[2][2] - x[1][2] * x[2][1], c01 = x[1][2] * x[2][0] - x[1][0] * x[2][2], c02 = x[1][0] * x[2][1] - x[1][1] * x[2][0];
        float c10 = x[0][2] * x[2][1] - x[0][1] * x[2][2], c11 = x[0][0] * x[2][2] - x[0][2] * x[2][0], c12 = x[0][1] * x[2][0] - x[0][0] * x[2][1];
        float c20 = x[0][1] * x[1][2] - x[0][2] * x[1][1], c21 = x[0][2] * x[1][0] - x[0][0] * x[1][2], c22 = x[0][0] * x[1][1] - x[0][1] * x[1][0];
        float det = x[0][0] * c00 + x[0][1] * c01 + x[0][2] * c02;
        if (!(det > 1e-6f)) return false;  // singular or a reflection
        const float inv = 1.0f / det;  // x^-T = cofactor matrix / det
        const float co[3][3] = {{c00, c01, c02}, {c10, c11, c12}, {c20, c21, c22}};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) x[i][j] = 0.5f * (x[i][j] + co[i][j] * inv);
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r[i][j] = x[i][j];
    return true;
}

// The nodes' beam neighbours (per car model).
struct Graph {
    int n = 0;
    int* start = nullptr;      // n + 1, into nbr / beam
    int* nbr = nullptr;        // the node at the beam's other end
    int* beam = nullptr;       // the beam
    float* spawnL0 = nullptr;  // each beam's rest length when the car is placed (sb::carInit)
    uint8_t* hub = nullptr;    // wheel hubs: never moved
    sb::V3 fwd = {0, 0, -1}, up = {0, 1, 0}, right = {1, 0, 0};  // the rest shape's frame (as sb::updateFrame)
    bool ok = false;
};

inline void graphFree(Graph& g) {
    free(g.start);
    free(g.nbr);
    free(g.beam);
    free(g.spawnL0);
    free(g.hub);
    g = Graph();
}

inline bool graphBuild(Graph& g, const sb::Def& d) {
    graphFree(g);
    const int n = d.nNodes;
    if (n <= 0 || d.ref[0] < 0 || d.ref[1] < 0 || d.ref[2] < 0 || d.ref[3] < 0) return false;
    g.n = n;
    g.start = (int*)calloc((size_t)n + 1, sizeof(int));
    g.nbr = (int*)calloc((size_t)d.nBeams * 2 + 1, sizeof(int));
    g.beam = (int*)calloc((size_t)d.nBeams * 2 + 1, sizeof(int));
    g.spawnL0 = (float*)calloc((size_t)d.nBeams + 1, sizeof(float));
    g.hub = (uint8_t*)calloc((size_t)n, 1);
    if (!g.start || !g.nbr || !g.beam || !g.spawnL0 || !g.hub) { graphFree(g); return false; }
    auto rest = [&](int i) { return sb::v3(d.nodes[i].pos[0], d.nodes[i].pos[1], d.nodes[i].pos[2]); };
    // v97: not the beams joining a door's nodes to the body's (NodeDef flag 8: hinges, latch, supports, straps): a door
    // is smoothed as its own panel, so one swung open is not drawn bent back towards its frame
    auto used = [&](const sb::BeamDef& b) {
        return (b.k > 0 || b.type == sb::B_BOUNDED) && b.a != b.b && b.a < n && b.b < n && !((d.nodes[b.a].flags ^ d.nodes[b.b].flags) & 8);
    };
    for (int i = 0; i < d.nBeams; ++i) {
        const sb::BeamDef& b = d.beams[i];
        g.spawnL0[i] = sb::len(rest(b.b) - rest(b.a)) * (b.precomp > 0 ? b.precomp : 1.0f);
        if (!used(b)) continue;
        ++g.start[b.a + 1];
        ++g.start[b.b + 1];
    }
    for (int i = 0; i < n; ++i) g.start[i + 1] += g.start[i];
    int* fill = (int*)calloc((size_t)n, sizeof(int));
    if (!fill) { graphFree(g); return false; }
    for (int i = 0; i < d.nBeams; ++i) {
        const sb::BeamDef& b = d.beams[i];
        if (!used(b)) continue;
        int ea = g.start[b.a] + fill[b.a]++, eb = g.start[b.b] + fill[b.b]++;
        g.nbr[ea] = b.b, g.beam[ea] = i;
        g.nbr[eb] = b.a, g.beam[eb] = i;
    }
    free(fill);
    for (int i = 0; i < d.nWheels; ++i) {
        if (d.wheels[i].n1 >= 0 && d.wheels[i].n1 < n) g.hub[d.wheels[i].n1] = 1;
        if (d.wheels[i].n2 >= 0 && d.wheels[i].n2 < n) g.hub[d.wheels[i].n2] = 1;
    }
    sb::V3 r = rest(d.ref[0]);
    sb::V3 back = sb::unit(rest(d.ref[1]) - r), left = sb::unit(rest(d.ref[2]) - r);
    sb::V3 up = sb::unit(sb::cross(back, left));
    if (sb::dot(up, rest(d.ref[3]) - r) < 0) up = up * -1.0f;
    g.fwd = back * -1.0f;
    g.up = up;
    g.right = sb::unit(sb::cross(g.fwd, g.up));
    g.ok = true;
    return true;
}

// Per car: the passes' positions and the nodes' weights.
struct Scratch {
    float *p = nullptr, *q = nullptr, *w = nullptr;
    int cap = 0;
};
inline void scratchFree(Scratch& s) {
    free(s.p);
    free(s.q);
    free(s.w);
    s = Scratch();
}

// How bent node i's beams are, 0 (not at all) to 1 (smoothed fully).
inline float bentWeight(float strain, const Params& pr) {
    float t = (strain - pr.strain0) / (pr.strain1 - pr.strain0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

// Smooths car c's nodes in rn (sb::renderNodes' layout, 4 floats a node; the wheels' pseudo-nodes after
// them are left alone). Returns how many nodes it moved.
inline int smooth(const Graph& g, const sb::Car& c, float* rn, Scratch& s, const Params& pr = Params()) {
    const int n = c.n;
    if (!g.ok || n != g.n || n <= 0 || !c.L0 || !c.broken || !c.restPos) return 0;
    if (s.cap < n) {
        scratchFree(s);
        s.p = (float*)malloc(sizeof(float) * 3 * (size_t)n);
        s.q = (float*)malloc(sizeof(float) * 3 * (size_t)n);
        s.w = (float*)malloc(sizeof(float) * (size_t)n);
        if (!s.p || !s.q || !s.w) { scratchFree(s); return 0; }
        s.cap = n;
    }
    // each node's weight: the most any of its beams has changed for good (a beam broken in the crash: fully)
    bool any = false;
    for (int i = 0; i < n; ++i) {
        float most = 0;
        for (int e = g.start[i]; e < g.start[i + 1]; ++e) {
            const int b = g.beam[e];
            float strain = c.broken[b] == 1 ? 1.0f : fabsf(c.L0[b] - g.spawnL0[b]) / fmaxf(g.spawnL0[b], 1e-4f);
            most = fmaxf(most, strain);
        }
        s.w[i] = g.hub[i] ? 0.0f : bentWeight(most, pr);
        any = any || s.w[i] > 0;
    }
    if (!any) return 0;
    for (int i = 0; i < n; ++i) {
        s.p[3 * i] = rn[4 * i], s.p[3 * i + 1] = rn[4 * i + 1], s.p[3 * i + 2] = rn[4 * i + 2];
    }
    // the rest shape's offsets turned the way the car faces now (rows: world, columns: car frame)
    const sb::V3 cf = c.fwd, cu = c.up, cr = c.right;
    float carRot[3][3];
    for (int r = 0; r < 3; ++r) {
        const float fr = r == 0 ? cf.x : r == 1 ? cf.y : cf.z, ur = r == 0 ? cu.x : r == 1 ? cu.y : cu.z, rr = r == 0 ? cr.x : r == 1 ? cr.y : cr.z;
        carRot[r][0] = fr * g.fwd.x + ur * g.up.x + rr * g.right.x;
        carRot[r][1] = fr * g.fwd.y + ur * g.up.y + rr * g.right.y;
        carRot[r][2] = fr * g.fwd.z + ur * g.up.z + rr * g.right.z;
    }
    int moved = 0;
    for (int pass = 0; pass < pr.passes; ++pass) {
        for (int i = 0; i < n; ++i) {
            float* q = s.q + 3 * i;
            const float* p = s.p + 3 * i;
            q[0] = p[0], q[1] = p[1], q[2] = p[2];
            if (s.w[i] <= 0) continue;
            sb::V3 cm = sb::v3(0, 0, 0), rm = sb::v3(0, 0, 0);
            int k = 0;
            for (int e = g.start[i]; e < g.start[i + 1]; ++e) {
                if (c.broken[g.beam[e]]) continue;
                const int j = g.nbr[e];
                cm = cm + sb::v3(s.p[3 * j], s.p[3 * j + 1], s.p[3 * j + 2]);
                rm = rm + c.restPos[j];
                ++k;
            }
            if (k < 3) continue;  // too few to say where it belongs (torn loose)
            const float inv = 1.0f / (float)k;
            cm = cm * inv, rm = rm * inv;
            float rot[3][3];
            memcpy(rot, carRot, sizeof rot);
            if (pr.local) {
                // the turn that best carries the neighbours' rest offsets onto theirs now, leaning on the car's
                // where they say nothing (all in one plane) and the car's when they have folded over
                float a[3][3] = {}, tr = 0;
                for (int e = g.start[i]; e < g.start[i + 1]; ++e) {
                    if (c.broken[g.beam[e]]) continue;
                    const int j = g.nbr[e];
                    const sb::V3 u = sb::v3(s.p[3 * j], s.p[3 * j + 1], s.p[3 * j + 2]) - cm, v = c.restPos[j] - rm;
                    const float uu[3] = {u.x, u.y, u.z}, vv[3] = {v.x, v.y, v.z};
                    for (int r = 0; r < 3; ++r)
                        for (int col = 0; col < 3; ++col) a[r][col] += uu[r] * vv[col];
                    tr += sb::dot(v, v);
                }
                for (int r = 0; r < 3; ++r)
                    for (int col = 0; col < 3; ++col) a[r][col] += 0.05f * tr * carRot[r][col];
                polar(a, rot);
            }
            const sb::V3 off = c.restPos[i] - rm;  // car frame
            const sb::V3 target = cm + sb::v3(rot[0][0] * off.x + rot[0][1] * off.y + rot[0][2] * off.z,
                                              rot[1][0] * off.x + rot[1][1] * off.y + rot[1][2] * off.z,
                                              rot[2][0] * off.x + rot[2][1] * off.y + rot[2][2] * off.z);
            sb::V3 mv = (target - sb::v3(p[0], p[1], p[2])) * (pr.pull * s.w[i]);
            const float l = sb::len(mv);
            if (!(l < 1e3f)) continue;  // not finite
            if (l > pr.maxMove) mv = mv * (pr.maxMove / l);
            q[0] = p[0] + mv.x, q[1] = p[1] + mv.y, q[2] = p[2] + mv.z;
        }
        float* t = s.p;
        s.p = s.q;
        s.q = t;
    }
    for (int i = 0; i < n; ++i) {
        if (s.w[i] <= 0) continue;
        rn[4 * i] = s.p[3 * i], rn[4 * i + 1] = s.p[3 * i + 1], rn[4 * i + 2] = s.p[3 * i + 2];
        ++moved;
    }
    return moved;
}

}  // namespace sbs
