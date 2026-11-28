// native/softbody.h on the desktop: the torsion bar's force against a finite difference, a small
// built-in car (no game data needed) dropped, driven and crashed, and, given a .sbc converted from
// BeamNG (tools/beam_convert.py), the real car: it settles on its wheels, stays still parked,
// drives and steers, and a 50 km/h hit on a wall dents its front for good without anything passing
// through the wall; plus the solver's cost.
//   test_softbody [car.sbc] [preview.ppm]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

#include "../native/softbody.h"

static int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); ++gFail; } } while (0)

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

// ground (y < 0), 140 m of it ahead of z = 0, and when wallZ > 0 a wall 2 m thick facing +Z at z = -wallZ
struct TestWorld {
    sb::World w;
    std::vector<uint16_t> cells;
    void build(float wallZ) {
        w.cell = 0.1f;
        w.org[0] = -12; w.org[1] = -1; w.org[2] = -130;
        w.dims[0] = 240; w.dims[1] = 50; w.dims[2] = 1400;
        cells.assign((size_t)w.dims[0] * w.dims[1] * w.dims[2], 0);
        for (int z = 0; z < w.dims[2]; ++z)
            for (int y = 0; y < w.dims[1]; ++y)
                for (int x = 0; x < w.dims[0]; ++x) {
                    float wy = w.org[1] + (y + 0.5f) * w.cell, wz = w.org[2] + (z + 0.5f) * w.cell, wx = w.org[0] + (x + 0.5f) * w.cell;
                    bool solid = wy < 0;
                    if (wallZ > 0 && wz < -wallZ && wz > -wallZ - 2 && wy < 3 && wx > -6 && wx < 6) solid = true;
                    if (solid) cells[(size_t)x + (size_t)w.dims[0] * ((size_t)y + (size_t)w.dims[1] * z)] = 1;
                }
        w.cells = cells.data();
        w.friction = 1.0f;
    }
};

static void testDihedral() {
    sb::V3 p[4] = {sb::v3(0.1f, 0.3f, 0.05f), sb::v3(0, 0, 0), sb::v3(1, 0.1f, 0.05f), sb::v3(1.2f, 0.4f, -0.3f)};
    sb::V3 g[4];
    sb::dihedralGrad(p[0], p[1], p[2], p[3], g);
    for (int k = 0; k < 4; ++k)
        for (int a = 0; a < 3; ++a) {
            sb::V3 q[4] = {p[0], p[1], p[2], p[3]};
            const float h = 1e-3f;
            (&q[k].x)[a] += h;
            float fp = sb::dihedral(q[0], q[1], q[2], q[3]);
            (&q[k].x)[a] -= 2 * h;
            float fm = sb::dihedral(q[0], q[1], q[2], q[3]);
            float num = (fp - fm) / (2 * h);
            CHECK(fabsf(num - (&g[k].x)[a]) < 2e-3f, "dihedral gradient node %d axis %d: analytic %f numeric %f", k, a, (&g[k].x)[a], num);
        }
    printf("dihedral gradient ok\n");
}

