// Desktop checks of native/grab.h: touch and hold, the screen maths, and the pull and turn
// on a stand-in rigid body laid out like the engine's (the real engine: shim_run).
//   c++ -std=c++17 -Wall -Wextra -Werror -o test_grab tools/test_grab.cpp && ./test_grab
#include <stdio.h>
#include <stdlib.h>

#include "../native/grab.h"

using car::Q;
using car::V3;

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

// One body: scene BodyInstance (pose) and PhysicsBody (centre, velocities, mass), reached
// through the same vectors and offsets as the engine's.
struct Fake {
    alignas(16) char scene[0x200] = {};
    alignas(16) char phys[0x100] = {};
    alignas(16) char body[car::kBodySz] = {};
    alignas(16) char pb[car::kPbSz] = {};
    int slot = 0;
    float m = 10, inertia = 1;  // kg, kg m^2 (a sphere-like body)
    float maxJ = 0;             // largest single push seen (probes excluded: taken back at once)
    Fake() {
        char* sb[2] = {body, body + car::kBodySz};
        memcpy(scene + car::kSdBodies, sb, sizeof sb);
        char* pv[2] = {pb, pb + car::kPbSz};
        memcpy(phys, pv, sizeof pv);
        int* sv[2] = {&slot, &slot + 1};
        memcpy(phys + car::kPhSlots, sv, sizeof sv);
        pb[gb::kPbDynamic] = 1;
        setMass(10, 1);
        Q q = {0, 0, 0, 1};
        memcpy(body + 0xc, &q, 16);
    }
    void setMass(float mass, float inr) { m = mass; inertia = inr; float inv = 1 / mass; memcpy(pb + car::kPbInvMass, &inv, 4); }
    V3 pos() const { return car::rd3(body); }
    Q rot() const { return car::rdq(body + 0xc); }
    V3 vel() const { return car::rd3(pb + car::kPbVel); }
    V3 ang() const { return car::rd3(pb + car::kPbAng); }
    void put(V3 p) { memcpy(body, &p, 12); memcpy(pb + car::kPbPos, &p, 12); }
    // The engine's step: gravity, a floor at y = 0 with friction (a dragged body slides on it), integration.
    void stepPhys(float dt, bool floor) {
        V3 v = vel(), w = ang(), p = pos();
        v.y -= car::kGravity * dt;
        p = car::add(p, car::scl(v, dt));
        if (floor && p.y < 0.5f) {  // resting on the floor (centre 0.5 m up)
            p.y = 0.5f;
            if (v.y < 0) v.y = 0;
            float slow = 0.6f * car::kGravity * dt, s = hypotf(v.x, v.z);
            float k = s > slow ? (s - slow) / s : 0;
            v.x *= k; v.z *= k;
        }
        Q q = rot();
        Q dq = {w.x * dt * 0.5f, w.y * dt * 0.5f, w.z * dt * 0.5f, 0};
        dq = car::qmul(dq, q);
        q = car::qnorm(Q{q.x + dq.x, q.y + dq.y, q.z + dq.z, q.w + dq.w});
        memcpy(pb + car::kPbVel, &v, 12);
        put(p);
        memcpy(body + 0xc, &q, 16);
    }
};
static Fake* gF;
static V3 fVelAt(const void*, int, const V3* at) { return car::add(gF->vel(), car::cross(gF->ang(), car::sub(*at, gF->pos()))); }
static void fImpulse(void*, const void*, int, const V3* at, const V3* j, float) {
    V3 v = car::add(gF->vel(), car::scl(*j, 1 / gF->m));
    V3 w = car::add(gF->ang(), car::scl(car::cross(car::sub(*at, gF->pos()), *j), 1 / gF->inertia));
    memcpy(gF->pb + car::kPbVel, &v, 12);
    memcpy(gF->pb + car::kPbAng, &w, 12);
}
static void fWake(void*, int) {}

// Net of the pushes one grab step gives (probes cancel), recorded per step.
static V3 gNet;
static void fImpulseRec(void* p, const void* s, int b, const V3* at, const V3* j, float d) { gNet = car::add(gNet, *j); fImpulse(p, s, b, at, j, d); }

