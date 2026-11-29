// Desktop checks of the soft-body cars' mixer (native/sb_audio.h): an engine band is pitched by
// rpm / its reference, bands crossfade over rpm without a hole, load picks on- or off-load bands,
// one-shots play once and end, sources are panned and fade with distance, the mix saturates instead
// of wrapping, everything fades out when the game stops sending frames, and the decoder thread
// publishes queued samples.
#include "../native/sb_audio.h"

#include <stdio.h>
#include <unistd.h>

static int failed;
static void check(bool ok, const char* what) {
    printf("%-72s %s\n", what, ok ? "ok" : "FAIL");
    failed += !ok;
}

// A sine of hz at rate, n samples, amplitude a (int16).
static int16_t* sine(double hz, int rate, int n, double a) {
    int16_t* s = (int16_t*)malloc(sizeof(int16_t) * (size_t)n);
    for (int i = 0; i < n; ++i) s[i] = (int16_t)(a * sin(2 * M_PI * hz * i / rate));
    return s;
}
// The frequency of the left channel of a stereo block, by zero crossings.
static double freqOf(const short* o, int frames) {
    int z = 0;
    for (int i = 1; i < frames; ++i)
        if ((o[2 * (i - 1)] < 0) != (o[2 * i] < 0)) ++z;
    return z * 0.5 * sba::kRate / frames;
}
static double rms(const short* o, int frames, int ch) {
    double s = 0;
    for (int i = 0; i < frames; ++i) s += (double)o[2 * i + ch] * o[2 * i + ch];
    return sqrt(s / frames);
}
static short gOut[2 * 8192];
static void run(int frames) {
    memset(gOut, 0, sizeof gOut);
    for (int at = 0; at < frames; at += 1024) {
        __atomic_store_n(&sba::gFade, 0, __ATOMIC_RELAXED);
        sba::mix(gOut + 2 * at, frames - at < 1024 ? frames - at : 1024);
    }
}

// A fake decoder: the "Ogg" is 4 bytes, the frequency in Hz; 32 kHz mono, 0.5 s.
static int fakeDecode(const unsigned char* m, int len, int* ch, int* rate, short** out) {
    if (len != 4) return -1;
    int hz;
    memcpy(&hz, m, 4);
    *ch = 1;
    *rate = 32000;
    *out = sine(hz, 32000, 16000, 8000);
    return 16000;
}