// A box frame car built here: 3 x 2 x 2 nodes, every pair joined, the bottom corner pairs as hubs.
struct Blob {
    std::vector<sb::NodeDef> nodes;
    std::vector<sb::BeamDef> beams;
    std::vector<sb::WheelDef> wheels;
    std::vector<sb::PieceDef> pieces;
    std::vector<sb::FitDef> fit;
    std::vector<sb::PointDef> points;
    std::vector<uint8_t> pal;
};
static void buildBox(Blob& b, sb::Def& d, float deform) {
    // nodes: x in {-0.8, 0.8}, y in {0.3, 0.9}, z in {-1.5, 0, 1.5}; hubs: extra nodes outside at y 0.3
    for (int zi = 0; zi < 3; ++zi)
        for (int yi = 0; yi < 2; ++yi)
            for (int xi = 0; xi < 2; ++xi) {
                sb::NodeDef n = {};
                n.pos[0] = xi ? 0.8f : -0.8f; n.pos[1] = yi ? 0.9f : 0.3f; n.pos[2] = -1.5f + 1.5f * zi;
                n.mass = 60; n.fric = 0.6f; n.flags = 1;
                b.nodes.push_back(n);
            }
    int body = (int)b.nodes.size();
    // hub pairs: inner = bottom corner node, outer = new node 0.15 m outside it
    const int corners[4] = {0, 1, 8, 9};  // z -1.5 (front) x-/x+, z +1.5 (back) x-/x+
    for (int k = 0; k < 4; ++k) {
        sb::NodeDef n = b.nodes[corners[k]];
        n.pos[0] += n.pos[0] > 0 ? 0.15f : -0.15f;
        n.mass = 10;
        n.flags = 0;
        b.nodes.push_back(n);
    }
    auto beam = [&](int a, int c, float k) {
        sb::BeamDef e = {};
        e.a = (uint16_t)a; e.b = (uint16_t)c; e.type = sb::B_NORMAL; e.group = sb::kNoGroup;
        e.k = k; e.c = 400; e.deform = deform; e.strength = 1e30f; e.precomp = 1; e.longB = 1e30f; e.shortB = 1;
        e.limK = 1; e.limC = 1; e.cReb = 400; e.limCReb = 1; e.defLim = 1e30f; e.defLimExp = 1e30f;
        b.beams.push_back(e);
    };
    for (int i = 0; i < body; ++i)
        for (int j = i + 1; j < body; ++j) beam(i, j, 1.5e6f);
    for (int k = 0; k < 4; ++k) {
        int h = body + k;
        // the hub node held by three beams to the body
        beam(h, corners[k], 2e6f);
        beam(h, corners[k] + 2, 2e6f);
        beam(h, corners[k] < 4 ? corners[k] + 4 : corners[k] - 4, 2e6f);
        sb::WheelDef wd = {};
        wd.n1 = (int16_t)corners[k]; wd.n2 = (int16_t)h; wd.arm = -1;
        wd.powered = k < 2; wd.radius = 0.3f; wd.width = 0.2f; wd.fric = 1.0f; wd.slideFric = 1.0f;
        wd.brake = 1200; wd.park = 900; wd.ratio = 3.9f; wd.mass = 20; wd.psi = 30; wd.shape = -1;
        b.wheels.push_back(wd);
    }
    // one piece of 4 points on the body
    sb::PieceDef p = {};
    p.origin[0] = -0.9f; p.origin[1] = 0.2f; p.origin[2] = -1.6f;
    p.dims[0] = 40; p.dims[1] = 20; p.dims[2] = 70;
    p.firstPoint = 0; p.nPoints = 4; p.firstFit = 0; p.nFit = (uint32_t)body;
    b.pieces.push_back(p);
    for (int i = 0; i < body; ++i) b.fit.push_back(sb::FitDef{(uint16_t)i, 1});
    for (int k = 0; k < 4; ++k) {
        sb::PointDef pt = {};
        pt.pos[0] = 0; pt.pos[1] = 0.6f; pt.pos[2] = -1.0f + 0.5f * k;
        pt.n[0] = 2; pt.n[1] = 3; pt.n[2] = 0;  // frame of nodes 2, 3, 0
        pt.pal = 1;
        b.points.push_back(pt);
    }
    b.pal.assign(256 * 34, 0);
    b.pal[34] = 5;
    d = sb::Def();
    snprintf(d.name, sizeof d.name, "box");
    d.voxel = 0.05f; d.rate = 2000;
    d.nNodes = (int)b.nodes.size(); d.nBeams = (int)b.beams.size(); d.nWheels = 4; d.nPieces = 1;
    d.nPoints = (int)b.points.size(); d.nFit = (int)b.fit.size();
    d.nodes = b.nodes.data(); d.beams = b.beams.data(); d.wheels = b.wheels.data();
    d.pieces = b.pieces.data(); d.fit = b.fit.data(); d.points = b.points.data(); d.palette = b.pal.data();
    d.nTorque = 4; d.nGears = 4;
    float tq[4][2] = {{0, 80}, {2000, 150}, {5000, 170}, {7000, 120}};
    memcpy(d.torque, tq, sizeof tq);
    float gears[4] = {-3.5f, 0, 3.4f, 1.9f};
    memcpy(d.gears, gears, sizeof gears);
    d.idleRpm = 800; d.maxRpm = 6500; d.revLimit = 6500; d.engBrake = 30;
    // point coefficients for the frame nodes 2,3,0 (solve p = n0 + c0 e1 + c1 e2 + c2 e3)
    for (sb::PointDef& pt : b.points) {
        sb::V3 a = sb::v3(b.nodes[2].pos[0], b.nodes[2].pos[1], b.nodes[2].pos[2]);
        sb::V3 e1 = sb::v3(b.nodes[3].pos[0], b.nodes[3].pos[1], b.nodes[3].pos[2]) - a;
        sb::V3 e2 = sb::v3(b.nodes[0].pos[0], b.nodes[0].pos[1], b.nodes[0].pos[2]) - a;
        sb::V3 cr = sb::cross(e1, e2);
        sb::V3 e3 = cr * (1.0f / sqrtf(sb::len(cr)));
        sb::V3 r = sb::v3(pt.pos[0], pt.pos[1], pt.pos[2]) - a;
        // e1, e2, e3 are orthogonal here
        pt.c[0] = sb::dot(r, e1) / sb::dot(e1, e1);
        pt.c[1] = sb::dot(r, e2) / sb::dot(e2, e2);
        pt.c[2] = sb::dot(r, e3) / sb::dot(e3, e3);
    }
}

