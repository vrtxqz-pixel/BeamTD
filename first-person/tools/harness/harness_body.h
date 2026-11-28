// Engine test: the real engine library, the test map, native/car.h.
#include "../../native/spawn.h"

static void* sym(void* h, const char* n) {
    void* p = dlsym(h, n);
    if (!p) { fprintf(stderr, "harness: missing %s\n", n); exit(2); }
    return p;
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static void* gScene;
static void* gPhys;
static StepFn eStep;
static car::World gW;

// One physics frame the way the game runs it (the shim calls car::substep from
// its Physics::prepareWheels hook; with 1/60 s frames there is one substep).
static void frame(void) {
    car::substep(gW, gScene, gPhys, 1.0f / 60);
    eStep(gPhys, gScene, 1.0f / 60);
    if (!getenv("NOVIS")) car::visuals(gW, gScene);
}
static void frames(int n) { for (int i = 0; i < n; ++i) frame(); }

static car::V3 cpos(int ci) { return car::chassisPos(gScene, gW.cars[ci]); }
static float cyaw(int ci) {
    car::V3 f = car::rot(car::chassisQ(gScene, gW.cars[ci]), car::v3(0, 0, -1));
    return atan2f(-f.x, -f.z);
}
static float cup(int ci) { return car::rot(car::chassisQ(gScene, gW.cars[ci]), car::v3(0, 1, 0)).y; }


// Ground height at (x, z) by a ray from high up, NAN if none.
static float groundY(float x, float z) {
    car::V3 o = car::v3(x, 60, z), d = car::v3(0, -1, 0);
    unsigned char hit[256];
    memset(hit, 0, sizeof hit);
    *(int*)hit = -1;
    if (!gW.api.ray(gScene, &o, &d, 120, hit)) return NAN;
    float dist;
    memcpy(&dist, hit + 4, 4);
    return 60 - dist;
}
// Put car ci at p (ground point) facing yaw, at rest.
static void place(int ci, car::V3 ground, float yaw) {
    car::Car& c = gW.cars[ci];
    char* cb = car::body(gScene, c.chassis);
    char* cp = car::physBody(gPhys, c.chassis);
    float lowest = 0;
    for (int k = 0; k < c.n; ++k) lowest = fminf(lowest, c.w[k].local.y - c.w[k].radius);
    car::V3 p = car::v3(ground.x, ground.y - lowest + 0.05f, ground.z);
    car::Q q = car::qaxis(car::v3(0, 1, 0), yaw);
    memcpy(cb, &p, 12); memcpy(cb + 0xc, &q, 16);
    memcpy(cp + car::kPbPos, &p, 12); memcpy(cp + car::kPbQ, &q, 16);
    memset(cp + car::kPbVel, 0, 24);
    gW.api.wake(gPhys, c.chassis);
}
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: harness <engine.so> <assets>\n"); return 2; }
    gAssets = argv[2];
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "harness: dlopen: %s\n", dlerror()); return 2; }
    eNew = (void* (*)(size_t))sym(h, "_Znwm");
    ParseFn parse = (ParseFn)sym(h, "_ZN9SceneFile5parseERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEER10SceneStatsP9SceneData");
    BuildFn build = (BuildFn)sym(h, "_ZN7Physics5buildER9SceneData");
    eStep = (StepFn)sym(h, "_ZN7Physics4stepER9SceneDataf");
    gW.api.ray = (int (*)(const void*, const car::V3*, const car::V3*, float, void*))sym(h, "_Z12raycastSceneRK9SceneDataRK4Vec3S4_fR6RayHit");
    gW.api.velAt = (car::V3 (*)(const void*, int, const car::V3*))sym(h, "_ZNK7Physics10velocityAtEiRK4Vec3");
    gW.api.impulse = (void (*)(void*, const void*, int, const car::V3*, const car::V3*, float))sym(h, "_ZN7Physics12applyImpulseERK9SceneDataiRK4Vec3S5_f");
    gW.api.wake = (void (*)(void*, int))sym(h, "_ZN7Physics8wakeBodyEi");
    gW.api.gridBuild = (void (*)(void*, const void*, float))sym(h, "_ZN9ShapeGrid5buildERK9SceneDataf");
    gScene = calloc(1, 1 << 16);
    void* stats = calloc(1, 1 << 16);
    gPhys = calloc(1, 1 << 20);
    NdkString path = ndkString("bin/test.bin");
    CHECK(parse(&path, stats, gScene), "test map parses");
    build(gPhys, gScene);
    frames(5);
    if (getenv("NOJOINTS")) ((void (*)(bool))sym(h, "_ZN7Physics16setJointsEnabledEb"))(false);

    // Where the pickup's front-left wheel is parked, before init.
    car::V3 ghostAt = car::v3(0, 0, 0);
    {
        car::Span wv = car::span(gScene, car::kSdWheels);
        for (size_t i = 0; i < wv.n(car::kWheelSz); ++i) {
            char* r = wv.b + i * car::kWheelSz;
            if (*(int*)(r + 0x6c) == 555) { ghostAt = car::rd3(car::body(gScene, *(int*)(r + 0x68))); break; }
        }
    }
    CHECK(car::init(gW, gScene, gPhys), "cars found");
    printf("cars: %d\n", gW.n);
    int pickup = -1, loader = -1;
    for (int i = 0; i < gW.n; ++i) {
        const car::Car& c = gW.cars[i];
        car::V3 p = cpos(i);
        printf("  car %d chassis %d wheels %d drivable %d mass %.0f radius %.2f at %.1f %.1f %.1f\n", i, c.chassis, c.n, c.drivable, c.mass, c.w[0].radius, p.x, p.y, p.z);
        if (c.chassis == 555) pickup = i;
        if (c.chassis == 548) loader = i;
    }
    CHECK(pickup >= 0 && loader >= 0, "pickup and loader found");
    if (pickup < 0 || loader < 0) return 1;

    if (getenv("LIFT")) {
        float lift = (float)atof(getenv("LIFT"));
        char* cb = car::body(gScene, 555);
        char* cp = car::physBody(gPhys, 555);
        ((float*)cb)[1] += lift;
        ((float*)(cp + 4))[1] += lift;
        gW.api.wake(gPhys, 555);
    }
    // Every car left parked for 20 s stays where it is (v24: 0.6-1.0 m of creep).
    {
        car::V3 s0[car::kMaxCars];
        for (int i = 0; i < gW.n; ++i) s0[i] = cpos(i);
        frames(1200);
        for (int i = 0; i < gW.n; ++i) {
            car::V3 p = cpos(i);
            float moved = hypotf(p.x - s0[i].x, p.z - s0[i].z);
            printf("parked 20 s: car %d moved %.3f m\n", i, moved);
            CHECK(moved < 0.1f, "parked car %d stays put (moved %.3f m)", i, moved);
        }
    }
    // Parked: settles on its wheels at about its original height, level, still.
    car::V3 p0 = cpos(pickup);
    frames(180);
    car::V3 p1 = cpos(pickup);
    printf("parked pickup: %.3f %.3f %.3f -> %.3f %.3f %.3f, up %.3f\n", p0.x, p0.y, p0.z, p1.x, p1.y, p1.z, cup(pickup));
    CHECK(fabsf(p1.y - p0.y) < 0.15f && fabsf(p1.x - p0.x) + fabsf(p1.z - p0.z) < 0.2f && cup(pickup) > 0.99f, "parked car rests on its wheels");
    car::Car& pc = gW.cars[pickup];
    for (int k = 0; k < pc.n; ++k) CHECK(pc.w[k].contact, "wheel %d on the ground", k);
    // Its wheels are drawn at the wheel positions, not left behind.
    {
        const char* wb = car::body(gScene, pc.w[0].body);
        car::V3 wp = car::rd3(wb);
        car::V3 expect = car::add(p1, car::rot(car::chassisQ(gScene, pc), pc.w[0].local));
        CHECK(car::length(car::sub(wp, expect)) < 0.2f, "wheel body follows the chassis (%.2f off)", car::length(car::sub(wp, expect)));
        // No wheel left in the collision grid at the parking spot: a sideways
        // ray at axle height through it hits no wheel.
        for (int side = -1; side <= 1; side += 2) {
            car::V3 o = car::add(ghostAt, car::v3(side * 2.5f, 0, 0)), d = car::v3(-side, 0, 0);
            unsigned char hit[256];
            memset(hit, 0, sizeof hit);
            *(int*)hit = -1;
            int ok = gW.api.ray(gScene, &o, &d, 5, hit);
            const char* s = ok ? car::shape(gScene, *(int*)hit) : nullptr;
            int b = s ? *(const int*)(s + car::kShBody) : -1;
            bool isWheel = false;
            for (int k = 0; k < pc.n; ++k) isWheel |= b == pc.w[k].body;
            CHECK(!isWheel, "no ghost wheel at the parking spot (ray from side %d hit body %d)", side, b);
        }
    }

    // The pickup is parked nose-in under a structure: reverse out first.
    pc.handbrake = false;
    pc.throttle = -1;
    car::V3 r0 = cpos(pickup);
    frames(150);
    car::V3 r1 = cpos(pickup);
    printf("reverse: moved %.2f m, speed %.1f\n", car::length(car::sub(r1, r0)), pc.speed);
    CHECK(car::length(car::sub(r1, r0)) > 2.5f && pc.speed < -1, "reverses out");
    // Turn around: reverse with the wheel turned, then forward.
    pc.steerIn = 1;
    float yr0 = cyaw(pickup);
    frames(150);
    printf("reverse turning: yaw %.2f -> %.2f\n", yr0, cyaw(pickup));
    CHECK(fabsf(cyaw(pickup) - yr0) > 0.3f, "turns while reversing");
    pc.steerIn = 0;
    pc.throttle = 0;
    pc.brake = true;
    frames(120);
    pc.brake = false;

    if (getenv("MAP")) {
        for (float z = -120; z <= 80; z += 5) {
            char line[128];
            int n = 0;
            for (float x = -100; x <= 100 && n < 120; x += 5) {
                float y = groundY(x, z);
                char ch = y != y ? ' ' : (y < 1.0f ? '~' : (y < 1.75f ? '.' : (y < 2.5f ? ':' : (y < 4 ? 'o' : (y < 8 ? 'O' : '#')))));
                line[n++] = ch;
            }
            line[n] = 0;
            printf("z %5.0f |%s|\n", z, line);
        }
    }
    // The rest on the open square west of the houses (x -45..-20, z -80..-50).
    float gy = groundY(-32, -50);
    printf("open square ground y %.2f\n", gy);
    place(pickup, car::v3(-32, gy, -50), 0);
    pc.throttle = 0; pc.steerIn = 0; pc.handbrake = true;
    frames(90);
    CHECK(cup(pickup) > 0.99f && pc.grounded, "placed upright on its wheels (up %.3f)", cup(pickup));
    pc.handbrake = false;

    // Drive: full throttle 2.5 s.
    pc.throttle = 1;
    car::V3 s0 = cpos(pickup);
    float yaw0 = cyaw(pickup);
    for (int i = 0; i < 150; ++i) {
        frame();
        if (i % 60 == 59) { car::V3 p = cpos(pickup); printf("  drive t %.0fs: pos %.2f %.2f %.2f speed %.1f up %.3f grounded %d\n", (i + 1) / 60.0, p.x, p.y, p.z, pc.speed, cup(pickup), pc.grounded); }
    }
    car::V3 s1 = cpos(pickup);
    float dist = car::length(car::sub(s1, s0));
    printf("drove %.1f m, speed %.1f m/s, yaw change %.3f\n", dist, pc.speed, cyaw(pickup) - yaw0);
    CHECK(dist > 8 && pc.speed > 5, "drives forward under throttle");
    CHECK(fabsf(cyaw(pickup) - yaw0) < 0.2f && cup(pickup) > 0.95f, "straight and upright");
    car::V3 fwd0 = car::v3(-sinf(yaw0), 0, -cosf(yaw0));
    CHECK(car::dot(car::sub(s1, s0), fwd0) > 0.8f * dist, "moved along its forward (-Z)");
    CHECK(fabsf(pc.w[0].spinRate) > 5, "wheels spin (%.1f rad/s)", pc.w[0].spinRate);

    // Steer right for 1.5 s.
    pc.steerIn = 1;
    float y1 = cyaw(pickup);
    frames(90);
    printf("steer right: yaw %.2f -> %.2f, up %.2f\n", y1, cyaw(pickup), cup(pickup));
    CHECK(cyaw(pickup) < y1 - 0.3f || cyaw(pickup) > y1 + 5.0f, "turns right");
    CHECK(cup(pickup) > 0.9f, "stays upright in the turn (up %.2f)", cup(pickup));
    pc.steerIn = 0;

    // Brake to a stop.
    pc.throttle = 0;
    pc.brake = true;
    frames(180);
    printf("brake: speed %.2f\n", pc.speed);
    CHECK(fabsf(pc.speed) < 0.5f, "brakes to a stop");
    pc.brake = false;
    pc.handbrake = true;
    frames(60);

    // Crash: west at full speed into the houses at x ~ -60 (z -60).
    // From the middle of the open square, find a direction with a clear run of
    // 20-50 m to a wall across the car's width, and charge at it.
    car::V3 from = car::v3(-32, groundY(-32, -64), -64);
    float bestYaw = 0, wallDist = 0;
    for (int k = 0; k < 24 && (!wallDist || getenv("LANES")); ++k) {
        float yaw = k * 6.2831853f / 24;
        car::V3 f = car::v3(-sinf(yaw), 0, -cosf(yaw)), r = car::v3(cosf(yaw), 0, -sinf(yaw));
        float lo = 1e9f, hi = -1e9f;
        bool ok = true;
        for (float off = -1.0f; off <= 1.0f && ok; off += 0.5f)
            for (float h = 0.45f; h <= 1.5f && ok; h += 0.35f) {
                car::V3 o = car::add(car::add(from, car::scl(r, off)), car::v3(0, h, 0));
                float d = car::castRay(gW, pc, gScene, o, f, 60);
                if (d < 0) { ok = false; break; }
                lo = fminf(lo, d); hi = fmaxf(hi, d);
            }
        if (getenv("LANES")) printf("  dir %2d yaw %3.0f ok %d lo %.1f hi %.1f\n", k, yaw * 57.3f, ok, lo, hi);
        if (ok && lo > 20 && lo < 50 && hi - lo < 4.5f && !wallDist) { bestYaw = yaw; wallDist = lo; }
    }
    CHECK(wallDist > 0, "a wall to crash into");
    int wallBody = -1;
    car::V3 wallPos0 = car::v3(0, 0, 0);
    {
        car::V3 f = car::v3(-sinf(bestYaw), 0, -cosf(bestYaw));
        car::V3 o = car::add(from, car::v3(0, 1.0f, 0));
        unsigned char hit[256];
        memset(hit, 0, sizeof hit);
        *(int*)hit = -1;
        gW.api.ray(gScene, &o, &f, 60, hit);
        const char* sh = car::shape(gScene, *(int*)hit);
        wallBody = sh ? *(const int*)(sh + car::kShBody) : -1;
        const char* wb = car::body(gScene, wallBody);
        if (wb) wallPos0 = car::rd3(wb);
        const float* bx = sh ? (const float*)(sh + car::kShAabb) : nullptr;
        printf("crash: wall is body %d dyn %d, shape box %.1f..%.1f x %.1f..%.1f y %.1f..%.1f z\n", wallBody, wb ? wb[0x34] : -1,
               bx ? bx[0] : 0, bx ? bx[3] : 0, bx ? bx[1] : 0, bx ? bx[4] : 0, bx ? bx[2] : 0, bx ? bx[5] : 0);
    }
    printf("crash: heading %.0f deg, wall %.1f m away\n", bestYaw * 57.3f, wallDist);
    place(pickup, from, bestYaw);
    pc.throttle = 0; pc.handbrake = true;
    frames(60);
    pc.handbrake = false;
    pc.throttle = 1;
    float peak = 0, maxCrash = 0;
    car::V3 crashAt = car::v3(0, 0, 0);
    for (int i = 0; i < 360; ++i) {
        car::substep(gW, gScene, gPhys, 1.0f / 60);
        eStep(gPhys, gScene, 1.0f / 60);
        car::visuals(gW, gScene);
        car::Crash cr[4];
        int nc = car::crashes(gW, gScene, gPhys, 1.0f / 60, cr, 4);
        for (int k = 0; k < nc; ++k)
            if (cr[k].car == pickup && cr[k].strength > maxCrash) { maxCrash = cr[k].strength; crashAt = cr[k].point; }
        peak = fmaxf(peak, pc.speed);
        if (getenv("CRASHTRACE") && peak > 10 && pc.speed < peak - 0.3f && i % 1 == 0) { car::V3 hv = car::rd3(car::physBody(gPhys, pc.chassis) + car::kPbVel); printf("  t %d speed %.2f horiz %.2f crashes %d\n", i, pc.speed, hypotf(hv.x, hv.z), nc); }
    }
    car::V3 cp = cpos(pickup);
    printf("crash: peak %.1f m/s, crash strength %.1f at %.2f %.2f %.2f, car now x %.2f speed %.2f\n", peak, maxCrash, crashAt.x, crashAt.y, crashAt.z, cp.x, pc.speed);
    CHECK(peak > 12 && maxCrash > 6, "a hard crash is detected");
    {
        const char* wb = car::body(gScene, wallBody);
        car::V3 wp = wb ? car::rd3(wb) : wallPos0;
        printf("crash: wall body moved %.2f m\n", car::length(car::sub(wp, wallPos0)));
    }
    car::V3 hd = car::v3(-sinf(bestYaw), 0, -cosf(bestYaw));
    float travelled = car::dot(car::sub(cp, from), hd);
    printf("crash: travelled %.1f m toward a wall %.1f m away\n", travelled, wallDist);
    // (The ray found the house's outer face; the car may get in through a door
    // and stop at an inner wall, but never through the 17 m house.)
    CHECK(travelled < wallDist + 8 && fabsf(pc.speed) < 3, "the house stops the car, no driving through it");
    CHECK(car::dot(car::sub(crashAt, cp), hd) > 1.5f, "crash point at the car's front");
    pc.throttle = 0;
    pc.handbrake = true;

    // Remote driver: the pickup follows a pose moving at 8 m/s across the square.
    {
        float gy3 = groundY(-30, -55);
        place(pickup, car::v3(-30, gy3, -55), 0);
        frames(30);
        car::V3 start = cpos(pickup);
        car::Q q0 = car::chassisQ(gScene, pc);
        pc.remote = true;
        pc.rQ = q0;
        pc.rVel = car::v3(0, 0, -8);
        float worst = 0;
        for (int i = 0; i < 150; ++i) {
            pc.rPos = car::add(start, car::v3(0, 0, -8.0f * (i + 1) / 60.0f));
            pc.rSteer = 0.2f;
            frame();
            if (i > 30) worst = fmaxf(worst, car::length(car::sub(cpos(pickup), pc.rPos)));
        }
        printf("remote follow: worst error %.2f m, travelled %.1f m, wheel spin %.1f rad/s, up %.2f\n", worst,
               car::length(car::sub(cpos(pickup), start)), pc.w[0].spinRate, cup(pickup));
        CHECK(worst < 0.5f && cup(pickup) > 0.95f, "a remote car follows its driver's pose");
        CHECK(fabsf(pc.w[0].spinRate) > 10 && fabsf(pc.steer - 0.2f) < 0.05f, "and its wheels spin and steer");
        // Far behind: it jumps there.
        pc.rPos = car::add(cpos(pickup), car::v3(0, 0, -20));
        pc.rVel = car::v3(0, 0, 0);
        frames(2);
        CHECK(car::length(car::sub(cpos(pickup), pc.rPos)) < 1.0f, "a far-off remote car jumps to its pose");
        pc.remote = false;
        pc.handbrake = true;
        frames(60);
        // Reach: the DRIVE prompt measures to the car's box.
        car::V3 side = car::add(cpos(pickup), car::rot(car::chassisQ(gScene, pc), car::v3(pc.boxHi.x + 1.0f, -0.5f, 0)));
        CHECK(car::nearest(gW, gScene, side, 2.0f) == pickup, "a player 1 m from the door can get in");
        car::V3 farAway = car::add(cpos(pickup), car::v3(0, 0, 10));
        CHECK(car::nearest(gW, gScene, farAway, 2.0f) != pickup, "not from 10 m away");
    }

    // Loader drives too.
    car::Car& lc = gW.cars[loader];
    lc.handbrake = false;
    lc.throttle = 1;
    car::V3 l0 = cpos(loader);
    frames(240);
    car::V3 l1 = cpos(loader);
    printf("loader: drove %.1f m, speed %.1f, up %.2f\n", car::length(car::sub(l1, l0)), lc.speed, cup(loader));
    CHECK(car::length(car::sub(l1, l0)) > 4 && cup(loader) > 0.9f, "loader drives");
    lc.throttle = 0;
    lc.handbrake = true;

    // The semi truck: its wheel rays start inside its own chassis voxels.
    for (int i = 0; i < gW.n; ++i) {
        if (gW.cars[i].chassis != 560) continue;
        car::Car& sc = gW.cars[i];
        sc.handbrake = false;
        sc.throttle = 1;
        car::V3 a0 = cpos(i);
        frames(120);
        car::V3 a1 = cpos(i);
        int touching = 0;
        for (int k = 0; k < sc.n; ++k) touching += sc.w[k].contact;
        printf("semi: drove %.1f m, %d of %d wheels on the ground, up %.2f\n", car::length(car::sub(a1, a0)), touching, sc.n, cup(i));
        CHECK(car::length(car::sub(a1, a0)) > 2.5f && touching >= 4 && cup(i) > 0.9f, "semi drives on its wheels");
        sc.throttle = 0;
        sc.handbrake = true;
    }

    // Spawning: a copy of the pickup in the open square, a new engine body on
    // its own wheels; it settles, drives, and leaves no ghost wheel behind.
    {
        gW.api.spawnDebris = (void (*)(void*, const void*, void*, void*))sym(h, "_Z17spawnDebrisBodiesR9SceneDataRKNSt6__ndk16vectorI11DebrisPieceNS1_9allocatorIS3_EEEERNS2_IiNS4_IiEEEESB_");
        gW.api.addBody = (void (*)(void*, const void*, int))sym(h, "_ZN7Physics7addBodyERK9SceneDatai");
        gW.api.voxScope = (void (*)(void*, const void*))sym(h, "_ZN10VoxelScopeC1ERK13ShapeInstance");
        gW.api.voxScopeEnd = (void (*)(void*))sym(h, "_ZN10VoxelScopeD1Ev");
        gW.api.freeMem = (void (*)(void*))sym(h, "_ZdlPv");
        static car::Spawner sp;
        car::snapTemplates(sp, gW, gScene);
        printf("spawn templates: %d\n", sp.n);
        int tp = -1;
        for (int i = 0; i < sp.n; ++i) if (sp.t[i].car == pickup) tp = i;
        CHECK(sp.n == 3 && tp >= 0, "templates: pickup, loader, semi cab");
        size_t bodies0 = car::span(gScene, car::kSdBodies).n(car::kBodySz);
        float gy = groundY(-32, -64);  // the open square, facing its 42 m clear run (bestYaw)
        float lowest = 0;
        for (int k = 0; k < pc.n; ++k) lowest = fminf(lowest, pc.w[k].local.y - pc.w[k].radius);
        car::V3 at = car::v3(-32, gy - lowest + 0.05f, -64);
        int newShapes[8], nNew = 0;
        int ci = car::spawnCar(sp, gW, gScene, gPhys, tp, at, bestYaw, newShapes, &nNew);
        size_t bodies1 = car::span(gScene, car::kSdBodies).n(car::kBodySz);
        printf("spawned car %d: %zu new bodies, %d new shapes, cars now %d\n", ci, bodies1 - bodies0, nNew, gW.n);
        CHECK(ci >= 0 && bodies1 - bodies0 == 5 && nNew == 5, "a pickup copy: chassis and 4 wheels");
        if (ci >= 0) {
            car::Car& sc = gW.cars[ci];
            frames(180);
            car::V3 p1 = cpos(ci);
            int touching = 0;
            for (int k = 0; k < sc.n; ++k) touching += sc.w[k].contact;
            printf("spawned pickup after 3 s: %.2f %.2f %.2f (placed %.2f %.2f %.2f), up %.3f, %d wheels on the ground\n", p1.x, p1.y, p1.z, at.x, at.y, at.z, cup(ci), touching);
            CHECK(car::length(car::sub(p1, at)) < 0.4f && cup(ci) > 0.98f && touching == sc.n, "the copy stands on its wheels where it was put");
            // Its wheels are drawn at the wheel positions, and none is left in the grid.
            const char* wb = car::body(gScene, sc.w[0].body);
            car::V3 expect = car::add(p1, car::rot(car::chassisQ(gScene, sc), sc.w[0].local));
            CHECK(wb && car::length(car::sub(car::rd3(wb), expect)) < 0.25f, "the copy's wheels follow it");
            car::V3 wheelAt = car::rd3(wb);
            for (int side = -1; side <= 1; side += 2) {
                car::V3 o = car::add(wheelAt, car::v3(side * 2.5f, 0, 0)), d = car::v3(-side, 0, 0);
                unsigned char hit[256];
                memset(hit, 0, sizeof hit);
                *(int*)hit = -1;
                int okr = gW.api.ray(gScene, &o, &d, 5, hit);
                const char* s = okr ? car::shape(gScene, *(int*)hit) : nullptr;
                int b = s ? *(const int*)(s + car::kShBody) : -1;
                bool isWheel = false;
                for (int k = 0; k < sc.n; ++k) isWheel |= b == sc.w[k].body;
                CHECK(!isWheel, "no collidable wheel on the copy (side %d hit body %d)", side, b);
            }
            sc.handbrake = false;
            sc.throttle = 1;
            car::V3 d0 = cpos(ci);
            frames(150);
            sc.throttle = 0;
            sc.handbrake = true;
            printf("spawned pickup driven 2.5 s: %.1f m, %.1f m/s, up %.2f\n", car::length(car::sub(cpos(ci), d0)), sc.speed, cup(ci));
            CHECK(car::length(car::sub(cpos(ci), d0)) > 8 && cup(ci) > 0.95f, "the copy drives");
            // The original pickup is untouched by all this.
            CHECK(car::rd3(car::body(gScene, pc.chassis)).y > 1.0f, "the original pickup is still there");
        }
    }

    if (failures) { printf("%d engine check(s) failed\n", failures); return 1; }
    printf("engine vehicle checks passed\n");
    return 0;
}
