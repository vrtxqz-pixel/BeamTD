// The time-of-day model (native/daylight.h) on its own: where the sun and moon stand for an hour,
// heading and height; that "Level's sun" (fromSun) gives back a level's sun; the light, sky light,
// fog and exposure by day, at dusk and at night, near the engine's own day sky at noon; that the
// sky is brightest at the sun (the skybox matches the light); the cubemap face directions; the
// star density; and that no setting gives a NaN.
// Build: c++ -std=c++17 tools/test_daylight.cpp ; run: test_daylight
#include <stdio.h>

#include <initializer_list>

#include "../native/daylight.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

using dl::V3;
static const float kDeg = 3.14159265f / 180.0f;
static float angle(V3 a, V3 b) { return acosf(dl::clampf(dl::dot(dl::unit(a), dl::unit(b)), -1, 1)) / kDeg; }
static bool finite3(V3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }
using dl::lum;  // v95: the model's own (daylight.h), the same weights
static dl::Settings set(float hours, float heading, float height, float bright = 1) {
    dl::Settings s;
    s.on = true, s.hours = hours, s.heading = heading, s.height = height, s.bright = bright;
    return s;
}
static V3 dirOf(float azDeg, float elDeg) {
    return dl::v3(sinf(azDeg * kDeg) * cosf(elDeg * kDeg), sinf(elDeg * kDeg), cosf(azDeg * kDeg) * cosf(elDeg * kDeg));
}

