// What broke off what. The engine makes a new body of every piece that breaks off another one:
// splitBodyIntoIslands after a hit (the parts no longer touching the rest), spawnDebrisBodies for
// what a big hole cuts loose. Teardown gives such a piece a new handle too, so a mod deleting its
// object (the KVN blowing up: Delete(drone) and its jointed bodies) missed every piece that had
// broken off it before (a bullet, the crash, our trigger hole), and they stayed as debris.
// fp_shim.cpp's hooks note each new body's source here; mod_glue.h's Delete(body) takes along
// the body's pieces, and pieces of its pieces. A deleted body's voxels stay in the scene (the
// engine cannot remove a body), so a hole cut there later still breaks pieces off it: those are
// born deleted and hidden once the engine has finished making them (late()). Bodies are only
// ever appended, so a piece is always newer than its source and one pass in body order finds
// them all. Engine independent; tested in tools/test_split_from.cpp.
#pragma once
#include <stdint.h>
#include <string.h>

namespace splitf {

const int kMax = 1 << 16;
int gFrom[kMax];      // body -> the body it broke off + 1 (0: none, or not tracked)
uint8_t gGone[kMax];  // 1: broke off a deleted body, still to hide; 2: deleted
uint8_t gOwn[kMax];   // made by a mod (mod_glue.h makeBody)
int gLateMin = kMax;  // the oldest body still to hide

inline void reset() {  // a new level: new bodies
    memset(gFrom, 0, sizeof gFrom);
    memset(gGone, 0, sizeof gGone);
    memset(gOwn, 0, sizeof gOwn);
    gLateMin = kMax;
}
inline void own(int b) {
    if (b >= 0 && b < kMax) gOwn[b] = 1;
}
inline void note(int piece, int from) {
    if (from < 0 || piece <= from || piece >= kMax) return;
    gFrom[piece] = from + 1;
    if (gGone[from] && !gGone[piece]) {
        gGone[piece] = 1;
        if (piece < gLateMin) gLateMin = piece;
    }
}
inline int from(int b) { return b >= 0 && b < kMax ? gFrom[b] - 1 : -1; }
// The object body b belongs to: the mod's body it broke off (through pieces of pieces), else b. A
// split can move a joint's shape into a piece, so a mod reaching its object through the joint
// (GetJointedBodies) gets the piece; deleting that means the whole object. Pieces of the map's
// bodies stay apart: only what broke off them goes along.
inline int object(int b) {
    int top = b;
    for (int f = from(top); f >= 0; f = from(top)) top = f;
    return top != b && gOwn[top] ? top : b;
}

// Deleting body b (of the first n bodies): fn(i) for each body that broke off it, directly or off
// one of its pieces; all of them are deleted from then on.
template <typename F> inline int pieces(int b, int n, F fn) {
    static uint8_t in[kMax];
    if (b < 0 || b >= kMax) return 0;
    if (n > kMax) n = kMax;
    in[b] = 1;
    gGone[b] = 2;
    int found = 0;
    for (int i = b + 1; i < n; ++i) {
        int f = gFrom[i] - 1;
        in[i] = f >= b && in[f];
        if (in[i]) {
            gGone[i] = 2;
            fn(i);
            ++found;
        }
    }
    return found;
}
// fn(i) for each piece that broke off a deleted body since the last call.
template <typename F> inline int late(int n, F fn) {
    if (n > kMax) n = kMax;
    int found = 0;
    for (int i = gLateMin; i < n; ++i)
        if (gGone[i] == 1) {
            gGone[i] = 2;
            fn(i);
            ++found;
        }
    gLateMin = kMax;
    return found;
}

}  // namespace splitf
