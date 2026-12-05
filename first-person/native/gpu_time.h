// The GPU's time per frame for the FPS overlay (v89): GL_EXT_disjoint_timer_query's TIME_ELAPSED queries,
// one after another round the frame's parts (only one may run at a time): before the 3D picture, the sun's
// shadow maps (shadowmap_gl.h), the G-buffer (the voxel world, a BeamNG map and the soft-body cars: one
// render pass, not split) and the rest up to eglSwapBuffers (lighting, effects, the HUD). Read back a few
// frames late, so nothing waits for the GPU, and only while the overlay asks for them (FpGetPerf).
// Included by fp_shim.cpp inside its namespace (nowSec).
#pragma once

namespace gpuT {
// v94: the time after the G-buffer split by the engine's program in use (classify, at link): its sun, ambient,
// reflection, lamp and volumetric fog passes; AFTER holds the rest (the composite, bloom, exposure, TAA, the
// tonemap, the HUD). v95: RAIN is ours (rain_gl.h: the cover map, the streaks, the drops and their picture).
enum { BEFORE, SHADOWMAPS, GBUFFER, AFTER, SUN, AMBIENT, REFLECT, LAMPS, FOG, RAIN, NPART, TOTAL = NPART };
const GLenum kTimeElapsed = 0x88BF, kDisjoint = 0x8FBB;  // GL_TIME_ELAPSED_EXT, GL_GPU_DISJOINT_EXT
const int kRing = 4, kPerFrame = 32;
struct Frame { GLuint q[kPerFrame]; int part[kPerFrame]; int n; bool pending; };
Frame gRing[kRing];
int gCur = 0;       // the frame being measured
int gOpen = -1;     // the query running (index in gRing[gCur]), or -1
int gState = 0;     // 0 not measured yet, 1 measured, 2 no timer queries on this GPU
float gLast[NPART + 1], gWorst[NPART + 1], gWorstNext[NPART + 1];
double gAskedAt = -1, gWindowAt = 0;
bool gTried = false, gOk = false;
// v94: each engine program's part by the uniforms it holds (0: not one of the passes split out), by GL name
const int kClassed = 4096;
uint8_t gClass[kClassed];
inline void classify(GLuint p) {
    if (p >= (GLuint)kClassed) return;
    GLint linked = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &linked);
    auto has = [&](const char* u) { return glGetUniformLocation(p, u) >= 0; };
    int c = 0;
    if (linked) {
        if (has("uLightSpread") && has("uLightLength")) c = SUN;
        else if (has("uAmbientColorAvg")) c = AMBIENT;
        else if ((has("uCubeMap") && has("uJitter") && has("uMaterial")) || (has("uNew") && has("uOld") && has("uMaterial"))) c = REFLECT;
        else if ((has("uLightType") && has("uLightData")) || has("uLampRange") || has("uLampTexel")) c = LAMPS;
        else if (has("uFogScale") || has("uMaxMarch")) c = FOG;
    }
    gClass[p] = (uint8_t)c;
}

inline void asked() { gAskedAt = nowSec(); }  // FpGetPerf: the overlay is showing
bool gForce = false;  // v94: the harness's "gpu on": measured without the overlay
inline bool on() {
    if (!gForce && (gAskedAt < 0 || nowSec() - gAskedAt > 1.0)) return false;
    if (!gTried) {
        gTried = true;
        const char* ext = (const char*)glGetString(GL_EXTENSIONS);
        gOk = ext && strstr(ext, "GL_EXT_disjoint_timer_query");
        if (gOk) {
            for (Frame& f : gRing) glGenQueries(kPerFrame, f.q);
            GLint disjoint = 0;
            glGetIntegerv(kDisjoint, &disjoint);  // clears it
        }
        if (!gOk) gState = 2;
    }
    return gOk;
}
inline void end() {
    if (gOpen < 0) return;
    glEndQuery(kTimeElapsed);
    gOpen = -1;
}
// The frame's next part starts here.
inline void mark(int part) {
    end();
    if (!on()) return;
    Frame& f = gRing[gCur];
    if (f.pending || f.n >= kPerFrame) return;
    glBeginQuery(kTimeElapsed, f.q[f.n]);
    f.part[f.n] = part;
    gOpen = f.n++;
}
// v95: the part being measured (-1: none), to go back to after a part of ours in the middle of another
inline int current() { return gOpen >= 0 ? gRing[gCur].part[gOpen] : -1; }
// v94: the engine switched programs (glUseProgram): past the G-buffer a pass of another part gets its own query
// (two kept back for the frame's end)
inline void program(GLuint p) {
    if (gOpen < 0) return;
    const Frame& f = gRing[gCur];
    const int cur = f.part[gOpen];
    if (cur < AFTER) return;
    const int c = p < (GLuint)kClassed && gClass[p] ? gClass[p] : AFTER;
    if (c == cur || f.n >= kPerFrame - 2) return;
    mark(c);
}

