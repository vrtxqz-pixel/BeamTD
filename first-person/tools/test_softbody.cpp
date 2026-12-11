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
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "../native/softbody.h"
#include "../native/sb_smooth.h"
#include "../native/sb_audio.h"
#include "../native/bmap_sb.h"
#include "bmap_writer.h"

static void testMap(const sb::Def& d, float settleTol);
static void testPlace(const sb::Def& d);
static void testPole(const sb::Def& d);
static void testSnag(const sb::Def& d);
static void testLook(const sb::Def& d);
static void testProps(const sb::Def& d);
static void testPopups(const sb::Def& d);
static void testSpin(const sb::Def& d);
static void testWet(const sb::Def& d);
static void testDoors(const sb::Def& d);

static int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); ++gFail; } } while (0)

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

// ground (y < 0), 140 m of it ahead of z = 0, and when wallZ > 0 a wall 2 m thick facing +Z at z = -wallZ;
// when curbZ > 0 a curb curbH tall and 1 m deep with its face at z = -curbZ
struct TestWorld {
    sb::World w;
    std::vector<uint16_t> cells;
    void build(float wallZ, float curbZ = 0, float curbH = 0.2f) {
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
                    if (curbZ > 0 && wz < -curbZ && wz > -curbZ - 1 && wy < curbH && wx > -6 && wx < 6) solid = true;
                    if (solid) cells[(size_t)x + (size_t)w.dims[0] * ((size_t)y + (size_t)w.dims[1] * z)] = 1;
                }
        w.cells = cells.data();
        w.friction = 1.0f;
    }
};

// As the game does once a frame (native/softbody_glue.h): the hits sb::carveRadius says break what
// they hit cut a hole in it. Returns the cells removed; *ground gets those below y = 0.
static int carveFrame(sb::Car& c, sb::World& w, uint16_t* cells, int* ground) {
    sb::Impact im[sb::kMaxImpacts];
    int ni = sb::takeImpacts(c, im, sb::kMaxImpacts), nh = 0, removed = 0;
    sb::V3 hits[8];
    float hr[8];
    for (int k = 0; k < ni && nh < 3; ++k) {
        float r = sb::carveRadius(im[k]);
        if (r <= 0) continue;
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
                    uint16_t& cell = cells[(size_t)xc + (size_t)w.dims[0] * ((size_t)yc + (size_t)w.dims[1] * zc)];
                    if (cell && sb::len(q - hits[k]) < hr[k]) {
                        cell = 0;
                        ++removed;
                        if (ground && q.y < 0) ++*ground;
                    }
                }
    }
    return removed;
}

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

static float minY(const sb::Car& c) { float m = 1e30f; for (int i = 0; i < c.n; ++i) m = fminf(m, sb::nodeP(c, i).y); return m; }
static float minZ(const sb::Car& c) { float m = 1e30f; for (int i = 0; i < c.n; ++i) m = fminf(m, sb::nodeP(c, i).z); return m; }
static float maxSpeed(const sb::Car& c) {
    float m = 0;
    for (int i = 0; i < c.n; ++i) m = fmaxf(m, sqrtf(c.vx[i] * c.vx[i] + c.vy[i] * c.vy[i] + c.vz[i] * c.vz[i]));
    return m;
}
static void run(sb::Car& c, const sb::World& w, float secs, float dt = 1.0f / 30) {
    for (float t = 0; t < secs; t += dt) { sb::step(c, w, dt); sb::visuals(c); }
}
// A car as the game spawns it: at the damage setting's default (native/softbody_glue.h).
static bool initCar(sb::Car& c, const sb::Def& d, sb::V3 at, float yaw) {
    bool ok = sb::carInit(c, d, at, yaw);
    // SB_DAMAGE: every check at another damage setting (the crash checks expect Normal's damage)
    c.deformScale = getenv("SB_DAMAGE") ? (float)atof(getenv("SB_DAMAGE")) : sb::kDamageNormal;
    return ok;
}

// A wall crash at kmh with the damage setting `damage` (Car::deformScale): the body's crush (the 10th to 90th
// percentile of its nodes along the run, at rest after against before: a part torn off does not count),
// the rebound, broken beams, deform groups gone and the windshield's progress towards its ratio.
struct WallCrash { float crush, rebound, windshield; int bent, broken, gone; bool cracked, dead; };
static WallCrash wallCrash(const sb::Def& d, TestWorld& tw, float kmh, float damage) {
    int windshield = -1;
    for (int g = 0; g < d.nDg; ++g)
        if (!strcmp(d.dg[g].name, "windshield_break")) windshield = g;
    sb::Car k;
    sb::carInit(k, d, sb::v3(0, 0.05f, -12), 0);
    k.deformScale = damage;
    run(k, tw.w, 3);
    auto body = [&](float* len) {
        std::vector<float> zs(k.z, k.z + k.n);
        std::sort(zs.begin(), zs.end());
        *len = zs[(size_t)(0.90f * (k.n - 1))] - zs[(size_t)(0.10f * (k.n - 1))];
    };
    float len0, len1;
    body(&len0);
    const float v = kmh / 3.6f;
    for (int i = 0; i < k.n; ++i) k.vz[i] -= v;
    for (int i = 0; i < d.nWheels; ++i) k.wOmega[i] = k.wSign[i] * v / d.wheels[i].radius;
    k.handbrake = false;
    run(k, tw.w, 4);
    body(&len1);
    WallCrash r = {};
    r.crush = len0 - len1;
    r.rebound = k.vel.z;
    for (int t = 0; t < d.nDgTrig; ++t)
        if (d.dgTrig[t].group == windshield) r.windshield = fmaxf(r.windshield, fabsf(k.L0[d.dgTrig[t].beam] / k.dgRest[t] - 1) / fmaxf(d.dgTrig[t].ratio, 1e-4f));
    for (int g = 0; g < d.nDg; ++g) r.gone += k.dgOn[g];
    r.cracked = windshield >= 0 && k.dgOn[windshield];
    r.bent = k.beamsDeformed;
    r.broken = k.beamsBroken;
    r.dead = k.dead;
    sb::carFree(k);
    return r;
}

// Bit for bit: every buffer and the solver's state (not the contacts, which stay with the copy stepped).
static bool sameCar(const sb::Car& a, const sb::Car& b) {
    const sb::Def& d = *a.d;
    const size_t nn = (size_t)d.nNodes, nb = (size_t)d.nBeams;
    bool eq = !memcmp(a.x, b.x, nn * 11 * sizeof(float)) && !memcmp(a.L0, b.L0, (nb * 7 + 1) * sizeof(float)) &&
              !memcmp(a.broken, b.broken, nb) && !memcmp(a.bent, b.bent, nb) && !memcmp(a.hL0, b.hL0, sizeof(float) * d.nHydros) &&
              !memcmp(a.hBroken, b.hBroken, (size_t)d.nHydros) && !memcmp(a.tBroken, b.tBroken, (size_t)d.nTors) &&
              !memcmp(a.sBroken, b.sBroken, (size_t)d.nSlides) && !memcmp(a.groupBroken, b.groupBroken, (size_t)a.nGroups) &&
              !memcmp(a.dgOn, b.dgOn, (size_t)d.nDg) && !memcmp(a.restPos, b.restPos, nn * sizeof(sb::V3));
    eq = eq && !memcmp(a.wOmega, b.wOmega, sizeof a.wOmega) && !memcmp(a.wAngle, b.wAngle, sizeof a.wAngle) &&
         !memcmp(a.wLoad, b.wLoad, sizeof a.wLoad) && !memcmp(a.wContact, b.wContact, sizeof a.wContact) &&
         !memcmp(a.wPrevPen, b.wPrevPen, sizeof a.wPrevPen) && !memcmp(a.wPos, b.wPos, sizeof a.wPos);
    eq = eq && !memcmp(&a.origin, &b.origin, sizeof a.origin) && !memcmp(&a.vel, &b.vel, sizeof a.vel) &&
         !memcmp(&a.anchor, &b.anchor, sizeof a.anchor) && a.gear == b.gear && !memcmp(&a.rpm, &b.rpm, sizeof a.rpm) &&
         !memcmp(&a.steerState, &b.steerState, sizeof a.steerState) && !memcmp(&a.acc, &b.acc, sizeof a.acc) &&
         !memcmp(&a.deformation, &b.deformation, sizeof a.deformation) && a.beamsBroken == b.beamsBroken &&
         a.retainedCrush == b.retainedCrush && a.peakCrush == b.peakCrush &&
         a.beamsDeformed == b.beamsDeformed && a.asleep == b.asleep && a.dead == b.dead && a.nDgEvents == b.nDgEvents;
    return eq;
}

// v89: the game steps a copy of each car (sb::carCopy, on a worker thread) and copies it back. Through a
// 120 km/h wall crash at the High damage setting (beams bending and breaking, glass going, impacts) the car
// stepped that way matches the car stepped itself, bit for bit, every frame.
// ---- lamps (v89, LMP1) ------------------------------------------------------------------------------
static sb::LampDef lampOf(std::initializer_list<std::pair<int, float>> terms, float on = 0.7f, float intense = 1.0f) {
    sb::LampDef L = {};
    for (const auto& t : terms) { L.e[L.nE] = (uint8_t)t.first; L.w[L.nE++] = t.second; }
    L.on = on;
    L.intense = intense;
    return L;
}
// BeamNG's glowMap rule (the sum of electrics x factors: <= 0.0001 off, < 0.5 on, else on_intense) on the
// hatch's own functions, with the electrics as electrics.lua makes them from the driving HUD.
static void testLampRules() {
    const sb::LampDef tail = lampOf({{sb::E_BRAKE, 0.49f}, {sb::E_LOWHIGHBEAM, 0.49f}}), chmsl = lampOf({{sb::E_BRAKE, 100}});
    sb::LampDef sigL = lampOf({{sb::E_LOWHIGHBEAM, 0.49f}, {sb::E_SIGNAL_L, 0.49f}}), sigR = lampOf({{sb::E_LOWHIGHBEAM, 0.49f}, {sb::E_SIGNAL_R, 0.49f}});
    sigL.kind = sigR.kind = sb::LAMP_SIGNAL;
    const sb::LampDef head = lampOf({{sb::E_LOWBEAM, 0.49f}, {sb::E_HIGHBEAM, 0.49f}}), park = lampOf({{sb::E_HIGHBEAM, 1}});
    const sb::LampDef rev = lampOf({{sb::E_REVERSE, 0.49f}}), tellR = lampOf({{sb::E_AUTO_R, 1}}, 1, 1), tellD = lampOf({{sb::E_AUTO_D, 1}}, 1, 1);
    sb::Car c;
    c.gear = 1;
    c.handbrake = false;
    float el[sb::E_COUNT];
    sb::electrics(c, 0, 0, false, el);
    CHECK(!sb::lampLevel(tail, el) && !sb::lampLevel(head, el) && !sb::lampLevel(sigL, el) && !sb::lampLevel(rev, el), "lamps: all dark with nothing on");
    sb::electrics(c, 1, 0, false, el);
    CHECK(sb::lampLevel(head, el) == 0.7f && sb::lampLevel(tail, el) == 0.7f && !sb::lampLevel(sigL, el) && !sb::lampLevel(park, el) &&
          !sb::lampLevel(chmsl, el), "lamps: low beam: headlights and tails on, indicators, parking and CHMSL dark");
    sb::electrics(c, 2, 0, false, el);
    CHECK(sb::lampLevel(head, el) == 0.7f && sb::lampLevel(park, el) == 1.0f, "lamps: high beam: the headlights on, the parking lamp intense");
    c.brake = 1;
    sb::electrics(c, 0, 0, false, el);
    CHECK(sb::lampLevel(tail, el) == 0.7f && sb::lampLevel(chmsl, el) == 1.0f, "lamps: braking with the lights off: tail lamps on, CHMSL intense");
    sb::electrics(c, 1, 0, false, el);
    CHECK(sb::lampLevel(tail, el) == 1.0f, "lamps: braking with the lights on: the tail lamps intense");
    c.brake = 0;
    sb::electrics(c, 0, 1, true, el);
    CHECK(sb::lampLevel(sigL, el) == 0.7f && !sb::lampLevel(sigR, el), "lamps: left indicator lit (lights off): on, the right one dark");
    sb::electrics(c, 1, 1, false, el);
    CHECK(!sb::lampLevel(sigL, el), "lamps: left indicator in the dark half of its blink");
    sb::electrics(c, 1, 3, true, el);
    CHECK(sb::lampLevel(sigL, el) == 1.0f && sb::lampLevel(sigR, el) == 1.0f && el[sb::E_HAZARD] == 1, "lamps: hazard with the lights on: both intense");
    c.gear = 0;
    sb::electrics(c, 0, 0, false, el);
    CHECK(sb::lampLevel(rev, el) == 0.7f && sb::lampLevel(tellR, el) == 1 && !sb::lampLevel(tellD, el), "lamps: reverse gear: reverse lamps and the R telltale");
    c.gear = 3;
    sb::electrics(c, 0, 0, false, el);
    CHECK(!sb::lampLevel(rev, el) && sb::lampLevel(tellD, el) == 1, "lamps: a forward gear: reverse lamps dark, D lit");
}
// A converted car's lamps (SB_CAR from v89's tools/beam_convert.py): the table, each lens on the car
// facing out (headlights forward, tail and reverse lamps back), the electrics lighting the right ones,
// and a lamp group gone when one of its beams breaks.
static void testLamps(const sb::Def& d) {
    if (!d.nLamp) {
        printf("%s: no lamps (converted before v89)\n", d.name);
        return;
    }
    int kinds[6] = {};
    bool table = true;
    for (int l = 0; l < d.nLamp; ++l) {
        const sb::LampDef& L = d.lamps[l];
        ++kinds[L.kind];
        table = table && d.lampOf[L.mat] == l && (L.lit < 0 || !(d.mats[L.lit].flags & sb::MAT_GLASS)) && L.nE > 0;
    }
    CHECK(table && kinds[sb::LAMP_HEAD] >= 2 && kinds[sb::LAMP_TAIL] >= 2 && kinds[sb::LAMP_SIGNAL] >= 2,
          "%s: %d lamps (%d head, %d tail, %d reverse, %d signal, %d dash): each its material's, lit looks opaque", d.name, d.nLamp,
          kinds[sb::LAMP_HEAD], kinds[sb::LAMP_TAIL], kinds[sb::LAMP_REVERSE], kinds[sb::LAMP_SIGNAL], kinds[sb::LAMP_DASH]);
    sb::Car c;
    initCar(c, d, sb::v3(0, 0.05f, -12), 0.7f);
    sb::V3 lo, hi, front = sb::v3(0, 0, 0), back = sb::v3(0, 0, 0);
    sb::bounds(c, &lo, &hi);
    int nf = 0, nb = 0;
    for (int l = 0; l < d.nLamp; ++l) {
        const sb::LampDef& L = d.lamps[l];
        sb::V3 p = sb::lampAt(c, L, nullptr);
        if (L.kind == sb::LAMP_HEAD) { front = front + p; ++nf; }
        if (L.kind == sb::LAMP_TAIL) { back = back + p; ++nb; }
    }
    const sb::V3 F = sb::unit(front * (1.0f / (float)(nf ? nf : 1)) - back * (1.0f / (float)(nb ? nb : 1)));
    int onCar = 0, facing = 0, faced = 0;
    for (int l = 0; l < d.nLamp; ++l) {
        const sb::LampDef& L = d.lamps[l];
        sb::V3 dir, p = sb::lampAt(c, L, &dir);
        onCar += p.x > lo.x - 0.25f && p.x < hi.x + 0.25f && p.y > lo.y - 0.25f && p.y < hi.y + 0.25f && p.z > lo.z - 0.25f && p.z < hi.z + 0.25f;
        if (L.kind == sb::LAMP_HEAD || L.kind == sb::LAMP_TAIL || L.kind == sb::LAMP_REVERSE) {
            ++faced;
            const float f = sb::dot(dir, F);
            facing += (L.kind == sb::LAMP_HEAD ? f > 0.5f : f < -0.5f) && fabsf(sb::len(dir) - 1) < 1e-3f;
        }
    }
    CHECK(onCar == d.nLamp && facing == faced, "%s: lenses on the car %d/%d, headlights forward and tail / reverse lamps back %d/%d",
          d.name, onCar, d.nLamp, facing, faced);
    // v92: the flares sit on the front glass where the eye sees it (sb::lensAt). From 3 m, 25 degrees above,
    // along the car's axis the lamp faces (ahead of it or behind), from its outer side and between, where the
    // flare shows (the lamp facing the eye at least 0.35): the flare's place on screen against the centre of
    // the front glass as that eye sees it (the projected-area-weighted centroid of the glass's own triangles
    // near the lamp: the material farthest out along the facing, as sb::lampLenses picks it), in cm at the
    // lamp; v91's point (the lamp's own) for comparison. On the car as spawned, not the rest pose.
    {
        auto vertAt = [&](uint32_t vi, sb::V3* p) {
            const sb::MeshVert& v = d.verts[vi];
            if (v.n[0] >= c.n || v.n[1] >= c.n || v.n[2] >= c.n) return false;
            sb::V3 a = sb::nodeP(c, v.n[0]), e1 = sb::nodeP(c, v.n[1]) - a, e2 = sb::nodeP(c, v.n[2]) - a, cr = sb::cross(e1, e2);
            float l = sb::len(cr);
            sb::V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : sb::v3(0, 0, 0);
            *p = a + e1 * v.c[0] + e2 * v.c[1] + e3 * v.c[2];
            return true;
        };
        const sb::V3 mid = (lo + hi) * 0.5f, up = sb::unit(c.up);
        float worst91 = 0, worst92 = 0;
        int flared = 0, seen = 0;
        for (int l = 0; l < d.nLamp; ++l) {
            const sb::LampDef& L = d.lamps[l];
            if (L.kind == sb::LAMP_DASH || L.kind == sb::LAMP_OTHER) continue;
            ++flared;
            sb::V3 f, p0 = sb::lampAt(c, L, &f);
            float hit = -1, size = 0;
            uint32_t glass = L.mat;
            for (int s = 0; s < d.nSub; ++s) {
                const sb::SubMesh& sm = d.subs[s];
                const bool own = sm.mat == L.mat;
                if (sm.wheel != 0xFFFFFFFFu || !(own || (d.mats[sm.mat].flags & sb::MAT_GLASS))) continue;
                for (uint32_t k = sm.first; k < sm.first + sm.count; k += 3) {
                    sb::V3 v[3];
                    if (!vertAt(d.idx[k], &v[0]) || !vertAt(d.idx[k + 1], &v[1]) || !vertAt(d.idx[k + 2], &v[2])) continue;
                    for (int j = 0; j < 3 && own; ++j) size = fmaxf(size, sb::len(v[j] - p0));
                    const float t = sb::rayTri(p0, f, v[0], v[1], v[2]);
                    if (t >= 0 && t <= 0.1f && t > hit) hit = t, glass = sm.mat;
                }
            }
            const sb::V3 fh = sb::unit(f - up * sb::dot(f, up)), fwd = sb::unit(c.fwd - up * sb::dot(c.fwd, up));
            const sb::V3 axis = sb::dot(fh, fwd) >= 0 ? fwd : fwd * -1.0f;  // the car's front or back, as the lamp faces
            sb::V3 side = sb::unit(sb::cross(up, axis));
            if (sb::dot(side, p0 - mid) < 0) side = side * -1.0f;
            const sb::V3 ways[3] = {axis, side, sb::unit(axis + side)};
            for (const sb::V3& w : ways) {
                const sb::V3 eye = p0 + sb::unit(w * cosf(0.436f) + up * sinf(0.436f)) * 3.0f;
                if (sb::dot(f, sb::unit(eye - p0)) < 0.35f) continue;  // the flare faint or none (flare_gl.h: look)
                const sb::V3 fw = sb::unit(p0 - eye), rt = sb::unit(sb::cross(fw, up)), us = sb::cross(rt, fw);
                auto screen = [&](sb::V3 q, float* x, float* y) {
                    const sb::V3 r = q - eye;
                    *x = sb::dot(r, rt) / sb::dot(r, fw), *y = sb::dot(r, us) / sb::dot(r, fw);
                };
                double sw = 0, sx = 0, sy = 0;
                for (int s = 0; s < d.nSub; ++s) {
                    const sb::SubMesh& sm = d.subs[s];
                    if (sm.wheel != 0xFFFFFFFFu || sm.mat != glass) continue;
                    for (uint32_t k = sm.first; k < sm.first + sm.count; k += 3) {
                        sb::V3 v[3];
                        if (!vertAt(d.idx[k], &v[0]) || !vertAt(d.idx[k + 1], &v[1]) || !vertAt(d.idx[k + 2], &v[2])) continue;
                        const sb::V3 ct = (v[0] + v[1] + v[2]) * (1.0f / 3.0f), cr = sb::cross(v[1] - v[0], v[2] - v[0]);
                        if (sb::len(ct - p0) > size + 0.05f || sb::len(cr) < 1e-10f) continue;
                        const sb::V3 n = sb::dot(cr, f) < 0 ? cr * -1.0f : cr;
                        const double wt = 0.5 * fmax(0.0, sb::dot(n, sb::unit(eye - ct)));
                        float x, y;
                        screen(ct, &x, &y);
                        sw += wt, sx += wt * x, sy += wt * y;
                    }
                }
                if (sw <= 0) continue;
                ++seen;
                float x91, y91, x92, y92;
                screen(p0, &x91, &y91);
                screen(sb::lensAt(c, l, eye), &x92, &y92);
                const float cx = (float)(sx / sw), cy = (float)(sy / sw);
                worst91 = fmaxf(worst91, 300 * hypotf(x91 - cx, y91 - cy));
                worst92 = fmaxf(worst92, 300 * hypotf(x92 - cx, y92 - cy));
            }
        }
        CHECK(d.lens && seen >= flared && worst92 < 0.8f,
              "%s: flares on the front glass as the eye sees it: %d views of %d lamps, v92 up to %.2f cm off its centre (v91 %.2f)",
              d.name, seen, flared, worst92, worst91);
        printf("%s: flares on the front glass: %d views of %d lamps from 3 m, the flare up to %.2f cm off the glass's centre as the eye "
               "sees it (v91's flares %.2f cm)\n", d.name, seen, flared, worst92, worst91);
    }
    float el[sb::E_COUNT];
    auto lit = [&](int kind) { int n = 0; for (int l = 0; l < d.nLamp; ++l) n += d.lamps[l].kind == kind && sb::lampLevel(d.lamps[l], el) > 0; return n; };
    c.gear = 2;
    c.brake = 0;
    sb::electrics(c, 0, 0, false, el);
    const int dark = lit(sb::LAMP_HEAD) + lit(sb::LAMP_TAIL) + lit(sb::LAMP_REVERSE) + lit(sb::LAMP_SIGNAL);
    sb::electrics(c, 1, 0, false, el);
    const int headOn = lit(sb::LAMP_HEAD), tailOn = lit(sb::LAMP_TAIL);
    // low beam lights some headlights, high beam some (the Gavril's are separate lamps): together all of them
    bool lowLit[sb::kMaxLamps] = {};
    for (int l = 0; l < d.nLamp; ++l) lowLit[l] = sb::lampLevel(d.lamps[l], el) > 0;
    sb::electrics(c, 2, 0, false, el);
    int headEither = 0;
    for (int l = 0; l < d.nLamp; ++l) headEither += d.lamps[l].kind == sb::LAMP_HEAD && (lowLit[l] || sb::lampLevel(d.lamps[l], el) > 0);
    c.brake = 1;
    sb::electrics(c, 0, 0, false, el);
    const int braking = lit(sb::LAMP_TAIL);
    c.brake = 0;
    c.gear = 0;
    sb::electrics(c, 0, 0, false, el);
    const int reversing = lit(sb::LAMP_REVERSE);
    c.gear = 2;
    sb::electrics(c, 0, 3, true, el);
    const int hazard = lit(sb::LAMP_SIGNAL);
    CHECK(!dark && headOn >= 2 && headEither == kinds[sb::LAMP_HEAD] && tailOn >= 2 && braking >= 2 && reversing == kinds[sb::LAMP_REVERSE] && hazard >= 2,
          "%s: lamps lit: none with nothing on, headlights %d on low beam, %d/%d on low or high, tail lamps %d (lights) %d (brake), reverse %d/%d, hazard %d", d.name,
          headOn, headEither, kinds[sb::LAMP_HEAD], tailOn, braking, reversing, kinds[sb::LAMP_REVERSE], hazard);
    sb::electrics(c, 1, 1, true, el);
    for (int i = 0; i < d.nLamp; ++i) {
        const sb::LampDef& lamp = d.lamps[i];
        sb::V3 at;
        if (lamp.kind != sb::LAMP_SIGNAL || !sb::restAt(d, lamp.n, lamp.c, &at) || fabsf(at.x) < 0.1f ||
            sb::lampHas(lamp, sb::E_SIGNAL_L) == sb::lampHas(lamp, sb::E_SIGNAL_R)) continue;
        CHECK((sb::lampLevel(lamp, el) > 0) == (at.x < 0), "%s: left signal lights only the left side (x %.2f)", d.name, at.x);
    }
    // v93: red stop / turn sections on a car with no rear indicator of its own (the D-Series) blink as amber
    // indicators, apart from the brake lamps (sb::lampRoles); other cars keep BeamNG's lamps
    {
        int amber = 0, tailBrake = 0;
        for (int l = 0; l < d.nLamp && d.lampRole; ++l) {
            amber += d.lampRole[l] == sb::ROLE_AMBER_TURN;
            tailBrake += d.lampRole[l] == sb::ROLE_TAIL_BRAKE;
        }
        if (amber) {
            auto litRole = [&](int role, int kind) {
                int k = 0;
                for (int l = 0; l < d.nLamp; ++l) k += d.lampRole[l] == role && d.lamps[l].kind == kind && sb::lampLevel(d.lamps[l], el) > 0;
                return k;
            };
            bool amberColour = true;
            for (int l = 0; l < d.nLamp; ++l)
                if (d.lampRole[l] == sb::ROLE_AMBER_TURN) amberColour = amberColour && d.lamps[l].colour[1] > 0.4f && d.lamps[l].colour[2] < 0.1f;
            c.gear = 2;
            c.brake = 0;
            sb::electrics(c, 0, 1, true, el);  // the left indicator lit
            const int blinkAmber = litRole(sb::ROLE_AMBER_TURN, sb::LAMP_SIGNAL), blinkTail = litRole(sb::ROLE_TAIL_BRAKE, sb::LAMP_TAIL);
            c.brake = 1;
            sb::electrics(c, 0, 0, false, el);
            const int brakeAmber = litRole(sb::ROLE_AMBER_TURN, sb::LAMP_SIGNAL), brakeTail = litRole(sb::ROLE_TAIL_BRAKE, sb::LAMP_TAIL);
            c.brake = 0;
            CHECK(amberColour && blinkAmber >= 1 && blinkTail == 0 && brakeAmber == 0 && brakeTail >= 2,
                  "%s: rear indicators amber (%d sections) apart from the brake lamps (%d): left indicator lights %d amber and %d brake "
                  "lamps, the brake %d amber and %d brake lamps", d.name, amber, tailBrake, blinkAmber, blinkTail, brakeAmber, brakeTail);
            printf("%s: red stop / turn sections split: %d amber indicators, %d red tail and brake lamps\n", d.name, amber, tailBrake);
        } else {
            printf("%s: rear indicators as BeamNG has them\n", d.name);
        }
    }
    if (d.nLampGroup && d.nLampTrig) {
        uint8_t gone[sb::kMaxLampGroups] = {};
        sb::lampGroups(c, gone);
        int before = 0, after = 0;
        for (int g = 0; g < d.nLampGroup; ++g) before += gone[g];
        const sb::LampTrig& t = d.lampTrig[0];
        c.broken[t.beam] = 1;
        sb::lampGroups(c, gone);
        for (int g = 0; g < d.nLampGroup; ++g) after += gone[g];
        CHECK(before == 0 && after >= 1 && gone[t.group], "%s: lamp group %s gone when its beam %d breaks (%d -> %d gone)", d.name,
              d.lampGroupName[t.group], t.beam, before, after);
    }
    printf("%s: %d lamps (%d head, %d tail, %d reverse, %d signal, %d dash, %d other), %d groups: lit by BeamNG's glowMap rule\n", d.name,
           d.nLamp, kinds[sb::LAMP_HEAD], kinds[sb::LAMP_TAIL], kinds[sb::LAMP_REVERSE], kinds[sb::LAMP_SIGNAL], kinds[sb::LAMP_DASH],
           kinds[sb::LAMP_OTHER], d.nLampGroup);
    sb::carFree(c);
}