static float minY(const sb::Car& c) { float m = 1e30f; for (int i = 0; i < c.n; ++i) m = fminf(m, c.y[i]); return m; }
static float minZ(const sb::Car& c) { float m = 1e30f; for (int i = 0; i < c.n; ++i) m = fminf(m, c.z[i]); return m; }
static float maxSpeed(const sb::Car& c) {
    float m = 0;
    for (int i = 0; i < c.n; ++i) m = fmaxf(m, sqrtf(c.vx[i] * c.vx[i] + c.vy[i] * c.vy[i] + c.vz[i] * c.vz[i]));
    return m;
}
static void run(sb::Car& c, const sb::World& w, float secs, float dt = 1.0f / 30) {
    for (float t = 0; t < secs; t += dt) { sb::step(c, w, dt); sb::visuals(c); }
}

static void testBox() {
    Blob b;
    sb::Def d;
    buildBox(b, d, 1e30f);
    TestWorld tw;
    tw.build(20);
    sb::Car c;
    CHECK(sb::carInit(c, d, sb::v3(0, 0.3f, 0), 0), "box init");
    run(c, tw.w, 3);
    CHECK(!c.dead, "box blew up settling");
    float hub = (c.y[0] + c.y[12]) * 0.5f;
    printf("box settled: hub height %.3f (radius 0.3), max node speed %.4f\n", hub, maxSpeed(c));
    CHECK(hub > 0.25f && hub < 0.31f, "box rests on its tyres: hub %.3f", hub);
    CHECK(maxSpeed(c) < 0.05f, "box at rest");
    c.handbrake = false;
    c.throttle = 1;
    run(c, tw.w, 3);
    printf("box after 3 s of throttle: speed %.2f m/s, gear %d, rpm %.0f\n", c.speed, c.gear, c.rpm);
    CHECK(c.speed > 5, "box drives forward: %.2f", c.speed);
    // into the wall (z = -20) with deformation on
    sb::Def d2;
    Blob b2;
    buildBox(b2, d2, 1.5e4f);
    sb::Car k;
    CHECK(sb::carInit(k, d2, sb::v3(0, 0.3f, -14), 0), "box 2 init");
    run(k, tw.w, 1);
    for (int i = 0; i < k.n; ++i) k.vz[i] = -14;  // 50 km/h towards the wall
    run(k, tw.w, 2);
    printf("box crash: deformed beams %d, plastic change %.3f m, front z %.2f (wall face -20)\n", k.beamsDeformed, k.deformation, minZ(k));
    CHECK(!k.dead, "box blew up in the crash");
    CHECK(minZ(k) > -20.05f, "nothing passed through the wall: %.3f", minZ(k));
    CHECK(k.beamsDeformed > 0, "the crash bent the frame");
    sb::carFree(c);
    sb::carFree(k);
}

