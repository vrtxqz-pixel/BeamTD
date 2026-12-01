// Soft-body car sounds: BeamNG's own engine bands, starters, crashes and glass (a car's SND1 section,
// tools/beam_convert.py --audio), mixed into the engine's audio output. The engine plays clips by
// name with a volume only (no pitch, no position), so the cars bring their own mixer: Audio::mixInto
// (hooked in fp_shim.cpp) fills blocks of up to 1024 frames of 44.1 kHz stereo int16 on the audio
// thread, and mix() adds ours to each. Samples are Ogg Vorbis, decoded by the engine's stb_vorbis on
// a thread of ours when a car model is first spawned (a few seconds for an engine's bands on a phone);
// a sample plays once it is ready. Engine independent but for decode(); tested in tools/test_sb_audio.cpp.
//
// Threads: the game thread sets each engine's parameters and queues one-shots (a ring it alone
// writes); the audio thread reads the parameters and takes the queue; samples are published once,
// decoded, and never freed. No locks on the audio thread.
#pragma once
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace sba {

const int kRate = 44100, kMaxPcm = 512, kMaxEngines = 3, kMaxBands = 128, kVoices = 24, kQueue = 64;

struct Pcm {
    char name[48];
    const uint8_t* ogg;   // the car file's data (owned by its Def, which lives as long as the game)
    uint32_t bytes;
    int16_t* s;           // decoded mono, published by `ready`
    int n, rate;
    int ready;            // 0 queued, 1 decoded, -1 failed
};
Pcm gPcm[kMaxPcm];
int gNPcm;
pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;  // gPcm's queue: game thread and decoder only
bool gThread;
int (*gDecode)(const unsigned char*, int, int*, int*, short**);  // stb_vorbis_decode_memory (the engine's)

// The engine's sound volume (Options > Audio > Sound, Audio::setVolumes), and its mixing level for us.
float gVolume = 1.0f;
const float kMaster = 0.5f;

inline int ready(const Pcm& p) { return __atomic_load_n(&p.ready, __ATOMIC_ACQUIRE); }

inline void* decodeThread(void*) {
    for (;;) {
        int next = -1;
        pthread_mutex_lock(&gLock);
        for (int i = 0; i < gNPcm && next < 0; ++i)
            if (__atomic_load_n(&gPcm[i].ready, __ATOMIC_RELAXED) == 0) next = i;
        if (next < 0) gThread = false;
        pthread_mutex_unlock(&gLock);
        if (next < 0) return nullptr;
        Pcm& p = gPcm[next];
        int ch = 0, rate = 0;
        short* out = nullptr;
        int n = gDecode ? gDecode(p.ogg, (int)p.bytes, &ch, &rate, &out) : -1;
        if (n > 0 && out && ch >= 1 && rate >= 4000) {
            if (ch > 1) {  // to mono
                for (int i = 0; i < n; ++i) {
                    int sum = 0;
                    for (int c = 0; c < ch; ++c) sum += out[i * ch + c];
                    out[i] = (short)(sum / ch);
                }
            }
            p.s = out;
            p.n = n;
            p.rate = rate;
            __atomic_store_n(&p.ready, 1, __ATOMIC_RELEASE);
        } else {
            free(out);
            __atomic_store_n(&p.ready, -1, __ATOMIC_RELEASE);
        }
    }
}

// A sample by name (the same BeamNG sample in two cars is decoded once): its slot, queued for
// decoding if new; -1 when full. Game thread.
inline int sample(const char* name, const uint8_t* ogg, uint32_t bytes) {
    for (int i = 0; i < gNPcm; ++i)
        if (!strncmp(gPcm[i].name, name, sizeof gPcm[i].name)) return i;
    if (gNPcm >= kMaxPcm) return -1;
    pthread_mutex_lock(&gLock);
    Pcm& p = gPcm[gNPcm];
    memset(&p, 0, sizeof p);
    strncpy(p.name, name, sizeof p.name - 1);
    p.ogg = ogg;
    p.bytes = bytes;
    int i = gNPcm++;
    bool start = !gThread;
    gThread = true;
    pthread_mutex_unlock(&gLock);
    if (start) {
        pthread_t t;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &a, decodeThread, nullptr) != 0) {
            pthread_mutex_lock(&gLock);
            gThread = false;
            pthread_mutex_unlock(&gLock);
        }
        pthread_attr_destroy(&a);
    }
    return i;
}
// Already decoded PCM (the desktop test), ready at once. Game thread.
inline int addPcm(const char* name, int16_t* s, int n, int rate) {
    if (gNPcm >= kMaxPcm) return -1;
    pthread_mutex_lock(&gLock);
    Pcm& p = gPcm[gNPcm];
    memset(&p, 0, sizeof p);
    strncpy(p.name, name, sizeof p.name - 1);
    p.s = s;
    p.n = n;
    p.rate = rate;
    __atomic_store_n(&p.ready, 1, __ATOMIC_RELEASE);
    int i = gNPcm++;
    pthread_mutex_unlock(&gLock);
    return i;
}

