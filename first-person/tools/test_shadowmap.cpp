// native/shadowmap.h: the shadow maps' cascades from the camera and the sun.
//   test_shadowmap
#include "../native/shadowmap.h"

#include <math.h>
#include <stdio.h>

static int gFails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++gFails;
}

// A GL perspective view-projection (column-major) for an eye, a yaw/pitch and a vertical field of view.
static void camera(float* vp, const float eye[3], float yaw, float pitch, float fovY, float aspect, float n = 0.05f, float f = 2000.0f) {
    const float fwd[3] = {sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch)};
    float right[3], up[3];
    const float wup[3] = {0, 1, 0};
    smap::cross3(fwd, wup, right);
    smap::norm3(right);
    smap::cross3(right, fwd, up);
    float view[16] = {right[0], up[0], -fwd[0], 0, right[1], up[1], -fwd[1], 0, right[2], up[2], -fwd[2], 0,
                      -smap::dot3(right, eye), -smap::dot3(up, eye), smap::dot3(fwd, eye), 1};
    const float t = 1.0f / tanf(fovY * 0.5f);
    float proj[16] = {t / aspect, 0, 0, 0, 0, t, 0, 0, 0, 0, -(f + n) / (f - n), -1, 0, 0, -2 * f * n / (f - n), 0};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += proj[k * 4 + r] * view[c * 4 + k];
            vp[c * 4 + r] = s;
        }
}

static unsigned gSeed = 777;
static float rnd() { gSeed = gSeed * 1664525u + 1013904223u; return (float)(gSeed >> 8) / 16777216.0f; }