// The skinned mesh (sb::renderNodes + sb::skinVertex, the vertex shader's formula) for car c.
static void skinAll(const sb::Car& c, std::vector<sb::V3>& pos, std::vector<sb::V3>& nrm) {
    const sb::Def& d = *c.d;
    std::vector<float> rn((size_t)sb::renderNodeCount(d) * 4);
    sb::renderNodes(c, rn.data());
    pos.resize((size_t)d.nVert);
    nrm.resize((size_t)d.nVert);
    for (int i = 0; i < d.nVert; ++i) pos[i] = sb::skinVertex(rn.data(), d.verts[i], &nrm[i]);
}

static void writePPM(const char* path, const sb::Car& c) {
    // side view of the skinned mesh (x right = -Z, y up), lit from the camera's side and above
    const int W = 640, H = 300;
    std::vector<unsigned char> img((size_t)W * H * 3, 40);
    std::vector<float> depth((size_t)W * H, 1e30f);
    const sb::Def& d = *c.d;
    std::vector<sb::V3> pos, nrm;
    skinAll(c, pos, nrm);
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    float cx = (lo.z + hi.z) * 0.5f, cy = (lo.y + hi.y) * 0.5f, scale = 120;
    sb::V3 light = sb::unit(sb::v3(-0.6f, 0.7f, 0.2f));
    for (int s = 0; s < d.nSub; ++s) {
        const sb::SubMesh& sm = d.subs[s];
        const sb::MeshMat& mt = d.mats[sm.mat];
        float base = mt.tex >= 0 ? 0.7f : (mt.colour[0] + mt.colour[1] + mt.colour[2]) / 3.0f;
        for (uint32_t t = sm.first; t < sm.first + sm.count; t += 3) {
            float sx[3], sy[3], sz[3];
            sb::V3 n = sb::v3(0, 0, 0);
            for (int k = 0; k < 3; ++k) {
                const sb::V3& p = pos[d.idx[t + k]];
                sx[k] = (cx - p.z) * scale + W / 2;
                sy[k] = H / 2 - (p.y - cy) * scale;
                sz[k] = p.x;
                n = n + nrm[d.idx[t + k]];
            }
            float shade = base * (0.35f + 0.65f * fabsf(sb::dot(sb::unit(n), light)));
            int x0 = (int)fmaxf(0, floorf(fminf(sx[0], fminf(sx[1], sx[2])))), x1 = (int)fminf(W - 1, ceilf(fmaxf(sx[0], fmaxf(sx[1], sx[2]))));
            int y0 = (int)fmaxf(0, floorf(fminf(sy[0], fminf(sy[1], sy[2])))), y1 = (int)fminf(H - 1, ceilf(fmaxf(sy[0], fmaxf(sy[1], sy[2]))));
            float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (fabsf(area) < 1e-6f) continue;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    float px = x + 0.5f, py = y + 0.5f;
                    float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                    float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                    float w2 = 1 - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    float dep = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
                    size_t o = (size_t)y * W + x;
                    if (dep > depth[o]) continue;
                    depth[o] = dep;
                    for (int k = 0; k < 3; ++k) img[o * 3 + k] = (unsigned char)fminf(255, shade * 255);
                }
        }
    }
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(img.data(), 1, img.size(), f);
    fclose(f);
}