static void testCopyStep(const sb::Def& d) {
    TestWorld tw;
    tw.build(25);
    sb::Car a, b, run;
    initCar(a, d, sb::v3(0, 0.05f, -12), 0);
    initCar(b, d, sb::v3(0, 0.05f, -12), 0);
    CHECK(initCar(run, d, sb::v3(5, 0, 5), 1), "%s: the step's copy", d.name);  // its own state is overwritten
    a.deformScale = b.deformScale = sb::kDamageHigh;
    int frames = 0, same = 0, impacts = 0, glass = 0;
    bool copied = true;
    auto frame = [&](float dt) {
        sb::step(a, tw.w, dt);
        sb::visuals(a);
        copied = copied && sb::carCopy(run, b);
        sb::step(run, tw.w, dt);
        copied = copied && sb::carCopy(b, run);
        sb::visuals(b);
        sb::Impact ia[sb::kMaxImpacts], ib[sb::kMaxImpacts];
        const int na = sb::takeImpacts(a, ia, sb::kMaxImpacts), nb = sb::takeImpacts(b, ib, sb::kMaxImpacts);
        impacts += na;
        glass += a.nDgEvents;
        bool eq = na == nb && !memcmp(ia, ib, sizeof(sb::Impact) * (size_t)na) && sameCar(a, b);
        a.nDgEvents = b.nDgEvents = 0;
        ++frames;
        same += eq;
    };
    for (int f = 0; f < 90; ++f) frame(1.0f / 30);
    const float v = 120 / 3.6f;
    for (int i = 0; i < a.n; ++i) { a.vz[i] -= v; b.vz[i] -= v; }
    for (int i = 0; i < d.nWheels; ++i) a.wOmega[i] = b.wOmega[i] = a.wSign[i] * v / d.wheels[i].radius;
    a.handbrake = b.handbrake = false;
    for (int f = 0; f < 120; ++f) frame(1.0f / 30);
    printf("%s stepped on a copy (the worker's way): %d of %d frames bit for bit the same through a 120 km/h crash "
           "(%d beams bent, %d broken, %d impacts, %d windows gone)\n", d.name, same, frames, a.beamsDeformed, a.beamsBroken, impacts, glass);
    CHECK(copied, "%s: carCopy copies the car both ways", d.name);
    CHECK(same == frames, "%s: a step on a copy is the car's own step (%d of %d frames the same)", d.name, same, frames);
    CHECK(a.beamsDeformed > 100 && a.beamsBroken > 0 && impacts > 0, "%s: the crash bends and breaks beams (%d, %d) and hits (%d)",
          d.name, a.beamsDeformed, a.beamsBroken, impacts);
    sb::Car other;
    CHECK(!sb::carCopy(other, a), "%s: no copy into a car that was never set up", d.name);
    sb::carFree(a);
    sb::carFree(b);
    sb::carFree(run);
}