// v94, the harness's "gpu finish": each engine program's time by the wall clock, the GPU finished at every switch
// (the desktop's software GPU draws a pass only when its picture is flushed, so its timer queries put a pass's
// time on a later one); "gpu programs" lists the costliest. Not for the phone: glFinish stalls the frame.
bool gFinish = false;
const GLuint kOursShadow = 0xFFFFFF01u, kOursMap = 0xFFFFFF02u, kOursCars = 0xFFFFFF03u, kOursRain = 0xFFFFFF04u;  // our own draws' rows (rain: v95)
GLuint gProg = 0;
double gProgAt = 0;
struct ProgTime { GLuint p; double ms; };
const int kProgTimes = 96;
ProgTime gProgTimes[kProgTimes];
int gNProgTimes = 0, gFinishFrames = 0;
inline void finishSwitch(GLuint next) {
    if (!gFinish) return;
    glFinish();
    const double t = nowSec();
    if (gProg) {
        int i = 0;
        while (i < gNProgTimes && gProgTimes[i].p != gProg) ++i;
        if (i == gNProgTimes && gNProgTimes < kProgTimes) gProgTimes[gNProgTimes++] = ProgTime{gProg, 0};
        if (i < gNProgTimes) gProgTimes[i].ms += (t - gProgAt) * 1000.0;
    }
    gProg = next;
    gProgAt = t;
}
// A lost context (the app paused) took the query names with it: start again with new ones.
inline void reset() {
    for (Frame& f : gRing) { f.n = 0; f.pending = false; }
    gCur = 0;
    gOpen = -1;
    gTried = gOk = false;
    if (gState == 2) gState = 0;
    memset(gClass, 0, sizeof gClass);  // the programs are the new context's
}
// The oldest frames' times, once the GPU has them all (queries finish in order: the last one says).
// gRing[gCur] is the oldest once swapBefore has moved on, so the frames are read oldest first.
inline void collect() {
    for (int k = 0; k < kRing; ++k) {
        Frame& f = gRing[(gCur + k) % kRing];
        if (!f.pending) continue;
        if (!glIsQuery(f.q[f.n - 1])) { reset(); return; }  // a begun query is a name in a live context
        GLuint avail = 0;
        glGetQueryObjectuiv(f.q[f.n - 1], GL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) return;
        GLint disjoint = 0;
        glGetIntegerv(kDisjoint, &disjoint);
        float ms[NPART + 1] = {};
        for (int i = 0; i < f.n; ++i) {
            GLuint ns = 0;
            glGetQueryObjectuiv(f.q[i], GL_QUERY_RESULT, &ns);
            ms[f.part[i]] += ns * 1e-6f;
        }
        f.pending = false;
        f.n = 0;
        if (disjoint) continue;  // the GPU's clock jumped (power state): this frame's numbers mean nothing
        for (int p = 0; p < NPART; ++p) ms[TOTAL] += ms[p];
        for (int p = 0; p <= NPART; ++p) {
            gLast[p] = ms[p];
            gWorstNext[p] = fmaxf(gWorstNext[p], ms[p]);
        }
        gState = 1;
    }
}
// At eglSwapBuffers, before it: this frame's queries out, the oldest read; and after it, the next frame's first.
inline void swapBefore() {
    if (gFinish) {
        finishSwitch(gProg);  // the frame's last program up to the swap
        ++gFinishFrames;
    }
    end();
    if (!gOk) return;
    Frame& f = gRing[gCur];
    if (f.n > 0) {
        f.pending = true;
        gCur = (gCur + 1) % kRing;
    }
    collect();
    const double now = nowSec();
    if (now - gWindowAt > 2.0) {
        for (int p = 0; p <= NPART; ++p) { gWorst[p] = gWorstNext[p]; gWorstNext[p] = 0; }
        gWindowAt = now;
    }
}
inline void swapAfter() { mark(BEFORE); }
}  // namespace gpuT