// The mesh along the car (its extent on z, the car facing -z) and checks that it is whole.
static float meshLength(const sb::Car& c, const char* what, float* front) {
    std::vector<sb::V3> pos, nrm;
    skinAll(c, pos, nrm);
    sb::V3 lo, hi;
    sb::bounds(c, &lo, &hi);
    float zlo = 1e30f, zhi = -1e30f;
    int bad = 0, outside = 0;
    for (size_t i = 0; i < pos.size(); ++i) {
        const sb::V3& p = pos[i];
        if (!(fabsf(p.x) < 1e6f && fabsf(p.y) < 1e6f && fabsf(p.z) < 1e6f) || !(fabsf(sb::len(nrm[i]) - 1) < 1e-3f)) ++bad;
        if (p.x < lo.x - 0.5f || p.x > hi.x + 0.5f || p.y < lo.y - 0.5f || p.y > hi.y + 0.5f || p.z < lo.z - 0.5f || p.z > hi.z + 0.5f) ++outside;
        zlo = fminf(zlo, p.z);
        zhi = fmaxf(zhi, p.z);
    }
    CHECK(!bad, "%s: every vertex finite with a unit normal (%d bad)", what, bad);
    CHECK(outside == 0, "%s: the mesh stays within 0.5 m of the nodes (%d vertices outside)", what, outside);
    if (front) *front = zlo;
    return zhi - zlo;
}

