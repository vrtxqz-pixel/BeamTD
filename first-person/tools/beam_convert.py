#!/usr/bin/env python3
"""BeamNG vehicle -> soft-body car (.sbc) for Breakdown (native/softbody.h).

    beam_convert.py --root <dir with vehicles/> [--root ...] --vehicle hatch [--config DXi_M.pc]
                    [--paint "Sea Blue"] [--voxel 0.1] -o hatch.sbc [--preview hatch.png] [--report hatch.json]

The roots are folders holding vehicles/<name>/ and vehicles/common/ as BeamNG unpacks them
(content/vehicles/<name>.zip and common.zip extracted). The physics is the vehicle's JBeam
(tools/beam_jbeam.py): nodes, beams, steering hydros, anti-roll torsion bars, the wheels' hub
nodes and tyre settings, and the drivetrain (torque curve, gears, the ratios on the way to each
driven wheel). Its look is BeamNG's own meshes and textures (tools/beam_mesh.py) turned into
voxels of --voxel metres; each voxel is bound to three nodes the way BeamNG binds a flexbody
vertex (a point in the frame of its nearest node and two neighbours), and the voxels are split
into pieces that the game draws as engine shapes and re-voxelizes as the car bends. Wheel meshes
become one spinning shape per wheel. Coordinates: BeamNG (x left, y back, z up) -> engine
(-x, z, y), the engine's car forward being -Z. File layout: native/softbody_file.h.

The output is build data from the player's own copy of the game: keep it out of git."""
import argparse, json, math, os, struct, sys, time
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import beam_jbeam as jb  # noqa: E402
import beam_mesh as bm  # noqa: E402

MAGIC, VERSION = b'SBC1', 1
GLASS, WOOD, METAL, PLASTIC, HARDMETAL = 1, 2, 5, 10, 11
F32_MAX = 3.0e38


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


# ---- meshes to voxels ------------------------------------------------------------------------
def material_class(name):
    low = name.lower()
    if 'glass' in low or 'lens' in low:
        return GLASS
    if any(k in low for k in ('tire', 'rubber', 'interior', 'seat', 'plastic', 'gauges', 'dash')):
        return PLASTIC
    if any(k in low for k in ('chrome', 'mech', 'engine', 'brake', 'exhaust', 'wheel', 'hub', 'suspension')):
        return HARDMETAL
    return METAL  # body panels and paint


def sample_triangles(tris, uvs, spacing):
    """Points over each triangle no farther apart than `spacing`: (points (N,3), uvs (N,2), tri index (N,))."""
    if not len(tris):
        return np.zeros((0, 3)), np.zeros((0, 2)), np.zeros(0, dtype=np.int64)
    e = np.stack([np.linalg.norm(tris[:, 1] - tris[:, 0], axis=1), np.linalg.norm(tris[:, 2] - tris[:, 1], axis=1),
                  np.linalg.norm(tris[:, 0] - tris[:, 2], axis=1)], axis=1).max(axis=1)
    sub = np.clip(np.ceil(e / spacing).astype(np.int64), 1, 200)
    P, U, I = [], [], []
    for s in np.unique(sub):
        idx = np.nonzero(sub == s)[0]
        bary = np.array([(1 - (i + j) / s, i / s, j / s) for i in range(s + 1) for j in range(s + 1 - i)])
        if s == 1:
            bary = np.vstack([bary, [1 / 3, 1 / 3, 1 / 3]])
        P.append(np.einsum('bk,tkd->tbd', bary, tris[idx]).reshape(-1, 3))
        U.append(np.einsum('bk,tkd->tbd', bary, uvs[idx]).reshape(-1, 2))
        I.append(np.repeat(idx, len(bary)))
    return np.concatenate(P), np.concatenate(U), np.concatenate(I)