static void testBox() {
    Blob b;
    sb::Def d;
    buildBox(b, d, 1e30f);
    TestWorld tw;
    tw.build(20);
    sb::Car c;
    CHECK(initCar(c, d, sb::v3(0, 0.3f, 0), 0), "box init");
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
    CHECK(initCar(k, d2, sb::v3(0, 0.3f, -14), 0), "box 2 init");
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

// The skinned mesh (sb::renderNodes + sb::skinVertex, the vertex shader's formula) for car c; smooth:
// with the drawing's softer crash creases (native/sb_smooth.h), as native/softbody_gl.h uploads them.
static void skinAll(const sb::Car& c, std::vector<sb::V3>& pos, std::vector<sb::V3>& nrm, const sbs::Params* smooth = nullptr) {
    const sb::Def& d = *c.d;
    std::vector<float> rn((size_t)sb::renderNodeCount(d) * 4);
    sb::renderNodes(c, rn.data());
    if (smooth) {
        sbs::Graph g;
        sbs::Scratch s;
        if (sbs::graphBuild(g, d)) sbs::smooth(g, c, rn.data(), s, *smooth);
        sbs::scratchFree(s);
        sbs::graphFree(g);
    }
    pos.resize((size_t)d.nVert);
    nrm.resize((size_t)d.nVert);
    for (int i = 0; i < d.nVert; ++i) pos[i] = sb::skinVertex(rn.data(), d.verts[i], &nrm[i]);
}

static void writePPM(const char* path, const sb::Car& c, bool smooth = false) {
    // side view of the skinned mesh (x right = -Z, y up), lit from the camera's side and above
    const int W = 640, H = 300;
    std::vector<unsigned char> img((size_t)W * H * 3, 40);
    std::vector<float> depth((size_t)W * H, 1e30f);
    const sb::Def& d = *c.d;
    std::vector<sb::V3> pos, nrm;
    const sbs::Params drawn;
    skinAll(c, pos, nrm, smooth ? &drawn : nullptr);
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
static float meshLength(const sb::Car& c, const char* what, float* front, bool smooth = false) {
    std::vector<sb::V3> pos, nrm;
    const sbs::Params drawn;
    skinAll(c, pos, nrm, smooth ? &drawn : nullptr);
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

// The creases a crash made, where the drawing's smoothing moves the mesh (over 1 mm): each fold between
// neighbouring triangles against the same fold on the car at rest, as the physics has the nodes (0) and
// as drawn (1): the mean change and the share of folds turned over 30 degrees; and how far nodes moved.
struct Creases { int pairs = 0, nodes = 0; float mean0 = 0, mean1 = 0, sharp0 = 0, sharp1 = 0, moveMean = 0, moveMax = 0; };
static Creases creases(const sb::Car& c, const sbs::Params& pr) {
    const sb::Def& d = *c.d;
    std::vector<sb::V3> p0, n0, p1, n1, pr0, nr0;
    skinAll(c, p0, n0, nullptr);
    skinAll(c, p1, n1, &pr);
    sb::Car rest;
    sb::carInit(rest, d, sb::v3(0, 0, 0), 0);
    skinAll(rest, pr0, nr0, nullptr);
    sb::carFree(rest);
    auto face = [&](const std::vector<sb::V3>& p, uint32_t t) {
        sb::V3 a = p[d.idx[t]], b = p[d.idx[t + 1]], e = p[d.idx[t + 2]];
        sb::V3 cr = sb::cross(b - a, e - a);
        float l = sb::len(cr);
        return l > 1e-12f ? cr * (1.0f / l) : sb::v3(0, 0, 0);
    };
    auto fold = [](sb::V3 a, sb::V3 b) { return acosf(fmaxf(-1.0f, fminf(1.0f, sb::dot(a, b)))) * 57.29578f; };
    std::unordered_map<uint64_t, std::pair<int64_t, int64_t>> edges;
    for (uint32_t t = 0; t + 2 < (uint32_t)d.nIdx; t += 3)
        for (int k = 0; k < 3; ++k) {
            uint32_t a = d.idx[t + k], b = d.idx[t + (k + 1) % 3];
            uint64_t key = a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a);
            auto it = edges.find(key);
            if (it == edges.end()) edges[key] = {(int64_t)t, -1};
            else if (it->second.second < 0) it->second.second = t;
        }
    Creases r;
    int sharp0 = 0, sharp1 = 0;
    for (const auto& e : edges) {
        if (e.second.second < 0) continue;
        uint32_t ta = (uint32_t)e.second.first, tb = (uint32_t)e.second.second;
        float moved = 0;
        for (int k = 0; k < 3; ++k) {
            moved = fmaxf(moved, sb::len(p1[d.idx[ta + k]] - p0[d.idx[ta + k]]));
            moved = fmaxf(moved, sb::len(p1[d.idx[tb + k]] - p0[d.idx[tb + k]]));
        }
        if (moved < 0.001f) continue;
        sb::V3 fa0 = face(p0, ta), fb0 = face(p0, tb), fa1 = face(p1, ta), fb1 = face(p1, tb), far = face(pr0, ta), fbr = face(pr0, tb);
        if (sb::len(fa0) == 0 || sb::len(fb0) == 0 || sb::len(fa1) == 0 || sb::len(fb1) == 0 || sb::len(far) == 0 || sb::len(fbr) == 0) continue;
        float rest0 = fold(far, fbr), a0 = fabsf(fold(fa0, fb0) - rest0), a1 = fabsf(fold(fa1, fb1) - rest0);
        r.mean0 += a0, r.mean1 += a1;
        sharp0 += a0 > 30, sharp1 += a1 > 30;
        ++r.pairs;
    }
    if (r.pairs) {
        r.mean0 /= r.pairs, r.mean1 /= r.pairs;
        r.sharp0 = sharp0 / (float)r.pairs, r.sharp1 = sharp1 / (float)r.pairs;
    }
    // the nodes as drawn against the physics'
    std::vector<float> a((size_t)sb::renderNodeCount(d) * 4), b;
    sb::renderNodes(c, a.data());
    b = a;
    sbs::Graph g;
    sbs::Scratch s;
    if (sbs::graphBuild(g, d)) sbs::smooth(g, c, b.data(), s, pr);
    for (int i = 0; i < c.n; ++i) {
        float m = sb::len(sb::v3(b[4 * i] - a[4 * i], b[4 * i + 1] - a[4 * i + 1], b[4 * i + 2] - a[4 * i + 2]));
        if (m > 0) ++r.nodes, r.moveMean += m, r.moveMax = fmaxf(r.moveMax, m);
    }
    if (r.nodes) r.moveMean /= r.nodes;
    sbs::scratchFree(s);
    sbs::graphFree(g);
    return r;
}

static void testCollisions(const sb::Def& d);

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
    CHECK(initCar(c, d, sb::v3(0, 0.05f, 0), 0), "init");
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
    // the engine as heard (sounds() in softbody_glue.h): sb::heardRpm eased as BeamNG's sound is
    float heard = c.rpm, heard03 = 0, heard1 = 0, heard12 = 0, heardShift = 0, launchI = 0;
    int physLimit = 0, heardLimit = 0, gear0 = -1;
    std::vector<double> hv, rv;
    FILE* strace = getenv("SB_SOUND_TRACE") ? fopen(getenv("SB_SOUND_TRACE"), "w") : nullptr;  // t, physics rpm, heard rpm
    for (int fr = 0; fr < 180; ++fr) {
        c.throttle = sb::tractionThrottle(c, 1.0f, 1.0f / 30);  // v98: the touch GAS as the game passes it on
        sb::step(c, tw.w, 1.0f / 30);
        sb::visuals(c);
        float before = heard;
        launchI = sb::launchStep(c, launchI, 1.0f / 30);
        heard = sba::smooth(heard, sb::heardRpm(d, c, launchI), 15, 25, 1.0f / 30);
        if (fr == 8) heard03 = heard;
        if (fr == 35) heard12 = heard;
        if (fr == 29) heard1 = heard, gear0 = c.gear;
        if (fr > 29 && !heardShift && (c.gear != gear0 || fr == 179)) heardShift = c.gear != gear0 ? before : heard;  // the first upshift, or the end
        if (fr >= 15) {
            physLimit += c.rpm > 0.97f * d.revLimit;
            heardLimit += heard > 0.97f * d.revLimit;
            hv.push_back(heard), rv.push_back(sb::roadRpm(d, c));
        }
        if (strace) fprintf(strace, "%.4f %.1f %.1f\n", (fr + 1) / 30.0f, c.rpm, heard);
        if (getenv("SB_TRACE") && fr % 10 == 0) {
            printf("  t %.2f speed %.2f gear %d rpm %.0f heard %.0f |", fr / 30.0f, c.speed, c.gear, c.rpm, heard);
            for (int k = 0; k < d.nWheels; ++k) printf(" wR %.1f slip %.2f load %.0f |", c.wSign[k] * c.wOmega[k] * d.wheels[k].radius, c.wSlip[k], c.wLoad[k]);
            printf("\n");
        }
    }
    if (strace) fclose(strace);
    t1 = now();
    printf("throttle 6 s: speed %.1f km/h, gear %d, rpm %.0f, %.2f ms per simulated second, travelled %.1f m sideways %.2f m\n",
           c.speed * 3.6f, c.gear - 1, c.rpm, (t1 - t0) * 1000 / 6, -(c.origin.z - o0.z), c.origin.x - o0.x);
    CHECK(c.speed > 12, "accelerates: %.1f m/s", c.speed);
    CHECK(fabsf(c.origin.x - o0.x) < 1.5f, "goes straight: %.2f m sideways", c.origin.x - o0.x);
    {   // heard: rising with the road speed, not held at the rev limiter by a spinning wheel
        double mh = 0, mr = 0, shh = 0, srr = 0, shr = 0;
        for (size_t k = 0; k < hv.size(); ++k) mh += hv[k], mr += rv[k];
        mh /= hv.size(), mr /= hv.size();
        for (size_t k = 0; k < hv.size(); ++k) shh += (hv[k] - mh) * (hv[k] - mh), srr += (rv[k] - mr) * (rv[k] - mr), shr += (hv[k] - mh) * (rv[k] - mr);
        double corr = shr / sqrt(shh * srr + 1e-9);
        printf("engine heard: physics rpm at the rev limiter %.1f s of 5.5 (a spinning wheel), heard %.1f s; heard at 0.3 s %.0f, 1 s %.0f, "
               "1.2 s %.0f, before the first shift %.0f rpm; heard against the road speed's rpm: correlation %.2f\n", physLimit / 30.0f,
               heardLimit / 30.0f, heard03, heard1, heard12, heardShift, corr);
        CHECK(heard1 < 0.7f * d.revLimit, "full throttle from a standstill: the engine is not heard at the rev limiter after 1 s (%.0f rpm, limit %.0f)",
              heard1, d.revLimit);
        CHECK(heard12 > 1.15f * heard03, "pulling away, the engine is heard climbing as BeamNG's clutch lets it: %.0f -> %.0f rpm", heard03, heard12);
        CHECK(heardShift > 1.4f * heard1, "the engine is heard rising through the first gear: %.0f -> %.0f rpm", heard1, heardShift);
    }
    // steer left 2 s at speed
    sb::V3 f0 = c.fwd;
    c.throttle = 0.3f;
    c.steer = -1;
    run(c, tw.w, 1.5f);
    float yaw = atan2f(sb::cross(f0, c.fwd).y, sb::dot(f0, c.fwd));
    printf("steer left 1.5 s: heading change %.1f deg, speed %.1f km/h\n", yaw * 57.3f, c.speed * 3.6f);
    CHECK(fabsf(yaw) > 0.2f, "steers: %.2f rad", yaw);
    // windows and lenses (DFG1): parking, 0-80 km/h and full lock leave every one whole
    {
        int gone = 0;
        for (int g = 0; g < d.nDg; ++g)
            if (c.dgOn[g]) { ++gone; printf("  deform group %s went while driving\n", d.dg[g].name); }
        printf("deform groups: %d (%d switched materials, %d trigger beams), gone while driving %d\n", d.nDg, d.nDgSwitch, d.nDgTrig, gone);
        CHECK(gone == 0, "no window or lens breaks from driving: %d", gone);
    }
    sb::carFree(c);
    // crash: 50 km/h into the wall at z = -25
    tw.build(25);
    sb::Car k;
    CHECK(initCar(k, d, sb::v3(0, 0.05f, -15), 0), "init 2");
    run(k, tw.w, 3);
    for (int i = 0; i < k.n; ++i) k.vz[i] -= 13.9f;
    for (int i = 0; i < d.nWheels; ++i) k.wOmega[i] = k.wSign[i] * 13.9f / d.wheels[i].radius;
    k.handbrake = false;
    float deepest0 = 1e30f, deepest1 = 1e30f;  // the mesh's front through the impact: as the physics has it, as drawn
    const sbs::Params drawn;
    for (int fr = 0; fr < 90; ++fr) {
        sb::step(k, tw.w, 1.0f / 30);
        sb::visuals(k);
        if (k.n && minZ(k) < -24.0f) {
            std::vector<sb::V3> pos, nrm;
            skinAll(k, pos, nrm, nullptr);
            for (const sb::V3& p : pos) deepest0 = fminf(deepest0, p.z);
            skinAll(k, pos, nrm, &drawn);
            for (const sb::V3& p : pos) deepest1 = fminf(deepest1, p.z);
        }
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
    printf("against the wall: the mesh's front at most z %.3f as the physics has it, %.3f as drawn (smoothed)\n", deepest0, deepest1);
    // the drawing's softening turns the bumper's binding triangles back towards their rest shape, which swings the
    // very front a few cm forward (the D-Series' about 5); the physics' own mesh already reaches past the wall face
    CHECK(deepest0 < 1e29f && deepest1 > deepest0 - 0.08f, "the drawn front stays within 8 cm of the physics' against the wall: %.3f vs %.3f", deepest1, deepest0);
    CHECK(len1 < len0 - 0.05f, "the mesh crumples with the nodes: %.3f -> %.3f m", len0, len1);
    CHECK(front > -25.15f, "the bumper's mesh stops at the wall: front z %.3f", front);
    if (d.nDg) {  // the crash breaks the windshield (cracked) and the headlights; their materials switch
        char went[512] = "";
        int windshield = -1, gone = 0, switched = 0;
        for (int g = 0; g < d.nDg; ++g) {
            if (!strcmp(d.dg[g].name, "windshield_break")) windshield = g;
            if (k.dgOn[g]) {
                ++gone;
                snprintf(went + strlen(went), sizeof went - strlen(went), " %s", d.dg[g].name);
            }
        }
        for (int s = 0; s < d.nDgSwitch; ++s)
            if (k.dgOn[d.dgSwitch[s].group] && sb::matNow(d, k, d.dgSwitch[s].mat) == d.dgSwitch[s].damaged) ++switched;
        printf("crash: %d of %d deform groups went (%s), %d materials switched, %d events\n", gone, d.nDg, went, switched, k.nDgEvents);
        for (int g = 0; g < d.nDg; ++g) {  // how near each group came: its trigger beams' plastic change over their ratio
            float most = 0, ratio = 0;
            int n = 0;
            for (int t = 0; t < d.nDgTrig; ++t) {
                const sb::DgTrigger& tr = d.dgTrig[t];
                if (tr.group != g) continue;
                ++n;
                float f = fabsf(k.L0[tr.beam] / k.dgRest[t] - 1) / fmaxf(tr.ratio, 1e-4f);
                if (f > most) most = f, ratio = tr.ratio;
            }
            printf("  %-24s %3d triggers, nearest %.2f of its ratio (%.3f)%s\n", d.dg[g].name, n, most, ratio, k.dgOn[g] ? ", went" : "");
        }
        CHECK(gone > 0 && switched > 0 && k.nDgEvents > 0, "windows go in the crash and their materials switch");
        // BeamNG's own thresholds: a harder crash cracks the windshield too
        tw.build(25);
        sb::Car h;
        CHECK(initCar(h, d, sb::v3(0, 0.05f, -12), 0), "init 3");
        run(h, tw.w, 3);
        for (int i = 0; i < h.n; ++i) h.vz[i] -= 25.0f;
        for (int i = 0; i < d.nWheels; ++i) h.wOmega[i] = h.wSign[i] * 25.0f / d.wheels[i].radius;
        h.handbrake = false;
        for (int fr = 0; fr < 60; ++fr) {
            sb::step(h, tw.w, 1.0f / 30);
            sb::visuals(h);
        }
        char went90[512] = "";
        for (int g = 0; g < d.nDg; ++g)
            if (h.dgOn[g]) snprintf(went90 + strlen(went90), sizeof went90 - strlen(went90), " %s", d.dg[g].name);
        printf("crash 90 km/h: plastic change %.2f m, deform groups gone:%s, dead %d\n", h.deformation, went90, h.dead);
        CHECK(!h.dead, "survives the 90 km/h crash numerically");
        CHECK(windshield < 0 || h.dgOn[windshield], "the 90 km/h crash cracks the windshield");
        // the drawing's softer crash creases (native/sb_smooth.h): the folds rounder, the crumple kept
        if (getenv("SB_SMOOTH_SWEEP")) {
            const float pulls[2] = {0.6f, 1.0f};
            const int passes[3] = {2, 4, 8};
            for (int lc = 0; lc < 2; ++lc)
                for (float pl : pulls)
                    for (int ps : passes) {
                        sbs::Params sp;
                        sp.pull = pl, sp.passes = ps, sp.local = lc != 0;
                        Creases q = creases(h, sp);
                        float fz = 0;
                        {
                            std::vector<sb::V3> pos, nrm;
                            skinAll(h, pos, nrm, &sp);
                            fz = 1e30f;
                            for (const sb::V3& p : pos) fz = fminf(fz, p.z);
                        }
                        printf("  sweep %s pull %.1f passes %d: %d folds, crash change %.1f -> %.1f deg, over 30 %.1f%% -> %.1f%%, nodes %d moved %.3f m mean %.3f max, front %.3f\n",
                               lc ? "local " : "global", pl, ps, q.pairs, q.mean0, q.mean1, q.sharp0 * 100, q.sharp1 * 100, q.nodes, q.moveMean, q.moveMax, fz);
                    }
        }
        Creases cr = creases(h, sbs::Params());
        float f0 = 0, f1 = 0;
        meshLength(h, "the 90 km/h wreck as the physics has it", &f0);
        meshLength(h, "the 90 km/h wreck as drawn (smoothed)", &f1, true);
        printf("crash 90 km/h drawn: %d folds smoothed, crash change %.1f -> %.1f deg, folds turned over 30 deg %.1f%% -> %.1f%%, %d nodes moved %.3f m (most %.3f), front z %.3f -> %.3f\n",
               cr.pairs, cr.mean0, cr.mean1, cr.sharp0 * 100, cr.sharp1 * 100, cr.nodes, cr.moveMean, cr.moveMax, f0, f1);
        CHECK(cr.pairs > 100, "the 90 km/h crash's creases are smoothed: %d folds", cr.pairs);
        CHECK(cr.mean1 < cr.mean0 * 0.92f && cr.sharp1 < cr.sharp0 * 0.9f, "rounder: the crash's folds %.1f -> %.1f deg, %.1f%% -> %.1f%% turned over 30",
              cr.mean0, cr.mean1, cr.sharp0 * 100, cr.sharp1 * 100);
        CHECK(fabsf(f1 - f0) < 0.12f, "the crumple kept: the very front %.3f -> %.3f", f0, f1);
        if (ppm) {
            std::string base(ppm);
            if (base.size() > 4 && base.compare(base.size() - 4, 4, ".ppm") == 0) base.resize(base.size() - 4);
            writePPM((base + "-90.ppm").c_str(), h);
            writePPM((base + "-90-smooth.ppm").c_str(), h, true);
        }
        sb::carFree(h);
    }
    testCopyStep(d);
    testLamps(d);
    if (ppm) writePPM(ppm, k);
    {   // the damage setting (the Spawn panel): BeamNG's values (Low) crumple least, High most; at Normal a
        // 50 km/h wall crash crushes the front about as a real one does
        TestWorld dw;
        dw.build(25);
        WallCrash lo = wallCrash(d, dw, 50, sb::kDamageLow), no = wallCrash(d, dw, 50, sb::kDamageNormal);
        WallCrash hi = wallCrash(d, dw, 50, sb::kDamageHigh), hard = wallCrash(d, dw, 120, sb::kDamageHigh);
        printf("damage setting, 50 km/h into the wall: crush Low %.3f m, Normal %.3f m, High %.3f m (windshield %.2f / %.2f / %.2f of its ratio); "
               "120 km/h at High %.3f m, %d beams broken\n", lo.crush, no.crush, hi.crush, lo.windshield, no.windshield, hi.windshield, hard.crush, hard.broken);
        CHECK(!lo.dead && !no.dead && !hi.dead && !hard.dead, "every damage setting survives its crashes numerically");
        CHECK(no.crush > lo.crush + 0.04f && hi.crush > no.crush + 0.04f, "more damage each step: %.3f < %.3f < %.3f m", lo.crush, no.crush, hi.crush);
        CHECK(no.crush > 0.2f && no.crush < 0.6f, "Normal: 50 km/h crushes the front %.3f m (a real compact car about 0.4)", no.crush);
        // the glass follows: BeamNG's own trigger ratios crack the windshield at Normal and High (the
        // D-Series' at Low too); what is left of its strain after the rebound is not ordered step by step
        CHECK(no.cracked && hi.cracked, "Normal and High: 50 km/h cracks the windshield (Low: %s)", lo.cracked ? "cracked too" : "whole");
        CHECK(hi.windshield > lo.windshield, "the windshield ends nearer its crack at High than at Low: %.2f > %.2f", hi.windshield, lo.windshield);
        CHECK(hard.crush > 0.7f, "120 km/h at High wrecks the front: %.3f m", hard.crush);
    }
    sb::carFree(k);
    testCollisions(d);
    testMap(d, 0.03f);
    testPlace(d);
    testPole(d);
    testSnag(d);
    testLook(d);
    testProps(d);
    testPopups(d);
    testSpin(d);
    testWet(d);
    testDoors(d);
    sb::defFree(d);
}

// ---- a BeamNG mesh map (native/bmap.h, v78) -------------------------------------------------------
// The car on a .bmap as the game runs it (native/bmap_glue.h): the map's triangles round the car
// gathered once a frame (bmsb::gather), no voxels. A synthetic map: terrain 256 m square, flat round
// z = 0 and rising 10 % towards -z from z = -40 (lane x = 0); a wall of two mesh triangles across
// lane x = 50 at z = -20; a mesh floor 0.5 m above the terrain over lane x = -50 (two 70 m
// triangles: the large list). BMAP_FILE (a converted level): the car from its default spawn.
struct MapRun {
    bmap::Map m;
    std::vector<uint8_t> bytes;
    uint8_t* aligned = nullptr;
    sb::MapStore st;
    sb::World w;
    std::vector<bmap::Tri> scratch = std::vector<bmap::Tri>(16384);
    double gatherS = 0, stepS = 0;
    int frames = 0, fullFrames = 0;
    bool load(const std::vector<uint8_t>& b) {
        bytes = b;
        aligned = (uint8_t*)aligned_alloc(16, (bytes.size() + 15) & ~(size_t)15);
        memcpy(aligned, bytes.data(), bytes.size());
        char err[160] = "";
        bool ok = bmap::read(aligned, bytes.size(), m, err, sizeof err);
        if (!ok) printf("map: %s\n", err);
        return ok;
    }
    ~MapRun() { bmap::release(m); sb::release(st); free(aligned); }
    void frame(sb::Car& c, float dt) {
        double t0 = now();
        bool full = false;
        bmsb::gather(m, c, dt, st, w, scratch.data(), (int)scratch.size(), &full);
        double t1 = now();
        sb::step(c, w, dt);
        sb::visuals(c);
        gatherS += t1 - t0;
        stepS += now() - t1;
        ++frames;
        fullFrames += full;
    }
    void run(sb::Car& c, float secs, float dt = 1.0f / 30) { for (float t = 0; t < secs; t += dt) frame(c, dt); }
    // the lowest any node is under the map's surface below it (rays down from 1 m above each node)
    float sunk(const sb::Car& c) const {
        float worst = 0;
        const float down[3] = {0, -1, 0};
        for (int i = 0; i < c.n; ++i) {
            if (!(c.d->nodes[i].flags & 1)) continue;
            const sb::V3 w = sb::nodeP(c, i);
            const float o[3] = {w.x, w.y + 1.0f, w.z};
            float t = bmap::ray(m, o, down, 1.5f);
            if (t < 1.5f) worst = fmaxf(worst, 1.0f - t);
        }
        return worst;
    }
};

static std::vector<uint8_t> testMapBytes() {
    BmapSpec sp;
    sp.n = 257;
    sp.sq = 1;
    sp.org[0] = -128;
    sp.org[1] = -128;
    sp.h.resize((size_t)sp.n * sp.n);
    for (uint32_t j = 0; j < sp.n; ++j)
        for (uint32_t i = 0; i < sp.n; ++i) {
            float z = sp.org[1] + j * sp.sq;
            sp.h[(size_t)j * sp.n + i] = z < -40 ? 0.1f * (-40 - z) : 0.0f;
        }
    const float wall[18] = {44, -1, -20, 56, -1, -20, 44, 3, -20, 56, -1, -20, 56, 3, -20, 44, 3, -20};
    const float floor_[18] = {-60, 0.5f, -60, -60, 0.5f, 10, -40, 0.5f, -60, -40, 0.5f, -60, -60, 0.5f, 10, -40, 0.5f, 10};
    sp.tris.assign(wall, wall + 18);
    sp.tris.insert(sp.tris.end(), floor_, floor_ + 18);
    return writeBmap(sp);
}

static void testMap(const sb::Def& d, float settleTol) {
    MapRun r;
    if (!r.load(testMapBytes())) { CHECK(false, "the synthetic map reads back"); return; }
    // settled on the terrain as on the voxel ground
    TestWorld flat;
    flat.build(0);
    sb::Car v, c;
    initCar(v, d, sb::v3(0, 0.05f, 0), 0);
    run(v, flat.w, 3);
    CHECK(initCar(c, d, sb::v3(0, 0.05f, 0), 0), "%s: init on the map", d.name);
    r.run(c, 3);
    printf("%s on a mesh map: settled at origin y %.3f (voxel ground %.3f), lowest node %.3f, sunk %.3f, max node speed %.3f\n",
           d.name, c.origin.y, v.origin.y, minY(c), r.sunk(c), maxSpeed(c));
    CHECK(!c.dead, "%s: settles on the map", d.name);
    CHECK(fabsf(c.origin.y - v.origin.y) < settleTol, "%s: rests as high as on the voxel ground (%.3f vs %.3f)", d.name, c.origin.y, v.origin.y);
    CHECK(r.sunk(c) < 0.02f, "%s: nothing under the terrain (%.3f)", d.name, r.sunk(c));
    CHECK(maxSpeed(c) < 0.15f, "%s: at rest on the map (%.3f)", d.name, maxSpeed(c));
    int contact = 0;
    for (int i = 0; i < d.nWheels; ++i) contact += c.wContact[i];
    CHECK(contact == d.nWheels, "%s: every tyre on the ground (%d of %d)", d.name, contact, d.nWheels);
    // driving on it
    c.handbrake = false;
    c.throttle = 1;
    float sunkMax = 0;
    for (int f = 0; f < 120; ++f) { r.frame(c, 1.0f / 30); sunkMax = fmaxf(sunkMax, r.sunk(c)); }
    printf("%s: 4 s of throttle on the map: %.1f km/h, deepest under the terrain %.3f m\n", d.name, c.speed * 3.6f, sunkMax);
    CHECK(c.speed > 5, "%s: drives on the map (%.2f m/s)", d.name, c.speed);
    CHECK(sunkMax < 0.03f, "%s: never sinks into the terrain driving (%.3f)", d.name, sunkMax);
    // up the 10 % slope: smooth (a voxel slope is a stair of 10 cm steps every metre)
    sb::Car s;
    float y0 = 0;
    bmap::height(r.m, 0, -42, &y0);
    initCar(s, d, sb::v3(0, y0 + 0.05f, -42), 0);
    r.run(s, 2);
    s.handbrake = false;
    s.throttle = 1;
    float startY = s.origin.y, vyPrev = 0, yPrev = s.origin.y, jolt = 0;
    sunkMax = 0;
    for (int f = 0; f < 150; ++f) {
        r.frame(s, 1.0f / 30);
        float vy = (s.origin.y - yPrev) * 30.0f;
        if (f > 30) jolt = fmaxf(jolt, fabsf(vy - vyPrev) * 30.0f);
        vyPrev = vy;
        yPrev = s.origin.y;
        sunkMax = fmaxf(sunkMax, r.sunk(s));
    }
    printf("%s: up the 10%% slope: climbed %.2f m to z %.1f at %.1f km/h, largest vertical acceleration %.2f m/s2, deepest %.3f m\n",
           d.name, s.origin.y - startY, s.origin.z, s.speed * 3.6f, jolt, sunkMax);
    CHECK(s.origin.y - startY > 1.0f && !s.dead, "%s: climbs the slope (%.2f m)", d.name, s.origin.y - startY);
    CHECK(sunkMax < 0.03f, "%s: never into the slope (%.3f)", d.name, sunkMax);
    CHECK(jolt < 6.0f, "%s: no jolts on the smooth slope (%.2f m/s2)", d.name, jolt);
    // into the mesh wall at 50 km/h
    sb::Car k;
    initCar(k, d, sb::v3(50, 0.05f, -12), 0);
    r.run(k, 1);
    for (int i = 0; i < k.n; ++i) k.vz[i] = -14;
    r.run(k, 2);
    printf("%s: into the map's wall at 50 km/h: front z %.3f (wall -20), %d beams deformed, %.0f%% of the impacts recorded\n",
           d.name, minZ(k), k.beamsDeformed, 100.0);
    CHECK(!k.dead, "%s: survives the wall numerically", d.name);
    CHECK(minZ(k) > -20.05f, "%s: nothing through the map's wall (%.3f)", d.name, minZ(k));
    sb::Impact im[sb::kMaxImpacts];
    int ni = sb::takeImpacts(k, im, sb::kMaxImpacts), mapHits = 0;
    for (int i = 0; i < ni; ++i) mapHits += im[i].who == sb::kWhoMap;
    CHECK(ni == 0 || mapHits == ni, "%s: hits on the map are the map's (%d of %d): nothing is carved", d.name, mapHits, ni);
    // on the mesh floor 0.5 m above the terrain
    sb::Car fl;
    initCar(fl, d, sb::v3(-50, 0.55f, 0), 0);
    r.run(fl, 3);
    printf("%s: on the mesh floor (y 0.5): lowest node %.3f\n", d.name, minY(fl));
    CHECK(minY(fl) > 0.47f && !fl.dead, "%s: stands on the mesh floor (%.3f)", d.name, minY(fl));
    fl.handbrake = false;
    fl.throttle = 1;
    r.run(fl, 3);
    printf("%s: 3 s of throttle on the mesh floor: %.1f km/h, lowest node %.3f\n", d.name, fl.speed * 3.6f, minY(fl));
    CHECK(fl.speed > 4 && minY(fl) > 0.47f, "%s: drives on the mesh floor (%.2f m/s)", d.name, fl.speed);
    printf("%s: map cost per frame: gather %.3f ms, step %.3f ms (%d frames, %d with a full box)\n", d.name,
           r.gatherS * 1e3 / r.frames, r.stepS * 1e3 / r.frames, r.frames, r.fullFrames);
    sb::carFree(v); sb::carFree(c); sb::carFree(s); sb::carFree(k); sb::carFree(fl);

    const char* file = getenv("BMAP_FILE");
    if (!file || !*file) return;
    FILE* f = fopen(file, "rb");
    if (!f) { CHECK(false, "cannot open BMAP_FILE %s", file); return; }
    std::vector<uint8_t> data;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
    MapRun g;
    if (!g.load(data)) { CHECK(false, "BMAP_FILE reads"); return; }
    const bmap::Spawn& sp = g.m.spawn[g.m.defSpawn];
    sb::Car gc;
    CHECK(initCar(gc, d, sb::v3(sp.pos[0], sp.pos[1] + 0.05f, sp.pos[2]), sp.yaw), "%s: init at %s", d.name, sp.name);
    g.run(gc, 3);
    float settled = g.sunk(gc);
    gc.handbrake = false;
    gc.throttle = 1;
    float deepest = 0, away = 0, secs = 0;
    // Until 20 m out (at most 6 s): a real level's spawn can face a wall further on (Pepper Valley's garage
    // spawn: 27 m), and a crumpled node pressed under a wall's or a boulder's bulge reads as sunk.
    for (int fr = 0; fr < 180 && away <= 20; ++fr) {
        g.frame(gc, 1.0f / 30);
        deepest = fmaxf(deepest, g.sunk(gc));
        away = sqrtf((gc.origin.x - sp.pos[0]) * (gc.origin.x - sp.pos[0]) + (gc.origin.z - sp.pos[2]) * (gc.origin.z - sp.pos[2]));
        secs = (fr + 1) / 30.0f;
        if (getenv("SB_MAPTRACE") && fr % 15 == 0)
            printf("  t %.1f: origin %.2f %.2f %.2f fwd %.2f %.2f %.2f speed %.2f gear %d rpm %.0f contact %d%d%d%d\n", fr / 30.0f, gc.origin.x, gc.origin.y,
                   gc.origin.z, gc.fwd.x, gc.fwd.y, gc.fwd.z, gc.speed, gc.gear, gc.rpm, gc.wContact[0], gc.wContact[1], gc.wContact[2], gc.wContact[3]);
    }
    printf("%s on %s from %s: up %.2f, settled (sunk %.3f), %.1f s of throttle: %.1f km/h, %.1f m away, deepest %.3f m; per frame gather %.3f ms, step %.3f ms\n",
           d.name, file, sp.name, gc.up.y, settled, secs, gc.speed * 3.6f, away, deepest, g.gatherS * 1e3 / g.frames, g.stepS * 1e3 / g.frames);
    CHECK(!gc.dead && fabsf(gc.speed) > 5 && away > 20, "%s: drives on %s (%.2f m/s, %.1f m)", d.name, file, gc.speed, away);
    CHECK(deepest < 0.05f, "%s: never under %s's surface (%.3f)", d.name, file, deepest);
    sb::carFree(gc);
}

// The collisions added after the phone test of v73: a wreck held on the throttle against a wall
// with the game's carving (it dug through the floor), a car started inside the ground, a curb in
// front of the tyres, two cars driven into each other, and the player's rays against a car.
static float lowestNodeRest(const sb::Def& d) {
    float lo = 1e30f;
    for (int k = 0; k < d.nNodes; ++k) lo = fminf(lo, d.nodes[k].pos[1]);
    return lo;
}
static float lowestRest(const sb::Def& d) {
    float lo = lowestNodeRest(d);
    for (int k = 0; k < d.nWheels; ++k) lo = fminf(lo, d.nodes[d.wheels[k].n1].pos[1] - d.wheels[k].radius);
    return lo;
}
static float maxZ(const sb::Car& c);
// v93: a thin pole (a square prism, side `w`, mesh triangles) at (px, pz) on the synthetic terrain.
static std::vector<uint8_t> poleMapBytes(float px, float pz, float w) {
    BmapSpec sp;
    sp.n = 257;
    sp.sq = 1;
    sp.org[0] = -128;
    sp.org[1] = -128;
    sp.h.assign((size_t)sp.n * sp.n, 0.0f);
    const float h = w * 0.5f, y0 = -0.5f, y1 = 3.0f;
    const float cx[4] = {px - h, px + h, px + h, px - h}, cz[4] = {pz - h, pz - h, pz + h, pz + h};
    for (int k = 0; k < 4; ++k) {
        int j = (k + 1) % 4;
        const float q[18] = {cx[k], y0, cz[k], cx[j], y0, cz[j], cx[j], y1, cz[j], cx[k], y0, cz[k], cx[j], y1, cz[j], cx[k], y1, cz[k]};
        sp.tris.insert(sp.tris.end(), q, q + 18);
    }
    return writeBmap(sp);
}

// v93: the car coasting into a thin pole on its centre line (or `off` to the side) at kmh: whether the pole
// went through it (the car's back passed the pole with the pole inside its width). *stop: how far the
// car's front got past the pole's face.
static double gPoleStepS;  // the pole runs' physics time (testPole: the skin contacts' cost)
static bool poleRun(const sb::Def& d, float kmh, float poleW, float off, float* frontPast, int* piercedOut, float* deepOut) {
    MapRun r;
    if (!r.load(poleMapBytes(off, -12, poleW))) return false;
    sb::Car c;
    const float y0 = 0.05f - lowestRest(d);
    float yaw = 0;
    initCar(c, d, sb::v3(0, y0, 0), yaw);
    if (c.fwd.z > 0) { sb::carFree(c); yaw = 3.14159265f; initCar(c, d, sb::v3(0, y0, 0), yaw); }
    r.run(c, 1);
    const sb::V3 f = sb::unit(c.fwd);
    for (int i = 0; i < c.n; ++i) { c.vx[i] = f.x * kmh / 3.6f; c.vz[i] = f.z * kmh / 3.6f; }
    for (int k = 0; k < c.d->nWheels; ++k) c.wOmega[k] = 0;
    c.handbrake = false;
    // the car's skin pierced: the pole's four upright edges crossing its collision triangles (a car that
    // wraps round the pole keeps them outside); the worst frame of the run
    float deep = 0;
    auto pierce = [&]() {
        int pierced = 0;
        const float h = poleW * 0.5f;
        for (int t = 0; t < c.d->nTris; ++t) {
            const sb::TriDef& T = c.d->tris[t];
            if (T.group != 0xFFFF && c.groupBroken && c.groupBroken[T.group]) continue;
            const sb::V3 a = sb::nodeP(c, T.n[0]), e1 = sb::nodeP(c, T.n[1]) - a, e2 = sb::nodeP(c, T.n[2]) - a;
            for (int k = 0; k < 4; ++k) {
                const sb::V3 o = sb::v3(off + ((k & 1) ? h : -h), 0.05f, -12 + ((k & 2) ? h : -h)), dir = sb::v3(0, 1, 0);
                const sb::V3 pv = sb::cross(dir, e2);
                float det = sb::dot(e1, pv);
                if (fabsf(det) < 1e-9f) continue;
                const sb::V3 tv = o - a;
                float u = sb::dot(tv, pv) / det;
                if (u < 0 || u > 1) continue;
                const sb::V3 qv = sb::cross(tv, e1);
                float v = sb::dot(dir, qv) / det, s = sb::dot(e2, qv) / det;
                if (v >= 0 && u + v <= 1 && s >= 0 && s <= 2.5f) {
                    ++pierced;
                    {   // how far inside the triangle the pole passes: its distance to the nearest edge
                        const float ar2 = sb::len(sb::cross(e1, e2)), w0 = 1 - u - v;
                        const float dIn = fminf(fminf(w0 * ar2 / fmaxf(1e-6f, sb::len(e2 - e1)), u * ar2 / fmaxf(1e-6f, sb::len(e2))), v * ar2 / fmaxf(1e-6f, sb::len(e1)));
                        deep = fmaxf(deep, dIn);
                    }
                    if (getenv("SB_POLE_TRACE") && kmh >= 30 && poleW < 0.2f) {
                        bool act = false;
                        for (int q = 0; q < c.nTriMap; ++q) act = act || c.triMap[q] == t;
                        const sb::V3 n = sb::unit(sb::cross(e1, e2));
                        const sb::V3 b = a + e1, cc = a + e2;
                        printf("  nodes (x,z rel. pole) %.2f %.2f / %.2f %.2f / %.2f %.2f y %.2f %.2f %.2f\n", a.x - off, a.z + 12, b.x - off, b.z + 12, cc.x - off, cc.z + 12, a.y, b.y, cc.y);
                        printf("  pierced tri %d (edge %d) at y %.2f, edges %.2f %.2f %.2f, normal %.2f %.2f %.2f, active %d\n", t, k, 0.05f + s,
                               sb::len(e1), sb::len(e2), sb::len(e2 - e1), n.x, n.y, n.z, act ? 1 : 0);
                    }
                }
            }
        }
        return pierced;
    };
    // the skin behind the pole within its width (the middle 80 %): how far any part of a collision triangle
    // got past the pole's near face there (a pole between the nodes: the skin went on past it)
    float behind = 0;
    auto skinBehind = [&]() {
        const float h = poleW * 0.4f, face = -12 + poleW * 0.5f;
        for (int t = 0; t < c.d->nTris; ++t) {
            const sb::TriDef& T = c.d->tris[t];
            if (T.group != 0xFFFF && c.groupBroken && c.groupBroken[T.group]) continue;
            const sb::V3 a = sb::nodeP(c, T.n[0]), b = sb::nodeP(c, T.n[1]), e = sb::nodeP(c, T.n[2]);
            if (fmaxf(fmaxf(a.x, b.x), e.x) < off - h || fminf(fminf(a.x, b.x), e.x) > off + h || fminf(fminf(a.z, b.z), e.z) > face) continue;
            const int ns = 24;
            for (int i = 0; i <= ns; ++i)
                for (int j = 0; i + j <= ns; ++j) {
                    const float u = (float)i / ns, v = (float)j / ns;
                    const sb::V3 p = a + (b - a) * u + (e - a) * v;
                    if (fabsf(p.x - off) < h && p.y > 0.1f && p.y < 2.5f && p.z < face && face - p.z > behind) {
                        behind = face - p.z;
                        if (getenv("SB_POLE_TRACE") && behind > 0.1f) {
                            bool act = false;
                            for (int q = 0; q < c.nTriMap; ++q) act = act || c.triMap[q] == t;
                            printf("  behind %.2f: tri %d active %d flags %d %d %d edges %.2f %.2f %.2f at %.2f %.2f %.2f\n", behind, t, act ? 1 : 0, c.d->nodes[T.n[0]].flags, c.d->nodes[T.n[1]].flags, c.d->nodes[T.n[2]].flags, sb::len(b - a), sb::len(e - b), sb::len(a - e), p.x - off, p.y, p.z + 12);
                        }
                    }
                }
        }
    };
    int worst = 0;
    float past = -1e30f;
    for (float t = 0; t < 4.0f; t += 1.0f / 30) {
        r.frame(c, 1.0f / 30);
        float minZ = 1e30f;
        for (int i = 0; i < c.n; ++i) minZ = fminf(minZ, sb::nodeP(c, i).z);
        past = fmaxf(past, (-12 + poleW * 0.5f) - minZ);
        if (past > -0.5f) skinBehind();
        if (past > -0.5f) { int pc = pierce(); if (getenv("SB_POLE_TRACE") && pc) printf(" t %.2f: %d pierced, %d triangles near the map, front past %.2f\n", t, pc, c.nTriMap, past); worst = std::max(worst, pc); }
    }
    *frontPast = past;
    bool through = maxZ(c) < -12 - poleW * 0.5f - 0.1f;
    *piercedOut = worst;
    *deepOut = behind;
    gPoleStepS += r.stepS;
    sb::carFree(c);
    return through;
}

static void testPole(const sb::Def& d) {
    const float speeds[3] = {10, 30, 60};
    int through[2] = {0, 0};
    float deepest[2] = {0, 0}, pastMax[2] = {0, 0};
    double stepMs[2] = {0, 0};
    long hits = 0;
    for (int on = 0; on < 2; ++on) {
        sb::skinOn() = on != 0;
        const long h0 = sb::skinHits();
        gPoleStepS = 0;
        for (float w : {0.1f, 0.25f})
            for (float kmh : speeds) {
                float past = 0, deep = 0;
                int p = 0;
                bool t = poleRun(d, kmh, w, 0.0f, &past, &p, &deep);
                through[on] += t;
                deepest[on] = fmaxf(deepest[on], deep);
                pastMax[on] = fmaxf(pastMax[on], past);
                printf("%s: skin contacts %s: into a %.0f cm pole at %.0f km/h: %s, front %.2f m past its face, the skin %.1f cm past the pole within its width\n",
                       d.name, on ? "on" : "off", w * 100, kmh, t ? "THROUGH" : "stopped", past, deep * 100);
            }
        if (on) hits = sb::skinHits() - h0;
        stepMs[on] = gPoleStepS * 1000.0 / (6 * (1 + 4.0 * 30));
    }
    sb::skinOn() = true;
    printf("%s: poles: front at most %.2f m past (%.2f without the skin contacts), the skin at most %.1f cm past the pole within its width (%.1f without); %ld points put back\n",
           d.name, pastMax[1], pastMax[0], deepest[1] * 100, deepest[0] * 100, hits);
    printf("%s: the pole runs' physics %.2f ms a frame with the skin contacts, %.2f without (this machine)\n", d.name, stepMs[1], stepMs[0]);
    CHECK(through[0] + through[1] == 0, "%s: no pole goes through the car (%d / %d of 6 runs)", d.name, through[0], through[1]);
    CHECK(deepest[1] < 0.08f && deepest[1] < deepest[0] * 0.5f, "%s: with the skin contacts the pole stays outside the skin, flat triangles cutting its corners at most 8 cm (%.1f cm; %.1f without)", d.name,
          deepest[1] * 100, deepest[0] * 100);
}

static float maxZ(const sb::Car& c) { float m = -1e30f; for (int i = 0; i < c.n; ++i) m = fmaxf(m, sb::nodeP(c, i).z); return m; }

// v93: the look sections. CAM1: the driver's eye inside the car's box, above its middle; LOK1: an ambient
// occlusion byte for each render vertex, the roof's top lighter than the cabin's middle.
// ---- v94: the props (PRP1): the steering wheel turns with the steering, the needles with the speed and rpm ----------
// Where prop k's vertex is at rest for a value, as the vertex shader puts it (c' = M c + o in its nodes' frame).
static sb::V3 propVertex(const sb::Def& d, const sb::MeshVert& v, const float* M, const float* o) {
    const float c[3] = {v.c[0], v.c[1], v.c[2]};
    float q[3];
    for (int r = 0; r < 3; ++r) q[r] = M[r] * c[0] + M[3 + r] * c[1] + M[6 + r] * c[2] + o[r];
    auto P = [&](int i) { return sb::v3(d.nodes[v.n[i]].pos[0], d.nodes[v.n[i]].pos[1], d.nodes[v.n[i]].pos[2]); };
    const sb::V3 a = P(0), e1 = P(1) - a, e2 = P(2) - a, cr = sb::cross(e1, e2);
    const sb::V3 e3 = cr * (1.0f / sqrtf(sb::len(cr)));
    return a + e1 * q[0] + e2 * q[1] + e3 * q[2];
}
static void testProps(const sb::Def& d) {
    if (!d.nProps) {
        printf("%s: no props (a car converted before v94: no steering wheel or needles)\n", d.name);
        return;
    }
    int steer = -1, speedo = -1;
    for (int k = 0; k < d.nProps; ++k) {
        if (d.props[k].func == sb::PF_STEERING && steer < 0) steer = k;
        if (d.props[k].func == sb::PF_WHEELSPEED && speedo < 0) speedo = k;
    }
    int verts[sb::kMaxProps] = {};
    for (int v = 0; v < d.nVert; ++v)
        if (d.verts[v].prop) ++verts[d.verts[v].prop - 1];
    printf("%s: %d props (lock %.0f deg), steering wheel %d, speedometer %d\n", d.name, d.nProps, d.steerLock, steer, speedo);
    for (int k = 0; k < d.nProps; ++k) {
        float M[9], o[3], N[9];
        const bool ok = sb::propPose(d, d.props[k], sb::propValue(d.props[k], 0.0f), M, o, N);
        CHECK(ok && verts[k] > 0, "%s: prop %d (function %d) has %d vertices and a pose", d.name, k, d.props[k].func, verts[k]);
    }
    CHECK(steer >= 0 && speedo >= 0, "%s: a steering wheel and a speedometer needle among the props", d.name);
    if (steer < 0 || speedo < 0) return;
    // the rim's top as the driver sees it: steering left (BeamNG's electric positive) carries it to the car's left (-x)
    // and turns it rigidly about the column
    float M0[9], o0[3], M1[9], o1[3], N[9];
    sb::propPose(d, d.props[steer], 0.0f, M0, o0, N);
    sb::propPose(d, d.props[steer], sb::propValue(d.props[steer], 90.0f), M1, o1, N);
    int top = -1;
    float topY = -1e30f, rigid = 0;
    for (int v = 0; v < d.nVert; ++v)
        if (d.verts[v].prop == steer + 1) {
            const sb::V3 p = propVertex(d, d.verts[v], M0, o0);
            if (p.y > topY) topY = p.y, top = v;
        }
    const sb::V3 a = propVertex(d, d.verts[top], M0, o0), b = propVertex(d, d.verts[top], M1, o1);
    for (int v = 0; v < d.nVert; ++v)
        if (d.verts[v].prop == steer + 1) {
            const sb::V3 p0 = propVertex(d, d.verts[v], M0, o0), p1 = propVertex(d, d.verts[v], M1, o1);
            rigid = fmaxf(rigid, fabsf(sb::len(p0 - a) - sb::len(p1 - b)));
        }
    printf("%s: the steering wheel's top at %.3f %.3f %.3f, turned 90 deg left %.3f %.3f %.3f; distances kept to %.4f m\n", d.name, a.x, a.y, a.z, b.x,
           b.y, b.z, rigid);
    CHECK(b.x < a.x - 0.05f && b.y < a.y - 0.03f, "%s: steering left turns the wheel's top to the car's left (x %.3f -> %.3f) and down", d.name, a.x, b.x);
    CHECK(rigid < 0.002f, "%s: the steering wheel turns as one piece (%.4f m)", d.name, rigid);
    // the speedometer's needle: its tip (the vertex farthest from its hub) left of the hub and low at a standstill,
    // up past the hub's middle at BeamNG's mid-scale speed (value 0: as modelled), right of where it started at 100 km/h
    float Ms[9], os[3], Mm[9], om[3], Mf[9], of[3];
    const sb::PropDef& S = d.props[speedo];
    sb::propPose(d, S, sb::propValue(S, 0.0f), Ms, os, N);
    sb::propPose(d, S, 0.0f, Mm, om, N);
    sb::propPose(d, S, sb::propValue(S, 100.0f / 3.6f), Mf, of, N);
    sb::V3 hub = sb::v3(0, 0, 0);
    int nv = 0, tip = -1;
    for (int v = 0; v < d.nVert; ++v)
        if (d.verts[v].prop == speedo + 1) { hub = hub + propVertex(d, d.verts[v], Mm, om); ++nv; }
    hub = hub * (1.0f / (float)(nv ? nv : 1));
    float far = -1;
    for (int v = 0; v < d.nVert; ++v)
        if (d.verts[v].prop == speedo + 1) {
            const float l = sb::len(propVertex(d, d.verts[v], Mm, om) - hub);
            if (l > far) far = l, tip = v;
        }
    const sb::V3 t0 = propVertex(d, d.verts[tip], Ms, os), tm = propVertex(d, d.verts[tip], Mm, om), tf = propVertex(d, d.verts[tip], Mf, of);
    printf("%s: the speedometer's needle tip at 0 km/h %.3f %.3f, at %.0f km/h %.3f %.3f, at 100 km/h %.3f %.3f (x left -, y up)\n", d.name, t0.x, t0.y,
           -S.offset * 3.6f, tm.x, tm.y, tf.x, tf.y);
    CHECK(t0.y < tm.y && tf.x > t0.x, "%s: the speedometer's needle rises from a standstill and sweeps right with the speed", d.name);
}

// v95: wet ground (native/weather.h wx::grip on the tyres): braking from 60 km/h stops farther on wet ground and
// farther still through standing water, dry ground as before; the puddles' share of flat ground; the steering
// wheel as drawn (Car::wheelShown) turning at a driver's pace while the front wheels follow the steering at once.
static float brakeRun(const sb::Def& d, TestWorld& tw, float kmh, float wet, float puddles, float startX) {
    sb::Car k;
    initCar(k, d, sb::v3(startX, 0.05f, -12), 0);
    tw.w.wet = tw.w.puddles = 0;
    run(k, tw.w, 3);
    const float v = kmh / 3.6f;
    for (int i = 0; i < k.n; ++i) k.vz[i] -= v;
    for (int i = 0; i < d.nWheels; ++i) k.wOmega[i] = k.wSign[i] * v / d.wheels[i].radius;
    k.handbrake = false;
    k.brake = 1;
    tw.w.wet = wet, tw.w.puddles = puddles;
    const float z0 = k.origin.z;
    run(k, tw.w, 7);
    tw.w.wet = tw.w.puddles = 0;
    const float dist = z0 - k.origin.z;
    sb::carFree(k);
    return dist;
}
static void testWet(const sb::Def& d) {
    // the numbers
    CHECK(fabsf(wx::grip(1, 0, 0, 0, 1, 50) - 0.78f) < 1e-5f && wx::grip(0, 1, 0, 0, 1, 50) == 1.0f, "wet ground grips 78 %% of dry, dry ground 100 %%");
    float worst = 1, share1 = 0, share03 = 0;
    for (int z = 0; z < 400; ++z)
        for (int x = 0; x < 400; ++x) {
            const float px = -2000.0f + x * 0.5f, pz = 1000.0f + z * 0.5f;
            const float m = wx::puddle(px, pz, 1.0f);
            share1 += m > 0.5f;
            share03 += wx::puddle(px, pz, 0.3f) > 0.5f;
            if (m > 0.99f) worst = fminf(worst, wx::grip(1, 1, px, pz, 1, 90) / 0.78f);
        }
    share1 /= 160000, share03 /= 160000;
    printf("%s: puddles cover %.1f %% of flat ground at full rain, %.1f %% at 30 %%; grip in one at 90 km/h %.0f %% of wet\n", d.name,
           100 * share1, 100 * share03, 100 * worst);
    CHECK(share1 > 0.12f && share1 < 0.4f && share03 > 0.005f && share03 < share1, "puddles: some of the flat ground, more in heavier rain (%.3f, %.3f)", share1, share03);
    CHECK(fabsf(worst - 0.25f) < 0.01f, "standing water at 90 km/h: a quarter of wet grip (aquaplaning): %.3f", worst);
    // braking from 60 km/h on flat ground (no wall within 100 m); the puddle run where the puddles lie thickest
    TestWorld tw;
    tw.build(-120);
    float bestX = 0, bestCover = -1;
    for (int k = -60; k <= 60; ++k) {
        float cover = 0;
        for (int s = 0; s < 60; ++s) cover += wx::puddle(k * 0.1f, -12.0f - s * 0.5f, 1.0f);
        if (cover > bestCover) bestCover = cover, bestX = k * 0.1f;
    }
    const float dry = brakeRun(d, tw, 60, 0, 0, bestX), wet = brakeRun(d, tw, 60, 1, 0, bestX), pud = brakeRun(d, tw, 60, 1, 1, bestX);
    printf("%s: braking from 60 km/h stops in %.1f m dry, %.1f m wet, %.1f m through puddles (%.0f %% of its path under water)\n", d.name, dry, wet, pud,
           100 * bestCover / 60);
    CHECK(dry > 5 && dry < 40, "%s: braking from 60 km/h on dry ground stops in %.1f m", d.name, dry);
    CHECK(wet > dry * 1.08f, "%s: wet ground stops it farther: %.1f m against %.1f dry", d.name, wet, dry);
    CHECK(pud > wet * 1.03f, "%s: standing water farther still: %.1f m against %.1f wet", d.name, pud, wet);
    // the steering wheel: the front wheels at full lock within a quarter of a second, the wheel drawn turning to it
    sb::Car c;
    initCar(c, d, sb::v3(0, 0.05f, -12), 0);
    run(c, tw.w, 1);
    c.handbrake = false;
    c.steer = 1;
    run(c, tw.w, 0.3f);
    const float at03 = c.wheelShown * d.steerLock, state03 = c.steerState;
    run(c, tw.w, 1.5f);
    const float at18 = c.wheelShown * d.steerLock;
    printf("%s: steering at full lock: the front wheels at %.2f of lock after 0.3 s; the wheel drawn at %.0f deg then, %.0f deg after 1.8 s (lock %.0f)\n",
           d.name, state03, at03, at18, d.steerLock);
    CHECK(state03 > 0.95f, "%s: the front wheels reach full lock in 0.3 s as before (%.2f)", d.name, state03);
    CHECK(at03 <= sb::kWheelTurn * 0.37f + 1.0f, "%s: the wheel drawn turns at most %.0f deg a second (%.0f deg after 0.3 s)", d.name, sb::kWheelTurn, at03);
    CHECK(fabsf(at18 - c.steerState * d.steerLock) < 1.0f, "%s: and reaches the lock the front wheels hold (%.0f deg of %.0f)", d.name, at18, c.steerState * d.steerLock);
    sb::carFree(c);
    // v98 (the user, of v97: the steering wheel "turns the wrong way"): rolling with the steering on, the rim's top
    // goes the way the car turns
    int steerProp = -1;
    for (int k = 0; k < d.nProps; ++k)
        if (d.props[k].func == sb::PF_STEERING && steerProp < 0) steerProp = k;
    if (steerProp >= 0) {
        sb::Car t;
        initCar(t, d, sb::v3(0, 0.05f, 0), 0);
        run(t, tw.w, 1);
        t.handbrake = false;
        t.throttle = 0.4f;
        run(t, tw.w, 2.0f);
        const sb::V3 f0 = t.fwd;
        t.steer = 1;
        run(t, tw.w, 1.5f);
        const float yawRight = -sb::cross(f0, t.fwd).y;  // y up: a turn to the right is clockwise from above
        float M0[9], o0[3], M1[9], o1[3], N[9];
        const sb::PropDef& S = d.props[steerProp];
        sb::propPose(d, S, sb::propValue(S, 0.0f), M0, o0, N);
        sb::propPose(d, S, sb::propValue(S, copysignf(30.0f, sb::propElectric(d, t, sb::PF_STEERING, true, 0))), M1, o1, N);  // its sign, 30 deg
        int top = -1;
        float topY = -1e30f;
        for (int v = 0; v < d.nVert; ++v)
            if (d.verts[v].prop == steerProp + 1) {
                const sb::V3 p = propVertex(d, d.verts[v], M0, o0);
                if (p.y > topY) topY = p.y, top = v;
            }
        const float rimRight = propVertex(d, d.verts[top], M1, o1).x - propVertex(d, d.verts[top], M0, o0).x;  // +x: the car's right
        printf("%s: steer +1 rolling: the car turns %s (%.3f), the rim's top moves %s (%.3f m)\n", d.name, yawRight > 0 ? "right" : "left", yawRight,
               rimRight > 0 ? "right" : "left", rimRight);
        CHECK(fabsf(yawRight) > 0.05f && yawRight * rimRight > 0, "%s: the steering wheel turns the way the car does", d.name);
        sb::carFree(t);
    }
}

// v98: hydros on the lights (the Civetta Bolide's pop-up headlights) rise with the switch on a parked car and
// fold again with it off
static void testPopups(const sb::Def& d) {
    int n = 0;
    for (int i = 0; i < d.nHydros; ++i) n += d.hydros[i].input == 2;
    if (!n) { printf("%s: no hydros on the lights\n", d.name); return; }
    TestWorld tw;
    tw.build(0);
    sb::Car c;
    initCar(c, d, sb::v3(0, 0.05f, 0), 0);
    run(c, tw.w, 1.5f);
    auto moved = [&]() {  // the most any of them is off its rest length, as a share of it
        float m = 0;
        for (int i = 0; i < d.nHydros; ++i)
            if (d.hydros[i].input == 2)
                m = fmaxf(m, fabsf(sb::len(sb::nodeP(c, d.hydros[i].b) - sb::nodeP(c, d.hydros[i].a)) / c.hL0[i] - 1.0f));
        return m;
    };
    const float off0 = moved();
    c.lights = 1;
    run(c, tw.w, 2.0f);
    const float on = moved();
    c.lights = 0;
    run(c, tw.w, 2.5f);
    const float off1 = moved();
    printf("%s: %d hydros on the lights: off %.3f, switched on %.3f, off again %.3f (length change over rest)\n", d.name, n, off0, on, off1);
    CHECK(off0 < 0.02f && on > 0.1f && off1 < 0.03f, "%s: the pop-up headlights rise with the lights on a parked car and fold with them off", d.name);
    sb::carFree(c);
}

// v98 (the user, of v97: the car "spins out"): on the touch GAS (full or nothing, through sb::tractionThrottle as the
// game passes it on), a 60 km/h bend at a third and at two thirds of lock, steered at the game's rate, does not swing
// the tail round (before the friction-circle term the Civetta Bolide spun at a third of lock; coasting it held)
static void testSpin(const sb::Def& d) {
    for (float want : {0.3f, 0.6f}) {
        MapRun mr;
        if (!mr.load(poleMapBytes(120, 120, 0.1f))) { CHECK(false, "%s: the open map for the bends", d.name); return; }
        sb::Car c;
        const float base = -lowestRest(d) + 0.05f;
        initCar(c, d, sb::v3(0, base, 90), 0);
        if (c.fwd.z > 0) { sb::carFree(c); initCar(c, d, sb::v3(0, base, 90), 3.14159265f); }
        mr.run(c, 2);
        c.handbrake = false;
        for (int fr = 0; fr < 900 && c.speed < 60 / 3.6f; ++fr) {
            c.throttle = sb::tractionThrottle(c, 1.0f, 1.0f / 30);
            mr.frame(c, 1.0f / 30);
        }
        const float v0 = c.speed;
        float s = 0, worst = 0, turned = 0;
        sb::V3 prev = c.fwd;
        for (int k = 0; k < 150; ++k) {
            s += sb::clampf(want - s, -4.0f / 30, 4.0f / 30);  // softbody_glue.h kSteerOut
            c.steer = s;
            c.throttle = sb::tractionThrottle(c, 1.0f, 1.0f / 30);
            mr.frame(c, 1.0f / 30);
            const float hv = sqrtf(c.vel.x * c.vel.x + c.vel.z * c.vel.z), hf = sqrtf(c.fwd.x * c.fwd.x + c.fwd.z * c.fwd.z);
            if (hv > 2 && hf > 0.1f) worst = fmaxf(worst, acosf(sb::clampf((c.vel.x * c.fwd.x + c.vel.z * c.fwd.z) / (hv * hf), -1, 1)) * 57.29578f);
            turned += atan2f(sb::cross(prev, c.fwd).y, sb::dot(prev, c.fwd)) * 57.29578f;
            prev = c.fwd;
        }
        printf("%s: full GAS into a bend from %.0f km/h, steering %.1f: sideslip at most %.1f deg, turned %.0f deg in 5 s, %.0f km/h at the end\n", d.name,
               v0 * 3.6f, want, worst, turned, c.speed * 3.6f);
        CHECK(worst < 15.0f && fabsf(turned) > 45.0f, "%s: full GAS in a 60 km/h bend (steering %.1f) turns the car without spinning it: %.1f deg of sideslip, %.0f deg turned",
              d.name, want, worst, turned);
        sb::carFree(c);
    }
}

static void testLook(const sb::Def& d) {
    if (d.eyeCam < 0 && !d.ao) { printf("%s: no CAM1 / LOK1 (converted before v93)\n", d.name); return; }
    sb::V3 lo = sb::v3(1e30f, 1e30f, 1e30f), hi = sb::v3(-1e30f, -1e30f, -1e30f);
    for (int k = 0; k < d.nNodes; ++k) {
        lo = sb::v3(fminf(lo.x, d.nodes[k].pos[0]), fminf(lo.y, d.nodes[k].pos[1]), fminf(lo.z, d.nodes[k].pos[2]));
        hi = sb::v3(fmaxf(hi.x, d.nodes[k].pos[0]), fmaxf(hi.y, d.nodes[k].pos[1]), fmaxf(hi.z, d.nodes[k].pos[2]));
    }
    auto rest = [&](int i) { return sb::v3(d.nodes[i].pos[0], d.nodes[i].pos[1], d.nodes[i].pos[2]); };
    if (d.eyeCam >= 0) {
        const sb::CamDef& C = d.cams[d.eyeCam];
        sb::V3 a = rest(C.n[0]), e1 = rest(C.n[1]) - a, e2 = rest(C.n[2]) - a, cr = sb::cross(e1, e2);
        float l = sb::len(cr);
        sb::V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : sb::v3(0, 0, 0), eye = a + e1 * C.c[0] + e2 * C.c[1] + e3 * C.c[2];
        printf("%s: the driver's eye at %.2f %.2f %.2f (CAM1 rest %.2f %.2f %.2f), fov %.0f\n", d.name, eye.x, eye.y, eye.z, C.pos[0], C.pos[1], C.pos[2], C.fov);
        CHECK(sb::len(eye - sb::v3(C.pos[0], C.pos[1], C.pos[2])) < 0.01f && eye.x > lo.x && eye.x < hi.x && eye.z > lo.z && eye.z < hi.z &&
                  eye.y > (lo.y + hi.y) * 0.5f && eye.y < hi.y + 0.2f,
              "%s: CAM1 puts the driver's eye inside the car, above its middle", d.name);
    }
    if (d.ao) {
        // each render vertex at rest, from its nodes as the renderer bends it (body vertices only)
        double sum = 0, roof = 0, cabin = 0;
        int nRoof = 0, nCabin = 0, nBody = 0;
        for (int v = 0; v < d.nVert; ++v) {
            const sb::MeshVert& mv = d.verts[v];
            if (mv.n[0] >= d.nNodes || mv.n[1] >= d.nNodes || mv.n[2] >= d.nNodes) continue;  // a wheel's
            sb::V3 a = rest(mv.n[0]), e1 = rest(mv.n[1]) - a, e2 = rest(mv.n[2]) - a, cr = sb::cross(e1, e2);
            float l = sb::len(cr);
            sb::V3 e3 = l > 1e-9f ? cr * (1.0f / sqrtf(l)) : sb::v3(0, 0, 0), p = a + e1 * mv.c[0] + e2 * mv.c[1] + e3 * mv.c[2];
            const float ao = d.ao[v] / 255.0f;
            sum += ao;
            ++nBody;
            const float fx = (p.x - lo.x) / (hi.x - lo.x), fy = (p.y - lo.y) / (hi.y - lo.y), fz = (p.z - lo.z) / (hi.z - lo.z);
            if (fy > 0.93f) { roof += ao; ++nRoof; }
            if (fx > 0.3f && fx < 0.7f && fy > 0.35f && fy < 0.6f && fz > 0.35f && fz < 0.65f) { cabin += ao; ++nCabin; }
        }
        const float mean = nBody ? (float)(sum / nBody) : 0, mr = nRoof ? (float)(roof / nRoof) : 0, mc = nCabin ? (float)(cabin / nCabin) : 1;
        printf("%s: LOK1 ambient occlusion: %d vertices, body mean %.2f, its top %.2f (%d), the cabin's middle %.2f (%d)\n", d.name, d.nVert, mean, mr, nRoof,
               mc, nCabin);
        CHECK(mean > 0.15f && mean < 0.95f && nRoof > 20 && nCabin > 20 && mr > mc + 0.15f, "%s: LOK1: the top of the car open, the cabin's middle shaded (%.2f > %.2f)",
              d.name, mr, mc);
    }
    if (d.matDetail) {
        int with = 0;
        for (int m = 0; m < d.nMat; ++m) with += d.matDetail[m] >= 0;
        int bad = 0;
        for (int t = 0; t < d.nDetail; ++t) bad += d.detail[t].format != (int)sb::kEtc2Rgba || d.detail[t].w < 4 || !d.detail[t].data[0];
        printf("%s: LOK1 detail maps: %d textures for %d of %d materials\n", d.name, d.nDetail, with, d.nMat);
        CHECK(d.nDetail > 0 && with >= d.nDetail && bad == 0, "%s: LOK1: the detail maps read back (%d, %d bad)", d.name, d.nDetail, bad);
    }
}

// v93: the repair's place on a BeamNG map (softbody_glue.h findPlace: bmsb::blocked and sb::placeTries).
// The car crashes into the synthetic map's wall (x 44..56 at z -20); a new car where the wreck's centre
// is would cross the wall (what the voxel-only check let through: the car stuck in the wall); the ring
// search puts it clear on the side away from the wall, where it settles and backs away.
static void testPlace(const sb::Def& d) {
    MapRun r;
    if (!r.load(testMapBytes())) { CHECK(false, "the synthetic map reads back"); return; }
    sb::MapStore st;
    std::vector<sb::V3> P((size_t)d.nNodes);
    sb::V3 rc = sb::v3(0, 0, 0);
    float m = 0;
    for (int k = 0; k < d.nNodes; ++k) {
        rc = rc + sb::v3(d.nodes[k].pos[0], d.nodes[k].pos[1], d.nodes[k].pos[2]) * d.nodes[k].mass;
        m += d.nodes[k].mass;
    }
    rc = rc * (1.0f / m);
    const float y0 = 0.05f - lowestRest(d);  // fits' spawn height on flat ground (restY)
    auto blockedAt = [&](float x, float z, float yaw, sb::V3* towards) {
        const sb::Q q = {0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)};
        for (int k = 0; k < d.nNodes; ++k) P[k] = sb::qrot(q, sb::v3(d.nodes[k].pos[0], d.nodes[k].pos[1], d.nodes[k].pos[2]));
        return bmsb::blocked(r.m, st, r.scratch.data(), (int)r.scratch.size(), sb::v3(x, y0, z), P.data(), d.nNodes, d.beams, d.nBeams, nullptr,
                             sb::qrot(q, rc), towards);
    };
    sb::Car c;
    float yaw = 0;
    initCar(c, d, sb::v3(50, y0, -4), yaw);
    if (c.fwd.z > 0) { sb::carFree(c); yaw = 3.14159265f; initCar(c, d, sb::v3(50, y0, -4), yaw); }
    CHECK(blockedAt(50, -4, yaw, nullptr) == 0, "%s: clear 16 m from the map's wall", d.name);
    CHECK(blockedAt(50, -20, yaw, nullptr) > 0, "%s: across the wall: blocked (%d)", d.name, blockedAt(50, -20, yaw, nullptr));
    CHECK(blockedAt(50, -4, yaw, nullptr) == 0 && blockedAt(-20, 0, yaw, nullptr) == 0, "%s: clear on open ground", d.name);
    // a node half a metre under the terrain (the slope from z -40)
    CHECK(blockedAt(0, -52, yaw, nullptr) > 0, "%s: sunk into the slope: blocked", d.name);
    r.run(c, 1);
    float t = 0, minZ = 1e30f;
    for (; t < 6 && minZ > -19.5f; t += 1.0f / 30) {
        c.throttle = 1;
        c.handbrake = false;
        r.frame(c, 1.0f / 30);
        minZ = 1e30f;
        for (int i = 0; i < c.n; ++i) minZ = fminf(minZ, sb::nodeP(c, i).z);
    }
    float hitKmh = fabsf(c.speed) * 3.6f;
    c.throttle = 0;
    c.brake = 1;
    r.run(c, 2);
    sb::V3 f = sb::unit(sb::v3(c.fwd.x, 0, c.fwd.z));
    float wy = atan2f(-f.x, -f.z);
    sb::V3 off = sb::qrot(sb::Q{0, sinf(wy * 0.5f), 0, cosf(wy * 0.5f)}, rc);
    sb::V3 towards;
    int here = blockedAt(c.origin.x - off.x, c.origin.z - off.z, wy, &towards);
    printf("%s: into the map's wall at %.0f km/h after %.1f s; a new car where the wreck stands: %d blocked, towards %.2f %.2f %.2f\n", d.name, hitKmh, t,
           here, towards.x, towards.y, towards.z);
    CHECK(here > 0, "%s: a new car where the wreck stands would cross the wall (%d)", d.name, here);
    CHECK(towards.z < 0, "%s: what blocks it is ahead, at the wall (%.2f)", d.name, towards.z);
    sb::V3 tries[7 + 36];
    int n = sb::placeTries(f, towards, tries, 7 + 36), got = -1;
    CHECK(n == 43 && tries[7].z > 1.9f, "%s: the ring search starts away from the wall (%.2f %.2f)", d.name, tries[7].x, tries[7].z);
    for (int k = 0; k < n && got < 0; ++k)
        if (!blockedAt(c.origin.x - off.x + tries[k].x, c.origin.z - off.z + tries[k].z, wy, nullptr)) got = k;
    CHECK(got >= 0, "%s: a clear place near the wreck (try %d)", d.name, got);
    if (got < 0) { sb::carFree(c); return; }
    const sb::V3 at = sb::v3(c.origin.x - off.x + tries[got].x, y0, c.origin.z - off.z + tries[got].z);
    printf("%s: repaired at try %d (%.2f %.2f from where it stood)\n", d.name, got, tries[got].x, tries[got].z);
    sb::Car n2;
    initCar(n2, d, at, wy);
    r.run(n2, 2);
    int beyond = 0;
    for (int i = 0; i < n2.n; ++i) {
        sb::V3 p = sb::nodeP(n2, i);
        if (p.x > 44 && p.x < 56 && p.y < 3 && p.z < -20.01f) ++beyond;
    }
    CHECK(!n2.dead && beyond == 0, "%s: the repaired car stands clear of the wall (%d nodes beyond it)", d.name, beyond);
    float z0 = n2.origin.z;
    n2.throttle = -1;
    n2.handbrake = false;
    r.run(n2, 3);
    printf("%s: the repaired car backs away %.2f m\n", d.name, n2.origin.z - z0);
    CHECK(n2.origin.z - z0 > 1.0f, "%s: and backs away from the wall (%.2f m)", d.name, n2.origin.z - z0);
    sb::carFree(n2);
    sb::carFree(c);
    sb::release(st);
}

static void testCollisions(const sb::Def& d) {
    printf("collision triangles: %d\n", d.nTris);
    CHECK(d.nTris > 100, "the car has BeamNG's collision triangles: %d", d.nTris);
    // the carving rule: never the ground, never a parked car's ringing node
    {
        sb::Impact ground = {}, ringing = {}, crash = {};
        ground.normal = sb::v3(0, 1, 0); ground.speed = 30; ground.carIn = 30;
        ringing.normal = sb::v3(0, 0, 1); ringing.speed = 60; ringing.carIn = 0.2f;
        crash.normal = sb::v3(0, 0, 1); crash.speed = 14; crash.carIn = 13.9f;
        CHECK(sb::carveRadius(ground) == 0, "a hit on the ground carves nothing");
        CHECK(sb::carveRadius(ringing) == 0, "a node ringing on a parked wreck carves nothing");
        CHECK(sb::carveRadius(crash) > 0.2f, "a 50 km/h crash breaks the wall: %.2f m", sb::carveRadius(crash));
    }
    const float base = -lowestRest(d) + 0.05f;
    // 1. 50 km/h into a wall, then 5 s of full throttle and full steering against it, carving as the
    // game does: the wall breaks, the floor does not, and the car stays on it
    {
        TestWorld tw;
        tw.build(25);
        sb::Car k;
        CHECK(initCar(k, d, sb::v3(0, base, -15), 0), "wreck init");
        run(k, tw.w, 2);
        for (int i = 0; i < k.n; ++i) k.vz[i] -= 13.9f;
        for (int i = 0; i < d.nWheels; ++i) k.wOmega[i] = k.wSign[i] * 13.9f / d.wheels[i].radius;
        k.handbrake = false;
        int wall = 0, floor = 0;
        float low = 1e30f, gapHeld = 0;
        for (int fr = 0; fr < 210 && !k.dead; ++fr) {
            // it hits about frame 22 and rebounds: held on the brakes from frame 30 so it stays at the
            // wall (v74 WIP rolled back 6 m in neutral), then 3 s straight and 2 s full lock against it
            if (fr == 30) { k.brake = 1; k.handbrake = true; }
            if (fr == 60) { k.brake = 0; k.handbrake = false; k.throttle = 1; gapHeld = minZ(k) + 25.0f; }
            if (fr == 150) k.steer = 1;
            sb::step(k, tw.w, 1.0f / 30);
            sb::visuals(k);
            wall += carveFrame(k, tw.w, tw.cells.data(), &floor);
            low = fminf(low, minY(k));
        }
        printf("wreck on the throttle: %.2f m from the wall when the throttle went on, wall cells carved %d, floor cells %d, lowest node %.3f, origin y %.2f, dead %d\n",
               gapHeld, wall, floor, low, k.origin.y, k.dead);
        // the floor the car stands on, short of the wall's foot (a carve low on the wall dents that)
        int holes = 0;
        for (int zc = 0; zc < tw.w.dims[2]; ++zc)
            for (int xc = 0; xc < tw.w.dims[0]; ++xc) {
                float wz = tw.w.org[2] + (zc + 0.5f) * tw.w.cell, wx = tw.w.org[0] + (xc + 0.5f) * tw.w.cell;
                if (wz > -24.4f && wz < -10 && fabsf(wx) < 3 && !tw.w.at(xc, 9, zc)) ++holes;  // y index 9: the floor's top cells
            }
        CHECK(!k.dead, "the wreck holds together");
        CHECK(wall > 0, "the crash breaks the wall: %d cells", wall);
        CHECK(holes == 0, "nothing digs into the floor under the car: %d cells gone (%d at the wall's foot)", holes, floor);
        CHECK(low > -0.12f, "the wreck stays on the floor: lowest node %.3f", low);
        // and it is not stuck: stopped, then in reverse, it backs away from the wall
        float x0 = k.origin.x, z0 = k.origin.z;
        k.steer = 0;
        k.throttle = 0;
        k.brake = 1;
        for (int fr = 0; fr < 60 && !k.dead && fabsf(k.speed) > 0.3f; ++fr) sb::step(k, tw.w, 1.0f / 30);
        k.brake = 0;
        k.throttle = -1;
        for (int fr = 0; fr < 120 && !k.dead; ++fr) {
            sb::step(k, tw.w, 1.0f / 30);
            carveFrame(k, tw.w, tw.cells.data(), nullptr);
        }
        printf("wreck at x %.2f z %.2f against the wall (face -25), then in reverse: backed %.2f m in 4 s\n", x0, z0, k.origin.z - z0);
        if (getenv("SB_TRACE")) {  // what holds a wreck that does not back away
            printf("  gear %d rpm %.0f speed %.2f broken %d |", k.gear, k.rpm, k.speed, k.beamsBroken);
            for (int i = 0; i < d.nWheels; ++i) printf(" w%d contact %d omega %.1f load %.0f powered %d |", i, k.wContact[i], k.wOmega[i], k.wLoad[i], d.wheels[i].powered);
            int past = 0, inside = 0;
            for (int i = 0; i < k.n; ++i) {
                int ci[3];
                past += k.z[i] < -25.0f;
                inside += tw.w.atP(sb::nodeP(k, i), ci) != 0;
            }
            printf(" nodes past the face %d, inside cells %d, front z %.2f\n", past, inside, minZ(k));
        }
        CHECK(z0 > -25.0f, "the wreck is still in front of the wall: z %.2f", z0);
        CHECK(k.origin.z - z0 > 1.0f, "the wreck backs away from the wall: %.2f m", k.origin.z - z0);
        sb::carFree(k);
    }
    TestWorld flat;
    flat.build(0);
    // 2. started with its lowest nodes 15 cm inside the ground (as when the world changes round a
    // car): led out, not dropped through
    {
        sb::Car k;
        CHECK(initCar(k, d, sb::v3(0, -lowestNodeRest(d) - 0.15f, 0), 0), "sunk init");
        int inside0 = 0;
        for (int i = 0; i < k.n; ++i) inside0 += k.y[i] < 0;
        run(k, flat.w, 3);
        printf("started sunk (%d nodes inside the ground): lowest node %.3f after 3 s, origin y %.2f, dead %d\n", inside0, minY(k), k.origin.y, k.dead);
        CHECK(inside0 > 0, "some nodes start inside the ground: %d", inside0);
        CHECK(!k.dead, "the sunk car holds together");
        CHECK(minY(k) > -0.03f, "every node is led out of the ground: lowest %.3f", minY(k));
        sb::carFree(k);
    }
    // 3. a 15 cm curb ahead at half throttle: the tyres meet its face and climb it instead of sinking in
    {
        TestWorld tc;
        const float kerb = getenv("SB_KERB") ? (float)atof(getenv("SB_KERB")) : 0.1f;
        tc.build(0, 8, kerb);
        sb::Car k;
        CHECK(initCar(k, d, sb::v3(0, base, 0), 0), "curb init");
        run(k, tc.w, 2);
        k.handbrake = false;
        k.throttle = getenv("SB_KERB_T") ? (float)atof(getenv("SB_KERB_T")) : 0.5f;
        float worst = 0;
        for (int fr = 0; fr < 150 && !k.dead; ++fr) {
            sb::step(k, tc.w, 1.0f / 30);
            for (int i = 0; i < d.nWheels; ++i) {
                sb::V3 h = (sb::nodeP(k, d.wheels[i].n1) + sb::nodeP(k, d.wheels[i].n2)) * 0.5f;
                float cy = fminf(h.y, kerb), cz = sb::clampf(h.z, -9.0f, -8.0f);
                float pen = d.wheels[i].radius - sqrtf((h.y - cy) * (h.y - cy) + (h.z - cz) * (h.z - cz));
                worst = fmaxf(worst, pen / d.wheels[i].radius);
            }
        }
        printf("curb: deepest tyre into it %.0f%% of its radius, origin z %.2f, dead %d\n", worst * 100, k.origin.z, k.dead);
        CHECK(!k.dead, "the curb car holds together");
        // with the ground fan alone the tyres sank 45% into the face and the car stuck there (Covet)
        CHECK(worst < 0.42f, "no tyre sinks into the curb's face: %.0f%% of its radius", worst * 100);
        CHECK(k.origin.z < -8.0f, "the car climbs the curb at a gentle throttle: origin z %.2f (face at -8)", k.origin.z);
        sb::carFree(k);
    }
    // 4. 30 km/h into the back of a parked car: they meet and push, neither passes through the other
    if (d.nTris) {
        sb::Car a, b;
        CHECK(initCar(a, d, sb::v3(0, base, 0), 0) && initCar(b, d, sb::v3(0, base, -10), 0), "two cars init");
        sb::Car* cars[2] = {&a, &b};
        const sb::World* worlds[2] = {&flat.w, &flat.w};
        for (int fr = 0; fr < 60; ++fr) sb::stepTogether(cars, worlds, 2, 1.0f / 30);
        float gap0 = a.origin.z - b.origin.z, len0 = maxZ(a) - minZ(a);
        for (int i = 0; i < a.n; ++i) a.vz[i] -= 8.3f;
        for (int i = 0; i < d.nWheels; ++i) a.wOmega[i] = a.wSign[i] * 8.3f / d.wheels[i].radius;
        a.handbrake = false;
        float closest = 1e30f, bFast = 0, overlap = 0;
        for (int fr = 0; fr < 120 && !a.dead && !b.dead; ++fr) {
            sb::stepTogether(cars, worlds, 2, 1.0f / 30);
            closest = fminf(closest, a.origin.z - b.origin.z);
            bFast = fmaxf(bFast, b.speed);  // along its own forward (-Z), the way it is shoved
            overlap = fmaxf(overlap, maxZ(b) - minZ(a));
        }
        printf("rear-ended at 30 km/h: centres %.2f m apart at closest (car %.2f m long), parked car pushed to %.1f km/h, deepest overlap %.2f m, %d contacts, dead %d %d\n",
               closest, len0, bFast * 3.6f, overlap, a.carHits, a.dead, b.dead);
        CHECK(!a.dead && !b.dead, "both cars hold together");
        CHECK(gap0 > 9.5f, "they start 10 m apart: %.2f", gap0);
        CHECK(a.carHits > 0, "they touch: %d contacts", a.carHits);
        CHECK(closest > len0 * 0.6f, "the moving car does not drive through the parked one: centres %.2f m apart", closest);
        CHECK(bFast * 3.6f > 8.0f, "the parked car is shoved forward: %.1f km/h", bFast * 3.6f);
        // the player's rays: they meet the car's skin and tyres, and miss what is beside it
        sb::V3 o = b.origin;
        float side = sb::rayCar(b, sb::v3(o.x + 3, o.y, o.z), sb::v3(-1, 0, 0), 6);
        float top = sb::rayCar(b, sb::v3(o.x, o.y + 4, o.z), sb::v3(0, -1, 0), 8);
        float miss = sb::rayCar(b, sb::v3(o.x + 3, o.y, o.z + 20), sb::v3(-1, 0, 0), 6);
        const sb::WheelDef& w0 = d.wheels[0];
        sb::V3 h1 = sb::nodeP(b, w0.n1), h2 = sb::nodeP(b, w0.n2), ax = sb::unit(h2 - h1);
        sb::V3 hub = (h1 + h2) * 0.5f;
        float out = sb::dot(hub - o, ax) > 0 ? 1.0f : -1.0f;  // from outside the car, along the axle
        float tyre = sb::rayCar(b, hub + ax * (out * 1.5f), ax * -out, 3);
        printf("rays at the parked car: side %.2f m, roof %.2f m below, beside it %.2f, tyre %.2f m along the axle\n", side, top, miss, tyre);
        CHECK(side > 1.6f && side < 2.6f, "a ray from 3 m beside it meets its side: %.2f m", side);
        CHECK(top > 2.2f && top < 3.6f, "a ray from 4 m above meets its roof: %.2f m", top);
        CHECK(miss < 0, "a ray beside it misses: %.2f", miss);
        CHECK(tyre > 1.3f && tyre < 1.5f, "a ray along the axle meets the tyre: %.2f m", tyre);
        sb::carFree(a);
        sb::carFree(b);
    }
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
    CHECK(initCar(c, d, sb::v3(x, gy - lowest + 0.05f, z), yaw), "replay init");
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
        if (getenv("SB_CARVE")) carveFrame(c, w, cells.data(), nullptr);  // as the game carves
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

// SB_CRASH_SWEEP="30,50,90" [SB_DAMAGE=0.5]: wallCrash at each speed, printed (the damage setting's tuning).
static void crashSweep(const char* path, const char* speeds, float damage) {
    FILE* f = fopen(path, "rb");
    if (!f) return;
    std::vector<uint8_t> data;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
    sb::Def d;
    char err[128] = "";
    if (!sb::defLoad(d, data.data(), data.size(), err, sizeof err)) { printf("load: %s\n", err); return; }
    float mass = 0;
    for (int i = 0; i < d.nNodes; ++i) mass += d.nodes[i].mass;
    printf("crash sweep %s (%.0f kg), damage %.2f\n", d.name, mass, damage);
    TestWorld tw;
    tw.build(25);
    for (const char* s = speeds; *s;) {
        float kmh = (float)atof(s);
        while (*s && *s != ',') ++s;
        if (*s == ',') ++s;
        WallCrash r = wallCrash(d, tw, kmh, damage);
        printf("  %5.0f km/h: crush %.3f m, rebound %.2f m/s, bent %d, broken %d, windshield %.2f of its ratio%s, %d of %d groups gone%s\n",
               kmh, r.crush, r.rebound, r.bent, r.broken, r.windshield, r.cracked ? " (cracked)" : "", r.gone, d.nDg, r.dead ? " DEAD" : "");
    }
    sb::defFree(d);
}

// ---- v94: a wreck caught on thin props (the user's v93 phone test: "the crashes are very laggy and the parts
// get stretched out": a D-Series torn round a power pole by a fence, a sheet of it 50 m back to a pole) ------
struct PropBox { float x, z, w, y1; };
static std::vector<uint8_t> propsMapBytes(const std::vector<PropBox>& boxes) {
    BmapSpec sp;
    sp.n = 257;
    sp.sq = 1;
    sp.org[0] = -128;
    sp.org[1] = -128;
    sp.h.assign((size_t)sp.n * sp.n, 0.0f);
    for (const PropBox& b : boxes) {
        const float h = b.w * 0.5f, y0 = -0.5f;
        const float cx[4] = {b.x - h, b.x + h, b.x + h, b.x - h}, cz[4] = {b.z - h, b.z - h, b.z + h, b.z + h};
        for (int k = 0; k < 4; ++k) {
            const int j = (k + 1) % 4;
            const float q[18] = {cx[k], y0, cz[k], cx[j], y0, cz[j], cx[j], b.y1, cz[j], cx[k], y0, cz[k], cx[j], b.y1, cz[j], cx[k], b.y1, cz[k]};
            sp.tris.insert(sp.tris.end(), q, q + 18);
        }
        const float top[18] = {cx[0], b.y1, cz[0], cx[1], b.y1, cz[1], cx[2], b.y1, cz[2], cx[0], b.y1, cz[0], cx[2], b.y1, cz[2], cx[3], b.y1, cz[3]};
        sp.tris.insert(sp.tris.end(), top, top + 18);
    }
    return writeBmap(sp);
}
struct SnagResult {
    double meanMs = 0, worstMs = 0, lateMs = 0;  // the physics a frame (gather + step); late: the last 2 s
    float far = 0, vmax = 0;                     // the farthest node from the car's middle (per-axis median); fastest node
    int trapped = 0, broken = 0, stretched = 0;  // nodes inside a prop; beams broken; skin triangles over 2.5x their size
    bool dead = false;
    long skin = 0;
};
// The car on full throttle from kmh into a 30 cm power pole `off` beside its centre line, a fence of 12 cm posts
// 2.5 m apart just behind it, for `secs` (the skin contacts on or off).
static SnagResult snagRun(const sb::Def& d, float kmh, float off, bool skin, float secs = 6.0f) {
    SnagResult out;
    std::vector<PropBox> boxes = {{off, -14, 0.3f, 9.0f}};
    if (off < 0.6f)  // a glancing hit (the pole at the front corner): no fence, the car goes on past it
        for (int k = -4; k <= 4; ++k) boxes.push_back({off + 1.25f + 2.5f * k, -14.6f, 0.12f, 1.2f});
    MapRun r;
    if (!r.load(propsMapBytes(boxes))) return out;
    const bool was = sb::skinOn();
    sb::skinOn() = skin;
    const long hits0 = sb::skinHits();
    sb::Car c;
    const float y0 = 0.05f - lowestRest(d);
    float yaw = 0;
    initCar(c, d, sb::v3(0, y0, 0), yaw);
    if (c.fwd.z > 0) { sb::carFree(c); yaw = 3.14159265f; initCar(c, d, sb::v3(0, y0, 0), yaw); }
    r.run(c, 1);
    const sb::V3 f = sb::unit(c.fwd);
    for (int i = 0; i < c.n; ++i) { c.vx[i] = f.x * kmh / 3.6f; c.vz[i] = f.z * kmh / 3.6f; }
    for (int k = 0; k < c.d->nWheels; ++k) c.wOmega[k] = kmh / 3.6f / fmaxf(0.1f, c.d->wheels[k].radius);
    c.handbrake = false;
    c.gear = 2;
    c.throttle = 1;
    int frames = 0, late = 0;
    double sum = 0, lateSum = 0;
    for (float t = 0; t < secs; t += 1.0f / 30) {
        const double s0 = r.stepS + r.gatherS;
        r.frame(c, 1.0f / 30);
        const double ms = (r.stepS + r.gatherS - s0) * 1000;
        out.worstMs = fmax(out.worstMs, ms);
        sum += ms;
        ++frames;
        if (t > secs - 2) { lateSum += ms; ++late; }
        out.vmax = fmaxf(out.vmax, maxSpeed(c));
    }
    out.meanMs = sum / (frames ? frames : 1);
    out.lateMs = lateSum / (late ? late : 1);
    // then backed away for 3 s, as a player reverses off the pole: a node held by a prop stays behind
    c.gear = 0;
    for (float t = 0; t < 3.0f; t += 1.0f / 30) r.frame(c, 1.0f / 30);
    std::vector<float> ax[3];
    for (int i = 0; i < c.n; ++i) {
        const sb::V3 p = sb::nodeP(c, i);
        ax[0].push_back(p.x); ax[1].push_back(p.y); ax[2].push_back(p.z);
        for (const PropBox& b : boxes)
            if (fabsf(p.x - b.x) < b.w * 0.5f - 0.005f && fabsf(p.z - b.z) < b.w * 0.5f - 0.005f && p.y < b.y1 - 0.005f) {
                ++out.trapped;
                if (getenv("SB_SNAG_TRACE")) {
                    int nb = 0, nbk = 0;
                    for (int k = 0; k < d.nBeams; ++k)
                        if (d.beams[k].a == i || d.beams[k].b == i) { ++nb; nbk += c.broken[k] ? 1 : 0; }
                    printf("  trapped node %d (%.2f kg, flags %d) %.3f %.3f %.3f in the %.0f cm prop at %.2f %.2f, beams %d (%d broken)\n", i, d.nodes[i].mass,
                           d.nodes[i].flags, p.x - b.x, p.y, p.z - b.z, b.w * 100, b.x, b.z, nb, nbk);
                }
                break;
            }
    }
    float mid[3];
    for (int a = 0; a < 3; ++a) {
        std::nth_element(ax[a].begin(), ax[a].begin() + ax[a].size() / 2, ax[a].end());
        mid[a] = ax[a][ax[a].size() / 2];
    }
    for (int i = 0; i < c.n; ++i) out.far = fmaxf(out.far, sb::len(sb::nodeP(c, i) - sb::v3(mid[0], mid[1], mid[2])));
    if (getenv("SB_SNAG_TRACE"))
        for (int i = 0; i < c.n; ++i) {
            const sb::V3 p = sb::nodeP(c, i);
            const float dm = sb::len(p - sb::v3(mid[0], mid[1], mid[2]));
            if (dm < 6) continue;
            int nb = 0, nbk = 0;
            for (int b = 0; b < d.nBeams; ++b)
                if (d.beams[b].a == i || d.beams[b].b == i) { ++nb; nbk += c.broken[b] ? 1 : 0; }
            printf("  node %d (%.1f kg, flags %d) at %.2f %.2f %.2f, %.1f m from the car, speed %.2f, beams %d (%d broken), pole at %.2f %.2f\n", i, d.nodes[i].mass,
                   d.nodes[i].flags, p.x, p.y, p.z, dm, sb::len(sb::v3(c.vx[i], c.vy[i], c.vz[i])), nb, nbk, off, -14.0f);
        }
    for (int i = 0; i < d.nBeams; ++i) out.broken += c.broken[i] ? 1 : 0;
    for (int t = 0; t < d.nTris; ++t) {
        const sb::TriDef& T = d.tris[t];
        if (T.group != 0xFFFF && c.groupBroken && c.groupBroken[T.group]) continue;
        for (int e = 0; e < 3; ++e) {
            const int a = T.n[e], b = T.n[(e + 1) % 3];
            const sb::V3 ra = sb::v3(d.nodes[a].pos[0], d.nodes[a].pos[1], d.nodes[a].pos[2]), rb = sb::v3(d.nodes[b].pos[0], d.nodes[b].pos[1], d.nodes[b].pos[2]);
            if (sb::len(sb::nodeP(c, a) - sb::nodeP(c, b)) > 2.5f * sb::len(ra - rb) + 0.05f) { ++out.stretched; break; }
        }
    }
    out.dead = c.dead;
    out.skin = sb::skinHits() - hits0;
    sb::skinOn() = was;
    sb::carFree(c);
    return out;
}
// The probe's two hardest runs as checks: straight into the pole at 90 km/h, and at 50 km/h beside it into the fence.
// The skin contacts may cost the physics at most twice what it costs without them (over the runs, and while the
// wreck rests on the pole: the last 2 s), and hold no more nodes inside a prop than the runs without them.
static void testSnag(const sb::Def& d) {
    const float runs[2][2] = {{90, 0.0f}, {50, 0.45f}};
    double on = 0, off = 0, onLate = 0, offLate = 0;
    int trapOn = 0, trapOff = 0, dead = 0;
    for (const auto& r : runs) {
        const SnagResult a = snagRun(d, r[0], r[1], false), b = snagRun(d, r[0], r[1], true);
        off += a.meanMs; on += b.meanMs; offLate += a.lateMs; onLate += b.lateMs;
        trapOff += a.trapped; trapOn += b.trapped;
        dead += a.dead + b.dead;
        printf("%s: snagged at %.0f km/h, pole %.2f m off: physics %.1f ms a frame with the skin contacts (last 2 s %.1f), %.1f without (%.1f); "
               "%d / %d nodes left in a prop; %ld skin pushes\n", d.name, r[0], r[1], b.meanMs, b.lateMs, a.meanMs, a.lateMs, b.trapped, a.trapped, b.skin);
    }
    CHECK(on <= 2.0 * off && onLate <= 2.0 * offLate, "%s: snagged on a pole, the skin contacts cost at most twice the physics without them: %.1f ms a frame against %.1f (resting %.1f against %.1f)",
          d.name, on / 2, off / 2, onLate / 2, offLate / 2);
    CHECK(trapOn <= trapOff, "%s: snagged on a pole, the skin contacts leave no more nodes inside it (%d, %d without)", d.name, trapOn, trapOff);
    CHECK(dead == 0, "%s: snagged on a pole, no run's car dead (%d)", d.name, dead);
}

static bool loadCar(const char* path, sb::Def& d, std::vector<uint8_t>& data) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return false;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, fp)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(fp);
    char err[128] = "";
    if (!sb::defLoad(d, data.data(), data.size(), err, sizeof err)) { printf("load: %s\n", err); return false; }
    return true;
}

