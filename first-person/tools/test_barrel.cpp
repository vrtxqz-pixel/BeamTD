// native/barrel.h (v93): the engine's barrel distortion and its inverse, which places the cars' light flares
// where the distorted picture shows their lamps. Checked against the engine shader's own formula, and
// against the user's v92 phone screenshot (2400 x 1080, Barrel distortion on): every flare sat about 0.91
// of the way to the screen's middle from its lit lens.
#include <math.h>
#include <stdio.h>

#include <initializer_list>

#include "../native/barrel.h"

static int gFail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); ++gFail; } } while (0)

// The engine's fragment shader, as written (vUv in [0, 1], the sampled picture's coordinate out).
static void engineShader(float u, float v, float amount, float* tu, float* tv) {
    const float aspectRatio = 1.0f;  // uPixelSize.x / uPixelSize.x
    float tx = (2.0f * u - 1.0f), ty = (2.0f * v - 1.0f) * aspectRatio;
    const float r = sqrtf(tx * tx + ty * ty), r2 = r * (0.9f + 0.05f * r * r);
    const float bx = (r > 0 ? tx / r : 0) * r2, by = (r > 0 ? ty / r : 0) * r2 / aspectRatio;
    *tu = u + ((bx + 1.0f) * 0.5f - u) * amount;
    *tv = v + ((by + 1.0f) * 0.5f - v) * amount;
}

int main() {
    // forward() is the shader in device coordinates
    float worst = 0;
    for (int i = 0; i <= 20; ++i)
        for (int j = 0; j <= 20; ++j)
            for (float a : {0.0f, 0.5f, 1.0f}) {
                const float px = -1.0f + 0.1f * (float)i, py = -1.0f + 0.1f * (float)j;
                float tu, tv, qx, qy;
                engineShader((px + 1) * 0.5f, (py + 1) * 0.5f, a, &tu, &tv);
                barrel::forward(px, py, a, &qx, &qy);
                worst = fmaxf(worst, fmaxf(fabsf(qx - (tu * 2 - 1)), fabsf(qy - (tv * 2 - 1))));
            }
    CHECK(worst < 1e-5f, "forward() differs from the engine's shader by %g", worst);
    printf("barrel: forward() is the engine's shader within %.1e over the screen, amounts 0, 0.5 and 1\n", worst);

    // inverse() undoes it: the screen point that shows a projected point
    float back = 0;
    for (int i = 0; i <= 40; ++i)
        for (int j = 0; j <= 40; ++j)
            for (float a : {0.25f, 1.0f}) {
                const float qx = -1.0f + 0.05f * (float)i, qy = -1.0f + 0.05f * (float)j;
                float px, py, rx, ry;
                barrel::inverse(qx, qy, a, &px, &py);
                barrel::forward(px, py, a, &rx, &ry);
                back = fmaxf(back, fmaxf(fabsf(rx - qx), fabsf(ry - qy)));
            }
    float px, py;
    barrel::inverse(0.3f, -0.2f, 0.0f, &px, &py);
    CHECK(back < 1e-5f && px == 0.3f && py == -0.2f, "inverse(): forward(inverse(q)) off by %g; amount 0 moved (%g %g)", back, px, py);
    printf("barrel: forward(inverse(q)) = q within %.1e; amount 0 leaves the point\n", back);

    // the user's screenshot (2400 x 1080, Barrel distortion on): each flare (drawn at the lamp's projection)
    // against its lit lens (where the distorted picture shows it), in pixels from the screen's middle
    struct Lamp { const char* name; float lensX, lensY, flareX, flareY; } lamps[] = {
        {"near headlight", 59, 256, 54, 234}, {"far headlight", 222, 206, 202, 187}, {"side marker", -58, 243, -53, 221}};
    for (const Lamp& L : lamps) {
        float qx, qy, sx, sy;
        barrel::forward(L.lensX / 1200.0f, L.lensY / 540.0f, 1.0f, &qx, &qy);
        barrel::inverse(L.flareX / 1200.0f, L.flareY / 540.0f, 1.0f, &sx, &sy);
        const float ex = qx * 1200 - L.flareX, ey = qy * 540 - L.flareY;
        CHECK(fabsf(ex) < 4 && fabsf(ey) < 4, "%s: the projection the picture shows at the lens (%.0f %.0f) is %+.1f %+.1f px from the "
              "phone's flare", L.name, L.lensX, L.lensY, ex, ey);
        printf("barrel: %s: lens %+.0f %+.0f px from the middle, v92's flare %+.0f %+.0f, the undistorted projection there %+.1f "
               "%+.1f; v93 draws the flare at %+.1f %+.1f\n", L.name, L.lensX, L.lensY, L.flareX, L.flareY, qx * 1200, qy * 540,
               sx * 1200, sy * 540);
    }
    // the vignette: none in the middle, a fifth at the corners
    CHECK(barrel::vignette(0, 0) == 1.0f && fabsf(barrel::vignette(1, 1) - 0.8f) < 1e-6f, "vignette: %g in the middle, %g in a corner",
          barrel::vignette(0, 0), barrel::vignette(1, 1));
    printf(gFail ? "barrel: %d FAILED\n" : "barrel: all checks passed\n", gFail);
    return gFail ? 1 : 0;
}
