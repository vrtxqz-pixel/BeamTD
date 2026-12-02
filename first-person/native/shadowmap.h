// Sun shadow maps for what the engine's voxel shadow volume does not hold: the BeamNG maps' meshes
// and terrain and the soft-body cars (Options > Graphics > Shadow maps, experimental, Off by
// default). The engine's sun pass marches a ray through its voxel volume per pixel; a BeamNG map's
// scene has one voxel, so nothing on it ever shadowed anything. With shadow maps on, the casters are
// drawn into up to four depth maps seen from the sun before the G-buffer pass (shadowmap_gl.h) and the
// sun pass's shader, patched as it compiles (shader_fix.h), also looks the pixel up in them: the
// voxel world keeps its own shadows and gets the maps' and cars' on top.
//
// This file is the engine-independent part: the cascades' spheres and matrices from the camera
// and the sun (tools/test_shadowmap.cpp).
//  - Cascade i serves the pixels within kReach[i] metres of the eye. Its sphere holds every point
//    of the view frustum that near (the eye and the four corner rays at that distance), so it
//    depends only on the field of view, not on where the camera looks: turning the camera neither
//    resizes nor moves it, and its centre is snapped to whole texels across the sun's view, so
//    still shadows stay still (no shimmering edges) while the camera moves.
//  - Depth runs from kBack[i] metres towards the sun past the sphere (casters out of view: a
//    building behind the player, a hill towards the sunset) to the sphere's far side.
#pragma once

#include <math.h>
#include <string.h>

