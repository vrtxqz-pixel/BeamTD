// Decides which touch pointers the engine sees, so fingers on our native
// buttons (FIRE, SWAP) never turn into camera look. Pure logic, unit-tested by
// tools/test_touch.cpp.
#pragma once

#include <stdint.h>

namespace tr {

// Values match AMOTION_EVENT_ACTION_* in <android/input.h>.
enum { DOWN = 0, UP = 1, MOVE = 2, CANCEL = 3, POINTER_DOWN = 5, POINTER_UP = 6, MASK = 0xff, IDX_SHIFT = 8 };

const int kMaxCaptured = 4;

// Pointers that went down on one of our buttons, until they lift.
struct Router {
    int32_t id[kMaxCaptured];
    int button[kMaxCaptured];
    int n = 0;
    bool held(int b) const { for (int i = 0; i < n; ++i) if (button[i] == b) return true; return false; }
    int find(int32_t pid) const { for (int i = 0; i < n; ++i) if (id[i] == pid) return i; return -1; }
    void drop(int k) { id[k] = id[n - 1]; button[k] = button[n - 1]; --n; }
    void clear() { n = 0; }
};

struct Result {
    int pressed;     // button newly pressed by this event, 0 if none
    bool swallow;    // every pointer in the event is captured: hide it
    bool remapped;   // engine should see map[0..n) and action
    int n;
    int map[16];
    int32_t action;
};

// classify(x, y) returns the button under a point, 0 for none.
template <typename Classify>
Result route(Router& r, int32_t action, int count, const int32_t* ids, const float* xs, const float* ys,
             Classify classify) {
    Result res = {0, false, false, 0, {}, action};
    if (count > 16) count = 16;
    int32_t masked = action & MASK;
    int idx = (action >> IDX_SHIFT) & 0xff;
    if (masked == DOWN) { idx = 0; r.clear(); }  // a fresh gesture: nothing can still be held
    if ((masked == DOWN || masked == POINTER_DOWN) && idx < count && r.n < kMaxCaptured && r.find(ids[idx]) < 0) {
        int b = classify(xs[idx], ys[idx]);
        if (b) { r.id[r.n] = ids[idx]; r.button[r.n] = b; ++r.n; res.pressed = b; }
    }
    bool any = false;
    for (int i = 0; i < count; ++i) {
        if (r.find(ids[i]) >= 0) any = true;
        else res.map[res.n++] = i;
    }
    bool actCaptured = idx < count && r.find(ids[idx]) >= 0;
    // Releases take effect after this event has been filtered.
    if (masked == UP || masked == CANCEL) r.clear();
    else if (masked == POINTER_UP && actCaptured) r.drop(r.find(ids[idx]));

    if (!any) { res.n = 0; return res; }
    if (res.n == 0) { res.swallow = true; return res; }
    res.remapped = true;
    res.action = masked;
    if (masked == POINTER_DOWN || masked == POINTER_UP) {
        if (actCaptured) {
            res.action = MOVE;
        } else {
            int ni = 0;
            for (int k = 0; k < res.n; ++k) if (res.map[k] == idx) ni = k;
            if (res.n == 1) res.action = masked == POINTER_DOWN ? DOWN : UP;
            else res.action = masked | (ni << IDX_SHIFT);
        }
    }
    return res;
}

}  // namespace tr
