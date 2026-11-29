// Unit tests for native/touch_route.h. Build: c++ -std=c++17 tools/test_touch.cpp
#include <stdio.h>
#include <stdlib.h>

#include "../native/touch_route.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// FIRE circle at (100,100) and SWAP circle at (100,300), both r=20; the stick is anywhere else.
static int classify(float x, float y) {
    if ((x - 100) * (x - 100) + (y - 100) * (y - 100) <= 400) return 1;
    if ((x - 100) * (x - 100) + (y - 300) * (y - 300) <= 400) return 2;
    return 0;
}
static int none(float, float) { return 0; }

int main() {
    using namespace tr;
    {   // FIRE alone: press and release are hidden from the engine.
        Router r;
        int32_t id[] = {7}; float x[] = {100}, y[] = {100};
        Result d = route(r, DOWN, 1, id, x, y, classify);
        CHECK(d.swallow && d.pressed == 1 && r.held(1));
        Result m = route(r, MOVE, 1, id, x, y, classify);
        CHECK(m.swallow && m.pressed == 0 && r.held(1));
        Result u = route(r, UP, 1, id, x, y, classify);
        CHECK(u.swallow && !r.held(1));
        // A second tap fires again.
        Result d2 = route(r, DOWN, 1, id, x, y, classify);
        CHECK(d2.swallow && d2.pressed == 1 && r.held(1));
        route(r, UP, 1, id, x, y, classify);
    }
    {   // Moving with the left thumb, then holding FIRE, then releasing FIRE.
        Router r;
        int32_t id1[] = {1}; float x1[] = {300}, y1[] = {500};
        Result a = route(r, DOWN, 1, id1, x1, y1, classify);
        CHECK(!a.swallow && !a.remapped && !r.held(1));
        int32_t id2[] = {1, 2}; float x2[] = {300, 105}, y2[] = {500, 95};
        Result b = route(r, POINTER_DOWN | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(r.held(1) && b.pressed == 1 && b.remapped && b.n == 1 && b.map[0] == 0 && b.action == MOVE);
        Result c = route(r, MOVE, 2, id2, x2, y2, classify);
        CHECK(c.remapped && c.n == 1 && c.map[0] == 0 && c.action == MOVE);
        Result d = route(r, POINTER_UP | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(!r.held(1) && d.remapped && d.action == MOVE && d.n == 1);
        Result e = route(r, MOVE, 1, id1, x1, y1, classify);
        CHECK(!e.remapped && !e.swallow);
    }
    {   // FIRE first, then the thumb goes down and up while FIRE stays held.
        Router r;
        int32_t id1[] = {4}; float x1[] = {100}, y1[] = {100};
        CHECK(route(r, DOWN, 1, id1, x1, y1, classify).swallow);
        int32_t id2[] = {4, 9}; float x2[] = {100, 400}, y2[] = {100, 450};
        Result b = route(r, POINTER_DOWN | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(r.held(1) && b.remapped && b.n == 1 && b.map[0] == 1 && b.action == DOWN);
        Result c = route(r, POINTER_UP | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(r.held(1) && c.remapped && c.action == UP && c.map[0] == 1);
        CHECK(route(r, UP, 1, id1, x1, y1, classify).swallow && !r.held(1));
    }
    {   // Holding FIRE and tapping SWAP: both hidden, SWAP reported once.
        Router r;
        int32_t id1[] = {1}; float x1[] = {100}, y1[] = {100};
        route(r, DOWN, 1, id1, x1, y1, classify);
        int32_t id2[] = {1, 2}; float x2[] = {100, 100}, y2[] = {100, 300};
        Result b = route(r, POINTER_DOWN | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(b.swallow && b.pressed == 2 && r.held(1) && r.held(2));
        Result c = route(r, MOVE, 2, id2, x2, y2, classify);
        CHECK(c.swallow && c.pressed == 0);
        Result d = route(r, POINTER_UP | (1 << IDX_SHIFT), 2, id2, x2, y2, classify);
        CHECK(d.swallow && r.held(1) && !r.held(2));
    }
    {   // Moving, looking, and tapping SWAP: only the SWAP finger disappears.
        Router r;
        int32_t id[] = {1, 2, 3}; float x[] = {300, 600, 100}, y[] = {500, 300, 300};
        route(r, DOWN, 1, id, x, y, classify);
        route(r, POINTER_DOWN | (1 << IDX_SHIFT), 2, id, x, y, classify);
        Result c = route(r, POINTER_DOWN | (2 << IDX_SHIFT), 3, id, x, y, classify);
        CHECK(c.pressed == 2 && c.remapped && c.n == 2 && c.map[0] == 0 && c.map[1] == 1 && c.action == MOVE);
    }
    {   // Three fingers: look, FIRE, then a third finger; indices are compacted.
        Router r;
        int32_t id[] = {1, 2, 3}; float x[] = {500, 100, 50}, y[] = {300, 100, 400};
        route(r, DOWN, 1, id, x, y, classify);
        route(r, POINTER_DOWN | (1 << IDX_SHIFT), 2, id, x, y, classify);
        CHECK(r.held(1));
        Result c = route(r, POINTER_DOWN | (2 << IDX_SHIFT), 3, id, x, y, classify);
        CHECK(c.remapped && c.n == 2 && c.map[0] == 0 && c.map[1] == 2);
        CHECK(c.action == (POINTER_DOWN | (1 << IDX_SHIFT)));
    }
    {   // Touches outside the buttons pass through; hidden buttons claim nothing.
        Router r;
        int32_t id[] = {1}; float x[] = {100}, y[] = {100};
        Result a = route(r, DOWN, 1, id, x, y, none);
        CHECK(!a.swallow && !a.remapped && !r.held(1) && a.pressed == 0);
    }
    {   // CANCEL releases everything; a lost UP is recovered by the next DOWN.
        Router r;
        int32_t id[] = {1}; float x[] = {100}, y[] = {100};
        route(r, DOWN, 1, id, x, y, classify);
        route(r, CANCEL, 1, id, x, y, classify);
        CHECK(!r.held(1));
        route(r, DOWN, 1, id, x, y, classify);
        float x2[] = {500};
        Result b = route(r, DOWN, 1, id, x2, y, classify);
        CHECK(!r.held(1) && !b.swallow);
    }
    if (failures) return 1;
    printf("touch routing checks passed\n");
    return 0;
}