def voxelize(mesh, transform, materials, paint, cell, frame):
    """Filled cells of one mesh: dict cell -> [sum rgb, sum alpha, count, glass votes, {class: votes}].
    `transform` maps mesh points into the car frame (BeamNG axes); `frame` maps car points (engine
    axes) into the grid's frame."""
    tris = to_engine(transform(mesh.tris.reshape(-1, 3)).reshape(-1, 3, 3))
    pts, uv, ti = sample_triangles(tris, mesh.uvs, cell * 0.5)
    pts = frame(pts)
    cells = np.floor(pts / cell).astype(np.int64)
    mats = np.array(mesh.mat, dtype=object)[ti] if len(ti) else np.zeros(0, dtype=object)
    acc = {}
    for mname in set(mats.tolist()):
        sel = np.nonzero(mats == mname)[0]
        rgba, glass = bm.shade(materials, mname, uv[sel], paint)
        cls = GLASS if glass else material_class(mname)
        keys = cells[sel]
        order = np.lexsort((keys[:, 2], keys[:, 1], keys[:, 0]))
        keys, rgba = keys[order], rgba[order]
        uniq, start, counts = np.unique(keys, axis=0, return_index=True, return_counts=True)
        sums = np.add.reduceat(rgba, start, axis=0)
        for k, s, c in zip(map(tuple, uniq), sums, counts):
            a = acc.get(k)
            if a is None:
                a = acc[k] = [np.zeros(3), 0.0, 0, 0, {}]
            a[0] += s[:3]
            a[1] += s[3]
            a[2] += int(c)
            a[3] += int(c) if cls == GLASS else 0
            a[4][cls] = a[4].get(cls, 0) + int(c)
    return acc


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


def palette_entry(rgb, alpha, mtype, refl, shine, metal, emissive=0.0):
    return struct.pack('<B3ff3ff', mtype, *[float(x) for x in rgb], float(alpha), refl, shine, metal, emissive) + b'\0'