// ---- engines ---------------------------------------------------------------------------------------
// A band: one sample at a reference rpm, on or off load, faded in and out over rpm ranges (BeamNG's
// "bands" engine events), pitched by rpm / ref.
struct Band { int pcm; uint8_t layer, load; float ref, in0, in1, out0, out1, gain; };
struct Engine {
    // set by the game thread
    Band bands[kMaxBands];
    int nBands;           // published last (release) when the model changes
    float layerGain[2];
    float rpm, load, on, gl, gr;  // on: 0..1 how much it runs (the starter, the key)
    // the audio thread's
    double pos[kMaxBands];
    float cur[kMaxBands];  // each band's gain now, eased to the target over a block
    float curL, curR;
};
Engine gEng[kMaxEngines];

inline float ramp(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    float t = (x - a) / (b - a);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}
// BeamNG's temporalSmoothingNonLinear (lua/common/filters.lua): eased toward the target at `away` per
// second when moving away from zero and `toward` per second when moving towards it, implicitly (no
// overshoot at any dt). Its engine sound takes rpm at (15, 25) and load at (20, 20).
inline float smooth(float cur, float target, float toward, float away, float dt) {
    float dif = target - cur;
    float r = (dif * cur >= 0 ? away : toward) * dt;
    return cur + dif * r / (1 + r);
}
// A band's gain at rpm and load (0 off .. 1 on): its fades over rpm, its load side (equal power).
inline float bandGain(const Band& b, float rpm, float load) {
    float g = b.gain;
    if (b.in0 >= 0) g *= ramp(b.in0, b.in1, rpm);
    if (b.out0 >= 0) g *= 1.0f - ramp(b.out0, b.out1, rpm);
    float l = load < 0 ? 0 : load > 1 ? 1 : load;
    return g * sqrtf(b.load ? l : 1.0f - l);
}

// ---- one-shots -------------------------------------------------------------------------------------
struct Shot { int pcm; float gl, gr, pitch; };
Shot gQueue[kQueue];
unsigned gQHead, gQTail;  // written by the game thread (head) and the audio thread (tail)
struct Voice { int pcm; double pos; float gl, gr, step; bool on; };
Voice gVoice[kVoices];
int gAlive;  // game frames: the audio thread fades everything out when they stop (pause, background)

inline bool play(int pcm, float gl, float gr, float pitch = 1.0f) {
    if (pcm < 0 || pcm >= gNPcm || !(gl + gr > 1e-4f)) return false;
    unsigned h = gQHead, t = __atomic_load_n(&gQTail, __ATOMIC_ACQUIRE);
    if (h - t >= (unsigned)kQueue) return false;
    gQueue[h % kQueue] = Shot{pcm, gl, gr, pitch};
    __atomic_store_n(&gQHead, h + 1, __ATOMIC_RELEASE);
    return true;
}

// Stereo gains for a source at distance d (metres) and side x (-1 left .. 1 right of the listener):
// full within ref metres, then falling as ref / d; panned, never fully to one side.
inline void place(float vol, float d, float x, float ref, float* gl, float* gr) {
    float att = d > ref ? ref / d : 1.0f;
    float p = x < -1 ? -1 : x > 1 ? 1 : x;
    *gl = vol * att * sqrtf(0.5f * (1.0f - 0.7f * p));
    *gr = vol * att * sqrtf(0.5f * (1.0f + 0.7f * p));
}

// ---- the audio thread ------------------------------------------------------------------------------
float gMix[2048 * 2];
int gFade;        // blocks since the last game frame
float gLevel = 1;  // fades to 0 when the game stops drawing
long gBlocks, gClipped;  // harness counters

inline float sampleAt(const Pcm& p, double pos) {
    int i = (int)pos;
    float f = (float)(pos - i);
    int j = i + 1 < p.n ? i + 1 : 0;
    return (p.s[i] + (p.s[j] - p.s[i]) * f) * (1.0f / 32768.0f);
}

