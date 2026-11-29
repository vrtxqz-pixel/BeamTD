// native/scene_meta.h: what the engine drops from a scene, read from its bytes.
//   test_scene_meta            a synthetic scene (make test)
//   test_scene_meta <scene.bin> [vehicles]   print what a real scene holds (zlib, end marker optional)
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "../native/scene_meta.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

struct Buf {
    unsigned char* p = nullptr;
    size_t n = 0, cap = 0;
    void put(const void* d, size_t k) {
        if (n + k > cap) { cap = (n + k) * 2 + 64; p = (unsigned char*)realloc(p, cap); }
        memcpy(p + n, d, k);
        n += k;
    }
    void u8(int v) { unsigned char b = (unsigned char)v; put(&b, 1); }
    void u32(unsigned v) { put(&v, 4); }
    void f32(float v) { put(&v, 4); }
    void zeros(size_t k) { for (size_t i = 0; i < k; ++i) u8(0); }
    void str(const char* s) { put(s, strlen(s) + 1); }
    void head(int type, unsigned id) { u8(type); u32(id); u8(0); str(""); }
    void end(unsigned children) { (void)children; }
};

// A body (id) with a shape whose flags byte is `flags`.
static void shape(Buf& b, unsigned id, int flags) {
    b.head(2, id);
    unsigned char hdr[66] = {0};
    hdr[31] = (unsigned char)flags;
    b.put(hdr, 66);
    b.u8(1);
    b.u32(1); b.u32(1); b.u32(1);
    b.u32(2); b.u8(0); b.u8(7);  // RLE: one voxel of colour 7
    b.u32(0);                    // palette
    b.f32(0.1f);
    b.zeros(8);
    b.u32(0);
    b.u32(0xBEEFBEEF);
}