def build_palette(cells_by_class):
    """(palette bytes 256*34, function (class, rgb, alpha) -> index 1..255): k-means per material
    class, the 255 entries shared out by voxel count."""
    total = sum(len(v) for v in cells_by_class.values()) or 1
    entries = [palette_entry((0, 0, 0), 0, 0, 0, 0, 0)]
    centers = {}
    classes = sorted(cells_by_class, key=lambda c: -len(cells_by_class[c]))
    for ci, cls in enumerate(classes):
        cols = np.array(cells_by_class[cls], dtype=np.float64)
        left = 255 - len(entries)
        rest = len(classes) - ci - 1
        k = max(1, min(left - rest, int(round(254 * len(cols) / total)), len(cols)))
        if cls == GLASS:
            k = min(k, 6)
        rng = np.random.default_rng(1234 + cls)
        c = cols[rng.choice(len(cols), size=k, replace=False)].copy() if len(cols) > k else cols.copy()
        for _ in range(12):
            lab = ((cols[:, None, :3] - c[None, :, :3]) ** 2).sum(-1).argmin(1)
            for j in range(len(c)):
                sel = cols[lab == j]
                if len(sel):
                    c[j] = sel.mean(0)
        base = len(entries)
        for col in c:
            rgb, a = col[:3], float(col[3])
            if cls == GLASS:
                entries.append(palette_entry(rgb, max(0.25, min(0.6, a if a < 0.95 else 0.4)), GLASS, 0.5, 0.8, 0.0))
            elif cls == METAL:
                entries.append(palette_entry(rgb, 1.0, METAL, 0.25, 0.7, 0.35))
            elif cls == HARDMETAL:
                entries.append(palette_entry(rgb, 1.0, HARDMETAL, 0.15, 0.4, 0.6))
            else:
                entries.append(palette_entry(rgb, 1.0, cls, 0.02, 0.2, 0.0))
        centers[cls] = (base, c)
    while len(entries) < 256:
        entries.append(palette_entry((0, 0, 0), 0, 0, 0, 0, 0))

    def index(cls, rgb, alpha):
        base, c = centers[cls]
        return base + int(((c[:, :3] - np.asarray(rgb)[None, :]) ** 2).sum(-1).argmin())

    return b''.join(entries), index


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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', action='append', required=True)
    ap.add_argument('--vehicle', required=True)
    ap.add_argument('--config')
    ap.add_argument('--paint')
    ap.add_argument('--voxel', type=float, default=0.05)
    ap.add_argument('--piece', type=float, default=0.8, help='piece size (m)')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--preview')
    ap.add_argument('--report')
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

    groups = {}

    def gid(lst):
        if not lst:
            return 0xFFFF
        if lst[0] not in groups:
            groups[lst[0]] = len(groups)
        return groups[lst[0]]

    # ---- meshes
    lib = bm.MeshLibrary([vdir] + cdirs)
    mats = bm.Materials([vdir] + cdirs, roots)
    cell = a.voxel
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
    wanted = [fb['mesh'] for fb in v.flexbodies if not fb['mesh'].endswith('_dmg')]
    step('mesh index: %d files' % len(lib.files))
    meshes = lib.find_many(sorted(set(wanted)))
    step('meshes: %d of %d found, %d triangles' % (len(meshes), len(set(wanted)), sum(len(m.tris) for m in meshes.values())))
    body_cells, wheel_acc, missing, used = [], [dict() for _ in v.wheels], [], []
    for fi, fb in enumerate(v.flexbodies):
        if fb['mesh'].endswith('_dmg'):
            continue
        mesh = meshes.get(fb['mesh'])
        if mesh is None:
            missing.append(fb['mesh'])
            continue
        used.append(fb['mesh'])
        tf = flex_transform(fb)
        span = np.ptp(tf(mesh.tris.reshape(-1, 3)), axis=0).max() if len(mesh.tris) else 0
        if span > 12.0:  # a mesh bigger than any car: wrong units or placement; leave it out
            missing.append('%s (%.0f m across)' % (fb['mesh'], span))
            used.pop()
            continue
        wi = next((wheel_of[g] for g in fb['groups'] if g in wheel_of), None)
        if wi is not None:
            o, R = wframes[wi]
            for k, val in voxelize(mesh, tf, mats, paint, cell, lambda p, o=o, R=R: (p - o) @ R.T).items():
                e = wheel_acc[wi].get(k)
                if e is None:
                    wheel_acc[wi][k] = val
                    continue
                e[0] += val[0]; e[1] += val[1]; e[2] += val[2]; e[3] += val[3]
                for c, n in val[4].items():
                    e[4][c] = e[4].get(c, 0) + n
            continue
        for k, val in voxelize(mesh, tf, mats, paint, cell, lambda p: p).items():
            body_cells.append((fi, k, val))
        step('  %s: %d triangles' % (fb['mesh'], len(mesh.tris)))
    del meshes
    step('voxelized: %d body cells, wheel cells %s' % (len(body_cells), [len(x) for x in wheel_acc]))

    # ---- palette
    def summary(val):
        return val[0] / max(val[2], 1), val[1] / max(val[2], 1), max(val[4].items(), key=lambda kv: kv[1])[0]
    body_summ = [summary(val) for _, _, val in body_cells]
    wheel_summ = [{k: summary(val) for k, val in acc.items()} for acc in wheel_acc]
    by_class = {}
    for rgb, alpha, cls in body_summ + [s for ws in wheel_summ for s in ws.values()]:
        by_class.setdefault(cls, []).append(list(rgb) + [alpha])
    pal, pindex = build_palette(by_class)
    step('palette')

    # ---- points, bindings, pieces
    pts = np.array([(np.array(k) + 0.5) * cell for _, k, _ in body_cells]) if body_cells else np.zeros((0, 3))
    pal_idx = np.array([pindex(cls, rgb, alpha) for rgb, alpha, cls in body_summ], dtype=np.int64)
    fbi = np.array([fi for fi, _, _ in body_cells], dtype=np.int64)
    node_groups = {}
    for i, n in enumerate(v.nodes):
        for g in n['groups']:
            node_groups.setdefault(g, []).append(i)
    sets = {}
    for i, fi in enumerate(fbi):
        sets.setdefault(tuple(v.flexbodies[fi]['groups']), []).append(i)
    node_sets = {}
    for key, idxs in sets.items():
        mem = sorted({m for g in key for m in node_groups.get(g, [])})
        node_sets[key] = (mem if len(mem) >= 3 else list(range(len(v.nodes))), idxs)
    step('binding %d points' % len(pts))
    bind_n, bind_c = bind_points(pts, npos, node_sets)
    step('bound')

    keys = {}
    for i in range(len(pts)):
        fb = v.flexbodies[fbi[i]]
        grp = fb['groups'][0] if fb['groups'] else fb['mesh']
        keys.setdefault((grp, tuple(np.floor(pts[i] / a.piece).astype(np.int64))), []).append(i)
    pieces = [list(ix) for ix in keys.values()]
    big = [p for p in pieces if len(p) >= 24] or pieces
    small = [p for p in pieces if len(p) < 24] if big is not pieces else []
    cent = np.array([pts[p].mean(0) for p in big])
    for p in small:
        big[int(((cent - pts[p].mean(0)) ** 2).sum(1).argmin())] += p
    margin = 3
    piece_recs, fit_recs, order = [], [], []
    for p in big:
        P = pts[p]
        lo = np.floor(P.min(0) / cell + 1e-6) - margin
        hi = np.floor(P.max(0) / cell + 1e-6) + margin + 1
        counts = {}
        for i in p:
            for nn in bind_n[i]:
                counts[int(nn)] = counts.get(int(nn), 0) + 1
        fit = sorted(counts.items(), key=lambda kv: -kv[1])[:48]
        piece_recs.append((lo * cell, (hi - lo).astype(np.int64), len(order), len(p), len(fit_recs), len(fit)))
        fit_recs += [(nn, min(c, 65535)) for nn, c in fit]
        order += p

    # ---- wheel shapes (voxels z-major: index = x + dx * (y + dy * z))
    wheel_shapes = []
    for wi, acc in enumerate(wheel_acc):
        if not acc:
            wheel_shapes.append(None)
            continue
        ks = np.array(list(acc.keys()))
        lo = ks.min(0)
        dims = ks.max(0) - lo + 1
        vox = np.zeros(tuple(dims[::-1]), dtype=np.uint8)
        for k, (rgb, alpha, cls) in wheel_summ[wi].items():
            x, y, z = np.array(k) - lo
            vox[z, y, x] = pindex(cls, rgb, alpha)
        wheel_shapes.append((dims, -lo.astype(np.float64) * cell, vox))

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
    out += MAGIC + struct.pack('<IIff', VERSION, 0, cell, float(rate))
    out += struct.pack('<9I', len(v.nodes), len(v.beams), len(v.hydros), len(v.torsionbars), len(v.wheels),
                       len(piece_recs), len(order), len(fit_recs), len(v.slidenodes))
    out += struct.pack('<4f', *paint) + nm + b'\0' * (64 - len(nm))
    for i, n in enumerate(v.nodes):
        flags = (1 if n['collision'] else 0) | (2 if n['selfCollision'] else 0) | (4 if n['fixed'] else 0)
        out += struct.pack('<3f2fB3x', *npos[i], float(node_mass[i]), float(n['friction']), flags)
    for b in v.beams:
        precomp = b.get('beamPrecompression', 1.0)
        if 'precompressionRange' in b:
            L = float(np.linalg.norm(npos[b['n'][0]] - npos[b['n'][1]]))
            precomp = max(0.0, (L + b['precompressionRange']) / (L + 1e-30))
        lb = b.get('beamLongBound', 1.0 if b['type'] in (jb.BEAM_BOUNDED, jb.BEAM_SUPPORT) else F32_MAX)
        dl = b.get('deformLimit', F32_MAX)
        out += struct.pack('<HHBBH13f', b['n'][0], b['n'][1], b['type'], 0, gid(b['breakGroup']),
                           f(b['beamSpring']), f(b['beamDamp']), f(b['beamDeform']), f(b['beamStrength']), f(precomp),
                           f(lb), f(b.get('beamShortBound', 1.0)), f(b.get('beamLimitSpring', 1.0)), f(b.get('beamLimitDamp', 1.0)),
                           f(b.get('beamDampRebound', b['beamDamp'])), f(b.get('beamLimitDampRebound', b.get('beamLimitDamp', 1.0))),
                           f(dl), f(b.get('deformLimitExpansion', dl)))
    for h in v.hydros:
        out += struct.pack('<HHHBB11f', h['n'][0], h['n'][1], gid(h['breakGroup']), 0, 0, f(h['factor']), f(h['inLimit']),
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
                           wi if wheel_shapes[wi] is not None else -1)
    out += struct.pack('<I6fI', len(torque), idle, maxrpm, revlim, jb.num(eng.get('inertia'), 0.1), jb.num(eng.get('friction'), 10),
                       jb.num(eng.get('engineBrakeTorque'), 30), len(gears))
    out += struct.pack('<%df' % len(gears), *gears)
    for rpm, tq in torque:
        out += struct.pack('<2f', rpm, tq)
    out += struct.pack('<4i', *ref)
    out += pal
    for lo, dims, fp, n, ff, nf in piece_recs:
        out += struct.pack('<3f3i4I', *lo, *[int(x) for x in dims], fp, n, ff, nf)
    for n, c in fit_recs:
        out += struct.pack('<HH', n, c)
    for i in order:
        out += struct.pack('<3f3HBx3f', *pts[i], *[int(x) for x in bind_n[i]], int(pal_idx[i]), *bind_c[i])
    for ws in wheel_shapes:
        if ws is not None:
            dims, centre, vox = ws
            out += struct.pack('<3i3f', *[int(x) for x in dims], *centre) + vox.tobytes()
    Path(a.out).write_bytes(bytes(out))

    rep = {
        'name': name, 'config': cfg_name, 'paint': paint, 'voxel': cell, 'rate_hz': rate, 'omega_max': wmax, 'damp_max': cmax,
        'nodes': len(v.nodes), 'beams': len(v.beams), 'hydros': len(v.hydros), 'torsionbars': len(v.torsionbars),
        'slidenodes': len(v.slidenodes), 'beams_missing': v.missing_beams[:20],
        'wheels': [{'name': w['name'], 'radius': w['radius'], 'drive_ratio': ratios.get(w['name'], 0.0), 'mass': wheel_mass[i],
                    'voxels': int((wheel_shapes[i][2] > 0).sum()) if wheel_shapes[i] is not None else 0} for i, w in enumerate(v.wheels)],
        'mass_kg': float(node_mass.sum()), 'pieces': len(piece_recs), 'points': len(order), 'fit_nodes': len(fit_recs),
        'break_groups': len(groups), 'meshes_used': len(used), 'meshes_missing': missing, 'gears': gears,
        'torque_peak': max(t for _, t in torque), 'bytes': len(out), 'seconds': round(time.time() - t0, 1), 'log': log[:20],
        'piece_dims_max': [int(x) for x in np.max([r[1] for r in piece_recs], axis=0)] if piece_recs else [],
    }
    if a.report:
        Path(a.report).write_text(json.dumps(rep, indent=1))
    print(json.dumps({k: rep[k] for k in rep if k not in ('log', 'meshes_missing')}))
    if missing:
        print('missing meshes:', ', '.join(missing))
    if a.preview:
        preview(a.preview, pts[order], pal_idx[order], pal, wheel_shapes, wframes, cell)