inline void mixEngine(Engine& e, int frames) {
    int nb = __atomic_load_n(&e.nBands, __ATOMIC_ACQUIRE);
    float tl = e.gl * e.on, tr = e.gr * e.on;
    float dl = (tl - e.curL) / frames, dr = (tr - e.curR) / frames;
    if (e.curL < 1e-5f && e.curR < 1e-5f && tl < 1e-5f && tr < 1e-5f) {
        e.curL = tl, e.curR = tr;
        return;
    }
    float rpm = e.rpm, load = e.load;
    for (int b = 0; b < nb; ++b) {
        const Band& band = e.bands[b];
        if (band.pcm < 0 || band.pcm >= gNPcm || ready(gPcm[band.pcm]) != 1) continue;
        const Pcm& p = gPcm[band.pcm];
        float target = bandGain(band, rpm, load) * e.layerGain[band.layer];
        float g = e.cur[b], dg = (target - g) / frames;
        e.cur[b] = target;
        if (g < 1e-5f && target < 1e-5f) continue;
        double step = (double)(rpm / band.ref) * p.rate / kRate;
        if (!(step > 0.05) || step > 8) continue;
        double pos = e.pos[b];
        if (pos >= p.n) pos = 0;
        float l = e.curL, r = e.curR;
        for (int i = 0; i < frames; ++i) {
            float v = sampleAt(p, pos) * g;
            gMix[2 * i] += v * l;
            gMix[2 * i + 1] += v * r;
            g += dg, l += dl, r += dr;
            pos += step;
            if (pos >= p.n) pos -= p.n;
        }
        e.pos[b] = pos;
    }
    e.curL = tl, e.curR = tr;
}

inline void startShots() {
    unsigned t = gQTail, h = __atomic_load_n(&gQHead, __ATOMIC_ACQUIRE);
    for (; t != h; ++t) {
        const Shot& s = gQueue[t % kQueue];
        int v = 0;  // a free voice, else the one furthest along
        double best = -1;
        for (int i = 0; i < kVoices; ++i) {
            if (!gVoice[i].on) { v = i; best = -1; break; }
            const Pcm& p = gPcm[gVoice[i].pcm];
            double along = p.n > 0 ? gVoice[i].pos / p.n : 1;
            if (along > best) best = along, v = i;
        }
        const Pcm& p = gPcm[s.pcm];
        if (ready(p) != 1) continue;  // not decoded yet: dropped, a crash is not worth waiting for
        gVoice[v] = Voice{s.pcm, 0.0, s.gl, s.gr, (float)((double)s.pitch * p.rate / kRate), true};
    }
    __atomic_store_n(&gQTail, t, __ATOMIC_RELEASE);
}

// ---- the horn --------------------------------------------------------------------------------------
// BeamNG's horns are FMOD events, not in the cars' files: a two-tone horn made here (420 and 525 Hz, a
// major third, soft-clipped for a horn's buzz; 0.2 s holds whole periods of both, so it loops cleanly),
// played while the driving HUD's horn is held, eased in and out over a block.
float gHornWant;  // game thread: 0, or 1 while held
float gHornCur;   // audio thread
double gHornPos;
int gHornPcm = -1;
int16_t gHornS[kRate / 5];
inline int makeHorn() {
    if (gHornPcm >= 0) return gHornPcm;
    const int n = kRate / 5;
    for (int i = 0; i < n; ++i) {
        double t = (double)i / kRate;
        const double w = 2 * 3.14159265358979 * t;
        double v = tanh(2.5 * sin(420 * w)) + 0.8 * tanh(2.5 * sin(525 * w));
        gHornS[i] = (int16_t)(v * (0.45 / 1.8) * 32767);
    }
    gHornPcm = addPcm("horn", gHornS, n, kRate);
    return gHornPcm;
}
inline void mixHorn(int frames) {
    float want = gHornWant;
    int h = gHornPcm;
    if (h < 0 || h >= gNPcm || ready(gPcm[h]) != 1 || (gHornCur < 1e-5f && want < 1e-5f)) {
        gHornCur = 0;
        gHornPos = 0;
        return;
    }
    const Pcm& p = gPcm[h];
    float g = gHornCur, dg = (want - g) / frames;
    double pos = gHornPos;
    for (int i = 0; i < frames; ++i) {
        float v = sampleAt(p, pos) * g * 0.7f;
        gMix[2 * i] += v;
        gMix[2 * i + 1] += v;
        g += dg;
        if ((pos += 1.0) >= p.n) pos -= p.n;
    }
    gHornCur = want;
    gHornPos = pos;
}