int main() {
    // invert4 against a known matrix
    float vp[16], inv[16];
    const float eye0[3] = {-1381.0f, 120.4f, 1347.5f};
    camera(vp, eye0, 3.14f, -0.08f, 1.2f, 16.0f / 9.0f);
    check(smap::invert4(vp, inv), "a camera matrix inverts");
    float worst = 0;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += vp[k * 4 + r] * inv[c * 4 + k];

            worst = fmaxf(worst, fabsf(s - (r == c ? 1.0f : 0.0f)));
        }
    check(worst < 1e-3f, "matrix times inverse is the identity");

    float e[3], f[3], cc;
    check(smap::cameraOf(vp, e, f, cc) && fabsf(e[0] - eye0[0]) < 0.05f && fabsf(e[1] - eye0[1]) < 0.05f && fabsf(e[2] - eye0[2]) < 0.05f,
          "the eye comes back out of the matrix (1.4 km from the origin)");
    check(fabsf(f[0] - sinf(3.14f) * cosf(-0.08f)) < 1e-3f && fabsf(f[1] - sinf(-0.08f)) < 1e-3f, "and the view direction");

    // every point of the frustum within a cascade's reach lands inside that cascade's map
    const float sunUp[3] = {0.0f, 0.819f, 0.574f};
    int outside = 0, tested = 0;
    float rMin = 1e9f, rMax = 0;
    for (int trial = 0; trial < 200; ++trial) {
        const float eye[3] = {(rnd() - 0.5f) * 3000.0f, 100.0f + rnd() * 80.0f, (rnd() - 0.5f) * 3000.0f};
        const float fov = 0.6f + rnd() * 1.0f, aspect = 1.2f + rnd() * 1.2f;
        camera(vp, eye, rnd() * 6.283f, (rnd() - 0.5f) * 2.4f, fov, aspect);
        float sun[3] = {(rnd() - 0.5f) * 2.0f, 0.15f + rnd(), (rnd() - 0.5f) * 2.0f};
        smap::Plan p;
        if (!smap::plan(p, smap::ON, vp, sun)) { ++outside; continue; }
        if (!smap::invert4(vp, inv)) continue;
        for (int s = 0; s < 400; ++s) {
            // a random point on screen at a random distance up to the last reach
            const float x = rnd() * 2 - 1, y = rnd() * 2 - 1;
            float a[4];
            for (int r = 0; r < 4; ++r) a[r] = inv[r] * x + inv[4 + r] * y + inv[8 + r] * 0.0f + inv[12 + r];
            float d[3] = {a[0] / a[3] - eye[0], a[1] / a[3] - eye[1], a[2] / a[3] - eye[2]};
            smap::norm3(d);
            const float dist = rnd() * p.fade1;
            const float q[3] = {eye[0] + d[0] * dist, eye[1] + d[1] * dist, eye[2] + d[2] * dist};
            int c = dist < p.c[0].reach ? 0 : (dist < p.c[1].reach ? 1 : 2);
            float t[3];
            smap::apply(p.c[c].tex, q, t);
            ++tested;
            if (!(t[0] > 0 && t[0] < 1 && t[1] > 0 && t[1] < 1 && t[2] > 0 && t[2] < 1)) ++outside;
        }
        rMin = fminf(rMin, p.c[2].radius);
        rMax = fmaxf(rMax, p.c[2].radius);
    }
    printf("     %d frustum points, %d outside their cascade; far cascade radius %.1f..%.1f m\n", tested, outside, rMin, rMax);
    check(tested > 70000 && outside == 0, "every on-screen point within a cascade's reach is inside its map (x, y and depth)");

    // the same camera turned: same spheres; moved a little: whole texels across the sun's view
    camera(vp, eye0, 1.0f, -0.1f, 1.2f, 16.0f / 9.0f);
    smap::Plan a, b, c2;
    smap::plan(a, smap::ON, vp, sunUp);
    camera(vp, eye0, 2.5f, 0.3f, 1.2f, 16.0f / 9.0f);
    smap::plan(b, smap::ON, vp, sunUp);
    bool same = true;
    for (int i = 0; i < smap::kCascades; ++i) same = same && a.c[i].radius == b.c[i].radius && a.c[i].texel == b.c[i].texel;
    check(same, "turning the camera changes no cascade's size or texel (no shimmer while looking round)");
    const float eye1[3] = {eye0[0] + 0.37f, eye0[1] + 0.05f, eye0[2] - 0.21f};
    camera(vp, eye0, 1.0f, -0.1f, 1.2f, 16.0f / 9.0f);
    smap::plan(a, smap::ON, vp, sunUp);
    camera(vp, eye1, 1.0f, -0.1f, 1.2f, 16.0f / 9.0f);
    smap::plan(c2, smap::ON, vp, sunUp);
    bool whole = true;
    const float pt[3] = {-1380.0f, 118.0f, 1340.0f};
    for (int i = 0; i < smap::kCascades; ++i) {
        float t0[3], t1[3];
        smap::apply(a.c[i].tex, pt, t0);
        smap::apply(c2.c[i].tex, pt, t1);
        for (int k = 0; k < 2; ++k) {
            const float texels = (t1[k] - t0[k]) * (float)a.res;
            whole = whole && fabsf(texels - roundf(texels)) < 0.02f;
        }
    }
    check(whole, "a moving camera moves the maps by whole texels: still shadows stay still");

    // nothing to draw
    smap::Plan n;
    const float down[3] = {0.0f, -0.3f, 0.95f}, low[3] = {1.0f, 0.01f, 0.0f};
    check(!smap::plan(n, smap::OFF, vp, sunUp) && n.n == 0, "off: no cascades");
    check(!smap::plan(n, smap::ON, vp, down) && !smap::plan(n, smap::ON, vp, low), "the sun at or under the horizon: no cascades");
    check(smap::plan(n, smap::HIGH, vp, sunUp) && n.res == smap::kResHigh && n.c[2].reach == smap::kReachHigh[2], "High: bigger maps, farther");
    check(n.c[0].texel < n.c[1].texel && n.c[1].texel < n.c[2].texel, "the near cascade has the finest texels");

    printf("%s: %d failed\n", gFails ? "FAILED" : "OK", gFails);
    return gFails ? 1 : 0;
}