def preview(path, pts, pidx, pal, wheel_shapes, wframes, cell):
    """Side, front, top and three-quarter orthographic views of the voxels (nearest drawn last)."""
    from PIL import Image
    cols = np.array([struct.unpack_from('<3f', pal, i * 34 + 1) for i in range(256)])
    allp, allc = [pts], [pidx]
    for ws, (o, R) in zip(wheel_shapes, wframes):
        if ws is None:
            continue
        dims, centre, vox = ws
        z, y, x = np.nonzero(vox)
        allp.append(((np.stack([x, y, z], 1) + 0.5) * cell - centre) @ R + o)
        allc.append(vox[z, y, x])
    P = np.concatenate(allp)
    C = cols[np.concatenate(allc)]

    def view(right, up, fwd, scale=90):
        u, w, d = P @ right, P @ up, P @ fwd
        W, H = 420, 260
        img = np.full((H, W, 3), 40.0)
        cx, cy = (u.max() + u.min()) / 2, (w.max() + w.min()) / 2
        px = ((u - cx) * scale + W / 2).astype(int)
        py = (H / 2 - (w - cy) * scale).astype(int)
        r = max(1, int(cell * scale / 2 + 0.5))
        for i in np.argsort(-d):
            x0, y0 = px[i], py[i]
            if 0 <= x0 < W and 0 <= y0 < H:
                img[max(0, y0 - r):y0 + r, max(0, x0 - r):x0 + r] = C[i] * 255
        return img

    ang = math.radians(35)
    r3 = np.array([math.cos(ang), 0, -math.sin(ang)])
    f3 = np.array([math.sin(ang), -0.5, math.cos(ang)])
    f3 /= np.linalg.norm(f3)
    u3 = np.cross(r3, f3)
    views = [view(np.array([0, 0, -1.0]), np.array([0, 1.0, 0]), np.array([1.0, 0, 0])),
             view(np.array([1.0, 0, 0]), np.array([0, 1.0, 0]), np.array([0, 0, 1.0])),
             view(np.array([0, 0, -1.0]), np.array([1.0, 0, 0]), np.array([0, -1.0, 0])),
             view(r3, -u3 if u3[1] < 0 else u3, f3)]
    img = np.concatenate([np.concatenate(views[:2], axis=1), np.concatenate(views[2:], axis=1)], axis=0)
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(path)


if __name__ == '__main__':
    main()