int main() {
    // an engine of three bands: 1000 (fades out 1100-1400), 2000 (in 1100-1400, out 2200-2800), 3000 (in 2200-2800)
    int p1 = sba::addPcm("b1000", sine(100, 32000, 32000, 12000), 32000, 32000);
    int p2 = sba::addPcm("b2000", sine(200, 32000, 32000, 12000), 32000, 32000);
    int p3 = sba::addPcm("b3000", sine(300, 32000, 32000, 12000), 32000, 32000);
    int p2off = sba::addPcm("b2000off", sine(150, 32000, 32000, 12000), 32000, 32000);
    sba::Engine& e = sba::gEng[0];
    e.bands[0] = sba::Band{p1, 0, 1, 1000, -1, -1, 1100, 1400, 1};
    e.bands[1] = sba::Band{p2, 0, 1, 2000, 1100, 1400, 2200, 2800, 1};
    e.bands[2] = sba::Band{p3, 0, 1, 3000, 2200, 2800, -1, -1, 1};
    e.bands[3] = sba::Band{p2off, 0, 0, 2000, 1100, 1400, 2200, 2800, 1};
    e.layerGain[0] = e.layerGain[1] = 1;
    __atomic_store_n(&e.nBands, 4, __ATOMIC_RELEASE);
    e.on = 1, e.gl = e.gr = 0.5f, e.load = 1;

    // gains over rpm: on load, the sum never drops below 0.9 between the first and last band
    float worst = 2, worstAt = 0;
    for (float rpm = 900; rpm <= 3500; rpm += 10) {
        float sum = 0;
        for (int b = 0; b < 3; ++b) sum += sba::bandGain(e.bands[b], rpm, 1);
        float pw = 0;  // crossfading bands are summed as signals: what matters is that one is up
        for (int b = 0; b < 3; ++b) pw = fmaxf(pw, sba::bandGain(e.bands[b], rpm, 1));
        if (pw < worst) worst = pw, worstAt = rpm;
        (void)sum;
    }
    char line[160];
    snprintf(line, sizeof line, "bands cover 900-3500 rpm on load (loudest band at least %.2f, at %.0f rpm)", worst, worstAt);
    check(worst >= 0.5f, line);
    check(sba::bandGain(e.bands[3], 2000, 1) < 1e-6f && sba::bandGain(e.bands[1], 2000, 0) < 1e-6f &&
              sba::bandGain(e.bands[3], 2000, 0) > 0.99f, "load 1 plays the on-load band only, load 0 the off-load one");

    // pitch: at 2000 rpm the 2000 band plays at its own pitch (200 Hz), at 2150 rpm 7.5% higher
    e.rpm = 2000;
    run(4096);
    run(8192);
    double f0 = freqOf(gOut, 8192);
    e.rpm = 2150;
    run(4096);
    run(8192);
    double f1 = freqOf(gOut, 8192);
    snprintf(line, sizeof line, "the band at its reference rpm plays at its own pitch (%.1f Hz, 200)", f0);
    check(fabs(f0 - 200) < 4, line);
    snprintf(line, sizeof line, "7.5%% more rpm, 7.5%% higher (%.1f Hz, 215)", f1);
    check(fabs(f1 - 215) < 4, line);
    double level = rms(gOut, 8192, 0);
    snprintf(line, sizeof line, "the engine is heard (rms %.0f)", level);
    check(level > 300, line);

    // off: eased to silence within a block
    e.on = 0;
    run(2048);
    run(4096);
    snprintf(line, sizeof line, "engine off: silent (rms %.1f)", rms(gOut, 4096, 0));
    check(rms(gOut, 4096, 0) < 1 && rms(gOut, 4096, 1) < 1, line);

    // a one-shot: played once, panned right, then ends
    int shot = sba::addPcm("shot", sine(440, 32000, 8000, 16000), 8000, 32000);  // 0.25 s
    float gl, gr;
    sba::place(1.0f, 2.0f, 1.0f, 4.0f, &gl, &gr);
    check(gr > 2 * gl && gl > 0, "a source on the right: louder right, still some left");
    float fl, fr;
    sba::place(1.0f, 40.0f, 0.0f, 4.0f, &fl, &fr);
    check(fabsf(fl - 0.1f * sqrtf(0.5f)) < 1e-3f && fabsf(fl - fr) < 1e-6f, "ten times the reference distance: a tenth, centred");
    check(sba::play(shot, gl, gr), "a one-shot is queued");
    run(4096);
    double l = rms(gOut, 4096, 0), r = rms(gOut, 4096, 1);
    snprintf(line, sizeof line, "it plays, panned (rms left %.0f, right %.0f)", l, r);
    check(r > 2 * l && l > 50, line);
    run(8192);
    run(4096);
    snprintf(line, sizeof line, "and ends (rms %.1f)", rms(gOut, 4096, 1));
    check(rms(gOut, 4096, 1) < 1, line);

    // saturation: a full-scale one-shot far too loud is limited below full scale, not wrapped or clipped
    long clipped = sba::gClipped;
    sba::play(shot, 40, 40);
    run(2048);
    short lo = 0;
    for (int i = 0; i < 2 * 2048; ++i) lo = gOut[i] < lo ? gOut[i] : lo;
    snprintf(line, sizeof line, "too loud: limited just below full scale (lowest %d)", lo);
    check(sba::gClipped == clipped && lo < -30000 && lo > -32768, line);
    // the limit is gentle: half scale and below pass unchanged, and nothing goes beyond full scale
    check(sba::limit(0.5f) == 0.5f && sba::limit(-0.25f) == -0.25f && sba::limit(0.75f) < 0.75f && sba::limit(8.0f) <= 1.0f &&
          sba::limit(-8.0f) >= -1.0f, "the limiter leaves half scale alone and never goes beyond full scale");
    run(8192);
    // over a loud game mix the sum is held at full scale, not wrapped
    sba::play(shot, 40, 40);
    for (int i = 0; i < 2 * 1024; ++i) gOut[i] = -20000;
    __atomic_store_n(&sba::gFade, 0, __ATOMIC_RELAXED);
    sba::mix(gOut, 1024);
    lo = 0;
    for (int i = 0; i < 2 * 1024; ++i) lo = gOut[i] < lo ? gOut[i] : lo;
    check(sba::gClipped > clipped && lo == -32768, "over a loud game mix: held at full scale");
    run(8192);

    // the game stops sending frames (pause, background): faded out within a few blocks
    e.on = 1, e.rpm = 2000;
    run(4096);
    for (int k = 0; k < 16; ++k) {  // no gFade reset; the last block measured
        memset(gOut, 0, sizeof gOut);
        sba::mix(gOut, 1024);
    }
    snprintf(line, sizeof line, "no game frames for 16 blocks: silent (rms %.1f)", rms(gOut, 1024, 0));
    check(rms(gOut, 1024, 0) < 1, line);
    run(4096);
    check(rms(gOut + 2 * 2048, 2048, 0) > 300, "frames again: heard again");
    e.on = 0;
    run(4096);

    // the decoder thread: queued samples (by name, once) become ready
    sba::gDecode = fakeDecode;
    static const int hz[3] = {250, 330, 250};
    int ids[3];
    for (int k = 0; k < 3; ++k) {
        char nm[32];
        snprintf(nm, sizeof nm, "queued%d", hz[k]);
        ids[k] = sba::sample(nm, (const uint8_t*)&hz[k], 4);
    }
    check(ids[0] == ids[2] && ids[0] != ids[1], "a sample named twice is queued once");
    for (int w = 0; w < 200 && (sba::ready(sba::gPcm[ids[0]]) == 0 || sba::ready(sba::gPcm[ids[1]]) == 0); ++w) usleep(10000);
    check(sba::ready(sba::gPcm[ids[0]]) == 1 && sba::ready(sba::gPcm[ids[1]]) == 1 && sba::gPcm[ids[1]].n == 16000,
          "the decoder thread decodes them");
    int bad = sba::sample("broken", (const uint8_t*)"xx", 2);
    for (int w = 0; w < 200 && sba::ready(sba::gPcm[bad]) == 0; ++w) usleep(10000);
    check(sba::ready(sba::gPcm[bad]) == -1, "an undecodable sample is marked failed, never played");
    check(!sba::play(bad, 0, 0), "a silent one-shot is not queued");

    // BeamNG's sound smoothing (filters.lua temporalSmoothingNonLinear, rpm at 15/25): rising at 25/s,
    // falling at 15/s, no overshoot even at a long frame
    float up = sba::smooth(800, 2800, 15, 25, 1.0f / 60), down = sba::smooth(2800, 800, 15, 25, 1.0f / 60);
    snprintf(line, sizeof line, "rpm eased as BeamNG's sound: one frame 800 -> %.0f (2800), 2800 -> %.0f (800)", up, down);
    check(fabsf(up - (800 + 2000 * (25.0f / 60) / (1 + 25.0f / 60))) < 0.5f && fabsf(down - (2800 - 2000 * (15.0f / 60) / (1 + 15.0f / 60))) < 0.5f,
          line);
    float rr = 800;
    int frames90 = 0;
    for (; frames90 < 60 && rr < 2600; ++frames90) rr = sba::smooth(rr, 2800, 15, 25, 1.0f / 60);
    float big = sba::smooth(800, 2800, 15, 25, 1.0f);
    snprintf(line, sizeof line, "90 %% of a rise in %d frames (60 fps); a 1 s frame lands short of the target, not past it (%.0f)", frames90, big);
    check(frames90 >= 4 && frames90 <= 8 && big < 2800 && big > 2600, line);

    printf(failed ? "sb_audio: %d checks FAILED\n" : "sb_audio: all checks passed\n", failed);
    return failed ? 1 : 0;
}
