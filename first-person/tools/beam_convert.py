#!/usr/bin/env python3
"""BeamNG vehicle -> soft-body car (.sbc) for Breakdown (native/softbody.h).

    beam_convert.py --root <dir with vehicles/> [--root ...] --vehicle hatch [--config DXi_M.pc]
                    [--paint "Sea Blue"] [--audio gameengine.zip] -o hatch.sbc [--report hatch.json]

The roots are folders holding vehicles/<name>/ and vehicles/common/ as BeamNG unpacks them
(content/vehicles/<name>.zip and common.zip extracted). The physics is the vehicle's JBeam
(tools/beam_jbeam.py): nodes, beams, steering hydros, anti-roll torsion bars, the wheels' hub
nodes and tyre settings, and the drivetrain (torque curve, gears, the ratios on the way to each
driven wheel). Its look is BeamNG's own meshes (tools/beam_mesh.py) with every vertex bound to three
nodes the way BeamNG binds a flexbody (a point in the frame of its nearest node and two neighbours),
so the game bends the mesh with the nodes, and each material's texture stages baked into one ETC2
texture (tools/beam_render.py). Wheel meshes turn with their wheel. Coordinates: BeamNG (x left,
y back, z up) -> engine (-x, z, y), the engine's car forward being -Z. File layout: version 2,
native/softbody.h (defLoad).

The output is build data from the player's own copy of the game: keep it out of git."""
import argparse, json, math, os, struct, sys, time
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import beam_jbeam as jb  # noqa: E402
import beam_mesh as bm  # noqa: E402
import beam_render as br  # noqa: E402
import beam_ao  # noqa: E402

MAGIC, VERSION = b'SBC1', 2
GLASS, WOOD, METAL, PLASTIC, HARDMETAL = 1, 2, 5, 10, 11
F32_MAX = 3.0e38
HIDDEN_MATS = ('invis', 'glass_invisible')  # BeamNG's materials that draw nothing
# v94 (PRP1): the electrics a prop may follow that the game drives (native/softbody.h PropFunc; any other: 0)
PROP_FUNCS = {'steering': 1, 'wheelspeed': 2, 'rpm': 3, 'rpmTacho': 3, 'fuel': 4, 'watertemp': 5, 'oiltemp': 6,
              'throttle': 7, 'brake': 8, 'clutch': 9, 'turnsignal': 10, 'parkingbrake': 11}
PROP = struct.Struct('<Bx3H3f3f3f5f')  # 64 B: function, nodes, pivot (frame coefficients), axis, translation, deg, min, max, offset, multiplier
MAX_PROPS = 16  # native/softbody.h kMaxProps


def to_engine(p):
    p = np.asarray(p, dtype=np.float64)
    return np.stack([-p[..., 0], p[..., 2], p[..., 1]], axis=-1)


def euler_xyz(deg):
    x, y, z = (math.radians(float(deg.get(a, 0) or 0)) for a in 'xyz')
    rx = np.array([[1, 0, 0], [0, math.cos(x), -math.sin(x)], [0, math.sin(x), math.cos(x)]])
    ry = np.array([[math.cos(y), 0, math.sin(y)], [0, 1, 0], [-math.sin(y), 0, math.cos(y)]])
    rz = np.array([[math.cos(z), -math.sin(z), 0], [math.sin(z), math.cos(z), 0], [0, 0, 1]])
    return rz @ ry @ rx


# ---- physics ----------------------------------------------------------------------------------
DOOR_LATCH, DOOR_HINGE, DOOR_STOP = 1, 2, 4  # BeamDef::flags (native/softbody.h kBeamDoorLatch, kBeamDoorHinge, kBeamDoorStop)
DOOR_STOP_DEG = 70.0                          # how far a door opens on its check strap (door_stops)
# the straps' stiffness and damping past their stop. v98: sized per strap (N/m, N s/m for the Covet's door, scaled
# by each door's inertia at its strap), 200000 and 500 sprang a door flung open straight back shut, 60000 and 800 let
# a Pessima door flung at 12 m/s swing on to 81 degrees, and 120000 and 2000 stopped a door turned out at 6 m/s in a
# 60 Hz game frame so hard that it bent the Covet's window frame past its glass's trigger; softer, a narrow door (the
# Pessima's rear: as fast at its edge, it turns faster) went on past 78. Now the door's straps together hold it as a
# spring of STRAP_W / far rad/s (far: its far edge from the hinge line), damped at STRAP_ZETA: a door as fast at its
# edge stops in as many degrees on every car (73-74 at 6 m/s, 75-78 at 12), its window whole at 6 m/s; FENDER_DEG out a
# stop FENDER_W / far quick stands in for the fender (at 24 m/s: 76-80 degrees; a Pessima rolled over at 100 km/h: 80)
STRAP_W, STRAP_ZETA = 52.7, 0.61
FENDER_DEG, FENDER_W = 78.0, 105.4  # the hard stop past it (door_stops)


def door_beams(v):
    """v97: each beam's door flags, the doors found and what door_stops needs of each. BeamNG holds a door
    shut with a break group of beams named door...latch... from the door's nodes to the body's and hangs it
    on two door...hinge... groups (the Covet's doorlatch_R and doorhinge_a_R / doorhinge_b_R; the Pessima's
    doorlatch_FL; the D-Series' doorlatch_FL in its body, doorlatch_a_RL on the crew cab's rear doors). A
    beam counts only when it joins a node of a door's node group (hatch_door_R) to one outside it."""
    door_of = {}
    for i, n in enumerate(v.nodes):
        g = [x for x in n['groups'] if 'door' in x.lower()]
        if g:
            door_of[i] = g[0]
    flags = [0] * len(v.beams)
    doors = {}
    for bi, b in enumerate(v.beams):
        g = b['breakGroup'][0] if b['breakGroup'] else ''
        low = g.lower()
        kind = DOOR_LATCH if low.startswith('door') and 'latch' in low else DOOR_HINGE if low.startswith('door') and 'hinge' in low else 0
        if not kind:
            continue
        da, dc = door_of.get(b['n'][0]), door_of.get(b['n'][1])
        if (da is None) == (dc is None):
            continue
        flags[bi] = kind
        dr = doors.setdefault(da or dc, {'latch_groups': set(), 'latch_beams': [], 'hinge_groups': set(), 'hinge_beams': []})
        dr['latch_groups' if kind == DOOR_LATCH else 'hinge_groups'].add(g)
        dr['latch_beams' if kind == DOOR_LATCH else 'hinge_beams'].append(bi)
    for name, dr in doors.items():
        dr['nodes'] = {i for i, x in door_of.items() if x == name}
    rep = {name: {'nodes': len(d['nodes']), 'latch_groups': sorted(d['latch_groups']), 'latch_beams': len(d['latch_beams']),
                  'hinge_groups': sorted(d['hinge_groups']), 'hinge_beams': len(d['hinge_beams'])}
           for name, d in sorted(doors.items())}
    return flags, rep, doors


def hinge_line(v, dr):
    """v98: a door's hinge line (native/softbody.h hingeLine picks the same): the two nodes its sprung hinge beams
    turn it about, on the side (body or door) with fewer distinct ends, most used first, then the lower index.
    BeamNG hangs the Covet's door from two body nodes; the Pessima's front doors, the D-Series' and the K-Series'
    by two door nodes (d1, d7), each held in a cage of six or seven body nodes, where v97's two most used body
    ends made a line across the floor."""
    uses = ({}, {})  # body ends, door ends
    for bi in dr['hinge_beams']:
        b = v.beams[bi]
        if b['beamSpring'] <= 0:
            continue
        door, body = (b['n'][0], b['n'][1]) if b['n'][0] in dr['nodes'] else (b['n'][1], b['n'][0])
        uses[0][body] = uses[0].get(body, 0) + 1
        uses[1][door] = uses[1].get(door, 0) + 1
    side = 1 if 2 <= len(uses[1]) < len(uses[0]) else 0
    return sorted(uses[side], key=lambda i: (-uses[side][i], i))[:2]