static void testReal(const char* path, const char* ppm) {
    FILE* f = fopen(path, "rb");
    if (!f) { printf("no %s: real car skipped\n", path); return; }
    std::vector<uint8_t> data;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
    sb::Def d;
    char err[128] = "";
    bool ok = sb::defLoad(d, data.data(), data.size(), err, sizeof err);
    CHECK(ok, "load %s: %s", path, err);
    if (!ok) return;
    float mass = 0;
    for (int i = 0; i < d.nNodes; ++i) mass += d.nodes[i].mass;
    if (getenv("SB_RATE")) d.rate = (float)atof(getenv("SB_RATE"));
    printf("%s: %d nodes, %d beams, %d hydros, %d torsion bars, %d slide nodes, %d wheels, %d triangles, %d vertices, %d materials, %d textures, %.0f kg, %.0f Hz\n",
           d.name, d.nNodes, d.nBeams, d.nHydros, d.nTors, d.nSlides, d.nWheels, d.nIdx / 3, d.nVert, d.nMat, d.nTex, mass, d.rate);
    TestWorld tw;
    tw.build(0);
    sb::Car c;
    CHECK(sb::carInit(c, d, sb::v3(0, 0.05f, 0), 0), "init");
    {
        int scaled = 0, shocks = 0;
        float lo = 1, shockLo = 1;
        for (int i = 0; i < d.nBeams; ++i) {
            if (c.cS[i] >= 1) continue;
            ++scaled;
            lo = fminf(lo, c.cS[i]);
            if (d.beams[i].type == sb::B_BOUNDED) { ++shocks; shockLo = fminf(shockLo, c.cS[i]); }
        }
        printf("damping scaled on %d of %d beams (lowest %.2f), %d of them bounded (lowest %.2f)\n", scaled, d.nBeams, lo, shocks, shockLo);
    }
    double t0 = now();
    run(c, tw.w, 4);
    double t1 = now();
    printf("settle: %.2f ms per simulated second, max node speed %.4f m/s, lowest node %.3f m, dead %d\n", (t1 - t0) * 1000 / 4, maxSpeed(c), minY(c), c.dead);
    CHECK(!c.dead, "settles without blowing up");
    float len0 = meshLength(c, "settled", nullptr);
    printf("mesh at rest: %.3f m long\n", len0);
    CHECK(maxSpeed(c) < 0.15f, "at rest after 4 s: %.3f m/s", maxSpeed(c));
    float hub0 = 0;
    for (int i = 0; i < d.nWheels; ++i) hub0 += (c.y[d.wheels[i].n1] + c.y[d.wheels[i].n2]) * 0.5f / d.nWheels;
    printf("hub height %.3f m (tyre radius %.3f), wheel loads %.0f %.0f %.0f %.0f N\n", hub0, d.wheels[0].radius, c.wLoad[0], c.wLoad[1], c.wLoad[2], c.wLoad[3]);
    CHECK(hub0 > d.wheels[0].radius * 0.85f && hub0 < d.wheels[0].radius * 1.02f, "on its tyres: hub %.3f", hub0);
    float load = c.wLoad[0] + c.wLoad[1] + c.wLoad[2] + c.wLoad[3];
    CHECK(fabsf(load - mass * 9.81f) < mass * 9.81f * 0.25f, "wheels carry the car: %.0f N of %.0f", load, mass * 9.81f);
    sb::V3 o0 = c.origin;
    run(c, tw.w, 6);
    printf("parked 6 s: drift %.3f m\n", sb::len(c.origin - o0));
    CHECK(sb::len(c.origin - o0) < 0.05f, "parked car stays put: %.3f m", sb::len(c.origin - o0));
    // drive: throttle 6 s
    c.handbrake = false;
    c.throttle = 1;
    t0 = now();
    for (int fr = 0; fr < 180; ++fr) {
        sb::step(c, tw.w, 1.0f / 30);
        sb::visuals(c);
        if (getenv("SB_TRACE") && fr % 10 == 0) {
            printf("  t %.2f speed %.2f gear %d rpm %.0f |", fr / 30.0f, c.speed, c.gear, c.rpm);
            for (int k = 0; k < d.nWheels; ++k) printf(" wR %.1f slip %.2f load %.0f |", c.wSign[k] * c.wOmega[k] * d.wheels[k].radius, c.wSlip[k], c.wLoad[k]);
            printf("\n");
        }
    }
    t1 = now();
    printf("throttle 6 s: speed %.1f km/h, gear %d, rpm %.0f, %.2f ms per simulated second, travelled %.1f m sideways %.2f m\n",
           c.speed * 3.6f, c.gear - 1, c.rpm, (t1 - t0) * 1000 / 6, -(c.origin.z - o0.z), c.origin.x - o0.x);
    CHECK(c.speed > 12, "accelerates: %.1f m/s", c.speed);
    CHECK(fabsf(c.origin.x - o0.x) < 1.5f, "goes straight: %.2f m sideways", c.origin.x - o0.x);
    // steer left 2 s at speed
    sb::V3 f0 = c.fwd;
    c.throttle = 0.3f;
    c.steer = -1;
    run(c, tw.w, 1.5f);
    float yaw = atan2f(sb::cross(f0, c.fwd).y, sb::dot(f0, c.fwd));
    printf("steer left 1.5 s: heading change %.1f deg, speed %.1f km/h\n", yaw * 57.3f, c.speed * 3.6f);
    CHECK(fabsf(yaw) > 0.2f, "steers: %.2f rad", yaw);
    sb::carFree(c);
    // crash: 50 km/h into the wall at z = -25
    tw.build(25);
    sb::Car k;
    CHECK(sb::carInit(k, d, sb::v3(0, 0.05f, -15), 0), "init 2");
    run(k, tw.w, 3);
    for (int i = 0; i < k.n; ++i) k.vz[i] -= 13.9f;
    for (int i = 0; i < d.nWheels; ++i) k.wOmega[i] = k.wSign[i] * 13.9f / d.wheels[i].radius;
    k.handbrake = false;
    for (int fr = 0; fr < 90; ++fr) {
        sb::step(k, tw.w, 1.0f / 30);
        sb::visuals(k);
        if (getenv("SB_TRACE") && fr % 6 == 0)
            printf("  t %.2f speed %.2f origin z %.2f gear %d brake %.1f hb %d asleep %d impacts so far %.1f\n", fr / 30.0f, k.speed, k.origin.z, k.gear, k.brake,
                   k.handbrake, k.asleep, k.maxImpact);
    }
    printf("crash 50 km/h: deformed beams %d, broken %d, plastic change %.2f m, front z %.3f (wall face -25), max impact %.1f m/s, dead %d\n",
           k.beamsDeformed, k.beamsBroken, k.deformation, minZ(k), k.maxImpact, k.dead);
    CHECK(!k.dead, "survives the crash numerically");
    CHECK(minZ(k) > -25.05f, "nothing passes through the wall: %.3f", minZ(k));
    CHECK(k.beamsDeformed > 50, "the front crumples: %d beams", k.beamsDeformed);
    float front = 0, len1 = meshLength(k, "after the crash", &front);
    printf("mesh after the crash: %.3f m long (was %.3f), front at z %.3f\n", len1, len0, front);
    CHECK(len1 < len0 - 0.05f, "the mesh crumples with the nodes: %.3f -> %.3f m", len0, len1);
    CHECK(front > -25.15f, "the bumper's mesh stops at the wall: front z %.3f", front);
    if (ppm) writePPM(ppm, k);
    sb::carFree(k);
    sb::defFree(d);
}

