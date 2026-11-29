// split_from.h: what broke off what, and what Delete(body) takes along.
//   c++ -std=c++17 -Wall -Wextra -Werror -o test_split_from tools/test_split_from.cpp
#include <stdio.h>
#include <vector>
#include "../native/split_from.h"

static int fails;
static void check(bool ok, const char* what) {
    printf("%-70s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok) ++fails;
}
static std::vector<int> del(int b, int n) {
    std::vector<int> got;
    splitf::pieces(splitf::object(b), n, [&](int i) { got.push_back(i); });
    return got;
}

int main() {
    using namespace splitf;
    // 0: the map; 10: a mod's drone, 11: its propeller (both made by the mod)
    reset();
    own(10);
    own(11);
    note(20, 10);  // the drone hit before its blast: two parts broke off it
    note(21, 10);
    note(22, 20);  // and a piece off one of those
    note(23, 11);  // the propeller split: the hinge's shape went with this piece
    note(24, 0);   // a piece of the map
    note(25, 24);
    check(from(22) == 20 && from(24) == 0 && from(10) == -1, "from: the body each piece broke off");
    check(object(23) == 11 && object(22) == 10 && object(10) == 10, "object: a piece of a mod's body belongs to that body");
    check(object(25) == 25 && object(24) == 24, "pieces of the map's bodies stay their own");
    // the mod: Delete(jointed bodies) -> the piece holding the hinge; Delete(drone)
    std::vector<int> a = del(23, 30), b = del(10, 30);
    check(a == std::vector<int>({23}) && gGone[11] == 2 && gGone[23] == 2, "Delete(piece of the propeller) takes the propeller and its pieces");
    check(b == std::vector<int>({20, 21, 22}) && gGone[10] == 2, "Delete(drone) takes every piece that broke off it, and theirs");
    check(!gGone[0] && !gGone[24] && !gGone[25], "the map and its pieces stay");
    // the map's piece deleted: only what broke off it goes along
    check(del(24, 30) == std::vector<int>({25}) && !gGone[0], "Delete(a piece of the map): its own pieces, never the map");
    // a hole later cuts the deleted drone again: born deleted, hidden once (late)
    note(26, 10);
    note(27, 26);
    note(28, 0);
    std::vector<int> late1, late2;
    late(30, [&](int i) { late1.push_back(i); });
    late(30, [&](int i) { late2.push_back(i); });
    check(late1 == std::vector<int>({26, 27}) && late2.empty() && !gGone[28], "pieces of a deleted body made later are hidden once");
    // never a loop, nothing out of range
    note(5, 5);
    note(4, 9);
    note(-1, 0);
    note(kMax, 0);
    check(from(5) == -1 && from(4) == -1 && from(kMax) == -1, "a piece is always newer than its source");
    check(del(-3, 30).empty() && del(kMax + 2, 30).empty(), "bad handles do nothing");
    reset();
    check(from(22) == -1 && !gGone[10] && !gOwn[10] && object(23) == 23, "a new level forgets it all");
    printf("%s\n", fails ? "FAILED" : "all ok");
    return fails ? 1 : 0;
}