def door_stops(v, doors, rep):
    """v97: a check strap for each door with a latch and hinges: bounded beams, slack until the door stands
    open DOOR_STOP_DEG (as real doors' straps stop them; BeamNG 0.22's doors swing on until their fender meets
    them by self-collision, which this physics leaves out), from the latch beam's door end farthest from the
    hinge axis (hinge_line) to that beam's body end. In the
    door's hinge groups (one each), so it goes when the door tears off. Returns the beams to append."""
    P = np.array([n['pos'] for n in v.nodes], dtype=np.float64)
    out = []
    for name in sorted(doors):
        dr = doors[name]
        if not dr['latch_beams'] or not dr['hinge_beams']:
            continue
        axis = hinge_line(v, dr)
        if len(axis) < 2:
            continue
        a0 = P[axis[0]]
        k = P[axis[1]] - a0
        k /= np.linalg.norm(k)

        def rot(p, deg):
            t = math.radians(deg)
            r = p - a0
            return a0 + r * math.cos(t) + np.cross(k, r) * math.sin(t) + k * np.dot(k, r) * (1 - math.cos(t))

        def off_axis(i):
            r = P[i] - a0
            return np.linalg.norm(r - k * np.dot(k, r))
        pairs = [(v.beams[bi]['n'][0], v.beams[bi]['n'][1]) if v.beams[bi]['n'][0] in dr['nodes'] else
                 (v.beams[bi]['n'][1], v.beams[bi]['n'][0]) for bi in dr['latch_beams']]
        dn, bn = max(pairs, key=lambda p: (off_axis(p[0]), -p[0], -p[1]))
        mid = P[sorted(dr['nodes'])].mean(axis=0)
        sign = 1.0 if abs(rot(mid, 10.0)[0]) > abs(rot(mid, -10.0)[0]) else -1.0  # outward: away from the car's middle (BeamNG x)
        L0 = float(np.linalg.norm(P[dn] - P[bn]))
        L1 = float(np.linalg.norm(rot(P[dn], sign * DOOR_STOP_DEG) - P[bn]))
        if L0 < 1e-3 or L1 <= L0 * 1.5:
            continue
        # v98: the door's far edge at its top and bottom held too (main strap last: native doorsOf takes the last);
        # stopped by the latch node alone, a door flung open bent its window frame and broke the glass
        far = max(off_axis(i) for i in dr['nodes'])
        mass = sum(float(v.nodes[i]['weight']) for i in dr['nodes'])
        # its moment of inertia about the hinge line (m_eff: as the main strap feels it, for the report)
        inertia = sum(float(v.nodes[i]['weight']) * off_axis(i) ** 2 for i in dr['nodes'])

        def rate_of(e, deg=DOOR_STOP_DEG):  # how fast a strap from door node e lengthens per radian at deg
            return float(np.linalg.norm(rot(P[e], sign * (deg + 0.5)) - P[bn]) -
                         np.linalg.norm(rot(P[e], sign * (deg - 0.5)) - P[bn])) / math.radians(1.0)
        m_eff = inertia / max(rate_of(dn) ** 2, 1e-6)
        edge = [i for i in sorted(dr['nodes']) if off_axis(i) > 0.75 * far and i != dn]
        ends = sorted({max(edge, key=lambda i: (P[i][2], -i)), min(edge, key=lambda i: (P[i][2], i))}) if edge else []
        ends = [i for i in ends if abs(P[i][2] - P[dn][2]) > 0.15] + [dn]
        ends = [e for e in ends if np.linalg.norm(P[e] - P[bn]) >= 1e-3 and
                np.linalg.norm(rot(P[e], sign * DOOR_STOP_DEG) - P[bn]) > np.linalg.norm(P[e] - P[bn]) * 1.05]
        # v98: the straps together hold the door as inertia * (STRAP_W / far)^2 about its hinge line (N m/rad; damping
        # 2 * STRAP_ZETA * inertia * STRAP_W / far): a door flung as fast at its far edge stops in as many degrees, at one damping
        # ratio, whatever its weight, width and strap geometry (each beam's share by how fast it lengthens there)
        rr = len(dr['hinge_groups']) * sum(rate_of(e) ** 2 for e in ends)
        if rr < 1e-9:
            continue
        # and, FENDER_DEG out, a stop FENDER_W / far rad/s stiff (where BeamNG's door meets its fender: no
        # self-collision here): on its soft strap alone a Pessima rolled over at 100 km/h hung its doors at 87 degrees
        rr_f = len(dr['hinge_groups']) * sum(rate_of(e, FENDER_DEG) ** 2 for e in ends)
        stages = [(DOOR_STOP_DEG, inertia * (STRAP_W / far) ** 2 / rr, 2.0 * STRAP_ZETA * inertia * STRAP_W / far / rr)]
        if rr_f > 1e-9:
            stages.append((FENDER_DEG, inertia * (FENDER_W / far) ** 2 / rr_f, 2.0 * STRAP_ZETA * inertia * FENDER_W / far / rr_f))
        made = 0
        for hinge in sorted(dr['hinge_groups']):  # one in each hinge group: the door keeps its strap until it tears off
            for e in ends:
                l0 = float(np.linalg.norm(P[e] - P[bn]))
                for deg, k_beam, c_beam in stages:  # both stages join the same nodes (doorsOf takes the last)
                    l1 = float(np.linalg.norm(rot(P[e], sign * deg) - P[bn]))
                    out.append({'n': (e, bn), 'type': jb.BEAM_BOUNDED, 'beamSpring': 0.0, 'beamDamp': 0.0, 'beamDeform': F32_MAX,
                                'beamStrength': F32_MAX, 'beamLongBound': l1 / l0 - 1.0, 'beamShortBound': 1.0,
                                'beamLimitSpring': k_beam, 'beamLimitDamp': c_beam,
                                'beamLimitDampRebound': c_beam, 'breakGroup': [hinge], 'deformGroup': '',
                                'deformationTriggerRatio': 0.0, 'part': 'door_stop', 'flags': DOOR_STOP})
                    made += 1
        rep[name].update({'stop_deg': DOOR_STOP_DEG, 'stop_m': [round(L0, 3), round(L1, 3)], 'axis': [v.nodes[i]['id'] for i in axis],
                          'stop_nodes': [v.nodes[dn]['id'], v.nodes[bn]['id']], 'strap_beams': made, 'mass_kg': round(mass, 1), 'strap_kg': round(m_eff, 2), 'far_m': round(far, 3)})
        # its support beams (push only, door to body: what keeps it out of its frame) no longer break once
        # stretched (BeamNG's past 7 times their length, its self-collision keeping the door out after; here
        # nothing would, and a door swung wide came back through the frame): they go with the hinges instead
        frame = opening = 0
        latch_of = {}
        for bi in dr['latch_beams']:
            latch_of.setdefault(tuple(v.beams[bi]['n']), v.beams[bi]['breakGroup'][0])
        strap_latch = latch_of.get((dn, bn)) or latch_of.get((bn, dn)) or sorted(dr['latch_groups'])[0]
        for b in v.beams:
            if b['type'] == jb.BEAM_SUPPORT and (b['n'][0] in dr['nodes']) != (b['n'][1] in dr['nodes']):
                b['beamLongBound'] = F32_MAX
                # v98: one squeezed as the door swings open (the Covet's beside its hinges: 5 % at 20 deg, at 401 kN/m)
                # sprang an unlatched door back shut from 47 deg; it goes with the latch instead (it never held the
                # door out of its frame, which squeezes it the other way)
                d_n, b_n = (b['n'][0], b['n'][1]) if b['n'][0] in dr['nodes'] else (b['n'][1], b['n'][0])
                L = float(np.linalg.norm(P[d_n] - P[b_n]))
                squeeze = min(float(np.linalg.norm(rot(P[d_n], sign * deg) - P[b_n])) for deg in range(5, 75, 5)) / max(L, 1e-6)
                if squeeze < 0.98:
                    b['breakGroup'] = [strap_latch]
                    rep[name].setdefault('opening_dg', []).append(b.get('deformGroup') or '')
                    opening += 1
                    continue
                b['breakGroup'] = [sorted(dr['hinge_groups'])[0]]
                frame += 1
        rep[name]['frame_supports'] = frame
        rep[name]['opening_supports'] = opening
    return out


def substep_rate(v, node_mass):
    """The lowest rate (Hz, 2000-4000) at which symplectic Euler stays stable for the car's stiffest
    and most damped modes: omega^2 dt^2 + 2 c dt / m <= 3 (4 is the limit). Support beams are slack
    at rest and left out; bounded beams with no free play count their limit spring."""
    n = len(v.nodes)
    P = np.array([nd['pos'] for nd in v.nodes])
    K = np.zeros((3 * n, 3 * n))
    C = np.zeros((3 * n, 3 * n))
    for b in v.beams:
        if b['type'] == jb.BEAM_SUPPORT:
            continue
        a, c = b['n']
        d = P[c] - P[a]
        L = np.linalg.norm(d)
        if L < 1e-6:
            continue
        d = np.outer(d / L, d / L)
        k = b['beamSpring']
        if b['type'] == jb.BEAM_BOUNDED and b.get('beamLongBound', 1) == 0 and b.get('beamShortBound', 1) == 0:
            k += b.get('beamLimitSpring', 0)
        for M, val in ((K, k), (C, b['beamDamp'])):
            blk = val * d
            M[3*a:3*a+3, 3*a:3*a+3] += blk
            M[3*c:3*c+3, 3*c:3*c+3] += blk
            M[3*a:3*a+3, 3*c:3*c+3] -= blk
            M[3*c:3*c+3, 3*a:3*a+3] -= blk
    s = np.repeat(1.0 / np.sqrt(np.maximum(node_mass, 1e-3)), 3)
    w2 = max(float(np.linalg.eigvalsh(s[:, None] * K * s[None, :]).max()), 0.0)
    cm = max(float(np.linalg.eigvalsh(s[:, None] * C * s[None, :]).max()), 0.0)
    dt = (-2 * cm + math.sqrt(4 * cm * cm + 12 * w2)) / (2 * w2) if w2 > 0 else 1 / 2000
    rate = min(4000, max(2000, math.ceil(1.0 / dt / 100) * 100))
    return rate, math.sqrt(w2), cm


