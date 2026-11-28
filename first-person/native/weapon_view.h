// First-person weapon view: voxel mesh, camera-space pose and animation.
// No GL here, so tools/preview_weapons.cpp can run the same code on a desktop.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "weapons_gen.h"

namespace wv {

enum { SLEDGE = 1, GUN, SHOTGUN, PIPEBOMB, BOMB, ROCKET, COUNT = 6 };

struct Vertex { float pos[3]; float nrm[3]; uint8_t col[4]; };

struct Mesh {
    Vertex* verts = nullptr;  // 4 per face
    float (*centre)[3] = nullptr;
    float (*normal)[3] = nullptr;
    int faces = 0;
    float muzzle[3] = {0, 0, 0};  // model units: centre of the front-most voxels
};

// Column-major 4x4, as GL expects.
struct Mat4 { float m[16]; };

inline Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
inline Mat4 ident() { Mat4 r = {}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
inline Mat4 translate(float x, float y, float z) { Mat4 r = ident(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
inline Mat4 scale(float x, float y, float z) { Mat4 r = ident(); r.m[0] = x; r.m[5] = y; r.m[10] = z; return r; }
inline Mat4 rotX(float a) { Mat4 r = ident(); float c = cosf(a), s = sinf(a); r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c; return r; }
inline Mat4 rotY(float a) { Mat4 r = ident(); float c = cosf(a), s = sinf(a); r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c; return r; }
inline Mat4 rotZ(float a) { Mat4 r = ident(); float c = cosf(a), s = sinf(a); r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c; return r; }
inline Mat4 perspective(float fovY, float aspect, float n, float f) {
    Mat4 r = {};
    float t = 1.0f / tanf(fovY * 0.5f);
    r.m[0] = t / aspect; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1; r.m[14] = 2 * f * n / (n - f);
    return r;
}
inline void xformPoint(const Mat4& a, const float p[3], float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = a.m[i] * p[0] + a.m[4 + i] * p[1] + a.m[8 + i] * p[2] + a.m[12 + i];
}
inline void xformDir(const Mat4& a, const float p[3], float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = a.m[i] * p[0] + a.m[4 + i] * p[1] + a.m[8 + i] * p[2];
}

// Exposed voxel faces only; colours shaded slightly per face for definition.
inline bool buildMesh(const WeaponModel& w, Mesh& out) {
    auto filled = [&](int x, int y, int z) -> int {
        if (x < 0 || y < 0 || z < 0 || x >= w.sx || y >= w.sy || z >= w.sz) return 0;
        return 1;
    };
    uint8_t* grid = (uint8_t*)calloc((size_t)w.sx * w.sy * w.sz, 1);
    if (!grid) return false;
    auto at = [&](int x, int y, int z) -> uint8_t& { return grid[((size_t)z * w.sy + y) * w.sx + x]; };
    for (int i = 0; i < w.count; ++i) {
        const uint8_t* v = w.vox + i * 4;
        at(v[0], v[1], v[2]) = (uint8_t)(v[3] + 1);
    }
    static const int N[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const int Q[6][4][3] = {
        {{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}, {{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}},
        {{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}};
    int faces = 0;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1) {
            out.faces = faces;
            out.verts = (Vertex*)malloc(sizeof(Vertex) * 4 * (faces ? faces : 1));
            out.centre = (float(*)[3])malloc(sizeof(float) * 3 * (faces ? faces : 1));
            out.normal = (float(*)[3])malloc(sizeof(float) * 3 * (faces ? faces : 1));
            if (!out.verts || !out.centre || !out.normal) { free(grid); return false; }
            faces = 0;
        }
        for (int z = 0; z < w.sz; ++z)
            for (int y = 0; y < w.sy; ++y)
                for (int x = 0; x < w.sx; ++x) {
                    int c = at(x, y, z);
                    if (!c) continue;
                    for (int f = 0; f < 6; ++f) {
                        int nx = x + N[f][0], ny = y + N[f][1], nz = z + N[f][2];
                        if (filled(nx, ny, nz) && at(nx, ny, nz)) continue;
                        if (pass == 1) {
                            const uint8_t* rgb = w.rgb + (c - 1) * 3;
                            // Cheap per-voxel variation, like the engine's voxel noise.
                            unsigned h = (unsigned)(x * 73856093u ^ y * 19349663u ^ z * 83492791u);
                            float k = 0.94f + 0.06f * ((h >> 7) & 7) / 7.0f;
                            Vertex* v = out.verts + faces * 4;
                            for (int q = 0; q < 4; ++q) {
                                v[q].pos[0] = (float)(x + Q[f][q][0]);
                                v[q].pos[1] = (float)(y + Q[f][q][1]);
                                v[q].pos[2] = (float)(z + Q[f][q][2]);
                                for (int i = 0; i < 3; ++i) {
                                    v[q].nrm[i] = (float)N[f][i];
                                    v[q].col[i] = (uint8_t)fminf(255.0f, rgb[i] * k);
                                }
                                v[q].col[3] = 255;
                            }
                            out.centre[faces][0] = x + 0.5f + 0.5f * N[f][0];
                            out.centre[faces][1] = y + 0.5f + 0.5f * N[f][1];
                            out.centre[faces][2] = z + 0.5f + 0.5f * N[f][2];
                            for (int i = 0; i < 3; ++i) out.normal[faces][i] = (float)N[f][i];
                        }
                        ++faces;
                    }
                }
    }
    free(grid);
    int maxZ = 0, k = 0;
    float sx = 0, sy = 0;
    for (int i = 0; i < w.count; ++i) if (w.vox[i * 4 + 2] > maxZ) maxZ = w.vox[i * 4 + 2];
    for (int i = 0; i < w.count; ++i)
        if (w.vox[i * 4 + 2] == maxZ) { sx += w.vox[i * 4] + 0.5f; sy += w.vox[i * 4 + 1] + 0.5f; ++k; }
    out.muzzle[0] = k ? sx / k : 0;
    out.muzzle[1] = k ? sy / k : 0;
    out.muzzle[2] = maxZ + 1.0f;
    return true;
}

// Everything the pose depends on, advanced once per game frame by update().
const float kSwitchTime = 0.34f;
const float kSledgeSpin = -0.9f;  // radians about the handle; striking face toward the centre

struct Anim {
    int tool = GUN;        // weapon currently in hand
    int want = GUN;        // weapon selected in the bar
    float switchT = kSwitchTime * 0.5f;  // >=0 while lowering/raising; starts mid-way so the first weapon is raised
    float useT = 10;       // seconds since the weapon was last used
    float idle = 0;        // free-running clock for breathing
    float bob = 0;
    float walk = 0;        // 0..1 walk intensity, smoothed
    float land = 0;        // landing dip, decays
    float lookX = 0, lookY = 0;  // sway from turning, decays
};

inline float smooth(float t) { t = t < 0 ? 0 : (t > 1 ? 1 : t); return t * t * (3 - 2 * t); }
inline float seg(float u, float a, float b) { return smooth((u - a) / (b - a)); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// dt is real frame time in seconds; dyaw/dpitch are the camera turn this frame (radians).
inline void update(Anim& a, float dt, float speed, bool grounded, bool landed, float dyaw, float dpitch) {
    dt = clampf(dt, 0.0f, 0.1f);
    if (a.want != a.tool && a.switchT < 0) a.switchT = 0;
    if (a.switchT >= 0) {
        float before = a.switchT;
        a.switchT += dt;
        if (before < kSwitchTime * 0.5f && a.switchT >= kSwitchTime * 0.5f) { a.tool = a.want; a.useT = 10; }
        if (a.switchT >= kSwitchTime) a.switchT = a.want != a.tool ? 0 : -1;
    }
    a.useT += dt;
    a.idle += dt;
    float target = grounded ? fminf(speed / 8.0f, 1.0f) : 0.0f;
    a.walk += (target - a.walk) * fminf(1.0f, dt * 8);
    if (grounded) a.bob += dt * (3.0f + speed * 1.6f);
    if (landed) a.land = 1;
    a.land = fmaxf(0.0f, a.land - dt * 4);
    // Lag behind the turn a little, then settle; bounded so fast turns cannot spin it.
    float decay = expf(-dt * 12);
    a.lookX = clampf((a.lookX + clampf(dyaw, -0.3f, 0.3f)) * decay, -0.25f, 0.25f);
    a.lookY = clampf((a.lookY + clampf(dpitch, -0.3f, 0.3f)) * decay, -0.2f, 0.2f);
}

inline bool switching(const Anim& a) { return a.switchT >= 0; }

// 0..1 muzzle flash brightness right after a shot.
inline float flash(const Anim& a) {
    if (a.tool != GUN && a.tool != SHOTGUN && a.tool != ROCKET) return 0;
    float len = a.tool == GUN ? 0.05f : 0.08f;
    return a.useT < len ? 1 - a.useT / len : 0;
}

// Model -> camera space. Camera looks down -z, x right, y up (engine convention).
inline Mat4 pose(const Anim& a) {
    const WeaponModel& w = kWeapons[a.tool - 1];
    float dx = 0, dy = 0, dz = 0, dp = 0, dyaw = 0, droll = 0;
    float u = a.useT;
    switch (a.tool) {
    case SLEDGE: {
        // Held upright at the lower right, head leaning in; lift back, chop down and forward, recover.
        droll += 0.30f;
        float up = seg(u, 0.0f, 0.10f) * (1 - seg(u, 0.10f, 0.18f));
        float hit = seg(u, 0.10f, 0.18f) * (1 - seg(u, 0.24f, 0.48f));
        dp += 0.32f * up - 0.75f * hit;
        dz += 0.06f * up - 0.13f * hit;
        dy += 0.05f * up - 0.04f * hit;
        dx -= 0.03f * hit;
        dyaw += 0.22f * hit;
        droll += 0.12f * up - 0.10f * hit;
        break;
    }
    case GUN: {
        float k = expf(-u * 16);
        dp += 0.09f * k; dz += 0.035f * k; droll += 0.03f * k;
        break;
    }
    case SHOTGUN: {
        float k = expf(-u * 9);
        dp += 0.24f * k; dz += 0.07f * k;
        float pump = seg(u, 0.22f, 0.34f) * (1 - seg(u, 0.40f, 0.55f));
        dz += 0.05f * pump; droll += 0.15f * pump;
        break;
    }
    case ROCKET: {
        // Kick, then dip and tilt to reload, then back up.
        float k = expf(-u * 7);
        dp += 0.10f * k; dz += 0.09f * k;
        float rl = seg(u, 0.30f, 0.50f) * (1 - seg(u, 0.80f, 1.10f));
        dy -= 0.10f * rl; dp -= 0.30f * rl; droll += 0.35f * rl;
        break;
    }
    case PIPEBOMB:
    case BOMB: {
        // Reach forward to place it, drop out of view, bring the next one up.
        float reach = seg(u, 0.0f, 0.12f) * (1 - seg(u, 0.12f, 0.2f));
        float gone = seg(u, 0.12f, 0.2f) * (1 - seg(u, 0.35f, 0.7f));
        dz -= 0.18f * reach; dy -= 0.04f * reach; dp -= 0.5f * reach;
        dy -= 0.35f * gone;
        break;
    }
    }
    if (a.switchT >= 0) {
        float t = a.switchT / kSwitchTime;
        float down = t < 0.5f ? smooth(t * 2) : 1 - smooth((t - 0.5f) * 2);
        dy -= 0.35f * down; dp -= 0.6f * down;
    }
    // Breathing while idle, step bob while walking.
    float still = 1 - a.walk;
    dy += sinf(a.idle * 1.7f) * 0.0035f * still;
    dp += sinf(a.idle * 1.7f + 0.6f) * 0.012f * still;
    dx += sinf(a.bob) * 0.012f * a.walk;
    dy -= fabsf(cosf(a.bob)) * 0.014f * a.walk + 0.03f * a.land;
    droll += sinf(a.bob) * 0.03f * a.walk;
    // Sway: the weapon trails the turn slightly. Engine yaw grows turning left,
    // pitch grows looking up; positive model yaw/pitch turn the muzzle left/up.
    dx += a.lookX * 0.05f;
    dy -= a.lookY * 0.05f;
    dyaw -= a.lookX * 0.35f;
    dp -= a.lookY * 0.35f;
    droll += a.lookX * 0.2f;

    Mat4 m = translate(w.ox + dx, w.oy + dy, w.oz + dz);
    m = mul(m, rotZ(droll));
    m = mul(m, rotY(w.yaw + dyaw));
    m = mul(m, rotX(w.pitch + dp));
    // Voxel units -> metres, and the model's +z (barrel) to the camera's -z.
    m = mul(m, scale(w.vsize, w.vsize, -w.vsize));
    if (a.tool == SLEDGE) {
        // Turn the head about the handle so its striking face points forward, not at the camera.
        m = mul(m, translate(w.sx * 0.5f, w.sy * 0.5f, 0.0f));  // handle is centred in x and y
        m = mul(m, rotZ(kSledgeSpin));
        m = mul(m, translate(w.sx * -0.5f, w.sy * -0.5f, 0.0f));
    }
    return m;
}

// Back-to-front list of camera-facing faces; returns how many were written.
inline int sortFaces(const Mesh& mesh, const Mat4& m, uint16_t* order, float* key) {
    int n = 0;
    for (int f = 0; f < mesh.faces; ++f) {
        float c[3], nn[3];
        xformPoint(m, mesh.centre[f], c);
        xformDir(m, mesh.normal[f], nn);
        if (nn[0] * c[0] + nn[1] * c[1] + nn[2] * c[2] >= 0) continue;  // facing away
        order[n] = (uint16_t)f;
        key[f] = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
        ++n;
    }
    // Farthest first.
    static const float* sKey;
    sKey = key;
    qsort(order, n, sizeof(uint16_t), [](const void* a, const void* b) {
        float ka = sKey[*(const uint16_t*)a], kb = sKey[*(const uint16_t*)b];
        return ka < kb ? 1 : (ka > kb ? -1 : 0);
    });
    return n;
}

// Same lighting the shader applies, for the desktop preview.
inline void light(const float n[3], float out[1]) {
    const float L[3] = {-0.38f, 0.80f, 0.46f};
    float d = n[0] * L[0] + n[1] * L[1] + n[2] * L[2];
    out[0] = 0.40f + 0.12f * n[1] + 0.70f * (d > 0 ? d : 0);
}

}  // namespace wv
