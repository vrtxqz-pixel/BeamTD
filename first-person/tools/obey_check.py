#!/usr/bin/env python3
"""obey_check.py - how a converted map's joints, ropes and water behave in the real
engine (map loader rewrite step 2).

  STEPS=300 WAKE=1 DUMP_BODIES=bodies.txt scene_check <engine.so> <assets> <scene.bin>
  python3 tools/obey_check.py <scene.bin> bodies.txt

scene_check writes every body's start and end transform; this maps them back to the
scene's body entities (the engine keeps bodies in file order) and reports, after the
steps: the gap between each joint's two attach points (a joint that holds keeps it
near 0), each hinge's angle against its limits, each rope's end distance against its
length, and where the loose bodies that start inside water end up."""
import math
import struct
import sys
import zlib

import tdmod_obey as O
import tdmod_scene as S


def rot(q, v):
    p = O.qmul(O.qmul(q, [v[0], v[1], v[2], 0.0]), O.conj(q))
    return p[:3]


def world(tr, p):
    v = rot(tr[1], p)
    return [v[i] + tr[0][i] for i in range(3)]


def inside(poly, x, z):
    n, c = len(poly), False
    for i in range(n):
        (x1, z1), (x2, z2) = poly[i], poly[(i + 1) % n]
        if (z1 > z) != (z2 > z) and x < (x2 - x1) * (z - z1) / (z2 - z1) + x1:
            c = not c
    return c


def check(scene, rows, out=print):
    bodies = [e for e in scene.entities() if e.type == 1]
    if len(bodies) != len(rows):
        raise SystemExit("scene has %d bodies, the dump %d" % (len(bodies), len(rows)))
    start, end = {}, {}
    for b, r in zip(bodies, rows):
        pos = struct.unpack_from("<3f", b.payload, 1)
        if math.dist(pos, r[2:5]) > 1e-3:
            raise SystemExit("body %d: dump starts at %s, scene says %s (order differs)" % (b.id, r[2:5], pos))
        start[b.id], end[b.id] = (r[2:5], r[5:9]), (r[9:12], r[12:16])
    parent = {}
    for root in scene.roots:
        for e in root.walk():
            for c in e.children:
                parent[c.id] = e
    byid = {e.id: e for e in scene.entities()}
    ident = ([0.0, 0.0, 0.0], [0.0, 0.0, 0.0, 1.0])

    def tr(shape_id, when):
        if not shape_id:
            return ident
        return when[parent[shape_id].id]

    res = {"joints": 0, "gap_max": 0.0, "gaps_over_10cm": 0, "hinges": 0, "hinge_outside_limits": 0, "ropes": 0,
           "rope_stretch_max": 0.0, "moved": 0}
    gaps = []
    for e in scene.entities():
        if e.type != S.JOINT:
            continue
        f = e.f
        a, b = world(tr(f["shape_a"], end), f["pos_a"]), world(tr(f["shape_b"], end), f["pos_b"])
        if f["joint_type"] == S.ROPE:
            res["ropes"] += 1
            d = math.dist(a, b)
            res["rope_stretch_max"] = max(res["rope_stretch_max"], d / f["rope_length"] if f["rope_length"] else 0.0)
            out("rope %d: ends %.2f m apart, length %.2f m" % (e.id, d, f["rope_length"]))
            continue
        res["joints"] += 1
        g = math.dist(a, b)
        gaps.append(g)
        res["gap_max"] = max(res["gap_max"], g)
        res["gaps_over_10cm"] += g > 0.1
        moved = any(math.dist(start[parent[s].id][0], end[parent[s].id][0]) > 0.05 for s in (f["shape_a"], f["shape_b"]) if s)
        res["moved"] += moved
        line = "joint %d (%s): gap %.3f m%s" % (e.id, {1: "ball", 2: "hinge", 3: "prismatic"}[f["joint_type"]], g, ", moved" if moved else "")
        if f["joint_type"] == S.HINGE:
            res["hinges"] += 1
            qa, qb = tr(f["shape_a"], end)[1], tr(f["shape_b"], end)[1]
            rel = O.qmul(O.qmul(O.conj(qa), qb), O.conj(f["hinge_rot"]))  # rotation away from the rest pose
            s = sum(rel[i] * f["axis_a"][i] for i in range(3))
            # The engine's hinge angle is shape A's turn against shape B about the axis: a
            # flap (A) under gravity stops at limit_min with limits "-45 0" and cannot move
            # with "0 45" (checked on the x86_64 engine).
            ang = -2 * math.atan2(s, rel[3])
            ang = (ang + math.pi) % (2 * math.pi) - math.pi
            lo, hi = f["limit_min"], f["limit_max"]
            outside = (lo or hi) and not (lo - 0.05 <= ang <= hi + 0.05)
            res["hinge_outside_limits"] += bool(outside)
            line += ", angle %.1f deg (limits %.0f..%.0f)%s" % (math.degrees(ang), math.degrees(lo), math.degrees(hi), " OUTSIDE" if outside else "")
        out(line)
    for e in scene.entities():
        if e.type != S.WATER:
            continue
        q, p0 = e.f["rot"], e.f["pos"]
        poly = e.f["vertices"]
        for b in bodies:
            if not b.payload[53]:
                continue
            s, n = start[b.id][0], end[b.id][0]
            lp = rot(O.conj(q), [s[i] - p0[i] for i in range(3)])
            if inside(poly, lp[0], lp[2]) and -e.f["depth"] <= lp[1] <= 2:
                out("water %d: body %d starts %.2f m from the surface, ends %.2f" % (e.id, b.id, lp[1], rot(O.conj(q), [n[i] - p0[i] for i in range(3)])[1]))
    if gaps:
        gaps.sort()
        res["gap_median"] = gaps[len(gaps) // 2]
    return res


def main(argv):
    # Lenient: the game's own test.bin has no zlib end marker (the engine reads it anyway).
    scene = S.parse_raw(zlib.decompressobj().decompress(open(argv[1], "rb").read()))
    rows = [[float(x) for x in line.split()] for line in open(argv[2]) if line.strip()]
    res = check(scene, rows)
    print("summary: " + ", ".join("%s %s" % (k, round(v, 3) if isinstance(v, float) else v) for k, v in res.items()))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