int main() {
    // the sun's path: at noon on the heading at the height; rising a quarter turn left of the
    // heading (facing it: +X for heading 0), setting a quarter turn right; below at midnight
    for (float hd : {0.0f, 90.0f, 200.0f})
        for (float ht : {30.0f, 55.0f, 80.0f}) {
            V3 noon = dl::sunDir(set(12, hd, ht));
            CHECK(angle(noon, dirOf(hd, ht)) < 0.05f, "noon at heading %.0f height %.0f: %.3f %.3f %.3f", hd, ht, noon.x, noon.y, noon.z);
            V3 rise = dl::sunDir(set(6, hd, ht)), down = dl::sunDir(set(18, hd, ht)), night = dl::sunDir(set(0, hd, ht));
            CHECK(angle(rise, dirOf(hd + 90, 0)) < 0.05f && angle(down, dirOf(hd - 90, 0)) < 0.05f, "06:00 and 18:00 on the horizon either side");
            CHECK(angle(night, dirOf(hd + 180, -ht)) < 0.05f, "midnight: under the far horizon");
        }
    // "Level's sun": the hour and heading that put the sun back where a level's is
    int round = 0;
    for (float az = 0; az < 360; az += 30)
        for (float el = 2; el < 62; el += 7) {
            V3 d = dirOf(az, el);
            dl::Settings s = dl::fromSun(d, 65);
            float a = angle(dl::sunDir(s), d);
            round += a < 0.1f;
            CHECK(a < 0.1f, "fromSun(az %.0f el %.0f) misses by %.2f degrees", az, el, a);
            CHECK(s.hours >= 6 && s.hours <= 12 && s.heading >= 0 && s.heading < 360, "fromSun: a morning hour, a heading in 0..360");
        }
    printf("fromSun: %d of %d level suns given back\n", round, 12 * 9);

    // noon, the sun 55 degrees up, as the engine's own day levels have it: near the light it loads
    // from data/env/day.dds (sun 0.72 0.69 0.63, sky light 0.35 0.47 0.72, fog 0.62 0.72 0.85)
    dl::State st;
    dl::compute(set(12, 0, 55), &st);
    printf("noon: light %.3f %.3f %.3f ambient %.3f %.3f %.3f fog %.3f %.3f %.3f\n", st.lightColor.x, st.lightColor.y, st.lightColor.z,
           st.ambient.x, st.ambient.y, st.ambient.z, st.fog.x, st.fog.y, st.fog.z);
    CHECK(angle(st.light, st.sun) < 0.01f && st.night == 0, "by day the light is the sun");
    CHECK(fabsf(st.lightColor.x - 0.72f) < 0.08f && fabsf(st.lightColor.y - 0.69f) < 0.08f && fabsf(st.lightColor.z - 0.63f) < 0.1f, "noon light near the engine's");
    CHECK(fabsf(st.ambient.x - 0.35f) < 0.12f && fabsf(st.ambient.y - 0.47f) < 0.12f && fabsf(st.ambient.z - 0.72f) < 0.12f, "noon sky light near the engine's");
    CHECK(st.ambient.z > st.ambient.x * 1.8f && st.fog.z > st.fog.x, "the sky light and the fog are blue by day");
    CHECK(fabsf(st.fog.x - 0.62f) < 0.25f && fabsf(st.fog.y - 0.72f) < 0.25f && fabsf(st.fog.z - 0.85f) < 0.25f, "noon fog near the engine's");
    CHECK(st.expMin == 1 && st.expMax == 5 && st.brightness == 1 && st.stars == 0, "day exposure as the levels' own, no stars");
    // the sky: blue overhead, its brightest point the sun (where the light comes from)
    V3 zen = dl::sky(st, dl::v3(0, 1, 0));
    CHECK(zen.z > 2.5f * zen.x, "a blue zenith: %.3f %.3f %.3f", zen.x, zen.y, zen.z);
    V3 atSun = dl::sky(st, st.sun);
    float around = 0;
    for (int i = 0; i < 36; ++i) around = fmaxf(around, lum(dl::sky(st, dl::unit(st.sun + dirOf(i * 10.0f, 0) * 0.2f))));
    CHECK(lum(atSun) > 5 * around, "the sun's disc in the sky where the light comes from: %.2f against %.2f", lum(atSun), around);
    V3 ground = dl::sky(st, dirOf(40, -30)), want = (st.lightColor * st.light.y + st.ambient) * 0.18f;
    CHECK(angle(ground, want) < 0.5f && fabsf(lum(ground) - lum(want)) < 0.001f, "below the horizon: the lit ground");

    // the day: the light fades and reddens to sunset, the sky light dims
    float prev = 10;
    for (float h = 12; h <= 17.9f; h += 0.5f) {
        dl::State s;
        dl::compute(set(h, 0, 55), &s);
        CHECK(lum(s.lightColor) <= prev + 1e-4f, "the light fades towards sunset (%.1f h)", h);
        prev = lum(s.lightColor);
    }
    dl::compute(set(17.8f, 0, 55), &st);
    CHECK(st.lightColor.x > 3 * st.lightColor.y && st.lightColor.y > 3 * st.lightColor.z, "sunset light: red, %.3f %.3f %.3f", st.lightColor.x, st.lightColor.y, st.lightColor.z);
    V3 toSun = dl::sky(st, dl::unit(dl::v3(st.sun.x, 0.03f, st.sun.z))), away = dl::sky(st, dl::unit(dl::v3(-st.sun.x, 0.03f, -st.sun.z)));
    CHECK(toSun.x > toSun.z && lum(toSun) > 2 * lum(away), "sunset: the glow on the sun's side");
    V3 zenD = dl::sky(st, dl::v3(0, 1, 0));
    CHECK(zenD.z > zenD.x && zenD.z > zenD.y, "dusk: the sky overhead stays blue (ozone): %.3f %.3f %.3f", zenD.x, zenD.y, zenD.z);

    // night: the moon (opposite the sun) lights it, dim and blue; stars; the exposure may rise
    dl::compute(set(23, 0, 55), &st);
    CHECK(st.night == 1 && angle(st.light, st.moon) < 0.01f && st.moon.y > 0.5f, "at night the light is the moon, up");
    CHECK(lum(st.lightColor) < 2e-5f && lum(st.lightColor) > 0 && st.lightColor.z >= st.lightColor.x, "the night's light: starlight, faint, blue (v92): %.2e %.2e %.2e",
          st.lightColor.x, st.lightColor.y, st.lightColor.z);
    CHECK(st.stars > 0 && st.expMax > 3.5f && lum(st.ambient) < 1e-5f, "night: stars, room for the exposure, a black sky light (v92): %.2e", lum(st.ambient));
    // v91: a low Sun height (the slider's 5 degrees) still gets a dark night - the sun at least 20 degrees
    // under at midnight - and its path does not jump where the night side begins (18:00, the horizon)
    dl::State lo;
    dl::compute(set(23, 0, 5), &lo);
    CHECK(lo.night == 1 && lo.sun.y < -0.3f && lum(lo.ambient) < 1e-5f, "Sun height 5: full night at 23:00 (the sun %.1f degrees under)", -asinf(lo.sun.y) * 57.2958f);
    float jump = 0;
    for (int m = -30; m < 30; ++m)
        jump = fmaxf(jump, angle(dl::sunDir(set(18 + m / 60.0f, 0, 5)), dl::sunDir(set(18 + (m + 1) / 60.0f, 0, 5))));
    CHECK(jump < 0.3f, "Sun height 5: the sun's path continuous at 18:00 (%.3f degrees a minute at most)", jump);
    // v92: a moonless night, pitch black: no disc where the light comes from, the zenith and the horizon black
    V3 atMoon = dl::sky(st, st.moon), zenN = dl::sky(st, dl::v3(0, 1, 0)), horN = dl::sky(st, dl::unit(dl::v3(1, 0.05f, 0)));
    CHECK(lum(atMoon) < 1e-4f && dl::maxc(zenN) < 1e-5f && dl::maxc(horN) < 1e-5f && zenN.z >= zenN.x,
          "a moonless night: no moon, a blue-black sky (zenith %.1e %.1e %.1e)", zenN.x, zenN.y, zenN.z);
    dl::Settings b2 = set(23, 0, 55, 2);
    dl::State st2;
    dl::compute(b2, &st2);
    CHECK(st2.brightness == 2 && st2.expMax == 2 * st.expMax, "Brightness 200%%: twice the target, and the night may rise with it");
    // the hand-over at dusk: no hard jump of the light's colour
    float worst = 0;
    dl::State a, b;
    dl::compute(set(17.5f, 0, 55), &a);
    for (float h = 17.5f; h < 18.8f; h += 1.0f / 60) {
        dl::compute(set(h + 1.0f / 60, 0, 55), &b);
        worst = fmaxf(worst, fabsf(lum(b.lightColor) - lum(a.lightColor)));
        a = b;
    }
    CHECK(worst < 0.05f, "a minute at dusk changes the light by %.3f at most", worst);

    // v95: the weather's overcast. 0 leaves the clear sky exactly as it was; 0.8 hides the sun's disc and dims its
    // light to 36 %; 1 (full rain) is a grey cloud deck, its sky light and fog grey too
    {
        dl::Settings c0 = set(10, 0, 55), c8 = c0, c1 = c0;
        c8.overcast = 0.8f;
        c1.overcast = 1.0f;
        dl::State s0, s8, s1, sc;
        dl::compute(c0, &s0);
        dl::compute(c8, &s8);
        dl::compute(c1, &s1);
        dl::Settings cc = c0;
        cc.overcast = 0;
        dl::compute(cc, &sc);
        const V3 dirs[3] = {dl::v3(0, 1, 0), dirOf(40, 10), s0.light};
        float same = 0;
        for (const V3& d : dirs) same = fmaxf(same, dl::maxc(dl::sky(s0, d) - dl::sky(sc, d)) + dl::maxc(dl::sky(sc, d) - dl::sky(s0, d)));
        CHECK(same == 0 && s0.overcast == 0 && lum(s0.lightColor) == lum(sc.lightColor), "overcast 0: the clear sky and light unchanged");
        CHECK(fabsf(lum(s8.lightColor) - 0.36f * lum(s0.lightColor)) < 1e-4f * (1 + lum(s0.lightColor)), "overcast 0.8: the sun's light at 36 %%");
        const V3 sunAt = dl::sky(s8, s0.light), sun0 = dl::sky(s0, s0.light);
        CHECK(lum(sunAt) < 0.3f * lum(sun0), "overcast 0.8: the sun's disc hidden (%.2f of clear)", lum(sunAt) / fmaxf(1e-6f, lum(sun0)));
        const V3 zen = dl::sky(s1, dl::v3(0, 1, 0)), hor = dl::sky(s1, dirOf(40, 5));
        CHECK(zen.z < 1.1f * zen.x && hor.z < 1.1f * hor.x && s1.fog.z < 1.1f * s1.fog.x && s1.ambient.z < 1.1f * s1.ambient.x,
              "overcast 1: a grey sky (zenith %.3f %.3f %.3f), grey sky light and fog", zen.x, zen.y, zen.z);
    }

    // cubemap faces in GL order: their centres the axes, the edges they share the same directions
    const V3 axes[6] = {dl::v3(1, 0, 0), dl::v3(-1, 0, 0), dl::v3(0, 1, 0), dl::v3(0, -1, 0), dl::v3(0, 0, 1), dl::v3(0, 0, -1)};
    for (int f = 0; f < 6; ++f) CHECK(angle(dl::faceDir(f, 0, 0), axes[f]) < 0.01f, "face %d's centre", f);
    // +X's u = -1 edge is +Z's u = +1 edge; +Y's v = +1 edge (its bottom row) is +Z's v = -1 (top)
    CHECK(angle(dl::faceDir(0, -1, 0.3f), dl::faceDir(4, 1, 0.3f)) < 0.01f, "+X meets +Z");
    CHECK(angle(dl::faceDir(2, 0.3f, 1), dl::faceDir(4, 0.3f, -1)) < 0.01f, "+Y meets +Z");
    CHECK(angle(dl::faceDir(3, 0.3f, -1), dl::faceDir(4, 0.3f, 1)) < 0.01f, "-Y meets +Z");
    CHECK(dl::faceDir(4, 0, 0.9f).y < 0 && dl::faceDir(0, 0.9f, 0).z < 0, "rows go down, columns to the face's right");

    // stars: one cell in about 500
    int cells = 0, starred = 0;
    for (int x = -60; x < 60; ++x)
        for (int z = -60; z < 60; ++z) {
            V3 d = dl::v3((x + 0.5f) / dl::kStarCells, 0.9f, (z + 0.5f) / dl::kStarCells);
            ++cells;
            starred += dl::star(d) > 0;
        }
    CHECK(starred * 350 < cells && starred * 700 > cells, "stars in %d of %d cells", starred, cells);

    // every setting: finite and not negative
    int bad = 0, n = 0;
    for (float h = 0; h <= 24; h += 0.25f)
        for (float hd = 0; hd < 360; hd += 45)
            for (float ht : {5.0f, 30.0f, 60.0f, 90.0f}) {
                dl::State s;
                dl::compute(set(h, hd, ht), &s);
                ++n;
                bool ok = finite3(s.light) && finite3(s.lightColor) && finite3(s.ambient) && finite3(s.fog) && s.lightColor.x >= 0 && s.ambient.x >= 0 &&
                          s.fog.x >= 0 && fabsf(dl::len(s.light) - 1) < 1e-3f && isfinite(s.expMax) && s.expMax >= s.expMin;
                V3 c = dl::sky(s, dirOf(hd + 30, 20));
                ok = ok && finite3(c) && c.x >= 0;
                bad += !ok;
            }
    CHECK(bad == 0, "%d of %d settings give a NaN or a negative", bad, n);

    if (failures) printf("%d daylight checks failed\n", failures);
    else printf("daylight: all checks passed\n");
    return failures ? 1 : 0;
}