static void snagProbe(const char* path, const char* spec) {
    std::vector<uint8_t> data;
    sb::Def d;
    if (!loadCar(path, d, data)) return;
    std::vector<float> kmhs = {50, 90}, offs = {0.0f, 0.45f, 0.85f};
    float k1 = 0, o1 = 0;
    if (spec && sscanf(spec, "%f,%f", &k1, &o1) == 2) { kmhs = {k1}; offs = {o1}; }
    for (float kmh : kmhs)
        for (float off : offs)
            for (int skin = 0; skin < 2; ++skin) {
                const SnagResult s = snagRun(d, kmh, off, skin != 0);
                printf("%s %3.0f km/h off %.2f skin %d: physics %.1f ms a frame (worst %.1f, last 2 s %.1f), farthest node %.1f m, fastest %.0f m/s, %d trapped, %d beams broken, %d skin triangles stretched, %ld skin pushes%s\n",
                       d.name, kmh, off, skin, s.meanMs, s.worstMs, s.lateMs, s.far, s.vmax, s.trapped, s.broken, s.stretched, s.skin, s.dead ? " DEAD" : "");
                fflush(stdout);
            }
    sb::defFree(d);
}

// ---- v97: doors that come open in a crash (the user's ask after v95: "I also want the doors can be opened
// when crash just like beamng does") ---------------------------------------------------------------------
// A door as the converter marks it: its nodes (NodeDef flag 8, one set joined by beams between them), its
// latch's break group (the latch beam its strap was made from), its hinge groups and the two body nodes its
// sprung hinge beams join most (the hinge line), and its strap's two ends, by which its opening is measured:
// their distance now read as the angle that would open it in the car as spawned (a crushed body moves the hinge
// and the pillar, so an angle about them says little), negative when the door's end has gone 5 cm or more
// inside the body's.
struct Door {
    int latch = -1;
    std::vector<int> nodes, hingeGroups;
    int axis[2] = {-1, -1};
    int doorNode = -1, bodyNode = -1;
    float side = 1, lateral0 = 0;  // the door's side (+1 right), the door end's offset outward from the body end at spawn
    float chord[181] = {};        // the measured beam's length with the door turned 0..180 degrees outward at spawn
};
static float doorOpen(const sb::Car& c, const Door& dr) {
    const sb::V3 dv = sb::nodeP(c, dr.doorNode) - sb::nodeP(c, dr.bodyNode);
    const float L = sb::len(dv);
    float deg = 0;
    if (L > dr.chord[0]) {
        int k = 1;
        while (k < 180 && dr.chord[k] < L) ++k;
        const float lo = dr.chord[k - 1], hi = dr.chord[k];
        deg = (k - 1) + (hi > lo ? fminf((L - lo) / (hi - lo), 1.0f) : 0.0f);
    }
    return sb::dot(dv, c.right) * dr.side < dr.lateral0 - 0.05f ? -deg : deg;
}
static std::vector<Door> findDoors(const sb::Def& d) {
    auto rest = [&](int i) { return sb::v3(d.nodes[i].pos[0], d.nodes[i].pos[1], d.nodes[i].pos[2]); };
    // the doors' nodes (NodeDef flag 8), one door to each set joined by beams between them
    std::vector<int> comp(d.nNodes, -1);
    int nComp = 0;
    for (int s = 0; s < d.nNodes; ++s) {
        if (!(d.nodes[s].flags & 8) || comp[s] >= 0) continue;
        comp[s] = nComp;
        for (bool grew = true; grew;) {
            grew = false;
            for (int i = 0; i < d.nBeams; ++i) {
                const sb::BeamDef& b = d.beams[i];
                if (!(d.nodes[b.a].flags & 8) || !(d.nodes[b.b].flags & 8) || (comp[b.a] == nComp) == (comp[b.b] == nComp)) continue;
                if (comp[b.a] < 0) comp[b.a] = nComp, grew = true;
                if (comp[b.b] < 0) comp[b.b] = nComp, grew = true;
            }
        }
        ++nComp;
    }
    std::vector<Door> doors;
    for (int k = 0; k < nComp; ++k) {
        Door dr;
        for (int n = 0; n < d.nNodes; ++n)
            if (comp[n] == k) dr.nodes.push_back(n);
        auto on = [&](int n) { return comp[n] == k; };
        for (int i = 0; i < d.nBeams; ++i) {
            const sb::BeamDef& b = d.beams[i];
            if (on(b.a) == on(b.b)) continue;
            if ((b.flags & sb::kBeamDoorStop) && on(b.a)) { dr.doorNode = b.a; dr.bodyNode = b.b; }
            if ((b.flags & sb::kBeamDoorHinge) && b.k > 0 &&
                std::find(dr.hingeGroups.begin(), dr.hingeGroups.end(), (int)b.group) == dr.hingeGroups.end())
                dr.hingeGroups.push_back(b.group);
        }
        for (int i = 0; i < d.nBeams; ++i)  // the latch beam the strap was made from (tools/beam_convert.py door_stops)
            if ((d.beams[i].flags & sb::kBeamDoorLatch) && d.beams[i].a + d.beams[i].b == dr.doorNode + dr.bodyNode &&
                (d.beams[i].a == dr.doorNode || d.beams[i].b == dr.doorNode))
                dr.latch = d.beams[i].group;
        sb::hingeLine(d, on, [](int) { return false; }, dr.axis);  // v98: as the converter and the solver find it
        if (dr.latch < 0 || dr.doorNode < 0 || dr.axis[0] < 0 || dr.axis[1] < 0) continue;
        const sb::V3 a0 = rest(dr.axis[0]), ax = sb::unit(rest(dr.axis[1]) - a0);
        sb::V3 mid = sb::v3(0, 0, 0);
        for (int n : dr.nodes) mid = mid + rest(n);
        mid = mid * (1.0f / dr.nodes.size());
        dr.side = mid.x < 0 ? -1.0f : 1.0f;
        dr.lateral0 = (rest(dr.doorNode).x - rest(dr.bodyNode).x) * dr.side;
        auto turn = [&](sb::V3 p, float deg) {  // p about the axis (Rodrigues)
            const float t = deg / 57.29578f;
            const sb::V3 r = p - a0;
            return a0 + r * cosf(t) + sb::cross(ax, r) * sinf(t) + ax * (sb::dot(ax, r) * (1 - cosf(t)));
        };
        const float out = fabsf(turn(mid, 10).x) > fabsf(turn(mid, -10).x) ? 1.0f : -1.0f;
        for (int a = 0; a <= 180; ++a) dr.chord[a] = sb::len(turn(rest(dr.doorNode), out * a) - rest(dr.bodyNode));
        doors.push_back(dr);
    }
    return doors;
}
// The doors' state through a run: unlatched, hinge groups gone, each door's widest opening (degrees).
struct DoorRun {
    int unlatched = 0, hingesGone = 0;
    float open[8] = {}, now[8] = {}, least[8] = {};
    float latchPeak[8] = {};  // each door's latch beam nearest BeamNG's break: its hardened beamDeform over beamStrength
    float forcePeak[8] = {};  // and the most spring force any of them carried, over beamStrength
    float stretch[8][2] = {};  // the widest stretch and squeeze of any of its latch beams (L / spawn rest - 1)
    float frame[8] = {};  // v98: how far the body at its opening has been bent (sb::DoorWatch::bent, summed; kFrameBent)
    bool dead = false;
    void take(const sb::Car& c, const std::vector<Door>& doors) {
        unlatched = hingesGone = 0;
        const sb::Def& d = *c.d;
        for (size_t k = 0; k < doors.size() && k < 8; ++k) {
            unlatched += c.groupBroken[doors[k].latch] ? 1 : 0;
            for (int g : doors[k].hingeGroups) hingesGone += c.groupBroken[g] ? 1 : 0;
            for (int w = 0; w < c.nDoorW; ++w)
                if (c.doorW[w].group == doors[k].latch) frame[k] = fmaxf(frame[k], c.doorW[w].bent);
            now[k] = doorOpen(c, doors[k]);
            open[k] = fmaxf(open[k], now[k]);
            least[k] = fminf(least[k], now[k]);
            for (int i = 0; i < d.nBeams; ++i) {
                const sb::BeamDef& b = d.beams[i];
                if (b.group != doors[k].latch || !(b.flags & sb::kBeamDoorLatch) || c.broken[i]) continue;
                latchPeak[k] = fmaxf(latchPeak[k], b.deform * fmaxf(c.rr[i], c.rri[i]) / b.strength);
                forcePeak[k] = fmaxf(forcePeak[k], fabsf(b.k * (sb::len(sb::nodeP(c, b.b) - sb::nodeP(c, b.a)) - c.L0[i])) / b.strength);
                const float L = sb::len(sb::nodeP(c, b.b) - sb::nodeP(c, b.a)) / c.L0s[i] - 1.0f;
                stretch[k][0] = fmaxf(stretch[k][0], L);
                stretch[k][1] = fminf(stretch[k][1], L);
            }
        }
        dead = dead || c.dead;
    }
};
static void sendOff(sb::Car& c, const sb::Def& d, sb::V3 v) {
    for (int i = 0; i < c.n; ++i) { c.vx[i] += v.x; c.vz[i] += v.z; }
    const float s = sb::len(v);
    for (int i = 0; i < d.nWheels; ++i) c.wOmega[i] = c.wSign[i] * s / d.wheels[i].radius;
    c.handbrake = false;
}
static std::string doorList(const std::vector<Door>& doors, const DoorRun& r) {
    std::string s;
    char buf[160];
    for (size_t k = 0; k < doors.size() && k < 8; ++k) {
        snprintf(buf, sizeof buf, "%s%.0f deg (now %.0f; latch %.2f F %.2f, %+.2f/%+.2f, frame %.0f mm)", k ? ", " : "", r.open[k], r.now[k], r.latchPeak[k],
                 r.forcePeak[k], r.stretch[k][0], r.stretch[k][1], r.frame[k] * 1000);
        s += buf;
    }
    return s;
}
// Car B at kmh into car A's side, square on, its centre line through the middle of A's door `which`.
static DoorRun sideImpact(const sb::Def& d, const std::vector<Door>& doors, int which, float kmh, DoorRun* bRun = nullptr) {
    TestWorld flat;
    flat.build(0);
    const float base = -lowestRest(d) + 0.05f;
    sb::V3 mid = sb::v3(0, 0, 0);
    for (int n : doors[which].nodes) mid = mid + sb::v3(d.nodes[n].pos[0], d.nodes[n].pos[1], d.nodes[n].pos[2]);
    mid = mid * (1.0f / doors[which].nodes.size());
    const float side = mid.x < 0 ? -1.0f : 1.0f;  // B comes from the door's side
    sb::Car a, b;
    DoorRun r, rb;
    if (!initCar(a, d, sb::v3(0, base, 0), 0) || !initCar(b, d, sb::v3(side * 7.0f, base, mid.z), side < 0 ? -1.5707963f : 1.5707963f)) {
        r.dead = true;
        return r;
    }
    sb::Car* cars[2] = {&a, &b};
    const sb::World* worlds[2] = {&flat.w, &flat.w};
    for (int fr = 0; fr < 60; ++fr) sb::stepTogether(cars, worlds, 2, 1.0f / 30);
    a.handbrake = true;
    sendOff(b, d, sb::v3(-side * kmh / 3.6f, 0, 0));
    for (int fr = 0; fr < 1200 && !a.dead && !b.dead; ++fr) {  // 5 s, the doors looked at every 1/240 s
        sb::stepTogether(cars, worlds, 2, 1.0f / 240);
        r.take(a, doors);
        rb.take(b, doors);
    }
    if (bRun) *bRun = rb;
    sb::carFree(a);
    sb::carFree(b);
    return r;
}

