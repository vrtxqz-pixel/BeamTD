// native/sb_smooth.h: the softer crash creases (drawing only) on a synthetic panel car.
#include "../native/softbody.h"
#include "../native/sb_smooth.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

static int gFails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); ++gFails; } else { printf("PASS "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// A crowned 9 x 9 panel (a bonnet: y = 0.5 - 0.4 x^2 - 0.2 z^2, 0.15 m apart) with its edges and both
// diagonals as beams, a node 0.3 m above its middle for the frame's up, one wheel on two corner nodes.
static const int G = 9;
static int at(int xi, int zi) { return zi * G + xi; }
static const int kTop = G * G, kHubA = G * G + 1, kHubB = G * G + 2;
struct Panel {
    std::vector<sb::NodeDef> nodes;
    std::vector<sb::BeamDef> beams;
    std::vector<sb::WheelDef> wheels;
    sb::Def d;
    void build() {
        for (int zi = 0; zi < G; ++zi)
            for (int xi = 0; xi < G; ++xi) {
                sb::NodeDef n = {};
                float x = (xi - 4) * 0.15f, z = (zi - 4) * 0.15f;
                n.pos[0] = x; n.pos[1] = 0.5f - 0.4f * x * x - 0.2f * z * z; n.pos[2] = z;
                n.mass = 5; n.fric = 0.6f; n.flags = 1;
                nodes.push_back(n);
            }
        sb::NodeDef top = nodes[at(4, 4)];
        top.pos[1] += 0.3f;
        nodes.push_back(top);
        for (int k = 0; k < 2; ++k) {  // the hub pair beside the corner (0, 0)
            sb::NodeDef h = nodes[at(0, 0)];
            h.pos[0] -= 0.1f + 0.15f * k;
            nodes.push_back(h);
        }
        auto beam = [&](int a, int c) {
            sb::BeamDef e = {};
            e.a = (uint16_t)a; e.b = (uint16_t)c; e.type = sb::B_NORMAL; e.group = sb::kNoGroup;
            e.k = 1e6f; e.c = 300; e.deform = 1e4f; e.strength = 1e30f; e.precomp = 1; e.longB = 1e30f; e.shortB = 1;
            e.limK = 1; e.limC = 1; e.cReb = 300; e.limCReb = 1; e.defLim = 1e30f; e.defLimExp = 1e30f;
            beams.push_back(e);
        };
        for (int zi = 0; zi < G; ++zi)
            for (int xi = 0; xi < G; ++xi) {
                if (xi + 1 < G) beam(at(xi, zi), at(xi + 1, zi));
                if (zi + 1 < G) beam(at(xi, zi), at(xi, zi + 1));
                if (xi + 1 < G && zi + 1 < G) { beam(at(xi, zi), at(xi + 1, zi + 1)); beam(at(xi + 1, zi), at(xi, zi + 1)); }
            }
        for (int k = 0; k < 4; ++k) beam(kTop, at(3 + 2 * (k & 1), 3 + 2 * (k >> 1)));
        beam(kHubA, at(0, 0)); beam(kHubA, at(0, 1)); beam(kHubA, at(1, 0));
        beam(kHubB, kHubA); beam(kHubB, at(0, 0)); beam(kHubB, at(0, 1));
        sb::WheelDef wd = {};
        wd.n1 = (int16_t)kHubA; wd.n2 = (int16_t)kHubB; wd.arm = -1; wd.radius = 0.3f; wd.width = 0.2f;
        wd.fric = 1; wd.slideFric = 1; wd.mass = 10; wd.psi = 30; wd.shape = -1;
        wheels.push_back(wd);
        d = sb::Def();
        snprintf(d.name, sizeof d.name, "panel");
        d.nNodes = (int)nodes.size(); d.nBeams = (int)beams.size(); d.nWheels = 1;
        d.nodes = nodes.data(); d.beams = beams.data(); d.wheels = wheels.data();
        d.ref[0] = at(4, 4); d.ref[1] = at(4, 5); d.ref[2] = at(3, 4); d.ref[3] = kTop;  // ref, back (+z), left (-x), up
        d.nGears = 2;
    }
};

static sb::V3 P(const sb::Car& c, int i) { return sb::v3(c.x[i], c.y[i], c.z[i]); }
static void setP(sb::Car& c, int i, sb::V3 p) { c.x[i] = p.x; c.y[i] = p.y; c.z[i] = p.z; }
// beams at node i (or all) take their current length as their rest length: bent for good
static void bend(sb::Car& c, int node) {
    const sb::Def& d = *c.d;
    for (int b = 0; b < d.nBeams; ++b)
        if (node < 0 || d.beams[b].a == node || d.beams[b].b == node)
            c.L0[b] = sb::len(P(c, d.beams[b].b) - P(c, d.beams[b].a));
}
// a rotation applied to every node about the car's middle (roll, pitch and yaw at once)
static void turn(sb::Car& c, float ax, float ay, float az) {
    sb::V3 o = P(c, at(4, 4));
    for (int i = 0; i < c.n; ++i) {
        sb::V3 p = P(c, i) - o;
        float y1 = p.y * cosf(ax) - p.z * sinf(ax), z1 = p.y * sinf(ax) + p.z * cosf(ax);
        p.y = y1, p.z = z1;
        float x2 = p.x * cosf(ay) + p.z * sinf(ay), z2 = -p.x * sinf(ay) + p.z * cosf(ay);
        p.x = x2, p.z = z2;
        float x3 = p.x * cosf(az) - p.y * sinf(az), y3 = p.x * sinf(az) + p.y * cosf(az);
        p.x = x3, p.y = y3;
        setP(c, i, o + p);
    }
}
struct Run {
    std::vector<float> before, after;
    int moved = 0;
};
static Run smoothed(const sbs::Graph& g, sb::Car& c, sbs::Scratch& s) {
    sb::updateFrame(c);
    Run r;
    r.before.resize((size_t)sb::renderNodeCount(*c.d) * 4);
    sb::renderNodes(c, r.before.data());
    r.after = r.before;
    r.moved = sbs::smooth(g, c, r.after.data(), s);
    return r;
}
static sb::V3 rp(const std::vector<float>& rn, int i) { return sb::v3(rn[4 * i], rn[4 * i + 1], rn[4 * i + 2]); }
static float maxMove(const Run& r, int from, int to) {
    float m = 0;
    for (int i = from; i < to; ++i) m = fmaxf(m, sb::len(rp(r.after, i) - rp(r.before, i)));
    return m;
}
// how far node i lies off the plane its four grid neighbours span (along the panel's up)
static float offPlane(const std::vector<float>& rn, int xi, int zi, sb::V3 up) {
    sb::V3 m = (rp(rn, at(xi - 1, zi)) + rp(rn, at(xi + 1, zi)) + rp(rn, at(xi, zi - 1)) + rp(rn, at(xi, zi + 1))) * 0.25f;
    return sb::dot(rp(rn, at(xi, zi)) - m, up);
}

int main() {
    Panel pn;
    pn.build();
    sbs::Graph g;
    CHECK(sbs::graphBuild(g, pn.d), "graph built: %d nodes", g.n);
    sbs::Scratch s;
    const int n = pn.d.nNodes;

    {   // placed, turned and moved, never bent: nothing changes
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(5, 1, -3), 0.8f);
        turn(c, 0.3f, -0.5f, 0.2f);
        Run r = smoothed(g, c, s);
        CHECK(r.moved == 0 && r.after == r.before, "a car that never bent is drawn as the physics has it (%d moved)", r.moved);
        setP(c, at(4, 4), P(c, at(4, 4)) - c.up * 0.05f);  // pressed in elastically: the beams keep their rest lengths
        r = smoothed(g, c, s);
        CHECK(r.moved == 0 && r.after == r.before, "an elastic dent (suspension, a bounce) is not smoothed (%d moved)", r.moved);
        sb::carFree(c);
    }
    {   // every beam bent for good but the panel in its rest shape, turned every way: the rest shape is where it belongs
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(-2, 0.4f, 7), -1.1f);
        turn(c, -0.4f, 0.9f, 0.35f);
        bend(c, -1);
        for (int b = 0; b < pn.d.nBeams; ++b) c.L0[b] *= 1.08f;  // as if every beam had flowed 8 %
        Run r = smoothed(g, c, s);
        CHECK(r.moved > 0 && maxMove(r, 0, n) < 0.002f, "fully bent, in its rest shape, turned: moved %.4f m at most (the frame turns the rest shape right)", maxMove(r, 0, n));
        sb::carFree(c);
    }
    {   // a spike: the middle node driven 12 cm in, its beams bent for good
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(1, 0.3f, 2), 0.6f);
        turn(c, 0.2f, 0.0f, -0.3f);
        sb::updateFrame(c);
        const sb::V3 up = c.up;
        const float rest = offPlane([&] { std::vector<float> rn((size_t)sb::renderNodeCount(pn.d) * 4); sb::renderNodes(c, rn.data()); return rn; }(), 4, 4, up);
        setP(c, at(4, 4), P(c, at(4, 4)) - up * 0.12f);
        bend(c, at(4, 4));
        Run r = smoothed(g, c, s);
        float before = rest - offPlane(r.before, 4, 4, up), after = rest - offPlane(r.after, 4, 4, up);
        printf("     spike: %.3f m deep before, %.3f m after; %d nodes moved\n", before, after, r.moved);
        CHECK(before > 0.11f && after < before * 0.5f, "a spike softens to under half its depth: %.3f -> %.3f m", before, after);
        float far = 0;
        for (int zi = 0; zi < G; ++zi)
            for (int xi = 0; xi < G; ++xi)
                if (abs(xi - 4) > 1 || abs(zi - 4) > 1) far = fmaxf(far, sb::len(rp(r.after, at(xi, zi)) - rp(r.before, at(xi, zi))));
        CHECK(far == 0.0f, "nodes whose beams did not bend stay put: %.5f m", far);
        sb::carFree(c);
    }
    {   // a broad dent (a pole into the bonnet): 3 rings around the middle pushed in up to 10 cm, all bent
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(0, 0.3f, 0), 0.0f);
        sb::updateFrame(c);
        const sb::V3 up = c.up;
        std::vector<float> rest((size_t)sb::renderNodeCount(pn.d) * 4);
        sb::renderNodes(c, rest.data());
        for (int zi = 0; zi < G; ++zi)
            for (int xi = 0; xi < G; ++xi) {
                float r2 = sqrtf((float)((xi - 4) * (xi - 4) + (zi - 4) * (zi - 4))) / 3.5f;
                if (r2 < 1) setP(c, at(xi, zi), P(c, at(xi, zi)) - up * (0.10f * 0.5f * (1 + cosf(3.14159f * r2))));
            }
        bend(c, -1);
        Run r = smoothed(g, c, s);
        float depth0 = sb::dot(rp(rest, at(4, 4)) - rp(r.before, at(4, 4)), up), depth1 = sb::dot(rp(rest, at(4, 4)) - rp(r.after, at(4, 4)), up);
        float sum0 = 0, sum1 = 0;
        for (int i = 0; i < G * G; ++i) {
            sum0 += sb::dot(rp(rest, i) - rp(r.before, i), up);
            sum1 += sb::dot(rp(rest, i) - rp(r.after, i), up);
        }
        printf("     dent: middle %.3f -> %.3f m, total %.3f -> %.3f\n", depth0, depth1, sum0, sum1);
        CHECK(depth1 > depth0 * 0.8f && fabsf(sum1 - sum0) < 0.2f * sum0, "a broad dent stays: middle %.3f -> %.3f m, total %.2f -> %.2f", depth0, depth1, sum0, sum1);
        sb::carFree(c);
    }
    {   // the wheel's hub nodes never move, bent or not
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(0, 0.3f, 0), 0.3f);
        setP(c, kHubA, P(c, kHubA) + sb::v3(0.05f, -0.07f, 0.02f));
        setP(c, at(0, 0), P(c, at(0, 0)) + sb::v3(0.0f, -0.09f, 0.0f));
        bend(c, kHubA);
        bend(c, at(0, 0));
        Run r = smoothed(g, c, s);
        CHECK(r.moved > 0 && sb::len(rp(r.after, kHubA) - rp(r.before, kHubA)) == 0 && sb::len(rp(r.after, kHubB) - rp(r.before, kHubB)) == 0,
              "the hubs stay where the physics has them (the wheels hang from them): %d others moved", r.moved);
        for (int i = n; i < sb::renderNodeCount(pn.d); ++i)
            CHECK(rp(r.after, i).x == rp(r.before, i).x && rp(r.after, i).y == rp(r.before, i).y, "wheel pseudo-node %d untouched", i);
        sb::carFree(c);
    }
    {   // torn in two along x = 0: the right half 10 cm lower, the beams across broken: the tear stays open
        sb::Car c;
        sb::carInit(c, pn.d, sb::v3(0, 0.3f, 0), 0.0f);
        sb::updateFrame(c);
        const sb::V3 up = c.up;
        for (int zi = 0; zi < G; ++zi)
            for (int xi = 5; xi < G; ++xi) setP(c, at(xi, zi), P(c, at(xi, zi)) - up * 0.10f);
        for (int b = 0; b < pn.d.nBeams; ++b) {
            int a = pn.d.beams[b].a, e = pn.d.beams[b].b;
            if (a >= G * G || e >= G * G) continue;
            bool across = (a % G <= 4) != (e % G <= 4);
            if (across) c.broken[b] = 1;
        }
        Run r = smoothed(g, c, s);
        float gap = 0;
        for (int zi = 1; zi < G - 1; ++zi) gap += sb::dot(rp(r.after, at(4, zi)) - rp(r.after, at(5, zi)), up);
        gap /= (G - 2);
        printf("     tear: the halves %.3f m apart after smoothing (0.100 + the crown before)\n", gap);
        CHECK(gap > 0.08f, "a tear is not pulled shut: %.3f m", gap);
        bool finite = true;
        for (float v : r.after) finite = finite && v == v && fabsf(v) < 1e6f;
        CHECK(finite, "every node finite");
        sb::carFree(c);
    }
    sbs::scratchFree(s);
    sbs::graphFree(g);
    printf("%s: %d failed\n", gFails ? "FAILED" : "OK", gFails);
    return gFails ? 1 : 0;
}