namespace smap {

const int kCascades = 4;
enum Mode { OFF = 0, ON = 1, HIGH = 2 };
// The first three are near BeamNG's own first three splits (about 9, 28 and 163 m); the fourth (v86)
// carries the shadows out as BeamNG's last split does, capped by the map's draw distance (plan's
// farCap: nothing past it is drawn, so nothing past it casts). v85 stopped at the third: 120 / 220 m.
const float kReachOn[kCascades] = {10, 35, 120, 400}, kReachHigh[kCascades] = {14, 50, 220, 800};
const float kBack[kCascades] = {60, 160, 400, 800};
const int kResOn = 1024, kResHigh = 2048;
const float kFade = 0.8f;  // shadows fade out over the last 20% of the last cascade's reach

struct Cascade {
    float lightVp[16];   // world -> the cascade's clip space (column-major): the casters are drawn with it
    float tex[16];       // world -> the map's texture space: x, y and depth in 0..1
    float centre[3] = {0, 0, 0}, radius = 0, texel = 0, reach = 0, depthRange = 0;  // radius: plan()'s last, kept against noise
};
struct Plan {
    int n = 0, res = 0;
    float fade0 = 0, fade1 = 0;  // m from the eye
    float eye[3] = {0, 0, 0}, sun[3] = {0, 1, 0};
    Cascade c[kCascades];
};

inline float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void cross3(const float* a, const float* b, float* o) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
inline bool norm3(float* v) {
    float l = sqrtf(dot3(v, v));
    if (!(l > 1e-9f)) return false;
    v[0] /= l, v[1] /= l, v[2] /= l;
    return true;
}

// Column-major 4x4 inverse; false when singular. T: float, or double where precision matters (cameraOf).
template <typename T>
inline bool invert4T(const T* m, T* out) {
    T inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = (double)m[0] * inv[0] + (double)m[1] * inv[4] + (double)m[2] * inv[8] + (double)m[3] * inv[12];
    if (fabs(det) < 1e-30) return false;
    for (int i = 0; i < 16; ++i) out[i] = (T)(inv[i] / det);
    return true;
}
inline bool invert4(const float* m, float* out) { return invert4T(m, out); }

// The eye, the view direction and the cosine of the widest corner ray from a perspective
// view-projection matrix (column-major, GL clip space).
inline bool cameraOf(const float* vp, float eye[3], float fwd[3], float& cosCorner) {
    // In double (v86): the eye is far from the origin (Pepper Valley's gas station: 1.4 km) and the
    // points unprojected below are centimetres in front of it; in float their difference kept three
    // digits, and the corner angle - the cascades' size - moved by 1% as the camera turned.
    double m[16], inv[16];
    for (int i = 0; i < 16; ++i) m[i] = vp[i];
    if (!invert4T(m, inv)) return false;
    // the eye: the point clip space sends to x = y = w = 0 (inv * (0, 0, z, 0) direction aside, the
    // homogeneous point inv * (0, 0, -1, 0) is the eye for a perspective matrix)
    double e[4], ed[3];
    for (int r = 0; r < 4; ++r) e[r] = -inv[8 + r];
    if (fabs(e[3]) < 1e-20) return false;
    for (int k = 0; k < 3; ++k) ed[k] = e[k] / e[3], eye[k] = (float)ed[k];
    auto at = [&](double x, double y, double* out) {
        double v[4], l = 0;
        for (int r = 0; r < 4; ++r) v[r] = inv[r] * x + inv[4 + r] * y + inv[12 + r];  // z = 0 (between near and far)
        if (fabs(v[3]) < 1e-20) return false;
        for (int k = 0; k < 3; ++k) out[k] = v[k] / v[3] - ed[k], l += out[k] * out[k];
        l = sqrt(l);
        if (!(l > 1e-12)) return false;
        for (int k = 0; k < 3; ++k) out[k] /= l;
        return true;
    };
    double f[3], cmin = 1;
    if (!at(0, 0, f)) return false;
    for (int k = 0; k < 4; ++k) {
        double d[3];
        if (!at((k & 1) ? 1.0 : -1.0, (k & 2) ? 1.0 : -1.0, d)) return false;
        cmin = fmin(cmin, d[0] * f[0] + d[1] * f[1] + d[2] * f[2]);
    }
    for (int k = 0; k < 3; ++k) fwd[k] = (float)f[k];
    cosCorner = (float)cmin;
    return cosCorner > 0.05f;
}

// The sun's frame: z towards the sun, x and y across its view.
inline void basis(const float sun[3], float x[3], float y[3]) {
    const float up[3] = {0, 1, 0}, north[3] = {0, 0, 1};
    cross3(fabsf(sun[1]) > 0.99f ? north : up, sun, x);
    norm3(x);
    cross3(sun, x, y);
}

// The sphere holding the frustum's points within reach of the eye: centred on the view axis.
inline void sphereFor(float reach, float cosCorner, float& along, float& radius) {
    along = cosCorner > 0.5f ? reach / (2.0f * cosCorner) : reach;
    radius = fmaxf(along, sqrtf(fmaxf(reach * reach + along * along - 2.0f * along * reach * cosCorner, 0.0f)));
}

// The cascades for this frame; false (n = 0) when there is nothing to draw: off, the sun at or
// below the horizon, or a matrix that is not a perspective camera.
// farCap: the farthest anything casts (the map's draw distance); the last cascade reaches no
// farther, and when that leaves it under a quarter past the third it is not used (p.n = 3).
inline bool plan(Plan& p, int mode, const float* vp, const float sunIn[3], float farCap = 1e9f) {
    p.n = 0;
    if (mode != ON && mode != HIGH) return false;
    float sun[3] = {sunIn[0], sunIn[1], sunIn[2]};
    if (!norm3(sun) || sun[1] < 0.02f) return false;
    float eye[3], fwd[3], cc;
    if (!cameraOf(vp, eye, fwd, cc)) return false;
    const float* base = mode == HIGH ? kReachHigh : kReachOn;
    float reach[kCascades];
    memcpy(reach, base, sizeof reach);
    reach[kCascades - 1] = fminf(base[kCascades - 1], farCap);
    const int n = reach[kCascades - 1] >= 1.25f * base[kCascades - 2] ? kCascades : kCascades - 1;
    p.res = mode == HIGH ? kResHigh : kResOn;
    memcpy(p.eye, eye, sizeof eye);
    memcpy(p.sun, sun, sizeof sun);
    float x[3], y[3];
    basis(sun, x, y);
    for (int i = 0; i < n; ++i) {
        Cascade& c = p.c[i];
        float along, r;
        sphereFor(reach[i], cc, along, r);
        // whole quarter metres with 5 cm to spare, and last frame's radius kept while it still holds the
        // frustum (at most half a metre over): float noise in the camera's corners would otherwise flip a
        // radius sitting on a quarter-metre step, and every texel with it (v86's far map shimmered so)
        const float prev = c.radius;
        r = prev >= r && prev - r < 0.5f ? prev : ceilf((r + 0.05f) * 4.0f) / 4.0f;
        const float texel = 2.0f * r / (float)p.res;
        float centre[3] = {eye[0] + fwd[0] * along, eye[1] + fwd[1] * along, eye[2] + fwd[2] * along};
        float cx = floorf(dot3(centre, x) / texel + 0.5f) * texel, cy = floorf(dot3(centre, y) / texel + 0.5f) * texel;
        const float cz = dot3(centre, sun);
        const float back = kBack[i], range = 2.0f * r + back;
        // rows of the clip matrix: x and y across, depth 0 (back metres towards the sun) to 1 (far side)
        const float row[3][4] = {
            {x[0] / r, x[1] / r, x[2] / r, -cx / r},
            {y[0] / r, y[1] / r, y[2] / r, -cy / r},
            {-2.0f * sun[0] / range, -2.0f * sun[1] / range, -2.0f * sun[2] / range, 2.0f * (cz + r + back) / range - 1.0f},
        };
        for (int col = 0; col < 4; ++col) {
            for (int k = 0; k < 3; ++k) {
                c.lightVp[col * 4 + k] = row[k][col];
                c.tex[col * 4 + k] = 0.5f * row[k][col] + (col == 3 ? 0.5f : 0.0f);
            }
            c.lightVp[col * 4 + 3] = c.tex[col * 4 + 3] = col == 3 ? 1.0f : 0.0f;
        }
        c.centre[0] = centre[0], c.centre[1] = centre[1], c.centre[2] = centre[2];
        c.radius = r;
        c.texel = texel;
        c.reach = reach[i];
        c.depthRange = range;
    }
    p.n = n;
    p.fade1 = reach[n - 1];
    p.fade0 = p.fade1 * kFade;
    return true;
}

// A world point through a column-major matrix (w taken as 1: the cascades' are affine).
inline void apply(const float* m, const float* p, float* o) {
    for (int r = 0; r < 3; ++r) o[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r];
}

}  // namespace smap