static void testDoors(const sb::Def& d) {
    std::vector<Door> doors = findDoors(d);
    int flagged[8] = {};
    for (int i = 0; i < d.nBeams; ++i) ++flagged[d.beams[i].flags & 7];
    printf("doors: %d found (%d latch, %d hinge, %d strap beams flagged)", (int)doors.size(), flagged[1], flagged[2], flagged[4]);
    for (const Door& dr : doors)
        printf("; %d nodes, latch group %d, hinge groups %d, axis %d-%d, strap %d-%d (%.2f m shut, %.2f at 70 deg)", (int)dr.nodes.size(), dr.latch,
               (int)dr.hingeGroups.size(), dr.axis[0], dr.axis[1], dr.doorNode, dr.bodyNode, dr.chord[0], dr.chord[70]);
    printf("\n");
    if (!flagged[1]) {
        printf("doors: no latch flags in this file (converted before v97): skipped\n");
        return;
    }
    const bool all = getenv("SB_DOORS") != nullptr;  // the door checks alone: more speeds, printed
    CHECK(doors.size() >= 2 && doors.size() <= 8, "the car's doors are found from their flags: %d", (int)doors.size());
    for (const Door& dr : doors)
        CHECK(dr.nodes.size() >= 6 && dr.hingeGroups.size() == 2 && dr.chord[70] > dr.chord[0] * 1.5f,
              "a door: its own nodes (%d), two hinge groups (%d) and a strap that tightens as it opens (%.2f m shut, %.2f at 70 deg)",
              (int)dr.nodes.size(), (int)dr.hingeGroups.size(), dr.chord[0], dr.chord[70]);
    if (doors.empty()) return;
    const float base = -lowestRest(d) + 0.05f;
    TestWorld flat;
    flat.build(0);
    int left = 0;  // the driver's door (the Covet's left), the one farthest to the left
    for (size_t k = 0; k < doors.size(); ++k)
        if (d.nodes[doors[k].doorNode].pos[0] < d.nodes[doors[left].doorNode].pos[0]) left = (int)k;
    auto widest = [&](const DoorRun& r) { float w = 0; for (size_t k = 0; k < doors.size() && k < 8; ++k) w = fmaxf(w, r.open[k]); return w; };
    auto inmost = [&](const DoorRun& r) { float w = 0; for (size_t k = 0; k < doors.size() && k < 8; ++k) w = fminf(w, r.least[k]); return w; };
    // 1. hard driving, no crash: 60 km/h, a full stop, then full lock both ways at 40 km/h; and a 3 m drop
    {
        sb::Car c;
        DoorRun r;
        initCar(c, d, sb::v3(0, base, 0), 0);
        printf("doors watched (latch beams, body beams at the opening):");
        for (int w = 0; w < c.nDoorW; ++w) printf(" %d, %d;", c.doorW[w].nLatch, c.doorW[w].nFrame);
        printf("\n");
        CHECK(c.nDoorW == (int)doors.size(), "every door is watched for a bent opening: %d of %d", c.nDoorW, (int)doors.size());
        run(c, flat.w, 2);
        sendOff(c, d, sb::v3(0, 0, -60 / 3.6f));
        uint8_t lampGone[sb::kMaxLampGroups] = {};
        for (int fr = 0; fr < 300 && !c.dead; ++fr) {
            if (fr == 30) c.brake = 1;
            if (fr == 120) { c.brake = 0; sendOff(c, d, c.fwd * (40 / 3.6f)); c.throttle = 0.6f; c.steer = 1; }
            if (fr == 210) c.steer = -1;
            sb::step(c, flat.w, 1.0f / 30);
            sb::lampGroups(c, lampGone);
            r.take(c, doors);
        }
        CHECK(sb::health(c) > 90.0f, "full-lock driving retains over 90%% engine health: %.3f m peak crush", c.peakCrush);
        CHECK(std::count(lampGone, lampGone + d.nLampGroup, uint8_t(1)) == 0, "full-lock driving leaves lamps intact");
        sb::carFree(c);
        DoorRun r2;
        initCar(c, d, sb::v3(0, base + 3.0f, 0), 0);
        for (int fr = 0; fr < 120 && !c.dead; ++fr) {
            sb::step(c, flat.w, 1.0f / 30);
            r2.take(c, doors);
        }
        sb::carFree(c);
        printf("doors driving hard (60 km/h, a full stop, full lock both ways): %d unlatched, %s; dropped from 3 m: %d unlatched (%s)\n", r.unlatched,
               doorList(doors, r).c_str(), r2.unlatched, doorList(doors, r2).c_str());
        CHECK(r.unlatched == 0 && !r.dead && widest(r) < 3.0f, "driving hard opens no door: %d unlatched, widest %.1f deg", r.unlatched, widest(r));
        CHECK(r2.unlatched == 0 && !r2.dead, "a 3 m drop onto its wheels opens no door: %d unlatched", r2.unlatched);
    }
    // 2. into the driver's door at 15 km/h (a knock: every door stays latched) and at 50 km/h
    DoorRun side50;
    for (float kmh : {15.0f, 30.0f, 40.0f, 50.0f, 64.0f}) {
        if (!all && kmh != 15 && kmh != 50) continue;
        DoorRun rb;
        DoorRun r = sideImpact(d, doors, left, kmh, &rb);
        printf("doors: %.0f km/h into the driver's door: %d unlatched (the driver's %s), hinge groups gone %d, %s; the other car's: %d unlatched\n", kmh,
               r.unlatched, r.open[left] > 3 || r.unlatched ? "latch given" : "latched", r.hingesGone, doorList(doors, r).c_str(), rb.unlatched);
        CHECK(!r.dead && !rb.dead, "%.0f km/h into a door: both cars hold together", kmh);
        if (kmh == 15) CHECK(r.unlatched == 0 && rb.unlatched == 0, "a 15 km/h knock on the driver's door leaves every door latched: %d unlatched", r.unlatched);
        if (kmh == 50) side50 = r;
    }
    // 3. the driver's door unlatched, full lock both ways at 40 km/h: it moves on its hinges (the Covet's
    // hinge line leans, so it falls shut by itself; the Pessima's swings out to its strap)
    {
        sb::Car c;
        DoorRun r;
        initCar(c, d, sb::v3(0, base, 0), 0);
        run(c, flat.w, 2);
        sb::breakGroup(c, (uint16_t)doors[left].latch);
        sendOff(c, d, sb::v3(0, 0, -40 / 3.6f));
        c.throttle = 0.4f;
        for (int fr = 0; fr < 150 && !c.dead; ++fr) {
            if (fr == 15) c.steer = 1;
            if (fr == 80) c.steer = -1;
            sb::step(c, flat.w, 1.0f / 30);
            r.take(c, doors);
        }
        printf("doors: the driver's door unlatched, full lock both ways at 40 km/h: widest %.1f deg, then %.1f deg\n", r.open[left], r.now[left]);
        CHECK(r.open[left] > 2.0f && r.open[left] < 78.0f && r.least[left] > -3.0f && r.hingesGone == 0,
              "an unlatched door moves on its hinges, within its strap and its frame: %.1f to %.1f deg", r.least[left], r.open[left]);
        sb::carFree(c);
    }
    // 4. the driver's door unlatched and flung open (its nodes thrown outward as it turns): the strap stops it
    // at about 70 degrees, it swings back no further than its frame, and it stays on its hinges
    for (float flung : {3.0f, 6.0f, 12.0f, 24.0f}) {
        if (!all && flung == 3.0f) continue;
        sb::Car c;
        DoorRun r;
        initCar(c, d, sb::v3(0, base, 0), 0);
        run(c, flat.w, 2);
        sb::breakGroup(c, (uint16_t)doors[left].latch);
        const Door& dr = doors[left];
        const sb::V3 outward = c.right * dr.side, a0 = sb::nodeP(c, dr.axis[0]), ax = sb::unit(sb::nodeP(c, dr.axis[1]) - a0);
        auto offAxis = [&](int n) { const sb::V3 q = sb::nodeP(c, n) - a0; return sb::len(q - ax * sb::dot(q, ax)); };
        const float edge = offAxis(dr.doorNode);
        for (int n : dr.nodes) {  // as fast as its distance from the hinge line allows
            c.vx[n] += outward.x * flung * offAxis(n) / edge;
            c.vz[n] += outward.z * flung * offAxis(n) / edge;
        }
        if (getenv("SB_G0")) flat.w.gravity = 0;
        for (int fr = 0; fr < 960 && !c.dead; ++fr) {
            sb::step(c, flat.w, 1.0f / 240);
            if (fr % 8 == 7) sb::visuals(c);
            r.take(c, doors);
            if (getenv("SB_DOORTRACE") && fr % 24 == 0) printf("  t %.2f deg %.1f\n", fr / 240.0f, r.now[left]);
            if (getenv("SB_DOORTRACE"))
                for (int g = 0; g < d.nDg; ++g)
                    if (strstr(d.dg[g].name, "door") && c.dgOn[g] == 1) { printf("  glass %s went at t %.3f, deg %.1f\n", d.dg[g].name, fr / 240.0f, r.now[left]); c.dgOn[g] = 2; }
        }
        flat.w.gravity = 9.81f;
        int doorGlass = 0;
        for (int g = 0; g < d.nDg; ++g) doorGlass += strstr(d.dg[g].name, "door") && c.dgOn[g];
        if (getenv("SB_DOORTRACE"))
            for (int t = 0; t < d.nDgTrig; ++t) {
                const sb::DgTrigger& tr = d.dgTrig[t];
                if (!strstr(d.dg[tr.group].name, "door")) continue;
                const float r0 = c.dgRest[t];
                if (c.broken[tr.beam] || (r0 > 0 && fabsf(c.L0[tr.beam] - r0) > fmaxf(tr.ratio, 1e-4f) * r0))
                    printf("  trigger beam %d (%d-%d type %d flags %d group %d) %s: broken %d, L0 %.4f rest %.4f ratio %.4f\n", tr.beam, d.beams[tr.beam].a, d.beams[tr.beam].b,
                           d.beams[tr.beam].type, d.beams[tr.beam].flags, d.beams[tr.beam].group, d.dg[tr.group].name, c.broken[tr.beam], c.L0[tr.beam], r0, tr.ratio);
            }
        printf("doors: the driver's door flung open at %.0f m/s: widest %.1f deg, back to %.1f deg at its most inward, then %.1f, hinge groups gone %d, door windows broken %d\n",
               flung, r.open[left], r.least[left], r.now[left], r.hingesGone, doorGlass);
        if (flung == 6.0f) CHECK(r.open[left] > 15.0f && doorGlass == 0, "a door flung at 6 m/s swings open, its window whole: %.1f deg, %d door windows broken", r.open[left], doorGlass);
        if (flung <= 12.0f) CHECK(r.open[left] < 78.0f, "its strap stops a door flung at %.0f m/s: %.1f deg (strap at 70)", flung, r.open[left]);
        CHECK(!r.dead && r.least[left] > -3.0f && r.hingesGone == 0 && r.open[left] < 85.0f,
              "flung at %.0f m/s it stays on its hinges and out of its frame: %.1f to %.1f deg, hinge groups gone %d", flung, r.least[left], r.open[left], r.hingesGone);
        sb::carFree(c);
    }
    // 5. into a wall: square at 50 km/h every door stays shut; at 80 (and 100) a door may come open
    DoorRun wall80;
    for (float kmh : {50.0f, 64.0f, 80.0f, 100.0f, -64.0f}) {
        if (!all && (kmh == 64 || kmh < 0)) continue;
        const bool offset = kmh < 0;
        kmh = fabsf(kmh);
        TestWorld tw;
        tw.build(25);
        sb::Car c;
        DoorRun r;
        initCar(c, d, sb::v3(offset ? -6.0f + 0.9f : 0.0f, base, -15), 0);
        run(c, tw.w, 2);
        sendOff(c, d, sb::v3(0, 0, -kmh / 3.6f));
        for (int fr = 0; fr < 1440 && !c.dead; ++fr) {
            sb::step(c, tw.w, 1.0f / 240);
            r.take(c, doors);
        }
        printf("doors: %.0f km/h into a wall%s: %d unlatched, hinge groups gone %d, %s (the car's up %.2f)\n", kmh, offset ? " (40 percent offset)" : "",
               r.unlatched, r.hingesGone, doorList(doors, r).c_str(), c.up.y);
        if (kmh == 50 && !offset) CHECK(r.unlatched == 0 && !r.dead, "a 50 km/h wall crash leaves every door shut: %d unlatched", r.unlatched);
        if (kmh == 80 && !offset) wall80 = r;
        // v98: a car that has rolled over hangs its open doors' weight on their straps on top of the crash (the
        // Pessima since its front doors turn about their true hinge line: on its roof after 100 km/h, a door at 80
        // degrees): held as a door flung at 24 m/s is (section 4)
        const float strapMost = c.up.y > 0.5f ? 78.0f : 85.0f;
        CHECK(!r.dead && r.hingesGone == 0 && widest(r) < strapMost, "%.0f km/h into a wall: the doors stay on their hinges, within their straps: widest %.1f deg (the car's up %.2f)",
              kmh, widest(r), c.up.y);
        if (c.up.y > 0.5f) CHECK(inmost(r) > -3.0f, "%.0f km/h into a wall: no door goes inside its frame: %.1f deg", kmh, inmost(r));
        sb::carFree(c);
    }
    CHECK(side50.unlatched + wall80.unlatched > 0, "a hard hit opens a door: %d at 50 km/h into the driver's door, %d at 80 km/h into a wall",
          side50.unlatched, wall80.unlatched);
}

