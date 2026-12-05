// The engine's barrel distortion (Options > Barrel distortion, options.gfx.barrel; v93): its last 3D pass
// (Barrel::render, "tonemap + barrel") draws each screen pixel from the picture at a point nearer the
// middle, so the picture on the screen is magnified about 1 / 0.9 at its middle and less towards the edges,
// and darkened a little at the edges. Its fragment shader (from the engine library):
//     float aspectRatio = uPixelSize.x / uPixelSize.x;          // 1: the engine divides x by x
//     vec2 tc = (2.0*vUv - vec2(1.0)) * vec2(1.0, aspectRatio);
//     float r = length(tc);
//     float r2 = r*(0.9 + 0.05*r*r);
//     vec2 barrelTc = normalize(tc)*r2 / vec2(1.0, aspectRatio);
//     tc = mix(vUv, (barrelTc + vec2(1.0))*0.5, uAmount);
//     float l = 1.0 - clamp((r2-0.6)*1.5, 0.0, 1.0) * 0.2;      // (plus 1 % of grain)
//     glFragColor = texture(uTexture, tc) * l;
// In the picture's normalized device coordinates: the screen point p shows the picture's point
// q = p (1 - a (0.1 - 0.05 |p|^2)), a = uAmount, |p| measured in those coordinates (not in pixels).
// Anything drawn over the finished picture at a 3D point's projection q (the cars' light flares) belongs at
// the p that shows q: inverse(). Engine-independent (tools/test_barrel.cpp); native/flare_gl.h's vertex
// shader does the same in GLSL (keep the two alike).
#pragma once
#include <math.h>

namespace barrel {

// The picture's point the screen point (px, py) shows, amount a.
inline void forward(float px, float py, float a, float* qx, float* qy) {
    const float r = sqrtf(px * px + py * py), s = 1.0f - a * (0.1f - 0.05f * r * r);
    *qx = px * s;
    *qy = py * s;
}

// The screen point that shows the picture's point (qx, qy), amount a in [0, 1]: |q| = |p| (1 - 0.1 a) +
// 0.05 a |p|^3 rises with |p|, so Newton's method from |q| / (1 - 0.1 a) settles in a few steps.
inline void inverse(float qx, float qy, float a, float* px, float* py) {
    const float rq = sqrtf(qx * qx + qy * qy);
    if (a <= 0.0f || rq < 1e-7f) { *px = qx; *py = qy; return; }
    const float k = 1.0f - 0.1f * a;
    float r = rq / k;
    for (int i = 0; i < 4; ++i) r -= (r * k + 0.05f * a * r * r * r - rq) / (k + 0.15f * a * r * r);
    *px = qx * (r / rq);
    *py = qy * (r / rq);
}

// The pass's darkening at the screen point (px, py), whatever the amount (grain left out).
inline float vignette(float px, float py) {
    const float r = sqrtf(px * px + py * py), r2 = r * (0.9f + 0.05f * r * r);
    const float t = fminf(1.0f, fmaxf(0.0f, (r2 - 0.6f) * 1.5f));
    return 1.0f - t * 0.2f;
}

}  // namespace barrel