static gb::View view(V3 eye, float yaw, float pitch) {
    gb::View v;
    v.eye = eye;
    v.fwd = car::v3(-sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch));
    v.right = car::unit(car::cross(v.fwd, car::v3(0, 1, 0)));
    v.up = car::cross(v.right, v.fwd);
    v.hfovDeg = 70;
    v.aspect = 2.2f;
    return v;
}

int main() {
    // ---- touch and hold ----
    {
        gb::Presses p;
        p.down(7, 1500, 600, 10.0f);
        CHECK(p.due(10.3f) < 0, "not yet at 0.30 s");
        CHECK(p.due(10.36f) == 0, "due after 0.35 s");
        p.p[0].tried = true;
        CHECK(p.due(11.0f) < 0, "one try per press");
        p.down(8, 1600, 500, 11.0f);
        p.move(8, 1610, 505, 20);
        CHECK(p.due(11.4f) == 1, "a small wobble still grabs");
        p.move(8, 1640, 500, 20);
        CHECK(p.due(11.5f) < 0, "a drag is a look, not a grab");
        p.up(7);
        CHECK(p.n == 1 && p.p[0].id == 8, "a lifted finger is forgotten");
        p.down(8, 0, 0, 12.0f);
        CHECK(p.n == 1, "the same finger is not added twice");
    }
    // ---- screen maths ----
    {
        V3 c = gb::screenToCam(0.5f, 0.5f, 70, 2.2f);
        CHECK(fabsf(c.x) < 1e-6f && fabsf(c.y) < 1e-6f && fabsf(c.z - 1) < 1e-6f, "the centre is straight ahead");
        float pts[4][2] = {{0.1f, 0.2f}, {0.9f, 0.85f}, {0.6f, 0.4f}, {0.5f, 0.95f}};
        for (auto& s : pts) {
            float x, y;
            V3 d = gb::screenToCam(s[0], s[1], 70, 2.2f);
            CHECK(gb::camToScreen(d, 70, 2.2f, &x, &y) && fabsf(x - s[0]) < 1e-4f && fabsf(y - s[1]) < 1e-4f, "round trip %.2f %.2f", s[0], s[1]);
        }
        V3 r = gb::screenToCam(1.0f, 0.5f, 90, 2.0f);
        CHECK(fabsf(r.x / r.z - 1.0f) < 1e-4f, "the right edge is half the horizontal FOV out");
        gb::View v = view(car::v3(0, 0, 0), 0.7f, -0.3f);
        V3 w = car::unit(car::v3(0.3f, -0.2f, -1.0f));
        V3 back = gb::toWorld(v, gb::toCam(v, w));
        CHECK(car::length(car::sub(back, w)) < 1e-5f, "camera frame round trip");
    }
    car::Api api = {};
    api.velAt = fVelAt;
    api.impulse = fImpulseRec;
    api.wake = fWake;
    // ---- a pure turn ----
    {
        Fake f;
        gF = &f;
        f.put(car::v3(1, 2, 3));
        gNet = car::v3(0, 0, 0);
        V3 L = car::v3(0.3f, -2.0f, 0.5f);
        gb::couple(api, f.phys, f.scene, 0, f.pos(), L);
        CHECK(car::length(gNet) < 1e-5f, "a couple pushes nowhere");
        CHECK(car::length(car::sub(f.ang(), car::scl(L, 1 / f.inertia))) < 1e-4f, "a couple turns by L");
    }
    // ---- lifting a light object: it comes to where it is held and turns with the view ----
    {
        Fake f;
        gF = &f;
        f.setMass(20, 0.8f);
        f.put(car::v3(0, 0.5f, -2));
        gb::View v = view(car::v3(0, 1.6f, 0), 0, -0.3f);
        gb::Grab g;
        gb::start(g, f.scene, 0, 20, false, f.pos(), v, 3);
        V3 hold = gb::holdPoint(g, v);
        CHECK(car::length(car::sub(hold, f.pos())) < 1e-4f, "held where it was grabbed");
        // Look up 0.4 rad and turn 90 degrees: it follows.
        float worst = 0;
        for (int i = 0; i < 120; ++i) {
            float t = fminf(1.0f, i / 30.0f);
            v = view(v.eye, 1.5708f * t, -0.3f + 0.4f * t);
            gNet = car::v3(0, 0, 0);
            CHECK(gb::step(g, api, f.phys, f.scene, 1 / 60.0f, v), "still held");
            worst = fmaxf(worst, car::length(gNet));
            f.stepPhys(1 / 60.0f, true);
        }
        float off = car::length(car::sub(gb::grabPoint(g, f.scene), gb::holdPoint(g, v)));
        Q want = car::qmul(car::qaxis(car::v3(0, 1, 0), 1.5708f), Q{0, 0, 0, 1});
        Q q = f.rot();
        float turned = 2 * acosf(fminf(1.0f, fabsf(q.x * want.x + q.y * want.y + q.z * want.z + q.w * want.w)));
        printf("light (20 kg): %.3f m from the hold point after 2 s, %.1f deg from its held angle, largest push %.1f N s\n", off, turned * 57.3f, worst);
        CHECK(off < 0.05f, "a light object sits where it is held (%.3f m)", off);
        CHECK(turned < 0.1f, "it turned with the view (%.2f rad off)", turned);
        CHECK(worst <= gb::kForce / 60.0f * 1.001f, "no push over the grab's strength");
        // Throw: out along the hold line.
        gb::throwIt(g, api, f.phys, f.scene, v);
        V3 dir = car::unit(gb::toWorld(v, g.dirCam));
        float along = car::dot(f.vel(), dir);
        CHECK(along > gb::kThrowSpeed * 0.8f, "thrown at about %.0f m/s (%.1f)", gb::kThrowSpeed, along);
    }
    // ---- too heavy to lift (900 kg): it stays on the floor but drags ----
    {
        Fake f;
        gF = &f;
        f.setMass(900, 180);
        f.put(car::v3(0, 0.5f, -2));
        gb::View v = view(car::v3(0, 1.6f, 0), 0, -0.4f);
        gb::Grab g;
        gb::start(g, f.scene, 0, 900, false, f.pos(), v, 3);
        CHECK(!g.lifts(), "900 kg is dragged");
        float worst = 0;
        V3 p0 = f.pos();
        float rose = 0;
        for (int i = 0; i < 240; ++i) {
            if (i < 60) v.eye.y = 1.6f + fminf(1.0f, i / 30.0f) * 0.5f;  // first try to lift it
            else v.eye.z += 1.0f / 60.0f;                                 // then walk back 1 m/s
            gNet = car::v3(0, 0, 0);
            if (!gb::step(g, api, f.phys, f.scene, 1 / 60.0f, v)) break;
            worst = fmaxf(worst, car::length(gNet));
            f.stepPhys(1 / 60.0f, true);
            rose = fmaxf(rose, f.pos().y - p0.y);
        }
        V3 p1 = f.pos();
        printf("heavy (900 kg): rose %.3f m, dragged %.2f m in 3 s, largest push %.1f N s\n", rose, p1.z - p0.z, worst);
        CHECK(rose < 0.01f, "too heavy to lift");
        CHECK(p1.z - p0.z > 0.5f, "but it drags along the floor");
        CHECK(worst <= gb::kForce / 60.0f * 1.001f, "no push over the grab's strength");
    }
    // ---- let go when stuck far behind ----
    {
        Fake f;
        gF = &f;
        f.put(car::v3(0, 0.5f, -2));
        gb::View v = view(car::v3(0, 1.6f, 0), 0, -0.3f);
        gb::Grab g;
        gb::start(g, f.scene, 0, 10, false, f.pos(), v, 3);
        v.eye.z += gb::kBreak + 1.0f;
        CHECK(!gb::step(g, api, f.phys, f.scene, 1 / 60.0f, v), "lets go when far from where it is held");
        f.pb[gb::kPbDynamic] = 0;
        gb::start(g, f.scene, 0, 10, false, f.pos(), view(car::v3(0, 1.6f, 0), 0, -0.3f), 3);
        CHECK(!gb::step(g, api, f.phys, f.scene, 1 / 60.0f, view(car::v3(0, 1.6f, 0), 0, -0.3f)), "lets go of a body that became fixed");
        CHECK(gb::walkScale(g) < 1.0f && gb::walkScale(gb::Grab()) == 1.0f, "walking slows only with a load");
    }
    if (failures) { printf("%d grab check(s) failed\n", failures); return 1; }
    printf("grab checks passed\n");
    return 0;
}