def drive_ratios(v):
    """Per wheel name: the ratio from the gearbox output to the wheel (product of the gearRatio of
    every device between them), or 0 when no device chain links it to the gearbox."""
    devs = {p['name']: p for p in v.powertrain}
    out = {}
    for p in v.powertrain:
        wheel = p.get('connectedWheel')
        if not wheel:
            continue
        ratio, cur, seen, ok = 1.0, p, set(), False
        while cur is not None and cur['name'] not in seen:
            seen.add(cur['name'])
            if 'gearbox' in str(cur.get('type', '')).lower():
                ok = True
                break
            r = cur.get('gearRatio')
            sec = v.sections.get(cur['name'], {})
            if isinstance(sec, dict) and isinstance(sec.get('gearRatio'), (int, float)):
                r = sec['gearRatio']
            if isinstance(r, (int, float)) and not isinstance(r, bool) and r != 0:
                ratio *= float(r)
            cur = devs.get(cur.get('inputName'))
        out[wheel] = ratio if ok else 0.0
    return out


DIFF_OPEN, DIFF_LSD, DIFF_LOCKED = 0, 1, 2


def differentials(v):
    """v98: each differential that splits torque between two wheels: (its name, the two wheel names, type, preload
    Nm, lock coefficient). Its wheels are those whose device chain first meets it; BeamNG's diffType "lsd" (lsdPreload,
    lsdLockCoef), "locked" / "welded" (one shaft), anything else open."""
    devs = {p['name']: p for p in v.powertrain}
    kids = {}
    for p in v.powertrain:
        wheel = p.get('connectedWheel')
        if not wheel:
            continue
        cur, seen = devs.get(p.get('inputName')), set()
        while cur is not None and cur['name'] not in seen and 'differential' not in str(cur.get('type', '')).lower():
            seen.add(cur['name'])
            cur = devs.get(cur.get('inputName'))
        if cur is not None and 'differential' in str(cur.get('type', '')).lower():
            kids.setdefault(cur['name'], []).append(wheel)
    out = []
    for name, wheels in sorted(kids.items()):
        if len(wheels) != 2:
            continue
        sec = v.sections.get(name, {}) if isinstance(v.sections.get(name), dict) else {}
        opt = dict(devs[name])
        opt.update(sec)
        kind = str(opt.get('diffType', 'open')).lower()
        t = DIFF_LSD if kind == 'lsd' else DIFF_LOCKED if kind in ('locked', 'welded') else DIFF_OPEN
        out.append((name, sorted(wheels), t, jb.num(opt.get('lsdPreload'), 0.0), jb.num(opt.get('lsdLockCoef'), 0.0)))
    return out


# ---- materials ------------------------------------------------------------------------------
# v93: the look of each kind of material by BeamNG's names, as the engine's material channels
# (reflectivity, shininess = 1 - roughness, metallic, emissive). Paint is the clear coat (its head-on
# reflectivity capped in the renderer, Fresnel adds the rest); its metallic flake from the paint's fourth
# value (BeamNG's legacy "chrominess").
LOOKS = [
    ('mirror', ('glass_mirror', 'mirrorglass', 'mirror_glass'), (0.85, 0.98, 1.0, 0.0)),
    ('chrome', ('chrome', 'lettering', 'badge', 'emblem', 'logo', 'reflector', '_lights', 'lights_', 'trim_chrome'), (0.55, 0.93, 1.0, 0.0)),
    ('rubber', ('tire', 'tyre', 'rubber', 'seal', 'mudflap', 'hose', 'belt', 'bushing', 'wiper'), (0.01, 0.12, 0.0, 0.0)),
    ('interior', ('interior', 'seat', 'gauges', 'dash', 'carpet', 'steer', 'headliner', 'pedal', 'shifter', 'cloth', 'leather', 'cabin'),
     (0.02, 0.3, 0.0, 0.0)),
    ('wheel', ('steelwheel', 'steel_wheel'), (0.1, 0.62, 0.35, 0.0)),
    ('alloy', ('wheel', 'hubcap', 'rim', 'alloy'), (0.3, 0.78, 0.9, 0.0)),
    ('mechanical', ('mechanical', 'mech', 'engine', 'v8', 'v6', 'i4', 'i6', 'diesel', 'transmission', 'gearbox', 'suspension', 'shock', 'spring',
                    'exhaust', 'muffler', 'brake', 'disc', 'caliper', 'axle', 'driveshaft', 'diff', 'radiator', 'frame', 'chassis', 'hitch', 'tank',
                    'strut', 'hub'), (0.05, 0.35, 0.6, 0.0)),
    ('plastic', ('plastic', 'grille', 'grill', 'trim', 'bumper', 'mirror', 'handle', 'vent', 'cladding'), (0.03, 0.45, 0.0, 0.0)),
    ('plate', ('licenseplate', 'license_plate', 'plate'), (0.06, 0.5, 0.25, 0.0)),
]
LOOK_TRIM = (0.03, 0.45, 0.0, 0.0)    # a paint material's unpainted part (black trims, bumpers)
LOOK_METAL = (0.1, 0.6, 0.4, 0.0)     # anything else: bare panels


def material_look(name, flags, paint):
    """(kind, base, paint) for material `name` (BeamNG's), its baked flags and the car's paint (rgb, chrominess)."""
    low = name.lower()
    if flags & br.FLAG_GLASS:
        return 'glass', (0.1, 1.0, 0.0, 0.0), (0.1, 1.0, 0.0, 0.0)
    if flags & br.FLAG_PAINT:
        flake = min(0.5, 0.3 * max(0.0, float(paint[3]) if len(paint) > 3 else 1.0))
        return 'paint', LOOK_TRIM, (0.25, 0.92, flake, 0.0)
    for kind, keys, look in LOOKS:
        if any(k in low for k in keys):
            return kind, look, look
    return 'metal', LOOK_METAL, LOOK_METAL


def flex_transform(fb):
    pos, rot, scl = fb.get('pos'), fb.get('rot'), fb.get('scale')
    off = fb.get('nodeOffset')
    if isinstance(off, dict) and all(isinstance(off.get(a), (int, float)) for a in 'xyz') and not fb.get('ignoreNodeOffset'):
        pos = dict(pos or {'x': 0, 'y': 0, 'z': 0})
        px = float(pos.get('x', 0) or 0)
        pos['x'] = px + math.copysign(1.0, px) * off['x'] if px != 0 else px
        pos['y'] = float(pos.get('y', 0) or 0) + off['y']
        pos['z'] = float(pos.get('z', 0) or 0) + off['z']
    mv = fb.get('nodeMove')
    if isinstance(mv, dict) and all(isinstance(mv.get(a), (int, float)) for a in 'xyz'):
        pos = dict(pos or {'x': 0, 'y': 0, 'z': 0})
        for a in 'xyz':
            pos[a] = float(pos.get(a, 0) or 0) + mv[a]
    if not isinstance(pos, dict) and not isinstance(rot, dict) and not isinstance(scl, dict):
        return lambda p: p
    t = np.array([float((pos or {}).get(a, 0) or 0) for a in 'xyz'])
    R = euler_xyz(rot or {})
    s = np.array([float((scl or {}).get(a, 1) or 1) for a in 'xyz'])
    return lambda p: (p * s) @ R.T + t


def bind_points(points, node_pos, node_sets):
    """For each point: three nodes (n0 nearest of its set, n1/n2 neighbours spanning a frame) and
    coefficients c with p = n0 + c0 e1 + c1 e2 + c2 e3, e3 = (e1 x e2)/sqrt|e1 x e2|."""
    out_n = np.zeros((len(points), 3), dtype=np.int64)
    out_c = np.zeros((len(points), 3))
    for members, idxs in node_sets.values():
        members = np.asarray(members)
        tree = cKDTree(node_pos[members])
        k = min(10, len(members))
        _, nn = tree.query(points[idxs], k=k)
        if k == 1:
            nn = nn[:, None]
        for row, pi in enumerate(idxs):
            cand = members[nn[row]]
            p = points[pi]
            n0 = cand[0]
            best = None
            for a in range(1, len(cand)):
                e1 = node_pos[cand[a]] - node_pos[n0]
                l1 = np.linalg.norm(e1)
                if l1 < 1e-4:
                    continue
                for b in range(a + 1, len(cand)):
                    e2 = node_pos[cand[b]] - node_pos[n0]
                    l2 = np.linalg.norm(e2)
                    if l2 < 1e-4:
                        continue
                    if np.linalg.norm(np.cross(e1 / l1, e2 / l2)) > 0.5 and (best is None or l1 + l2 < best[0]):
                        best = (l1 + l2, cand[a], cand[b])
                if best is not None and a >= 3:
                    break
            if best is None:
                others = list(cand[1:3]) + [n0, n0]
                best = (0, others[0], others[1])
            n1, n2 = best[1], best[2]
            e1 = node_pos[n1] - node_pos[n0]
            e2 = node_pos[n2] - node_pos[n0]
            cr = np.cross(e1, e2)
            ln = np.linalg.norm(cr)
            e3 = cr / math.sqrt(ln) if ln > 1e-9 else np.zeros(3)
            try:
                c = np.linalg.solve(np.stack([e1, e2, e3], axis=1), p - node_pos[n0])
            except np.linalg.LinAlgError:
                c, n1, n2 = np.zeros(3), n0, n0
            out_n[pi] = (n0, n1, n2)
            out_c[pi] = c
    return out_n, out_c