static int synthetic() {
    Buf b;
    b.zeros(104); b.str("sky"); b.zeros(130); b.str("amb"); b.f32(1); b.u32(0); b.zeros(34);
    b.u32(1); b.zeros(10753);
    b.u32(0);
    b.u32(2);  // roots: a static body with a collide="false" shape, then a vehicle
    b.head(1, 10); b.zeros(56); b.u32(2); shape(b, 11, 0x35); shape(b, 12, 0x25); b.u32(0xBEEFBEEF);
    b.head(8, 20);  // vehicle: chassis body 21, parts 21 (itself), 25
    b.u8(0); b.u32(21); b.zeros(28 + 28);
    b.u32(1); b.u32(22);
    const float f[8] = {8.33f, 8.33f, 1.0f, 0.8f, 0.35f, 20.0f, 2.0f, 0.5236f};
    for (float x : f) b.f32(x);
    b.u8(0); b.f32(1); b.f32(1); b.f32(1.5f); b.f32(3.2f);
    b.str("tank"); b.f32(1); b.zeros(48); b.f32(0.5f); b.f32(1); b.u32(100);
    b.u32(2); b.u32(21); b.u32(25);
    b.u32(0); b.u32(0); b.f32(5);
    b.u32(2);
    {   // chassis body 21: a shape and a wheel (body 23, steer -0.33, drive 1, travel -0.1 0)
        b.head(1, 21); b.zeros(56); b.u32(2);
        shape(b, 30, 0x36);
        b.head(9, 22); b.u8(0); b.u32(20); b.u32(21); b.u32(23); b.u32(31); b.zeros(28 + 28);
        b.f32(-0.33f); b.f32(1); b.f32(-0.1f); b.f32(0); b.zeros(20);
        b.u32(1); b.head(1, 23); b.zeros(56); b.u32(1); shape(b, 31, 0x36); b.u32(0xBEEFBEEF);
        b.u32(0xBEEFBEEF);
        b.u32(0xBEEFBEEF);
    }
    {   // the turret, body 25, with a collide="false" shape
        b.head(1, 25); b.zeros(56); b.u32(1); shape(b, 32, 0x26); b.u32(0xBEEFBEEF);
    }
    b.u32(0xBEEFBEEF);

    meta::Scene s;
    CHECK(meta::read(b.p, b.n, s), "synthetic scene reads");
    CHECK(s.nShapes == 5, "shapes %zu", s.nShapes);
    CHECK(!meta::noCollide(s, 0) && meta::noCollide(s, 1) && !meta::noCollide(s, 2) && !meta::noCollide(s, 3) && meta::noCollide(s, 4),
          "collide flags");
    CHECK(!meta::noCollide(s, 99) && !meta::noCollide(s, -1), "out of range");
    CHECK(s.nVehicles == 1, "vehicles %d", s.nVehicles);
    const meta::VehicleP* v = meta::vehicle(s, 1);  // bodies in file order: 10 -> 0, 21 -> 1, 23 -> 2, 25 -> 3
    CHECK(v != nullptr, "chassis body index 1");
    if (v) {
        CHECK(v->topspeed > 8.3f && v->topspeed < 8.34f && v->strength == 20 && v->friction == 2 && v->accel > 0.34f && v->accel < 0.36f,
              "settings");
        CHECK(v->nParts == 1 && v->part[0] == 3, "parts %d", v->nParts);
        CHECK(v->nWheels == 1 && v->w[0].body == 2 && v->w[0].parent == 1 && v->w[0].steer < -0.32f && v->w[0].drive == 1 && v->w[0].travelMin < -0.09f,
              "wheel");
        CHECK(meta::wheel(*v, 2) == &v->w[0] && !meta::wheel(*v, 3), "wheel by body");
        CHECK(meta::vehicleOfWheel(s, 2) == v && !meta::vehicleOfWheel(s, 1), "vehicle of a wheel");
    }
    // Cut short anywhere: refused, nothing kept.
    for (size_t cut = 1; cut < b.n; cut += 97) {
        meta::Scene t;
        CHECK(!meta::read(b.p, cut, t) && !t.noCollide && !t.v, "cut at %zu", cut);
    }
    meta::release(s);
    free(b.p);
    if (failures) { printf("%d scene meta check(s) failed\n", failures); return 1; }
    printf("scene meta checks passed\n");
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return synthetic();
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* z = (unsigned char*)malloc((size_t)n);
    if (fread(z, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);
    size_t cap = (size_t)n * 16 + (1 << 20), out = 0;
    unsigned char* raw = (unsigned char*)malloc(cap);
    z_stream st;
    memset(&st, 0, sizeof st);
    inflateInit(&st);
    st.next_in = z;
    st.avail_in = (uInt)n;
    for (;;) {
        if (out == cap) { cap *= 2; raw = (unsigned char*)realloc(raw, cap); }
        st.next_out = raw + out;
        st.avail_out = (uInt)(cap - out > 0x40000000 ? 0x40000000 : cap - out);
        int r = inflate(&st, Z_SYNC_FLUSH);
        out = (size_t)(st.next_out - raw);
        if (r == Z_STREAM_END || (r != Z_OK && r != Z_BUF_ERROR) || (st.avail_in == 0 && st.avail_out)) break;
    }
    inflateEnd(&st);
    free(z);
    meta::Scene s;
    bool ok = meta::read(raw, out, s);
    size_t off = 0;
    for (size_t i = 0; i < s.nShapes; ++i) off += meta::noCollide(s, (int)i);
    printf("%s: %s, %zu shapes (%zu collide=\"false\"), %d vehicles\n", argv[1], ok ? "read" : "NOT understood", s.nShapes, off, s.nVehicles);
    const int show = argc > 2 ? atoi(argv[2]) : 0;
    for (int i = 0; i < s.nVehicles && i < show; ++i) {
        const meta::VehicleP& v = s.v[i];
        printf("  chassis %d: top %.1f km/h, acc %.2f, str %.1f, friction %.2f, %d parts, wheels:", v.body, v.topspeed * 3.6f, v.accel, v.strength,
               v.friction, v.nParts);
        for (int k = 0; k < v.nWheels; ++k) printf(" %d(s%.2f d%.1f)", v.w[k].body, v.w[k].steer, v.w[k].drive);
        printf("\n");
    }
    meta::release(s);
    free(raw);
    return ok ? 0 : 1;
}
