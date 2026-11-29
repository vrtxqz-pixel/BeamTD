"""Obey-the-mod entities for converted maps (tdmod_pack.py convert-map --obey, map
loader rewrite step 2).

Builds what a Workshop map's XML describes beyond bodies, shapes and lights as the
engine's own entities: joints (ball, hinge, prismatic), ropes, water, vehicles with
their wheels, and locations. This is the reference the phone builder (step 3) has to
match byte for byte, so every rule is written out here. The rules come from the
engine's own compiled scene, assets/bin/test.bin (docs/SCENE-ENTITIES.md):

- a joint's attach points and axes are in its two bodies' frames, and
  hinge_rot = conj(body A rotation) * body B rotation: true for all 358 attached ball
  and hinge joints in test.bin. It is the pose the joint holds at rest;
- the first shape of a joint is the <vox>/<voxbox> it sits in (else the nearest
  shape), the second the nearest shape of another body; "near" = a solid voxel within
  the joint's size. With no second shape the joint holds the first to the world (0);
- ropes: knots on the straight line between the two end <location>s, rope length =
  that distance + slack, about 0.4 m segments and never fewer than 10 knots;
- a vehicle is its first <body> (the chassis, holding the wheels) plus its other
  bodies; wheel radius = shape height / 2, width = shape thickness, extra_a = width
  signed by the wheel's side, extra_b = -height of the wheel in the chassis frame.

Engine independent; numpy only."""
import math

import numpy as np

import tdmod_scene as S

I3 = [1, 0, 0, 0, 1, 0, 0, 0, 1]
JOINT_TYPES = {"ball": S.BALL, "hinge": S.HINGE, "prismatic": S.PRISMATIC}
# Values for attributes a mod leaves out, as the game compiles them (test.bin): every
# rope (ropes take no rotstrength/rotspring in XML) carries 0.5/0.5 and all 26 hinges
# have size 0.1. Mods write rotspring="0" 632 times: the default is not 0.
JOINT_SIZE = 0.1
# A <light> belongs to the shape it sits in, as in the game's own maps (test.bin: 136 of 137
# lights are children of their lamp's shape, the position in that shape's body frame). The
# engine then switches it off when that voxel goes (or, for a light outside the voxels, when
# the shape breaks) and moves it with the body. The shape: one of the enclosing <vox>'s with
# a solid voxel within LIGHT_REACH, else any shape the light is inside; else none (the light
# stays fixed and unbreakable, as before).
LIGHT_REACH = 0.5
JOINT_ROT_STRENGTH = 0.5
JOINT_ROT_SPRING = 0.5
# The <joint>'s local axis a hinge turns around and a prismatic joint slides along: Z.
# Of the 90 Russian Town hinges that sit on one edge of a slab-shaped part (doors, lids,
# shutters), local Z runs along that edge for 88 (Y for 2, X for none); local Y lies
# along the slab's thickness for 201 of its 229 slab hinges.
HINGE_AXIS = 2
ROPE_SEGMENT = 0.4        # test.bin ropes: 0.40-0.42 m segments ...
ROPE_MIN_KNOTS = 10       # ... and never fewer than 10 knots (at most 212)
ROPE_MAX_KNOTS = 256
ROPE_MIN_LENGTH = 0.05
ROPE_END = 0.1            # a rope end holds the nearest shape with a solid voxel this close
ROPE_ACTIVE = 60          # 54 of 73 test.bin ropes are nonzero, most of them 60
ROPE_COLOR = (0.0, 0.0, 0.0, 1.0)  # 72 of 73 test.bin ropes
ROPE_STRENGTH = 1.0       # all test.bin ropes
WATER = {"depth": 10.0, "wave": 0.5, "ripple": 1.0, "motion": 0.5, "foam": 0.5}  # wave..foam: both test.bin waters
MAX_WATER_VERTICES = 4096
VEHICLE = {"topspeed": 70.0, "spring": 1.0, "damping": 1.0, "acceleration": 1.0, "strength": 1.0,
           "friction": 1.3, "antispin": 0.0, "steerassist": 0.0, "antiroll": 0.0, "difflock": 0.0}
