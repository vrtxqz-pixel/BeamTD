// Desktop test of the sharp-upscaling decisions (native/upscale.h, without GL).
// Build: c++ -std=c++17 tools/test_upscale.cpp
#include <math.h>
#include <stdio.h>

#define US_NO_GL
#include "../native/upscale.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

int main() {
    CHECK(us::shouldUpscale(true, true, 0, 1200, 540, 2400, 1080), "50%% on the phone's screen");
    CHECK(us::shouldUpscale(true, true, 0, 960, 432, 2400, 1080), "40%%");
    CHECK(!us::shouldUpscale(false, true, 0, 1200, 540, 2400, 1080), "option off: the engine's stretch");
    CHECK(!us::shouldUpscale(true, false, 0, 1200, 540, 2400, 1080), "another program");
    CHECK(!us::shouldUpscale(true, true, 7, 1200, 540, 2400, 1080), "drawing into a framebuffer, not the screen");
    CHECK(!us::shouldUpscale(true, true, 0, 2400, 1080, 2400, 1080), "100%%: nothing to stretch");
    CHECK(us::shouldUpscale(true, true, 0, 2400, 1079, 2400, 1080), "smaller in one direction");
    CHECK(!us::shouldUpscale(true, true, 0, 0, 0, 2400, 1080), "no picture size (no GLES 3.1 query)");
    CHECK(!us::shouldUpscale(true, true, 0, 1200, 540, 0, 0), "no viewport");

    float v[4];
    us::viewportInfo(1200, 540, v);
    CHECK(fabsf(v[0] - 1.0f / 1200) < 1e-9f && fabsf(v[1] - 1.0f / 540) < 1e-9f && v[2] == 1200 && v[3] == 540, "ViewportInfo");

    us::Kinds k;
    CHECK(k.get(42) == us::UNKNOWN, "unseen program");
    k.set(42, us::COMPOSITE);
    k.set(6, us::OTHER);
    CHECK(k.get(42) == us::COMPOSITE && k.get(6) == us::OTHER, "remembered");
    k.set(42, us::UNKNOWN);
    CHECK(k.get(42) == us::UNKNOWN, "linked again: forgotten");
    k.set(us::Kinds::kMax + 5, us::COMPOSITE);
    CHECK(k.get(us::Kinds::kMax + 5) == us::UNKNOWN, "names past the table are always looked up");

    CHECK(us::gles31("OpenGL ES 3.2 V@0676.42 (GIT@...) (Date:...)"), "Adreno 740");
    CHECK(us::gles31("OpenGL ES 3.2 v1.r46p0-01eac0.8a2fc4f1d6d1e6a4bc8d0a2a1b0a6e0b"), "Mali");
    CHECK(us::gles31("OpenGL ES 3.1 Mesa 25.2.8"), "3.1");
    CHECK(!us::gles31("OpenGL ES 3.0 V@415.0"), "3.0 only: off");
    CHECK(!us::gles31("OpenGL ES 2.0") && !us::gles31(nullptr) && !us::gles31("garbage"), "older or unreadable: off");
    printf("upscale: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