// SB_GRID=<file from the harness's "sb dumpgrid"> SB_AT="x ground z yaw": the car on the level's
// own ground as the game samples it, settling then driving, traced every 5 frames.
static void replayGrid(const char* sbc, const char* gridPath, const char* at) {
    FILE* f = fopen(sbc, "rb");
    FILE* g = fopen(gridPath, "rb");
    if (!f || !g) { printf("replay: cannot read %s or %s\n", sbc, gridPath); if (f) fclose(f); if (g) fclose(g); ++gFail; return; }
    std::vector<uint8_t> data;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
    char magic[8];
    sb::World w;
    std::vector<uint16_t> cells;
    bool ok = fread(magic, 1, 8, g) == 8 && !memcmp(magic, "SBGRID1", 8) && fread(w.org, 4, 3, g) == 3 && fread(&w.cell, 4, 1, g) == 1 &&
              fread(w.dims, 4, 3, g) == 3;
    if (ok) {
        cells.resize((size_t)w.dims[0] * w.dims[1] * w.dims[2]);
        ok = fread(cells.data(), 2, cells.size(), g) == cells.size();
    }
    fclose(g);
    sb::Def d;
    char err[128] = "";
    if (!ok || !sb::defLoad(d, data.data(), data.size(), err, sizeof err)) { printf("replay: bad grid or car %s\n", err); ++gFail; return; }
    w.cells = cells.data();
    float x = 0, gy = 0, z = 0, yaw = 0;
    sscanf(at, "%f %f %f %f", &x, &gy, &z, &yaw);
    float lowest = 1e30f;
    for (int k = 0; k < d.nNodes; ++k) lowest = fminf(lowest, d.nodes[k].pos[1]);
    for (int k = 0; k < d.nWheels; ++k) lowest = fminf(lowest, d.nodes[d.wheels[k].n1].pos[1] - d.wheels[k].radius);
    sb::Car c;
    CHECK(sb::carInit(c, d, sb::v3(x, gy - lowest + 0.05f, z), yaw), "replay init");
    printf("replay on %s: grid %d x %d x %d at %.2f %.2f %.2f\n", gridPath, w.dims[0], w.dims[1], w.dims[2], w.org[0], w.org[1], w.org[2]);
    // SB_INPUTS="frame:throttle,steer,brake ...": the controls from that frame on (default: full throttle at 50)
    const char* inputs = getenv("SB_INPUTS") ? getenv("SB_INPUTS") : "50:1,0,0";
    int frames = getenv("SB_FRAMES") ? atoi(getenv("SB_FRAMES")) : 150;
    for (int fr = 0; fr < frames && !c.dead; ++fr) {
        for (const char* p = inputs; p && *p;) {
            int at;
            float t, s, b;
            if (sscanf(p, "%d:%f,%f,%f", &at, &t, &s, &b) == 4 && at == fr) {
                c.handbrake = false;
                c.throttle = t;
                c.steer = s;
                c.brake = b;
            }
            p = strchr(p, ' ');
            if (p) ++p;
        }
        if (fr == 50) {
            for (int k = 0; k < d.nWheels; ++k) {
                sb::V3 h = (sb::nodeP(c, d.wheels[k].n1) + sb::nodeP(c, d.wheels[k].n2)) * 0.5f;
                printf("  hub %d at %.2f %.2f %.2f\n", k, h.x, h.y, h.z);
            }
        }
        sb::step(c, w, 1.0f / 30);
        sb::visuals(c);
        if (getenv("SB_CARVE")) {
            // as the game does once a frame: hard hits (> 9 m/s) cut a hole in what they hit
            sb::Impact im[sb::kMaxImpacts];
            int ni = sb::takeImpacts(c, im, sb::kMaxImpacts), nh = 0;
            sb::V3 hits[8];
            float hr[8];
            for (int k = 0; k < ni && nh < 8; ++k) {
                if (im[k].speed <= 9.0f) continue;
                float r = fminf(0.2f + 0.025f * (im[k].speed - 9.0f), 0.55f);
                sb::V3 at = im[k].at - im[k].normal * 0.12f;
                bool close = false;
                for (int j = 0; j < nh && !close; ++j) close = sb::len(hits[j] - at) < r;
                if (close) continue;
                hits[nh] = at;
                hr[nh++] = r;
            }
            for (int k = 0; k < nh; ++k) {
                int c0[3], c1[3];
                for (int a = 0; a < 3; ++a) {
                    float p = (&hits[k].x)[a];
                    c0[a] = (int)floorf((p - hr[k] - w.org[a]) / w.cell);
                    c1[a] = (int)ceilf((p + hr[k] - w.org[a]) / w.cell);
                }
                for (int zc = c0[2]; zc <= c1[2]; ++zc)
                    for (int yc = c0[1]; yc <= c1[1]; ++yc)
                        for (int xc = c0[0]; xc <= c1[0]; ++xc) {
                            if ((unsigned)xc >= (unsigned)w.dims[0] || (unsigned)yc >= (unsigned)w.dims[1] || (unsigned)zc >= (unsigned)w.dims[2]) continue;
                            sb::V3 q = sb::v3(w.org[0] + (xc + 0.5f) * w.cell, w.org[1] + (yc + 0.5f) * w.cell, w.org[2] + (zc + 0.5f) * w.cell);
                            if (sb::len(q - hits[k]) < hr[k]) cells[(size_t)xc + (size_t)w.dims[0] * ((size_t)yc + (size_t)w.dims[1] * zc)] = 0;
                        }
            }
        }
        if (fr % 5 == 0 || fr == frames - 1 || c.dead) {
            printf("  fr %3d at %.2f %.2f %.2f speed %5.1f km/h rpm %4.0f bent %3d broken %2d plastic %6.2f lowest %.3f |", fr, c.origin.x, c.origin.y,
                   c.origin.z, c.speed * 3.6f, c.rpm, c.beamsDeformed, c.beamsBroken, c.deformation, minY(c));
            for (int k = 0; k < d.nWheels; ++k) printf(" %.0fN s%.1f", c.wLoad[k], c.wSlip[k]);
            printf("\n");
        }
    }
    printf("replay: speed %.1f km/h, bent %d, broken %d, plastic %.2f m, dead %d\n", c.speed * 3.6f, c.beamsDeformed, c.beamsBroken, c.deformation, c.dead);
    sb::carFree(c);
    sb::defFree(d);
}

int main(int argc, char** argv) {
    if (getenv("SB_GRID") && argc > 1) {
        replayGrid(argv[1], getenv("SB_GRID"), getenv("SB_AT") ? getenv("SB_AT") : "0 0 0 0");
        return gFail ? 1 : 0;
    }
    testDihedral();
    testBox();
    if (argc > 1) testReal(argv[1], argc > 2 ? argv[2] : nullptr);
    if (gFail) { printf("%d check(s) failed\n", gFail); return 1; }
    printf("softbody: all checks passed\n");
    return 0;
}