REVERSE_KMH = 30.0        # test.bin: reverse speed = min(topspeed, 30 km/h)
MAX_STEER = math.radians(30)  # all test.bin vehicles
ASSIST_MULTIPLIER = 1.5   # all test.bin vehicles
VITAL_RADIUS = 0.5        # all test.bin vitals
WHEEL_TRAVEL = (-0.1, 0.1)
VEHICLE_POINTS = ("camera", "player", "exit", "propeller")
MAX_TAG = 64


# ---------------------------------------------------------------- math (row-major 3x3, quaternions x y z w)
def _t(m):
    return [m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]]


def _mul(a, b):
    return [a[(i // 3) * 3] * b[i % 3] + a[(i // 3) * 3 + 1] * b[i % 3 + 3] + a[(i // 3) * 3 + 2] * b[i % 3 + 6] for i in range(9)]


def _mv(m, v):
    return [m[i * 3] * v[0] + m[i * 3 + 1] * v[1] + m[i * 3 + 2] * v[2] for i in range(3)]


def to_local(t, R, p):
    """World point p in the frame (t, R)."""
    return _mv(_t(R), [p[i] - t[i] for i in range(3)])


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]


def conj(q):
    return [-q[0], -q[1], -q[2], q[3]]


def column(R, k):
    return [R[k], R[3 + k], R[6 + k]]


def parse_tags(s):
    """Teardown tags "a b=c": [("a", ""), ("b", "c")], printable ASCII, at most 255."""
    out = []
    for tok in (s or "").split():
        k, _, v = tok.partition("=")
        k = "".join(ch for ch in k if 32 < ord(ch) < 127)[:MAX_TAG]
        v = "".join(ch for ch in v if 32 < ord(ch) < 127)[:MAX_TAG]
        if k and len(out) < 255:
            out.append((k, v))
    return out


def ascii_name(s):
    return "".join(ch for ch in (s or "") if 31 < ord(ch) < 127)[:MAX_TAG]


# ---------------------------------------------------------------- shapes near a point
def shape_box(sh):
    lo, hi = [math.inf] * 3, [-math.inf] * 3
    for k in range(8):
        q = [sh.dims[i] * sh.scale if (k >> i) & 1 else 0.0 for i in range(3)]
        p = [sh.pos[i] + v for i, v in enumerate(_mv(sh.R, q))]
        for i in range(3):
            lo[i], hi[i] = min(lo[i], p[i]), max(hi[i], p[i])
    return lo, hi


def voxels_near(sh, p, r):
    """(distance in m from p to the nearest solid voxel of sh, solid voxels within r),
    or (None, 0) when none is within r. A voxel is a cube; distance to its closest point."""
    s = sh.scale
    l = [v / s for v in _mv(_t(sh.R), [p[i] - sh.pos[i] for i in range(3)])]
    rv = r / s
    dx, dy, dz = sh.dims
    x0, x1 = max(0, int(math.floor(l[0] - rv))), min(dx, int(math.ceil(l[0] + rv)))
    y0, y1 = max(0, int(math.floor(l[1] - rv))), min(dy, int(math.ceil(l[1] + rv)))
    z0, z1 = max(0, int(math.floor(l[2] - rv))), min(dz, int(math.ceil(l[2] + rv)))
    if x0 >= x1 or y0 >= y1 or z0 >= z1:
        return None, 0
    zs, ys, xs = np.nonzero(sh.dense[z0:z1, y0:y1, x0:x1])
    if not len(xs):
        return None, 0
    xs, ys, zs = xs + x0, ys + y0, zs + z0
    ex = np.maximum(np.maximum(xs - l[0], 0.0), l[0] - (xs + 1))
    ey = np.maximum(np.maximum(ys - l[1], 0.0), l[1] - (ys + 1))
    ez = np.maximum(np.maximum(zs - l[2], 0.0), l[2] - (zs + 1))
    d = np.sqrt(ex * ex + ey * ey + ez * ez)
    inside = d <= rv
    if not inside.any():
        return None, 0
    return float(d.min()) * s, int(inside.sum())


class ShapeIndex:
    """World boxes of the converter's shapes on a coarse grid, for point queries."""
    CELL = 8.0

    def __init__(self, shapes):
        self.shapes, self.grid, self.big, self.box = shapes, {}, [], []
        for i, sh in enumerate(shapes):
            lo, hi = shape_box(sh)
            self.box.append((lo, hi))
            c0 = [int(math.floor(v / self.CELL)) for v in lo]
            c1 = [int(math.floor(v / self.CELL)) for v in hi]
            if (c1[0] - c0[0] + 1) * (c1[1] - c0[1] + 1) * (c1[2] - c0[2] + 1) > 512:
                self.big.append(i)  # ground and other huge shapes: always checked
                continue
            for x in range(c0[0], c1[0] + 1):
                for y in range(c0[1], c1[1] + 1):
                    for z in range(c0[2], c1[2] + 1):
                        self.grid.setdefault((x, y, z), []).append(i)

    def near(self, p, r):
        """[(distance, shape index)] of the shapes with a solid voxel within r of p,
        nearest first (ties: lower index first)."""
        c0 = [int(math.floor((p[k] - r) / self.CELL)) for k in range(3)]
        c1 = [int(math.floor((p[k] + r) / self.CELL)) for k in range(3)]
        cand = set(self.big)
        for x in range(c0[0], c1[0] + 1):
            for y in range(c0[1], c1[1] + 1):
                for z in range(c0[2], c1[2] + 1):
                    cand.update(self.grid.get((x, y, z), ()))
        out = []
        for i in sorted(cand):
            lo, hi = self.box[i]
            if any(p[k] < lo[k] - r or p[k] > hi[k] + r for k in range(3)):
                continue
            d, _ = voxels_near(self.shapes[i], p, r)
            if d is not None:
                out.append((d, i))
        out.sort()
        return out


# ---------------------------------------------------------------- resolve (after the walk)
def _frame(cv, b):
    if not b:
        return [0.0, 0.0, 0.0], I3
    return cv.bodies[b]["t"], cv.bodies[b]["R"]


def _kind(cv, b):
    return cv.bodies[b].get("kind") if b else "fixed"


def resolve(cv):
    """Joints, ropes, water and locations the walk recorded (cv.obey_raw) -> cv.obey_ents,
    with converter shape indices (entity ids are given out by assemble). Issues go to
    cv.issue; an entity with a broken attribute is left out with an issue."""
    raw = cv.obey_raw
    nums = cv.nums
    idx = ShapeIndex(cv.shapes)
    out = {"joints": [], "ropes": [], "waters": [], "locations": [], "vehicle_points": {}}
    for kind, items, fn in (("joint", raw["joint"], _joint), ("rope", raw["rope"], _rope), ("water", raw["water"], _water)):
        for it in items:
            try:
                fn(cv, idx, nums, it, out)
            except Exception as e:  # ConvertError from nums: a non-finite number
                cv.issue("omitted", "<%s> with an unreadable attribute (%s)" % (kind, str(e)[:60]))
    for loc in raw["location"]:
        _location(cv, loc, out)
    out["lights"] = [_light(idx, l) for l in cv.lights]
    cv.obey_ents = out
    return out


def _light(idx, light):
    """The converter shape index a light belongs to (LIGHT_REACH), or None."""
    t, _q, _col, _R, parent = light
    near = idx.near(t, LIGHT_REACH)
    first, last = parent or (0, 0)
    own = [c for c in near if first <= c[1] < last]
    inside = [c for c in near if c[0] == 0.0]
    best = own or inside
    return best[0][1] if best else None


def _joint(cv, idx, nums, j, out):
    a = j["attrs"]
    typ = (a.get("type") or "ball").strip().lower()
    if typ not in JOINT_TYPES:
        cv.issue("omitted", "joint of unknown type %r" % typ[:20])
        return
    size = nums(a.get("size"), 1, JOINT_SIZE)[0]
    if not size > 0:
        size = JOINT_SIZE
    near = idx.near(j["t"], size)
    if not near:
        cv.issue("omitted", "joint with no shape within its size (nothing to join)")
        return
    first, last = j["parent"] or (0, 0)
    own = [c for c in near if first <= c[1] < last]
    A = (own or near)[0][1]
    ba = cv.shapes[A].body
    other = [c for c in near if cv.shapes[c[1]].body != ba]
    B = other[0][1] if other else None
    bb = cv.shapes[B].body if B is not None else 0
    if "wheel" in (_kind(cv, ba), _kind(cv, bb)):
        cv.issue("omitted", "joint on a vehicle wheel (the game's car code turns the wheels)")
        return
    if not ba and not bb:
        cv.issue("omitted", "joint on fixed shapes only (nothing moves)")
        return
    if B is None:
        cv.issue("approximation", "joint with one shape: held to the world")
    lim = nums(a.get("limits"), 2, 0.0)
    if typ != "prismatic":
        lim = [math.radians(v) for v in lim]  # degrees in XML, radians in the engine
    out["joints"].append({
        "type": JOINT_TYPES[typ], "A": A, "B": B, "p": list(j["t"]), "axis": column(j["R"], HINGE_AXIS),
        "collide": a.get("collide") in ("true", "1"), "size": size,
        "rot_strength": nums(a.get("rotstrength"), 1, JOINT_ROT_STRENGTH)[0],
        "rot_spring": nums(a.get("rotspring"), 1, JOINT_ROT_SPRING)[0], "limits": lim})


def _rope(cv, idx, nums, rp, out):
    a = rp["attrs"]
    if len(rp["ends"]) != 2:
        cv.issue("omitted", "rope without exactly two end <location>s")
        return
    ends = []
    for p in rp["ends"]:
        near = idx.near(p, ROPE_END)
        ends.append(near[0][1] if near else None)
    e0, e1 = rp["ends"]
    length = max(ROPE_MIN_LENGTH, math.dist(e0, e1) + nums(a.get("slack"), 1, 0.0)[0])
    knots = min(ROPE_MAX_KNOTS, max(ROPE_MIN_KNOTS, int(math.ceil(length / ROPE_SEGMENT)) + 1))
    col = nums(a.get("color"), 3, 0.0) + [1.0] if a.get("color") else list(ROPE_COLOR)
    out["ropes"].append({
        "A": ends[0], "B": ends[1], "ends": [list(e0), list(e1)], "length": length, "knots": knots,
        "color": [min(1.0, max(0.0, c)) for c in col],
        "strength": nums(a.get("strength"), 1, ROPE_STRENGTH)[0],
        "maxstretch": nums(a.get("maxstretch"), 1, 0.0)[0]})
    if None in ends:
        cv.issue("approximation", "rope end with no shape at it: held to the world")


def _water(cv, idx, nums, w, out):
    a = w["attrs"]
    verts = w["verts"]
    if len(verts) < 3:
        verts = _water_box(cv, nums, w)
        if verts is None:
            return
    if len(verts) > MAX_WATER_VERTICES:
        cv.issue("omitted", "water outline over %d vertices" % MAX_WATER_VERTICES)
        return
    f = {k: nums(a.get(k), 1, v)[0] for k, v in WATER.items()}
    f["foam"] = min(1.0, max(0.0, f["foam"]))
    out["waters"].append({"t": list(w["t"]), "R": list(w["R"]), "f": f, "verts": [list(v) for v in verts]})
    if a.get("color") or a.get("visibility"):
        cv.issue("approximation", "water colour and visibility: the engine has no such field (game default water)")


WATER_MARGIN_M = 100


def _water_box(cv, nums, w):
    """A <water> without an outline is Teardown's box water (Widestreet's has size="1.1 1.1"): the
    engine only knows outlines (it skips one of under 3 points), so the box becomes a square
    in the water's XZ plane. With size: that size, centred on its position (inferred). Without:
    every shape of the map and WATER_MARGIN_M more (New York mini's sea around the island and
    Boeing 737's ocean are outline- and size-less waters). Polygon water without 3 points: None."""
    a = w["attrs"]
    if (a.get("type") or "box") == "polygon":
        cv.issue("omitted", "polygon water with fewer than 3 <vertex>")
        return None
    if a.get("size"):
        sx, sz = nums(a.get("size"), 2)
        if not (sx > 0 and sz > 0):
            cv.issue("omitted", "water box without a positive size")
            return None
        cv.issue("approximation", "water box: its size centred on its position (inferred)")
        hx, hz = sx / 2, sz / 2
    else:
        lo, hi = cv.bounds
        r = 0.0
        if lo[0] <= hi[0]:
            for x in (lo[0], hi[0]):
                for z in (lo[2], hi[2]):
                    dx, dz = x - w["t"][0], z - w["t"][2]
                    r = max(r, math.sqrt(dx * dx + dz * dz))
        hx = hz = float(math.ceil(r) + WATER_MARGIN_M)
        cv.issue("approximation", "water without an outline or size covers the whole map (the PC game's default box)")
    return [[-hx, -hz], [hx, -hz], [hx, hz], [-hx, hz]]


def _location(cv, loc, out):
    tags = parse_tags(loc["tags"])
    v = loc["vehicle"]
    if not v:
        out["locations"].append({"t": list(loc["t"]), "R": list(loc["R"]), "tags": tags, "name": ascii_name(loc["name"])})
        return
    names = [k for k, _ in tags]
    pts = out["vehicle_points"].setdefault(v, {"exhaust": [], "vital": []})
    tv, Rv = _frame(cv, v)
    used = False
    for k in VEHICLE_POINTS:
        if k in names and k not in pts:
            pts[k] = to_local(tv, Rv, loc["t"])
            used = True
    if "exhaust" in names:
        pts["exhaust"].append((to_local(tv, Rv, loc["t"]), S.quat_from_matrix(_mul(_t(Rv), loc["R"]))))
        used = True
    if "vital" in names:
        pts["vital"].append((loc["body"] or v, list(loc["t"])))
        used = True
    if not used:
        cv.issue("omitted", "vehicle location for scripts only (%s)" % (" ".join(names)[:30] or "no tags"))


# ---------------------------------------------------------------- assemble
def _f(v):
    return [float(x) for x in v]


def renumber(roots):
    """Give every entity an id in file order (1, 2, ...) and update the ids records hold.
    The engine maps shape ids to shapes with a table it resizes to id + 1 at every shape
    it reads (readEntity, then SceneFile::parse resolves joint ends through it): a shape
    followed in the file by one with a smaller id drops out of the table, and joints on
    it attach to nothing. test.bin, whose ids are not quite in order, loses 37 joint ends
    that way; ids in file order lose none."""
    remap = {0: 0}
    n = 0
    for r in roots:
        for e in r.walk():
            n += 1
            remap[e.id] = n
            e.id = n
    for r in roots:
        for e in r.walk():
            if not isinstance(e, S.Record):
                continue
            f = e.f
            if e.type == S.JOINT:
                f["shape_a"], f["shape_b"] = remap[f["shape_a"]], remap[f["shape_b"]]
            elif e.type == S.WHEEL:
                for k in ("vehicle", "vehicle_body", "body", "shape"):
                    f[k] = remap[f[k]]
            elif e.type == S.VEHICLE:
                f["body"] = remap[f["body"]]
                f["wheels"] = [remap[w] for w in f["wheels"]]
                f["refs"] = [remap[b] for b in f["refs"]]
                for v in f["vitals"]:
                    v["body"] = remap[v["body"]]
    return roots


def assemble(cv, log=print):
    """The obey-mode entity tree, laid out like test.bin: the fixed world body, loose
    bodies, vehicles (Vehicle -> chassis body -> its shapes, then its wheels, each
    wheel holding its own body; then the vehicle's other bodies), lights, joints,
    ropes, water, locations. Ids: body k = k + 1, shapes after the bodies, the rest
    after the shapes. Returns (roots, counts)."""
    ob = cv.obey_ents
    bodies = cv.bodies
    nb = len(bodies)
    sid = {i: nb + 1 + i for i in range(len(cv.shapes))}
    nid = nb + 1 + len(cv.shapes)
    groups = [[] for _ in bodies]
    first_shape = {}
    shape_ent = {}  # converter shape index -> its entity (lights become its children)
    placed = {0}  # bodies in the tree
    for i, sh in enumerate(cv.shapes):
        pos, R = sh.pos, sh.R
        if sh.body:  # shape transforms are relative to their body
            t, Rb = _frame(cv, sh.body)
            pos, R = to_local(t, Rb, pos), _mul(_t(Rb), R)
        hdr = S.new_shape_header(pos, S.quat_from_matrix(R), sh.pi, sh.density, getattr(sh, "collide", True))
        e = S.Shape(sid[i], hdr, sh.dims, S.rle_encode(sh.dense.ravel()), sh.pi, sh.scale,
                    tags=[("unbreakable", "")] if (sh.ground or sh.unbreakable) else [])
        groups[sh.body].append(e)
        shape_ent[i] = e
        first_shape.setdefault(sh.body, (i, sh))
    counts = {"vehicles": 0, "wheels": 0, "joints": 0, "ropes": 0, "waters": 0, "locations": 0, "loose": 0}

    def body_entity(k):
        b = bodies[k]
        e = S.new_dynamic_body(k + 1, b["t"], S.quat_from_matrix(b["R"]), groups[k])
        placed.add(k)
        if b.get("kind") == "wheel":
            pl = bytearray(e.payload)
            pl[53] = 0  # wheels are static bodies, as in the built-in maps
            e.payload = bytes(pl)
        return e

    vehicles = [k for k in range(1, nb) if bodies[k].get("kind") == "vehicle"]
    parts = {v: [k for k in range(1, nb) if bodies[k].get("vehicle") == v and groups[k]] for v in vehicles}
    wheels = {v: [k for k in range(1, nb) if bodies[k].get("kind") == "wheel" and bodies[k].get("parent") == v and groups[k]]
              for v in vehicles}
    in_vehicle = set()
    roots = [S.new_body(1, groups[0])]
    vroots = []
    for v in vehicles:
        if not groups[v]:
            cv.issue("omitted", "vehicle without chassis shapes (its other bodies stay loose)")
            continue
        in_vehicle.update([v] + parts[v] + wheels[v])
        vid = nid
        nid += 1
        chassis = body_entity(v)
        tv, Rv = _frame(cv, v)
        wids = []
        for w in wheels[v]:
            wid = nid
            nid += 1
            i, sh = first_shape[w]
            tw, Rw = _frame(cv, w)
            p = to_local(tv, Rv, tw)
            wa = bodies[w].get("attrs", {})
            nums = cv.nums
            width = sh.dims[0] * sh.scale
            travel = nums(wa.get("travel"), 2, 0.0) if wa.get("travel") else list(WHEEL_TRAVEL)
            chassis.children.append(S.Record(S.WHEEL, wid, {
                "flags": 1, "vehicle": vid, "vehicle_body": v + 1, "body": w + 1, "shape": sid[i],
                "pos": _f(p), "rot": _f(S.quat_from_matrix(_mul(_t(Rv), Rw))), "pos2": [0.0] * 3, "rot2": [0.0, 0.0, 0.0, 1.0],
                "steer": nums(wa.get("steer"), 1, 0.0)[0], "drive": nums(wa.get("drive"), 1, 0.0)[0],
                "travel_min": travel[0], "travel_max": travel[1],
                "radius": sh.dims[1] * sh.scale / 2, "width": width, "angular_speed": 0.0,
                "extra_a": math.copysign(width, p[0]), "extra_b": -p[1]}, children=[body_entity(w)]))
            wids.append(wid)
        va = bodies[v].get("attrs", {})
        nums = cv.nums
        vf = {k: nums(va.get(k), 1, d)[0] for k, d in VEHICLE.items()}
        snd = (va.get("sound") or "").split()
        pts = ob["vehicle_points"].get(v, {"exhaust": [], "vital": []})
        shapes = [sh for k in [v] + parts[v] for sh in cv.shapes if sh.body == k]
        voxels = sum(int(np.count_nonzero(sh.dense)) for sh in cv.shapes if sh.body == v)
        lo, hi = [math.inf] * 3, [-math.inf] * 3
        for sh in shapes:
            for c in range(8):
                q = [sh.dims[i] * sh.scale if (c >> i) & 1 else 0.0 for i in range(3)]
                pl = to_local(tv, Rv, [sh.pos[i] + d for i, d in enumerate(_mv(sh.R, q))])
                for i in range(3):
                    lo[i], hi[i] = min(lo[i], pl[i]), max(hi[i], pl[i])
        vitals = []
        for b, p in pts["vital"]:
            n = sum(voxels_near(sh, p, VITAL_RADIUS)[1] for sh in cv.shapes if sh.body == b)
            vitals.append({"body": b + 1, "pos": _f(to_local(*_frame(cv, b), p)), "radius": VITAL_RADIUS, "voxel_count": n})
        top = vf["topspeed"] / 3.6
        vrec = S.Record(S.VEHICLE, vid, {
            "flags": 0, "body": v + 1, "pos": _f(tv), "rot": _f(S.quat_from_matrix(Rv)),
            "pos2": [0.0] * 3, "rot2": [0.0, 0.0, 0.0, 1.0], "wheels": wids,
            "topspeed": top, "reverse_speed": min(top, REVERSE_KMH / 3.6),
            "spring": vf["spring"], "damping": vf["damping"], "acceleration": vf["acceleration"],
            "strength": vf["strength"], "friction": vf["friction"], "max_steer": MAX_STEER, "handbrake": 0,
            "antispin": vf["antispin"], "steerassist": vf["steerassist"], "assist_multiplier": ASSIST_MULTIPLIER,
            "antiroll": vf["antiroll"], "sound": ascii_name(snd[0] if snd else ""),
            "sound_pitch": nums(snd[1] if len(snd) > 1 else None, 1, 1.0)[0],
            "camera": _f(pts.get("camera", [0.0] * 3)), "player": _f(pts.get("player", [0.0] * 3)),
            "exit": _f(pts.get("exit", [0.0] * 3)), "propeller": _f(pts.get("propeller", [0.0] * 3)),
            "difflock": vf["difflock"], "health": 1.0, "voxel_count": voxels,
            "refs": [v + 1] + [k + 1 for k in parts[v]],
            "exhausts": [{"pos": _f(p), "rot": _f(q)} for p, q in pts["exhaust"]], "vitals": vitals,
            "bounds": math.dist(lo, hi) if shapes else 0.0},
            children=[chassis] + [body_entity(k) for k in parts[v]])
        vroots.append(vrec)
        counts["vehicles"] += 1
        counts["wheels"] += len(wids)
    for k in range(1, nb):
        if groups[k] and k not in in_vehicle:
            if bodies[k].get("kind") == "wheel":
                continue  # a wheel of a vehicle without chassis shapes: dropped with it
            roots.append(body_entity(k))
            counts["loose"] += 1
    roots += vroots
    for (pos, q, col, R, _parent), k in zip(cv.lights, ob["lights"]):
        if k is not None and cv.shapes[k].body in placed:
            # a child of its shape, positioned in that shape's body frame like the shape
            b = cv.shapes[k].body
            if b:
                t, Rb = _frame(cv, b)
                pos, q = to_local(t, Rb, pos), S.quat_from_matrix(_mul(_t(Rb), R))
            shape_ent[k].children.append(S.new_light(nid, pos, q, col))
        else:
            roots.append(S.new_light(nid, pos, q, col))
        nid += 1

    for j in ob["joints"]:
        A, B = j["A"], j["B"]
        ba = cv.shapes[A].body
        bb = cv.shapes[B].body if B is not None else 0
        ta, Ra = _frame(cv, ba)
        tb, Rb = _frame(cv, bb)
        hinge = j["type"] != S.BALL
        roots.append(S.Record(S.JOINT, nid, {
            "joint_type": j["type"], "shape_a": sid[A], "shape_b": sid[B] if B is not None else 0,
            "pos_a": _f(to_local(ta, Ra, j["p"])), "pos_b": _f(to_local(tb, Rb, j["p"])),
            "axis_a": _f(_mv(_t(Ra), j["axis"])) if hinge else [0.0] * 3,
            "axis_b": _f(_mv(_t(Rb), j["axis"])) if hinge else [0.0] * 3,
            "connected": 1, "collide": 1 if j["collide"] else 0,
            "rot_strength": j["rot_strength"], "rot_spring": j["rot_spring"],
            "hinge_rot": _f(qmul(conj(S.quat_from_matrix(Ra)), S.quat_from_matrix(Rb))),
            "limit_min": j["limits"][0], "limit_max": j["limits"][1], "max_velocity": 0.0, "strength": 0.0,
            "size": j["size"]}))
        nid += 1
        counts["joints"] += 1
    for r in ob["ropes"]:
        f = {"joint_type": S.ROPE, "connected": 1, "collide": 1, "axis_a": [0.0] * 3, "axis_b": [0.0] * 3,
             "rot_strength": JOINT_ROT_STRENGTH, "rot_spring": JOINT_ROT_SPRING, "hinge_rot": [0.0, 0.0, 0.0, 1.0],
             "limit_min": 0.0, "limit_max": 0.0, "max_velocity": 0.0, "strength": 0.0, "size": 0.2,
             "color": _f(r["color"]), "rope_unused": 0.0, "rope_strength": r["strength"],
             "rope_maxstretch": r["maxstretch"], "rope_length": r["length"],
             "segment_length": r["length"] / (r["knots"] - 1), "rope_active": ROPE_ACTIVE}
        for end, key in ((r["A"], "a"), (r["B"], "b")):
            p = r["ends"][0 if key == "a" else 1]
            b = cv.shapes[end].body if end is not None else 0
            f["shape_" + key] = sid[end] if end is not None else 0
            f["pos_" + key] = _f(to_local(*_frame(cv, b), p))
        e0, e1 = r["ends"]
        n = r["knots"]
        f["knots"] = [{"pos": _f([e0[i] + (e1[i] - e0[i]) * k / (n - 1) for i in range(3)])} for k in range(n)]
        for k in f["knots"]:
            k["old_pos"] = list(k["pos"])
        roots.append(S.Record(S.JOINT, nid, f))
        nid += 1
        counts["ropes"] += 1
    for w in ob["waters"]:
        roots.append(S.Record(S.WATER, nid, dict(
            {"flags": 0, "pos": _f(w["t"]), "rot": _f(S.quat_from_matrix(w["R"]))}, **w["f"],
            vertices=[_f(v) for v in w["verts"]])))
        nid += 1
        counts["waters"] += 1
    for loc in ob["locations"]:
        roots.append(S.Record(S.LOCATION, nid, {"flags": 1, "pos": _f(loc["t"]), "rot": _f(S.quat_from_matrix(loc["R"]))},
                              tags=loc["tags"], name=loc["name"]))
        nid += 1
        counts["locations"] += 1
    for sh in cv.shapes:
        sh.dense = None
    renumber(roots)
    log("obey: %(loose)d loose bodies, %(vehicles)d vehicles (%(wheels)d wheels), %(joints)d joints, "
        "%(ropes)d ropes, %(waters)d water, %(locations)d locations" % counts)
    return roots, counts