int main(int argc, char** argv) {
    if (getenv("SB_DOORS") && argc > 1) {  // v97: the door checks alone (tuning)
        std::vector<uint8_t> data;
        sb::Def d;
        if (!loadCar(argv[1], d, data)) return 1;
        testDoors(d);
        sb::defFree(d);
        if (gFail) { printf("%d check(s) failed\n", gFail); return 1; }
        printf("softbody doors: all checks passed\n");
        return 0;
    }
    if (getenv("SB_SNAG") && argc > 1) {
        snagProbe(argv[1], getenv("SB_SNAG"));
        return 0;
    }
    if (getenv("SB_POLE") && argc > 1) {  // v94: the pole and snag checks alone (tuning)
        std::vector<uint8_t> data;
        sb::Def d;
        if (!loadCar(argv[1], d, data)) return 1;
        testPole(d);
        testSnag(d);
        sb::defFree(d);
        if (gFail) { printf("%d check(s) failed\n", gFail); return 1; }
        printf("softbody poles: all checks passed\n");
        return 0;
    }
    if (getenv("SB_CRASH_SWEEP") && argc > 1) {
        crashSweep(argv[1], getenv("SB_CRASH_SWEEP"), getenv("SB_DAMAGE") ? (float)atof(getenv("SB_DAMAGE")) : sb::kDamageNormal);
        return 0;
    }
    if (getenv("SB_GRID") && argc > 1) {
        replayGrid(argv[1], getenv("SB_GRID"), getenv("SB_AT") ? getenv("SB_AT") : "0 0 0 0");
        return gFail ? 1 : 0;
    }
    testDihedral();
    testBox();
    testLampRules();
    {
        Blob b;
        sb::Def d;
        buildBox(b, d, 1.5e4f);
        testMap(d, 0.03f);
    }
    if (argc > 1) testReal(argv[1], argc > 2 ? argv[2] : nullptr);
    if (gFail) { printf("%d check(s) failed\n", gFail); return 1; }
    printf("softbody: all checks passed\n");
    return 0;
}
