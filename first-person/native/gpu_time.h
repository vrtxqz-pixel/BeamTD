// The GPU's time per frame for the FPS overlay (v89): GL_EXT_disjoint_timer_query's TIME_ELAPSED queries,
// one after another round the frame's parts (only one may run at a time): before the 3D picture, the sun's
// shadow maps (shadowmap_gl.h), the G-buffer (the voxel world, a BeamNG map and the soft-body cars: one
// render pass, not split) and the rest up to eglSwapBuffers (lighting, effects, the HUD). Read back a few
// frames late, so nothing waits for the GPU, and only while the overlay asks for them (FpGetPerf).
// Included by fp_shim.cpp inside its namespace (nowSec).
#pragma once

namespace gpuT {
enum { BEFORE, SHADOWMAPS, GBUFFER, AFTER, NPART, TOTAL = NPART };
const GLenum kTimeElapsed = 0x88BF, kDisjoint = 0x8FBB;  // GL_TIME_ELAPSED_EXT, GL_GPU_DISJOINT_EXT
const int kRing = 4, kPerFrame = 16;
struct Frame { GLuint q[kPerFrame]; int part[kPerFrame]; int n; bool pending; };
Frame gRing[kRing];
int gCur = 0;       // the frame being measured
int gOpen = -1;     // the query running (index in gRing[gCur]), or -1
int gState = 0;     // 0 not measured yet, 1 measured, 2 no timer queries on this GPU
float gLast[NPART + 1], gWorst[NPART + 1], gWorstNext[NPART + 1];
double gAskedAt = -1, gWindowAt = 0;
bool gTried = false, gOk = false;

inline void asked() { gAskedAt = nowSec(); }  // FpGetPerf: the overlay is showing
inline bool on() {
    if (gAskedAt < 0 || nowSec() - gAskedAt > 1.0) return false;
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
// A lost context (the app paused) took the query names with it: start again with new ones.
inline void reset() {
    for (Frame& f : gRing) { f.n = 0; f.pending = false; }
    gCur = 0;
    gOpen = -1;
    gTried = gOk = false;
    if (gState == 2) gState = 0;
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