# Crash sounds: BeamNG's metal impacts by size (native/sb_audio.h picks the size from how much the car
# bent that frame), its low thump for big hits and the shrapnel of parts breaking off. (set, name prefix)
CRASH_SETS = [('impact_vsmall', 'imp_metalmix_vsmall_'), ('impact_small', 'imp_metalmix_small_'),
              ('impact_medium', 'imp_metalmix_medium_'), ('impact_large', 'imp_metalmix_large_'),
              ('impact_vlarge', 'imp_metalmix_vlarge_'), ('impact_lfe', 'imp_lfe_'), ('shrapnel', 'vehicle_impact_shrapnel_')]
SND_RATE = 32000  # engine bands and one-shots alike (the bands are pitched by rpm, the source is 48 kHz)


def sound_section(path, v, step, per_set=6):
    """SND1: the engine's bands (BeamNG's own: a sample per reference rpm, on and off load, faded in and
    out over rpm ranges), its starter, and the one-shot sets (crash sizes, shrapnel, each glass sound
    the deform groups name). Returns (section bytes, {deformSound event: set index}, report)."""
    import beam_audio as ba
    src = ba.AudioSource(path)
    eng = v.sections.get('mainEngine') if isinstance(v.sections.get('mainEngine'), dict) else {}
    idle = jb.num(eng.get('idleRPM'), 800)
    top = jb.num(eng.get('revLimiterRPM'), jb.num(eng.get('maxRPM'), 6500))
    samples, index = [], {}

    def sample(name):
        if name not in index:
            pcm, rate = src.pcm(name)
            index[name] = len(samples)
            samples.append((name, ba.encode_ogg(pcm, rate, SND_RATE)))
        return index[name]

    bands, gains = [], [0.0, 0.0]
    for layer, key in ((0, 'soundConfig'), (1, 'soundConfigExhaust')):
        cfg = v.sections.get(eng.get(key)) if isinstance(eng.get(key), str) else None
        if not isinstance(cfg, dict) or not cfg.get('sampleName'):
            continue
        gains[layer] = jb.num(cfg.get('mainGain'), 0.0)
        found = src.engine_bands(cfg['sampleName'])
        # the intake's muffling picks the engine layer's variant (BeamNG crossfades the two); the
        # exhaust is heard as from outside the car, open
        want = ('muffled' if jb.num(cfg.get('intakeMuffling'), 1.0) >= 0.5 else 'open') if layer == 0 else 'open'
        if not any(b['variant'] == want for b in found):
            want = found[0]['variant'] if found else want
        for b in found:
            lo = (b['fade_in'] or (0, 0))[0]
            hi = (b['fade_out'] or (1e9, 1e9))[1]
            if b['variant'] != want or hi < idle * 0.8 or lo > top * 1.1:
                continue
            fi, fo = b['fade_in'] or (-1.0, -1.0), b['fade_out'] or (-1.0, -1.0)
            bands.append((sample(b['name']), layer, 1 if b['load'] == 'on' else 0, b['ref_rpm'], *fi, *fo, b['trim_db']))
    sets = []  # (name, gain, [sample indices])
    starter = eng.get('starterSample')
    if isinstance(starter, str) and starter:
        names = src.event_samples(starter)[:1]
        if names:
            sets.append(('starter', jb.num(eng.get('starterVolume'), 1.0), [sample(n) for n in names]))
    for set_name, prefix in CRASH_SETS:
        names = [n for n in src.names(prefix) if not n.endswith('_r')][:per_set]  # the _l/_r pairs: one side
        if names:
            sets.append((set_name, 1.0, [sample(n) for n in names]))
    set_of_event = {}
    for fb in v.flexbodies:
        ev = fb.get('deformSound')
        if isinstance(ev, str) and ev and ev not in set_of_event:
            # all of the event's takes: its multi-instrument picks one at random (the 0.21 glass events
            # each hold the same 12 side-window recordings)
            names = src.event_samples(ev)[:16]
            if names:
                set_of_event[ev] = len(sets)
                sets.append(('glass%d' % len(set_of_event), 1.0, [sample(n) for n in names]))
    out = bytearray(b'SND1')
    out += struct.pack('<3I4f', len(samples), len(bands), len(sets), gains[0], gains[1], idle, top)
    for name, ogg in samples:
        out += struct.pack('<48sII', name.encode('utf-8')[:47], SND_RATE, len(ogg)) + ogg + b'\0' * (-len(ogg) % 4)
    for b in bands:
        out += struct.pack('<HBB6f', *b)
    for name, gain, idx in sets:
        out += struct.pack('<16sfI', name.encode('utf-8')[:15], gain, len(idx)) + struct.pack('<%dH' % len(idx), *idx)
        out += b'\0' * (-2 * len(idx) % 4)
    rep = {'samples': len(samples), 'bands': len(bands), 'sets': [(n, len(i)) for n, _, i in sets],
           'ogg_bytes': sum(len(o) for _, o in samples)}
    step('sounds: %d samples (%.2f MB Ogg), %d engine bands, sets %s' % (
        rep['samples'], rep['ogg_bytes'] / 1e6, rep['bands'], ', '.join('%s %d' % s for s in rep['sets'])))
    return bytes(out), set_of_event, rep


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', action='append', required=True)
    ap.add_argument('--vehicle', required=True)
    ap.add_argument('--config')
    ap.add_argument('--paint')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--report')
    ap.add_argument('--audio', help="BeamNG's gameengine.zip (its FMOD banks): engine, starter, crash and glass sounds")
    a = ap.parse_args()
    t0 = time.time()

    def step(msg):
        print('[%6.1fs] %s' % (time.time() - t0, msg), file=sys.stderr, flush=True)
    roots = [os.path.abspath(r) for r in a.root]
    vdir = next((os.path.join(r, 'vehicles', a.vehicle) for r in roots if os.path.isdir(os.path.join(r, 'vehicles', a.vehicle))), None)
    cdirs = [os.path.join(r, 'vehicles', 'common') for r in roots if os.path.isdir(os.path.join(r, 'vehicles', 'common'))]
    if not vdir:
        raise SystemExit('vehicles/%s not found in the roots' % a.vehicle)
    db = jb.PartDB([vdir] + cdirs)
    ipath = os.path.join(vdir, 'info.json')
    info = jb.loads(open(ipath, encoding='utf-8', errors='replace').read()) if os.path.exists(ipath) else {}
    cfg_name = a.config or (str(info['default_pc']) + '.pc' if info.get('default_pc') else None)
    cfg = jb.loads(open(os.path.join(vdir, cfg_name), encoding='utf-8', errors='replace').read()) if cfg_name else {'parts': {}}
    log = []
    main_part = next((n for n, p in db.parts.items() if p.get('slotType') == 'main' and db.files[n].startswith(vdir)), a.vehicle)
    v = jb.build_vehicle(db, main_part, cfg, log.append)
    name = (str(info.get('Brand', '')) + ' ' + str(info.get('Name', a.vehicle))).strip()
    colors = info.get('colors', {}) if isinstance(info.get('colors'), dict) else {}
    pname = a.paint or info.get('default_color')
    paint = [float(x) for x in str(colors[pname]).split()][:4] if pname in colors else [0.6, 0.6, 0.6, 1.0]
    paint = (paint + [1.0, 1.0, 1.0, 1.0])[:4]

    npos = to_engine(np.array([n['pos'] for n in v.nodes]))
    ratios = drive_ratios(v)
    # the tyre and rim nodes BeamNG would generate weigh on the hub nodes
    node_mass = np.array([n['weight'] for n in v.nodes], dtype=np.float64)
    wheel_mass = []
    for w in v.wheels:
        m = max(4.0, w['numRays'] * 2 * (w['tireNodeWeight'] + 0.25)) if w['hasTire'] else 4.0
        wheel_mass.append(m)
        node_mass[w['n1']] += m * 0.5
        node_mass[w['n2']] += m * 0.5
    step('vehicle: %d nodes, %d beams' % (len(v.nodes), len(v.beams)))
    rate, wmax, cmax = substep_rate(v, node_mass)
    step('substep rate %d Hz' % rate)
    door_flags, doors, door_info = door_beams(v)
    stops = door_stops(v, door_info, doors)  # appended: the beams' indices (deform and lamp triggers) stay
    v.beams += stops
    door_flags += [b['flags'] for b in stops]
    step('doors: %s' % (', '.join('%s (latch %s: %d beams; hinges %s: %d; %s)' % (
        k, '/'.join(d['latch_groups']) or '-', d['latch_beams'], '/'.join(d['hinge_groups']) or '-', d['hinge_beams'],
        'a strap at %.0f deg, %.2f -> %.2f m, %d frame supports' % (d['stop_deg'], *d['stop_m'], d['frame_supports']) if 'stop_deg' in d else 'no strap')
        for k, d in doors.items()) or 'none'))

    groups = {}

    def gid(lst):
        if not lst:
            return 0xFFFF
        if lst[0] not in groups:
            groups[lst[0]] = len(groups)
        return groups[lst[0]]

    # ---- meshes: BeamNG's own, bound to the nodes as its flexbodies are (tools/beam_render.py)
    lib = bm.MeshLibrary([vdir] + cdirs)
    mats = bm.Materials([vdir] + cdirs, roots)
    wheel_of = {}
    for wi, w in enumerate(v.wheels):
        for g in (w['hubGroup'], w['group'], 'hubcap_' + w['name'], 'wheel_' + w['name'], 'tire_' + w['name']):
            if isinstance(g, str) and g:
                wheel_of[g] = wi
    wframes = []  # origin at the hub midpoint, x along the axle, y up (engine axes)
    for w in v.wheels:
        p1, p2 = npos[w['n1']], npos[w['n2']]
        ax = (p2 - p1) / (np.linalg.norm(p2 - p1) or 1)
        up = np.array([0, 1.0, 0]) - ax * ax[1]
        up /= np.linalg.norm(up) or 1
        wframes.append(((p1 + p2) * 0.5, np.stack([ax, up, np.cross(ax, up)])))
    # deform groups (BeamNG's flexbody deformMaterialBase -> deformMaterialDamaged): a window's
    # material switches when a beam of its group deforms past its trigger ratio or breaks. A switched
    # mesh's base material gets its own key "material@group" (its own submeshes); "_dmg" meshes (the
    # windshield's crack lines) are kept when they belong to a group, hidden until it triggers.
    def switched(fb):
        g, base, dmg = fb.get('deformGroup') or '', fb.get('deformMaterialBase') or '', fb.get('deformMaterialDamaged') or ''
        return bool(g and base and dmg and (dmg != base or base in HIDDEN_MATS))

    wanted = [fb['mesh'] for fb in v.flexbodies if not fb['mesh'].endswith('_dmg') or switched(fb)]
    step('mesh index: %d files' % len(lib.files))
    meshes = lib.find_many(sorted(set(wanted)))
    step('meshes: %d of %d found, %d triangles' % (len(meshes), len(set(wanted)), sum(len(m.tris) for m in meshes.values())))
    builder = br.Builder()
    missing, used, area = [], [], {}
    switches, dg_sound = {}, {}  # key -> (group, base, damaged); group -> (deformSound, volume)
    glow = v.sections.get('glowMap') if isinstance(v.sections.get('glowMap'), dict) else {}
    lamp_keys = {k: e for k, e in glow.items() if br.lamp_usable(e) and br.lamp_terms(e.get('simpleFunction'))}
    lamp_parts = {}  # lamp key -> [(triangles, vertex normals, node groups)]: where its light is
    for fi, fb in enumerate(v.flexbodies):
        if fb['mesh'].endswith('_dmg') and not switched(fb):
            continue
        mesh = meshes.get(fb['mesh'])
        if mesh is None:
            missing.append(fb['mesh'])
            continue
        tf = flex_transform(fb)
        tris = to_engine(tf(mesh.tris.reshape(-1, 3))).reshape(-1, 3, 3)
        span = np.ptp(tris.reshape(-1, 3), axis=0).max() if len(tris) else 0
        if span > 12.0:  # a mesh bigger than any car: wrong units or placement; leave it out
            missing.append('%s (%.0f m across)' % (fb['mesh'], span))
            continue
        used.append(fb['mesh'])
        lin = np.stack([tf(e) - tf(np.zeros(3)) for e in np.eye(3)])  # row vectors: p @ lin
        nrms = to_engine(mesh.nrms.reshape(-1, 3) @ np.linalg.inv(lin).T).reshape(-1, 3, 3)
        wi = next((wheel_of[g] for g in fb['groups'] if g in wheel_of), None)
        tri_mats = list(mesh.mat)
        if switched(fb):
            g, base = fb['deformGroup'], fb['deformMaterialBase']
            key = base + '@' + g
            n_sw = sum(1 for m in tri_mats if m == base)
            if n_sw:
                tri_mats = [key if m == base else m for m in tri_mats]
                switches[key] = (g, base, fb['deformMaterialDamaged'])
            elif fb['mesh'].endswith('_dmg'):
                continue  # crack lines whose material is not the switched one: never shown
            if fb.get('deformSound') and g not in dg_sound:
                dg_sound[g] = (fb['deformSound'], float(fb.get('deformVolume', 1.0)))
        # lamps (v89, LMP1): a glowMap key is the lamp's mesh material; it is keyed "material@group" by its
        # flexbody's deform group, so each lamp (left, right, front, back) goes dark when its own beams go
        lg = fb.get('deformGroup') or ''
        for m in sorted(set(tri_mats)) if wi is None else ():
            if m.split('@')[0] not in lamp_keys:
                continue
            key = m if ('@' in m or not lg) else m + '@' + lg
            if key != m:
                tri_mats = [key if x == m else x for x in tri_mats]
            sel = np.array([x == key for x in tri_mats], dtype=bool)
            lamp_parts.setdefault(key, []).append((tris[sel], nrms[sel], tuple(fb['groups'])))
        builder.add(tuple(fb['groups']) if wi is None else ('wheel', wi), wi, tris, nrms, mesh.uvs, tri_mats)
        tri_area = 0.5 * np.linalg.norm(np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0]), axis=1)
        names, inv = np.unique(np.array(mesh.mat, dtype=object), return_inverse=True)
        for k, nm in enumerate(names):
            area[nm] = area.get(nm, 0.0) + float(tri_area[inv.reshape(-1) == k].sum())
        step('  %s: %d triangles' % (fb['mesh'], len(mesh.tris)))
    del meshes

    # ---- props (v94, PRP1): BeamNG's moving meshes (the steering wheel, the gauges' needles, the pedals), each
    # where its Collada node puts it, bound to its three nodes (idRef, idX, idY) and turned about the node's
    # origin along its own axes (BeamNG's baseRotation lines the reference frame up with those axes)
    prop_rows, prop_rep = [], []
    pmeshes = lib.find_many(sorted({p['mesh'] for p in v.props})) if v.props else {}
    # the ones the game drives first (the D-Series' six engine pulleys and driveshaft would fill the slots)
    for p in sorted(v.props, key=lambda p: p['func'] not in PROP_FUNCS):
        mesh = pmeshes.get(p['mesh'])
        if mesh is None or not len(mesh.tris) or len(prop_rows) >= MAX_PROPS:
            continue
        tris = to_engine(mesh.tris.reshape(-1, 3)).reshape(-1, 3, 3)
        if np.ptp(tris.reshape(-1, 3), axis=0).max() > 2.0:
            continue  # bigger than a dashboard part: wrong units or placement
        a0, b0, c0 = (npos[i] for i in p['nodes'])
        e1, e2 = b0 - a0, c0 - a0
        cr = np.cross(e1, e2)
        ln = np.linalg.norm(cr)
        if ln < 1e-9:
            continue
        F0 = np.stack([e1, e2, cr / math.sqrt(ln)], axis=1)
        W = mesh.world
        axes = W[:3, :3] / np.maximum(np.linalg.norm(W[:3, :3], axis=0, keepdims=True), 1e-12)  # the node's axes (columns)
        bx, by, _ = (math.radians(a) for a in p.get('baseRotation', (0.0, 0.0, 0.0)))
        mtris, mnrms = mesh.tris, mesh.nrms
        if np.allclose(axes, np.eye(3), atol=1e-4) and (abs(bx) > 1e-6 or abs(by) > 1e-6):
            # v98: a mesh whose node is unrotated turns in baseRotation's frame (x then y; its z turn only spins that
            # frame about its own z), as the meshes whose node carries that turn (the Covet's: x -71). The ETK
            # K-Series' steering wheel is also modelled lying flat there (its pedals and driveshaft in place): it is
            # stood up by that turn about its node, or it was drawn lying down, turning about the vertical
            Rx = np.array([[1, 0, 0], [0, math.cos(bx), -math.sin(bx)], [0, math.sin(bx), math.cos(bx)]])
            Ry = np.array([[math.cos(by), 0, math.sin(by)], [0, 1, 0], [-math.sin(by), 0, math.cos(by)]])
            axes = Rx @ Ry
            if p['func'] == 'steering':
                at = W[:3, 3] * mesh.unit
                mtris = (mesh.tris.reshape(-1, 3) - at) @ axes.T + at
                mnrms = mesh.nrms.reshape(-1, 3) @ axes.T
        tris = to_engine(np.asarray(mtris).reshape(-1, 3)).reshape(-1, 3, 3)
        pivot = to_engine(W[:3, 3] * mesh.unit)
        rot = np.array(p['rotation'], dtype=float)
        deg = float(np.linalg.norm(rot))
        axis = to_engine(axes @ (rot / deg)) if deg > 1e-9 else np.array([0.0, 1.0, 0.0])
        trans = to_engine(axes @ np.array(p['translation'], dtype=float))
        k = len(prop_rows)
        nrms = to_engine(np.asarray(mnrms).reshape(-1, 3)).reshape(-1, 3, 3)
        builder.add((br.PROP, k), None, tris, nrms, mesh.uvs, list(mesh.mat))
        prop_rows.append((PROP_FUNCS.get(p['func'], 0), p['nodes'], np.linalg.solve(F0, pivot - a0), axis / (np.linalg.norm(axis) or 1.0), trans,
                          deg, p['min'], p['max'], p['offset'], p['multiplier']))
        prop_rep.append({'func': p['func'], 'mesh': p['mesh'], 'triangles': int(len(tris)), 'driven': p['func'] in PROP_FUNCS})
        used.append(p['mesh'])
    step('props: %s' % (', '.join('%s (%s)' % (r['mesh'], r['func']) for r in prop_rep) or 'none'))

    node_groups = {}
    for i, n in enumerate(v.nodes):
        for g in n['groups']:
            node_groups.setdefault(g, []).append(i)

    def bind(points, sets):
        node_sets, fixed = {}, {}
        for key, idxs in sets.items():
            if isinstance(key, tuple) and len(key) == 2 and key[0] == br.PROP:
                fixed[key] = idxs
                continue
            mem = sorted({m for g in key for m in node_groups.get(g, [])})
            node_sets[key] = (mem if len(mem) >= 3 else list(range(len(v.nodes))), list(idxs))
        bn, bc = bind_points(points, npos, node_sets)
        for key, idxs in fixed.items():  # v94: a prop's vertices in its own three nodes' frame
            nd = prop_rows[key[1]][1]
            a0, b0, c0 = (npos[i] for i in nd)
            e1, e2 = b0 - a0, c0 - a0
            cr = np.cross(e1, e2)
            F0 = np.stack([e1, e2, cr / math.sqrt(np.linalg.norm(cr))], axis=1)
            idxs = np.asarray(idxs)
            bn[idxs] = nd
            bc[idxs] = np.linalg.solve(F0, (points[idxs] - a0).T).T
        return bn, bc

    rmesh = builder.build(bind, wframes, npos, step)
    pseudo = np.concatenate([np.stack([o, o + R[0], o + R[1]]) for o, R in wframes]) if wframes else np.zeros((0, 3))
    p_rec, n_rec = br.skin(np.concatenate([npos, pseudo]), rmesh['nodes'], rmesh['coef'], rmesh['cov'])
    bind_err = np.linalg.norm(p_rec - rmesh['pos'], axis=1)
    nrm_err = np.degrees(np.arccos(np.clip((n_rec * rmesh['nrm']).sum(1), -1, 1)))
    step('bound: position error max %.5f m (%d over 1 cm), normal error max %.2f deg' % (
        bind_err.max(initial=0), int((bind_err > 0.01).sum()), nrm_err.max(initial=0)))
    for vi in np.nonzero(nrm_err > 10)[0][:8]:  # v98: what a normal the nodes cannot carry is bound to
        nd = rmesh['nodes'][vi]
        allp = np.concatenate([npos, pseudo])
        e1, e2 = allp[nd[1]] - allp[nd[0]], allp[nd[2]] - allp[nd[0]]
        step('  normal off %.0f deg: vertex %d at %s, material %d, nodes %s, frame area %.2e m2, mesh normal %s, rebuilt %s' % (
            nrm_err[vi], vi, np.round(rmesh['pos'][vi], 3).tolist(), int(rmesh['mat'][vi]) if 'mat' in rmesh and len(rmesh['mat']) == len(rmesh['pos']) else -1,
            [int(x) for x in nd], np.linalg.norm(np.cross(e1, e2)) / 2, np.round(rmesh['nrm'][vi], 3).tolist(), np.round(n_rec[vi], 3).tolist()))

    # ---- materials: the stages baked into one ETC2 texture each, sized by how much of the car they cover
    plain = (0.02, 0.2, 0.0, 0.0)
    textures, mats_out, tex_bytes, mat_rep = [], [], 0, []
    details, detail_of = [], {}  # v93: the detail textures (LOK1) and each real material's
    # the damaged materials are baked too (no triangles of their own: the switch draws them instead)
    for key, (g, base, dmg) in sorted(switches.items()):
        if dmg not in HIDDEN_MATS:
            builder.material(dmg)
            area[dmg] = max(area.get(dmg, 0.0), area.get(base, 0.0))
    baked = {}  # real material -> (texture, flags, colour): a material keyed per deform group shares its texture
    for mname, mid in sorted(builder.mat_ids.items(), key=lambda kv: kv[1]):
        real = mname.split('@')[0]
        ar = area.get(real, 0.0)
        if real not in baked:
            rgba, colour, flags = br.bake(mats, real, paint, 1024 if ar >= 2.0 else 512 if ar >= 0.25 else 256)
            ti = -1
            if rgba is not None:
                levels = br.etc2_levels(rgba)
                ti = len(textures)
                textures.append((rgba.shape[1], rgba.shape[0], levels))
                tex_bytes += sum(len(lv) for lv in levels)
            baked[real] = (ti, flags, colour)
            if not (flags & br.FLAG_GLASS):  # v93: its normal and spec maps (LOK1)
                drgba = beam_ao.detail_rgba(mats, real, 512 if ar >= 0.25 else 256)
                if drgba is not None:
                    detail_of[real] = len(details)
                    details.append((drgba.shape[1], drgba.shape[0], br.etc2_levels(drgba)))
        ti, flags, colour = baked[real]
        kind, base, paintp = material_look(real, flags, paint)
        mats_out.append((ti, flags, colour, base, paintp))
        mat_rep.append({'name': mname, 'texture': list(textures[ti][:2]) if ti >= 0 else None, 'flags': flags, 'area_m2': round(ar, 3), 'look': kind})
    # lamps (LMP1): each lit look is a material of its own (no triangles: drawn instead of the lamp while
    # it is on, opaque, its emissive set by the game), and each lamp's light sits at its lens, bound to
    # the nodes like a vertex, with its outward direction in the same frame
    assert len(mats_out) == len(builder.mat_ids)
    lamp_keys_used = [k for k in sorted(lamp_parts) if k in builder.mat_ids]
    lamp_groups = sorted({k.split('@', 1)[1] for k in lamp_keys_used if '@' in k})
    lg_index = {g: i for i, g in enumerate(lamp_groups)}
    lit_of, lamp_rows, lamp_pts, lamp_nrm, lamp_sets = {}, [], [], [], {}
    for key in lamp_keys_used:
        lname = key.split('@')[0]
        e = lamp_keys[lname]
        terms = br.lamp_terms(e.get('simpleFunction'))
        kind = br.lamp_kind(lname, terms)
        tr = np.concatenate([t for t, _, _ in lamp_parts[key]])
        nv = np.concatenate([n for _, n, _ in lamp_parts[key]])
        w = 0.5 * np.linalg.norm(np.cross(tr[:, 1] - tr[:, 0], tr[:, 2] - tr[:, 0]), axis=1) + 1e-9
        out_n = (nv.mean(axis=1) * w[:, None]).sum(axis=0)
        if kind == br.LAMP_HEAD and out_n[2] > -0.5 * (np.linalg.norm(out_n) or 1.0):
            # v98: headlight material not facing forward (the K-Series' shining down on its number plate) glows, casts no
            # beam; every headlight of the four cars faces forward (z -0.9 or less)
            kind = br.LAMP_OTHER
        mid = builder.mat_ids[key]
        two = mats_out[mid][1] & br.FLAG_TWO_SIDED
        cut = kind == br.LAMP_DASH and e.get('off') in HIDDEN_MATS  # a telltale BeamNG hides when off: its icon's shape
        if (e['on'], cut, two) not in lit_of:
            rgba = br.bake_lit(mats, e['on'], 256, cut)
            ti = -1
            if rgba is not None:
                levels = br.etc2_levels(rgba)
                ti = len(textures)
                textures.append((rgba.shape[1], rgba.shape[0], levels))
                tex_bytes += sum(len(lv) for lv in levels)
            colour = (1.0, 1.0, 1.0, 1.0) if rgba is not None else tuple(br.LAMP_FLAT[kind]) + (1.0,)
            flags = (br.FLAG_CUTOUT if cut and rgba is not None else 0) | two
            lit_of[(e['on'], cut, two)] = len(mats_out)
            mats_out.append((ti, flags, colour, plain, plain))
            mat_rep.append({'name': e['on'] + ' (lit)', 'texture': list(textures[ti][:2]) if ti >= 0 else None, 'flags': flags, 'area_m2': 0.0})
        intense = e.get('on_intense')
        strengths = (0.7, 1.0) if isinstance(intense, str) and br.lamp_usable({'on': intense}) else (1.0, 1.0)
        lamp_sets.setdefault(lamp_parts[key][0][2], []).append(len(lamp_pts))
        lamp_pts.append((tr.mean(axis=1) * w[:, None]).sum(axis=0) / w.sum())
        lamp_nrm.append(out_n / (np.linalg.norm(out_n) or 1.0))
        lamp_rows.append((key, mid, lit_of[(e['on'], cut, two)], lg_index.get(key.split('@', 1)[1], 0xFFFF) if '@' in key else 0xFFFF,
                          kind, terms, strengths))
    lamp_bytes = b''
    lamp_rep = []
    if lamp_rows:
        pts = np.array(lamp_pts)
        ln, lc = bind(pts, lamp_sets)
        ltrig = [(bi, lg_index[b['deformGroup']], float(b.get('deformationTriggerRatio', 0.0)))
                 for bi, b in enumerate(v.beams) if b.get('deformGroup') in lg_index]
        lamp_bytes = bytearray(b'LMP1') + struct.pack('<4I', len(lamp_rows), len(lamp_groups), len(ltrig), 0)
        for i, (key, mid, lit, gi, kind, terms, (s_on, s_int)) in enumerate(lamp_rows):
            n0, n1, n2 = (int(x) for x in ln[i])
            e1, e2 = npos[n1] - npos[n0], npos[n2] - npos[n0]
            cr = np.cross(e1, e2)
            e3 = cr / math.sqrt(np.linalg.norm(cr)) if np.linalg.norm(cr) > 1e-9 else np.zeros(3)
            try:
                dc = np.linalg.solve(np.stack([e1, e2, e3], axis=1), lamp_nrm[i])
            except np.linalg.LinAlgError:
                dc = np.zeros(3)
            ev = [t[0] for t in terms] + [0] * (4 - len(terms))
            wv = [t[1] for t in terms] + [0.0] * (4 - len(terms))
            lamp_bytes += br.LAMP.pack(mid, lit, gi, kind, len(terms), *ev, *wv, s_on, s_int, *br.LAMP_LIGHT.get(kind, (0.0, 0.0, 0.0)),
                                    n0, n1, n2, 0, *(float(x) for x in lc[i]), *(float(x) for x in dc))
            lamp_rep.append({'key': key, 'kind': kind, 'electrics': {br.ELECTRICS[t[0]]: t[1] for t in terms},
                             'group': lamp_groups[gi] if gi != 0xFFFF else None, 'at': [round(float(x), 3) for x in lamp_pts[i]],
                             'facing': [round(float(x), 2) for x in lamp_nrm[i]]})
        for g in lamp_groups:
            lamp_bytes += struct.pack('<32s', g.encode('utf-8')[:31])
        for bi, gi, ratio in ltrig:
            lamp_bytes += struct.pack('<HHf', bi, gi, ratio)
        step('lamps: %d (%d lit looks, %d groups, %d trigger beams)' % (len(lamp_rows), len(lit_of), len(lamp_groups), len(ltrig)))
    step('materials: %d (%d two-sided), textures: %d (%.1f MB ETC2)' % (
        len(mats_out), sum(1 for m in mats_out if m[1] & br.FLAG_TWO_SIDED), len(textures), tex_bytes / 1e6))
    section, n_sub = br.pack(rmesh, mats_out, textures)

    ref = [v.ref.get(k, -1) for k in ('ref', 'back', 'left', 'up')]
    eng = v.sections.get('mainEngine') if isinstance(v.sections.get('mainEngine'), dict) else {}
    torque = [(float(r[0]), float(r[1])) for r in (eng.get('torque') or [])[1:]
              if isinstance(r, list) and len(r) >= 2 and all(isinstance(x, (int, float)) for x in r[:2])]
    gb = v.sections.get('gearbox') if isinstance(v.sections.get('gearbox'), dict) else {}
    gears = [float(g) for g in (gb.get('gearRatios') or []) if isinstance(g, (int, float))]
    torque = torque or [(0, 0), (1000, 100), (3000, 140), (5000, 150), (6500, 120)]
    gears = gears or [-3.5, 0, 3.5, 2.0, 1.4, 1.0, 0.8]
    idle, maxrpm = jb.num(eng.get('idleRPM'), 800), jb.num(eng.get('maxRPM'), 6500)
    revlim = jb.num(eng.get('revLimiterRPM'), maxrpm)

    # ---- write (layout: native/softbody_file.h)
    f = lambda x: float(min(x, F32_MAX)) if x is not None else 0.0
    out = bytearray()
    nm = name.encode('utf-8')[:63]
    out += MAGIC + struct.pack('<IIff', VERSION, 0, 0.05, float(rate))  # 0.05: the voxel size field of version 1
    out += struct.pack('<9I', len(v.nodes), len(v.beams), len(v.hydros), len(v.torsionbars), len(v.wheels),
                       0, 0, 0, len(v.slidenodes))  # no voxel pieces, points or fit nodes since version 2
    out += struct.pack('<4f', *paint) + nm + b'\0' * (64 - len(nm))
    door_nodes = set().union(*(d['nodes'] for d in door_info.values())) if door_info else set()
    for i, n in enumerate(v.nodes):
        flags = (1 if n['collision'] else 0) | (2 if n['selfCollision'] else 0) | (4 if n['fixed'] else 0) | (8 if i in door_nodes else 0)
        out += struct.pack('<3f2fB3x', *npos[i], float(node_mass[i]), float(n['friction']), flags)
    for bi, b in enumerate(v.beams):
        precomp = b.get('beamPrecompression', 1.0)
        if 'precompressionRange' in b:
            L = float(np.linalg.norm(npos[b['n'][0]] - npos[b['n'][1]]))
            precomp = max(0.0, (L + b['precompressionRange']) / (L + 1e-30))
        lb = b.get('beamLongBound', 1.0 if b['type'] in (jb.BEAM_BOUNDED, jb.BEAM_SUPPORT) else F32_MAX)
        dl = b.get('deformLimit', F32_MAX)
        out += struct.pack('<HHBBH13f', b['n'][0], b['n'][1], b['type'], door_flags[bi], gid(b['breakGroup']),
                           f(b['beamSpring']), f(b['beamDamp']), f(b['beamDeform']), f(b['beamStrength']), f(precomp),
                           f(lb), f(b.get('beamShortBound', 1.0)), f(b.get('beamLimitSpring', 1.0)), f(b.get('beamLimitDamp', 1.0)),
                           f(b.get('beamDampRebound', b['beamDamp'])), f(b.get('beamLimitDampRebound', b.get('beamLimitDamp', 1.0))),
                           f(dl), f(b.get('deformLimitExpansion', dl)))
    for h in v.hydros:
        # input byte: 0 steering; 2 (v98) the lights (the Civetta Bolide's pop-up headlights); 1 anything else (the
        # D-Series' tailgate struts), which the game holds at rest
        steering = 0 if h['input'] in ('steering', 'steering_input') else 2 if h['input'] in ('lowhighbeam', 'lights') else 1
        out += struct.pack('<HHHBB11f', h['n'][0], h['n'][1], gid(h['breakGroup']), steering, 0, f(h['factor']), f(h['inLimit']),
                           f(h['outLimit']), f(h['inRate']), f(h['outRate']), f(h['autoCenterRate']), f(h['beamSpring']),
                           f(h['beamDamp']), f(h['beamDeform']), f(h['beamStrength']), f(h['beamPrecompression']))
    for t in v.torsionbars:
        out += struct.pack('<4HHH4f', *t['n'], gid(t['breakGroup']), 0, f(t['spring']), f(t['damp']), f(t['deform']), f(t['strength']))
    for s in v.slidenodes:
        rail = (s['rail'] + [0] * 8)[:8]
        flags = (1 if s['looped'] else 0) | (2 if s['capped'] else 0) | (4 if s['attached'] else 0)
        out += struct.pack('<HBB8H3f', s['node'], min(len(s['rail']), 8), flags, *rail, f(s['spring']), f(s['strength']), f(s['tolerance']))
    for wi, w in enumerate(v.wheels):
        r = ratios.get(w['name'], 0.0)
        out += struct.pack('<3hBB9fi', w['n1'], w['n2'], w['arm'], 1 if r > 0 else 0, 0, w['radius'], w['width'], w['friction'],
                           w['slidingFriction'], w['brakeTorque'], w['parkingTorque'], r, wheel_mass[wi], w['pressurePSI'],
                           -1)  # no voxel wheel shape
    out += struct.pack('<I6fI', len(torque), idle, maxrpm, revlim, jb.num(eng.get('inertia'), 0.1), jb.num(eng.get('friction'), 10),
                       jb.num(eng.get('engineBrakeTorque'), 30), len(gears))
    out += struct.pack('<%df' % len(gears), *gears)
    for rpm, tq in torque:
        out += struct.pack('<2f', rpm, tq)
    out += struct.pack('<4i', *ref)
    out += b'\0' * (256 * 34)  # the voxel palette of version 1, unused
    out += section
    # TRI1 (optional, after the mesh): the collision triangles other cars and the player meet
    tris = [t for t in v.triangles if all(i < len(v.nodes) for i in t['n'])]
    out += b'TRI1' + struct.pack('<I', len(tris))
    for t in tris:
        out += struct.pack('<4H', *t['n'], gid(t['breakGroup']))
    step('collision triangles: %d' % len(tris))
    # SND1 (optional, last): BeamNG's own engine, starter, crash and glass sounds (tools/beam_audio.py)
    snd, set_of_event = b'', {}
    if a.audio:
        snd, set_of_event, snd_rep = sound_section(a.audio, v, step)
    # DFG1 (optional, after TRI1): the deform groups' material switches and the beams that trigger them
    dg_names = sorted({g for g, _, _ in switches.values()})
    dg_index = {g: i for i, g in enumerate(dg_names)}
    trig = [(bi, dg_index[b['deformGroup']], float(b.get('deformationTriggerRatio', 0.0)))
            for bi, b in enumerate(v.beams) if b.get('deformGroup') in dg_index]
    out += b'DFG1' + struct.pack('<3I', len(dg_names), len(switches), len(trig))
    for g in dg_names:
        dmgs = [d for gg, _, d in switches.values() if gg == g]
        # what is left of the pane: side windows' "_glass_dmg" is a ragged rim (the pane falls out in
        # shards), lamps' "_lights_dmg" broken lenses, a windshield's "_windshield_dmg" a crack web
        shatter = 2 if any(d.endswith('_glass_dmg') for d in dmgs) else 1 if any('lights_dmg' in d for d in dmgs) else 0
        ev, vol = dg_sound.get(g, ('', 1.0))
        out += struct.pack('<32sBBHf', g.encode('utf-8')[:31], set_of_event.get(ev, 0xFF), shatter, 0, vol)
    for key, (g, base, dmg) in sorted(switches.items()):
        mid = builder.mat_ids[key]
        out += struct.pack('<HHhh', dg_index[g], mid, -1 if base in HIDDEN_MATS else mid,
                           -1 if dmg in HIDDEN_MATS else builder.mat_ids[dmg])
    for bi, gi, ratio in trig:
        out += struct.pack('<HHf', bi, gi, ratio)
    step('deform groups: %d (%d switched materials, %d trigger beams)' % (len(dg_names), len(switches), len(trig)))
    out += snd
    # LMP1 (optional, after SND1): the lamps (v89; older games stop reading at SND1)
    out += lamp_bytes
    # CAM1 (v93, optional, after LMP1; tag + byte size): BeamNG's inside cameras, each bound to its own
    # nodes like a lamp point, so the driver's eye ("dash") moves with the cab and its crash damage
    cams = [cm for cm in getattr(v, 'cameras', [])][:8]
    if cams:
        body = bytearray(struct.pack('<I', len(cams)))
        for cm in cams:
            p = to_engine(np.array([cm['pos']]))
            cn, cc = bind_points(p, npos, {'cam': (sorted(set(cm['nodes'])), [0])})
            body += struct.pack('<16s3f4H4f', cm['type'].encode()[:15], *[float(x) for x in p[0]], *[int(x) for x in cn[0]], 0,
                                *[float(x) for x in cc[0]], float(cm['fov']))
        out += b'CAM1' + struct.pack('<I', len(body)) + body
    step('inside cameras: %s' % (', '.join('%s %.2f %.2f %.2f' % (cm['type'], *cm['pos']) for cm in cams) or 'none'))
    # LOK1 v2 (v93, optional, after CAM1; tag + byte size): version, vertex count, material count, detail
    # texture count; each render vertex's ambient occlusion (a byte, 255 open), padded to 4; each material's
    # detail texture (int32, -1 none); the detail textures (w, h, GL format, levels, then each level's size
    # and ETC2 data padded to 4: linear RGBA, RG the normal, B the spec map)
    glass_ids = {mid for mname, mid in builder.mat_ids.items() if baked.get(mname.split('@')[0], (0, 0, 0))[1] & br.FLAG_GLASS}
    ao = beam_ao.bake(rmesh['pos'], rmesh['nrm'], rmesh['tris'], rmesh['mat'], rmesh['wheel'], glass_ids, float(rmesh['pos'][:, 1].min()),
                      step=step)
    mat_detail = [-1] * len(mats_out)
    for mname, mid in builder.mat_ids.items():
        mat_detail[mid] = detail_of.get(mname.split('@')[0], -1)
    body = bytearray(struct.pack('<4I', 2, len(ao), len(mats_out), len(details))) + ao.tobytes()
    body += b'\0' * (-len(body) % 4)
    body += struct.pack('<%di' % len(mat_detail), *mat_detail)
    detail_bytes = 0
    for w, h, levels in details:
        body += struct.pack('<4I', w, h, 0x9278, len(levels))  # GL_COMPRESSED_RGBA8_ETC2_EAC: linear
        for lv in levels:
            body += struct.pack('<I', len(lv)) + lv + b'\0' * (-len(lv) % 4)
            detail_bytes += len(lv)
    out += b'LOK1' + struct.pack('<I', len(body)) + body
    step('detail maps: %d (%d bytes) for %s' % (len(details), detail_bytes, ', '.join(sorted(detail_of)) or 'none'))
    # PRP1 (v94, optional, after LOK1; tag + byte size): the props' count and the steering wheel's lock (degrees),
    # then each prop (PROP); its vertices carry its slot (k + 1)
    if prop_rows:
        body = bytearray(struct.pack('<If', len(prop_rows), float(v.steer_lock)))
        for fn, nd, pc, axis, trans, deg, lo, hi, offset, mult in prop_rows:
            body += PROP.pack(fn, *[int(x) for x in nd], *[float(x) for x in pc], *[float(x) for x in axis], *[float(x) for x in trans],
                              deg, float(lo), float(hi), float(offset), float(mult))
        out += b'PRP1' + struct.pack('<I', len(body)) + body
    # DIF1 (v98): the differentials that are not open (native/softbody.h DiffDef); none: no section, the car as before
    wheel_index = {w['name']: i for i, w in enumerate(v.wheels)}
    diffs = [(wheel_index[a], wheel_index[b], t, pre, lock) for _, (a, b), t, pre, lock in differentials(v)
             if t != DIFF_OPEN and a in wheel_index and b in wheel_index][:8]
    if diffs:
        body = struct.pack('<I', len(diffs)) + b''.join(struct.pack('<4B2f', a, b, t, 0, pre, lock) for a, b, t, pre, lock in diffs)
        out += b'DIF1' + struct.pack('<I', len(body)) + body
    step('differentials: %s' % (', '.join('%s %s %s' % (n, '/'.join(w), ('open', 'limited-slip %.0f Nm + %.2f' % (pre, lock), 'locked')[t])
                                          for n, w, t, pre, lock in differentials(v)) or 'none'))
    kind_of = {mid: material_look(mname.split('@')[0], baked.get(mname.split('@')[0], (0, 0, 0))[1], paint)[0] for mname, mid in builder.mat_ids.items()}
    ao_kind = {}
    for kind in sorted(set(kind_of.values())):
        ids = [mid for mid, k in kind_of.items() if k == kind]
        vs = np.unique(rmesh['tris'][np.isin(rmesh['mat'], ids)])
        if len(vs):
            ao_kind[kind] = round(float(ao[vs].mean()) / 255, 2)
    step('ambient occlusion by kind: %s' % ', '.join('%s %.2f' % kv for kv in ao_kind.items()))
    Path(a.out).write_bytes(bytes(out))

    rep = {
        'name': name, 'config': cfg_name, 'paint': paint, 'rate_hz': rate, 'omega_max': wmax, 'damp_max': cmax,
        'nodes': len(v.nodes), 'beams': len(v.beams), 'hydros': len(v.hydros), 'torsionbars': len(v.torsionbars),
        'slidenodes': len(v.slidenodes), 'beams_missing': v.missing_beams[:20],
        'wheels': [{'name': w['name'], 'radius': w['radius'], 'drive_ratio': ratios.get(w['name'], 0.0), 'mass': wheel_mass[i]}
                   for i, w in enumerate(v.wheels)],
        'mass_kg': float(node_mass.sum()), 'triangles': int(len(rmesh['tris'])), 'vertices': int(len(rmesh['pos'])),
        'materials': len(mats_out), 'material_list': mat_rep, 'textures': len(textures), 'texture_bytes': tex_bytes, 'submeshes': n_sub,
        'bind_error_max_m': round(float(bind_err.max(initial=0)), 5), 'bind_over_1cm': int((bind_err > 0.01).sum()),
        'break_groups': len(groups), 'collision_triangles': len(tris), 'meshes_used': len(used), 'meshes_missing': missing, 'gears': gears,
        'deform_groups': dg_names, 'switched_materials': len(switches), 'deform_triggers': len(trig),
        'lamps': len(lamp_rep), 'lamp_list': lamp_rep, 'lamp_groups': lamp_groups,
        'props': prop_rep, 'steer_lock': v.steer_lock, 'doors': doors,
        'sounds': snd_rep if a.audio else None,
        'torque_peak': max(t for _, t in torque), 'bytes': len(out), 'seconds': round(time.time() - t0, 1), 'log': log[:20],
    }
    if a.report:
        Path(a.report).write_text(json.dumps(rep, indent=1))
    print(json.dumps({k: rep[k] for k in rep if k not in ('log', 'meshes_missing', 'material_list')}))
    if missing:
        print('missing meshes:', ', '.join(missing))


if __name__ == '__main__':
    main()