// ---- the indicators' relay ---------------------------------------------------------------------------
// A click on each blink edge (on and off), made here like the horn: a 30 ms burst ringing at 2.2 and
// 3.4 kHz, decaying fast. The game thread counts edges in gTickWant; the audio thread plays each once.
int gTickWant;    // game thread: blink edges so far
int gTickSeen;    // audio thread
double gTickPos = -1;
int gTickPcm = -1;
int16_t gTickS[kRate * 3 / 100];
inline int makeTick() {
    if (gTickPcm >= 0) return gTickPcm;
    const int n = kRate * 3 / 100;
    uint32_t seed = 12345;
    for (int i = 0; i < n; ++i) {
        double t = (double)i / kRate;
        seed = seed * 1664525u + 1013904223u;
        double noise = ((seed >> 8) & 0xffff) / 32768.0 - 1.0;
        double v = (0.55 * sin(2 * 3.14159265358979 * 2200 * t) + 0.35 * sin(2 * 3.14159265358979 * 3400 * t) + 0.25 * noise)
                   * exp(-t * 180.0);
        gTickS[i] = (int16_t)(v * 0.5 * 32767);
    }
    gTickPcm = addPcm("tick", gTickS, n, kRate);
    return gTickPcm;
}
inline void mixTick(int frames) {
    int want = __atomic_load_n(&gTickWant, __ATOMIC_RELAXED);
    int h = gTickPcm;
    if (h < 0 || h >= gNPcm || ready(gPcm[h]) != 1) { gTickSeen = want; return; }
    if (want != gTickSeen) { gTickSeen = want; gTickPos = 0; }
    if (gTickPos < 0) return;
    const Pcm& p = gPcm[h];
    double pos = gTickPos;
    for (int i = 0; i < frames && pos < p.n; ++i, pos += 1.0) {
        float v = sampleAt(p, pos) * 0.6f;
        gMix[2 * i] += v;
        gMix[2 * i + 1] += v;
    }
    gTickPos = pos < p.n ? pos : -1;
}

// After the engine mixed its own sounds into out (frames of stereo int16).
// Our part (x: 1 = full scale) as is up to half scale, then saturating smoothly towards full scale:
// a big crash stacks several voices (the Covet's 50 km/h wall crash peaked at 99.5 % alone), which
// would otherwise clip hard against the game's own sounds.
inline float limit(float x) {
    const float k = 0.5f;
    float a = fabsf(x);
    if (a <= k) return x;
    float y = k + (1 - k) * tanhf((a - k) / (1 - k));
    return x < 0 ? -y : y;
}
inline void mix(short* out, int frames) {
    ++gBlocks;
    startShots();
    int fade = __atomic_add_fetch(&gFade, 1, __ATOMIC_RELAXED);
    gLevel = fade > 8 ? fmaxf(0.0f, gLevel - 0.25f) : fminf(1.0f, gLevel + 0.25f);  // ~0.2 s without game frames
    if (gLevel <= 0) return;
    for (int at = 0; at < frames; at += 1024) {
        int n = frames - at < 1024 ? frames - at : 1024;
        memset(gMix, 0, sizeof(float) * 2 * (size_t)n);
        for (Engine& e : gEng) mixEngine(e, n);
        mixHorn(n);
        mixTick(n);
        for (Voice& v : gVoice) {
            if (!v.on) continue;
            const Pcm& p = gPcm[v.pcm];
            double pos = v.pos;
            for (int i = 0; i < n; ++i) {
                if (pos >= p.n - 1) { v.on = false; break; }
                float s = sampleAt(p, pos);
                gMix[2 * i] += s * v.gl;
                gMix[2 * i + 1] += s * v.gr;
                pos += v.step;
            }
            v.pos = pos;
        }
        float g = kMaster * gVolume * gLevel;
        short* o = out + 2 * at;
        for (int i = 0; i < 2 * n; ++i) {
            float v = o[i] + limit(gMix[i] * g) * 32767.0f;
            if (v > 32767) v = 32767, ++gClipped;
            if (v < -32768) v = -32768, ++gClipped;
            o[i] = (short)v;
        }
    }
}

}  // namespace sba
