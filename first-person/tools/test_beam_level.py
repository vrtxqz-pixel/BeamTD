#!/usr/bin/env python3
"""Tests for tools/beam_level.py (a BeamNG level to a .bmap mesh map), tools/bmap_read.py (the game's
checks on one) and a map mod holding one (tools/tdmod_pack.py: map.mesh, game 40). A small level is
written here as BeamNG lays one out: items.level.json, a .dae with two detail levels, a nulldetail, a
collision mesh and bounds, a v8 .ter with two terrain materials, materials.json, a decal road, a water
plane and a spawn. It is converted (with --mod), read back, damaged, and packed as a mod.
    python3 tools/test_beam_level.py [converted.bmap ...]
Converted levels given (BeamNG's data: never in git) are read and their numbers checked too."""
import io
import json
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import zipfile

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bmap_read as BR  # noqa: E402
import tdmod_pack as P  # noqa: E402

F_DECAL, F_WATER = 16, 32
fails = 0


def check(ok, what):
    global fails
    print('%-96s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


# ---- the level -----------------------------------------------------------------------------------
def cube(lo, hi):
    """12 triangles, wound outwards (BeamNG's Z-up)."""
    x0, y0, z0 = lo
    x1, y1, z1 = hi
    v = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    quads = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    return [(v[a], v[b], v[c]) for a, b, c, d in quads] + [(v[a], v[c], v[d]) for a, b, c, d in quads]


def dae(nodes):
    """A COLLADA 1.4.1 file (Z-up, metres) with a node and geometry per (name, triangles, material)."""
    geo, scene, mats = [], [], sorted({m for _, t, m in nodes if t})
    for i, (name, tris, mat) in enumerate(nodes):
        if not tris:
            scene.append('<node id="n%d" name="%s"/>' % (i, name))
            continue
        t = np.array(tris, dtype=np.float64)
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        n /= np.linalg.norm(n, axis=1, keepdims=True)
        pos = ' '.join('%g' % f for f in t.reshape(-1))
        nrm = ' '.join('%g' % f for f in np.repeat(n, 3, axis=0).reshape(-1))
        uv = ' '.join('%g' % f for f in (t[:, :, :2].reshape(-1) * 0.5))
        p = ' '.join('%d %d %d' % (k, k, k) for k in range(len(t) * 3))
        geo.append('<geometry id="g%d" name="%s"><mesh>'
                   '<source id="g%d-p"><float_array id="g%d-pa" count="%d">%s</float_array><technique_common><accessor source="#g%d-pa" count="%d" stride="3"/></technique_common></source>'
                   '<source id="g%d-n"><float_array id="g%d-na" count="%d">%s</float_array><technique_common><accessor source="#g%d-na" count="%d" stride="3"/></technique_common></source>'
                   '<source id="g%d-t"><float_array id="g%d-ta" count="%d">%s</float_array><technique_common><accessor source="#g%d-ta" count="%d" stride="2"/></technique_common></source>'
                   '<vertices id="g%d-v"><input semantic="POSITION" source="#g%d-p"/></vertices>'
                   '<triangles material="m0" count="%d"><input semantic="VERTEX" source="#g%d-v" offset="0"/>'
                   '<input semantic="NORMAL" source="#g%d-n" offset="1"/><input semantic="TEXCOORD" source="#g%d-t" offset="2" set="0"/><p>%s</p></triangles>'
                   '</mesh></geometry>' % (i, name, i, i, t.size, pos, i, len(t) * 3, i, i, t.size, nrm, i, len(t) * 3,
                                           i, i, len(t) * 6, uv, i, len(t) * 3, i, i, len(t), i, i, i, p))
        scene.append('<node id="n%d" name="%s"><instance_geometry url="#g%d"><bind_material><technique_common>'
                     '<instance_material symbol="m0" target="#%s-material"/></technique_common></bind_material></instance_geometry></node>' % (i, name, i, mat))
    lib_mat = ''.join('<material id="%s-material" name="%s"><instance_effect url="#e"/></material>' % (m, m) for m in mats)
    return ('<?xml version="1.0" encoding="utf-8"?>\n<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">'
            '<asset><unit name="meter" meter="1"/><up_axis>Z_UP</up_axis></asset>'
            '<library_effects><effect id="e"><profile_COMMON><technique sid="c"><lambert/></technique></profile_COMMON></effect></library_effects>'
            '<library_materials>%s</library_materials><library_geometries>%s</library_geometries>'
            '<library_visual_scenes><visual_scene id="s" name="s">%s</visual_scene></library_visual_scenes>'
            '<scene><instance_visual_scene url="#s"/></scene></COLLADA>\n') % (lib_mat, ''.join(geo), ''.join(scene))


N, SQ, TPOS = 16, 2.0, (-16.0, -16.0, 8.0)


def ter_height(i):
    """BeamNG z of terrain column i (x index): 1/32 m fixed point, 64 + 16 i, plus the block's z."""
    return TPOS[2] + (64 + 16 * i) / 32.0


def write_level(root):
    lv = os.path.join(root, 'levels', 'TestLevel')
    art = os.path.join(lv, 'art')
    os.makedirs(os.path.join(lv, 'main', 'MissionGroup'))
    os.makedirs(art)
    top = [((-0.5, -0.5, 1), (0.5, -0.5, 1), (0.5, 0.5, 1)), ((-0.5, -0.5, 1), (0.5, 0.5, 1), (-0.5, 0.5, 1))]
    open(os.path.join(art, 'box.dae'), 'w').write(dae([
        ('box_a100', cube((-0.5, -0.5, 0), (0.5, 0.5, 1)), 'box_mat'),
        ('box_a20', top, 'box_mat'),
        ('nulldetail5', [], ''),
        ('Colmesh-1', cube((-0.5, -0.5, 0), (0.5, 0.5, 1)), 'box_mat'),
        ('bounds', cube((-0.6, -0.6, 0), (0.6, 0.6, 1.1)), 'box_mat')]))
    for name, rgb in (('box', (200, 60, 40)), ('road', (40, 40, 40)), ('grass', (60, 160, 50)), ('asphalt', (90, 90, 95))):
        Image.new('RGBA', (8, 8), rgb + (255,)).save(os.path.join(art, name + '.png'))
    mats = {
        'box_mat': {'name': 'box_mat', 'mapTo': 'box_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/testlevel/art/box.png'}, {}, {}, {}]},
        'road_mat': {'name': 'road_mat', 'mapTo': 'road_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/testlevel/art/road.png'}, {}, {}, {}]},
        'Grass': {'name': 'Grass', 'internalName': 'Grass', 'class': 'TerrainMaterial', 'diffuseMap': 'levels/testlevel/art/grass.png', 'diffuseSize': 4},
        'Asphalt': {'name': 'Asphalt', 'internalName': 'Asphalt', 'class': 'TerrainMaterial', 'diffuseMap': 'levels/testlevel/art/asphalt.png', 'diffuseSize': 8},
    }
    json.dump(mats, open(os.path.join(art, 'main.materials.json'), 'w'))
    # v8 terrain: heights rise with x, the far half (y index >= 8) is Asphalt
    h = np.array([[64 + 16 * i for i in range(N)] for j in range(N)], dtype='<u2')
    layer = np.array([[1 if j >= 8 else 0 for i in range(N)] for j in range(N)], dtype='u1')
    names = b''.join(bytes([len(s)]) + s for s in (b'Grass', b'Asphalt'))
    open(os.path.join(lv, 'test.ter'), 'wb').write(bytes([8]) + struct.pack('<I', N) + h.tobytes() + layer.tobytes()
                                                    + bytes(N * N * 4) + struct.pack('<I', 2) + names)
    objs = [
        {'class': 'TerrainBlock', 'name': 'theTerrain', 'terrainFile': 'levels/testlevel/test.ter', 'squareSize': SQ, 'position': list(TPOS)},
        {'class': 'TSStatic', 'shapeName': 'levels/testlevel/art/box.dae', 'position': [5, 6, 10], 'rotationMatrix': [1, 0, 0, 0, 1, 0, 0, 0, 1]},
        {'class': 'TSStatic', 'shapeName': 'levels/testlevel/art/box.dae', 'position': [-5, -6, 10], 'rotationMatrix': [0, -1, 0, 1, 0, 0, 0, 0, 1],
         'scale': [2, 2, 2], 'collisionType': 'None'},
        {'class': 'TSStatic', 'shapeName': 'levels/testlevel/art/missing.dae', 'position': [0, 0, 10]},
        {'class': 'DecalRoad', 'Material': 'road_mat', 'nodes': [[-10, 0, 0, 4], [0, 0, 0, 4], [10, 0, 0, 4]]},
        {'class': 'DecalRoad', 'Material': 'road_invisible', 'nodes': [[-10, 4, 0, 4], [10, 4, 0, 4]]},
        {'class': 'WaterPlane', 'position': [0, 0, 5]},
        {'class': 'SpawnSphere', 'name': 'spawn_test', 'position': [1, 2, 13], 'rotationMatrix': [1, 0, 0, 0, 1, 0, 0, 0, 1]},
    ]
    with open(os.path.join(lv, 'main', 'MissionGroup', 'items.level.json'), 'w') as f:
        for o in objs:
            f.write(json.dumps(o) + '\n')
    return root


# ---- tests ---------------------------------------------------------------------------------------
def convert(root, out, mod=None):
    cmd = [sys.executable, os.path.join(HERE, 'beam_level.py'), '--root', root, '--level', 'testlevel', '-o', out, '--report', out + '.json']
    if mod:
        cmd += ['--mod', mod, '--mod-id', 'test-beam-level']
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def tri_normals(t):
    return np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])


def test_level(tmp):
    root = write_level(os.path.join(tmp, 'beamng'))
    out = os.path.join(tmp, 'test.bmap')
    mod = os.path.join(tmp, 'mod')
    rc, log = convert(root, out, mod)
    check(rc == 0, 'the level converts (rc %d)%s' % (rc, '' if rc == 0 else ':\n' + log[-1500:]))
    if rc:
        return None
    data = open(out, 'rb').read()
    m = BR.read(data)
    rep = json.load(open(out + '.json'))
    check(rep['missing_shapes'] == {'levels/testlevel/art/missing.dae': 1} or list(rep['missing_shapes'].values()) == [1],
          'a missing shape is reported, not fatal: %s' % rep['missing_shapes'])
    check(rep['skipped'] == {'DecalRoad (road_invisible)': 1}, "an invisible road is skipped: %s" % rep['skipped'])
    # the shape: BeamNG's detail levels largest first, then the nulldetail (nothing drawn); no bounds
    shapes = [s for s in m['shapes'] if len(s[0]) == 3]
    check(len(shapes) == 1, 'box.dae: one shape with three detail levels (%s)' % [[(round(sz), mi) for sz, mi in s[0]] for s in m['shapes']])
    if shapes:
        lods = shapes[0][0]
        sizes = [round(sz) for sz, _ in lods]
        tris = [len(m['meshes'][mi]['idx']) // 3 if mi != BR.NO_MESH else 0 for _, mi in lods]
        check(sizes == [100, 20, 5] and tris == [12, 2, 0] and lods[2][1] == BR.NO_MESH,
              'detail levels 100 / 20 px (12 / 2 triangles), nulldetail 5 draws nothing: %s %s' % (sizes, tris))
    # the instances: BeamNG (x, y, z) is the engine's (-x, z, y)
    inst = m['instances']
    boxes = [(np.round(i['lo'], 2).tolist(), np.round(i['hi'], 2).tolist()) for i in inst if len(m['shapes'][i['shape']][0]) == 3]
    check(([-5.5, 10.0, 5.5], [-4.5, 11.0, 6.5]) in [tuple(b) for b in boxes], 'the box at BeamNG (5, 6, 10) is at engine (-5, 10, 6): %s' % boxes)
    check(([4.0, 10.0, -7.0], [6.0, 12.0, -5.0]) in [tuple(b) for b in boxes], 'scaled 2 and turned: 2 m at engine (5, 10, -6)')
    # collision: the collision mesh of the one that collides, nothing of roads, water or the other box
    col = m['collision']
    allc = np.concatenate([col['large'], col['tris']])
    check(len(allc) == 12, 'collision: the Colmesh of the colliding box only (%d triangles)' % len(allc))
    if len(allc):
        lo, hi = allc.reshape(-1, 3).min(0), allc.reshape(-1, 3).max(0)
        check(np.allclose(lo, [-5.5, 10, 5.5], atol=1e-3) and np.allclose(hi, [-4.5, 11, 6.5], atol=1e-3), 'where the box is: %s %s' % (lo, hi))
        ab = allc.reshape(-1, 3).mean(0)
        nrm = tri_normals(allc)
        c = allc.mean(1)
        check(((nrm * (c - ab)).sum(1) > 0).all(), 'its triangles face outwards')
    check(m['lowest'] <= rep['terrain']['height_range_m'][0] + 1e-3, 'the lowest point is the terrain\'s (%.2f)' % m['lowest'])
    # roads and water: drawn, facing up, decal and water materials
    fl = m['materials']['flags']
    kinds = {}
    for me in m['meshes']:
        p, idx = me['v']['p'], me['idx']
        for mat, first, count in me['subs']:
            for bit in (F_DECAL, F_WATER):
                if fl[mat] & bit:
                    t = p[idx[first:first + count]].reshape(-1, 3, 3)
                    kinds.setdefault(bit, []).append(t)
    road = np.concatenate(kinds.get(F_DECAL, [np.zeros((0, 3, 3))]))
    water = np.concatenate(kinds.get(F_WATER, [np.zeros((0, 3, 3))]))
    check(len(road) > 4 and (tri_normals(road)[:, 1] > 0).all(), 'the road: %d triangles, all facing up (drawn from above)' % len(road))
    check(len(water) == 2 and (tri_normals(water)[:, 1] > 0).all() and np.allclose(water[..., 1], 5.0, atol=1e-3),
          'the water: a plane at BeamNG z 5, facing up')
    t = m['terrain']
    check(t is not None and t['n'] == N and abs(t['sq'] - SQ) < 1e-6, 'terrain %s x %s at %s m' % (t and t['n'], t and t['n'], t and t['sq']))
    if t is not None:
        def hgt(i, j):  # BeamNG column i (x), row j (y): the engine's column n-1-i
            return t['hmin'] + t['h'][j, N - 1 - i] * t['hscale']
        ex = t['org'][0] + (N - 1 - 3) * SQ
        check(abs(hgt(3, 5) - ter_height(3)) < 0.01 and abs(ex - -(TPOS[0] + 3 * SQ)) < 1e-4 and abs(t['org'][2] + 5 * SQ - (TPOS[1] + 5 * SQ)) < 1e-4,
              'a terrain vertex: BeamNG (%.0f, %.0f) at %.2f m is engine x %.0f, z %.0f, %.2f m' % (
                  TPOS[0] + 3 * SQ, TPOS[1] + 5 * SQ, ter_height(3), ex, t['org'][2] + 5 * SQ, hgt(3, 5)))
        check(int(t['layer'][2, N - 1]) == 0 and int(t['layer'][12, N - 1]) == 1 and len(t['materials']) == 2,
              'its materials: Grass near, Asphalt from row 8')
        # the road lies on it, a little above (BeamNG projects decal roads onto the ground)
        rx = -road[..., 0]  # BeamNG x
        i_f = (rx - TPOS[0]) / SQ
        under = TPOS[2] + (64 + 16 * i_f) / 32.0
        check(np.abs(road[..., 1] - under - 0.03).max() < 0.06, 'the road is draped on the terrain (within %.3f m)' % np.abs(road[..., 1] - under - 0.03).max())
    sp = m['spawns']
    check(len(sp) == 1 and sp[0][0] == 'spawn_test' and np.allclose([sp[0][1][0], sp[0][1][2]], [-1, 2], atol=1e-3),
          'the spawn: spawn_test at engine x -1, z 2 (%s)' % (sp and str((sp[0][0], np.round(sp[0][1], 2).tolist()))))
    return data, mod


def test_damage(data):
    """Every truncation and random damage: refused with BmapError, or read; nothing else raised."""
    bad, other, r1 = 0, [], random.Random(1)
    cuts = sorted(set([0, 3, 4, 8, 12, 16, len(data) - 8, len(data) - 1] + [r1.randrange(len(data)) for _ in range(200)]))
    for c in cuts:
        try:
            BR.read(data[:c])
            other.append('cut %d read' % c)
        except BR.BmapError:
            bad += 1
        except Exception as e:  # noqa: BLE001
            other.append('cut %d: %r' % (c, e))
    check(not other, 'every truncation refused (%d): %s' % (bad, other[:3]))
    rng, other, refused = random.Random(7), [], 0
    for _ in range(300):
        d = bytearray(data)
        for _ in range(rng.randrange(1, 8)):
            d[rng.randrange(len(d))] = rng.randrange(256)
        try:
            BR.read(bytes(d))
        except BR.BmapError:
            refused += 1
        except Exception as e:  # noqa: BLE001
            other.append(repr(e))
    check(not other, 'random damage: refused (%d of 300) or read, never a crash: %s' % (refused, other[:3]))
    v = bytearray(data)
    struct.pack_into('<I', v, 4, 2)
    try:
        BR.read(bytes(v))
        ok = False
    except BR.BmapError as e:
        ok = 'version' in str(e)
    check(ok, 'an unknown version is refused')


def zip_folder(folder, extra=None, drop=()):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as zf:
        for d, _, fs in os.walk(folder):
            for f in sorted(fs):
                rel = os.path.relpath(os.path.join(d, f), folder).replace(os.sep, '/')
                if rel in drop:
                    continue
                data = open(os.path.join(d, f), 'rb').read()
                if extra and rel in extra:
                    data = extra[rel](data)
                zf.writestr(rel, data)
    return buf.getvalue()


def test_mod(mod, data):
    man = json.load(open(os.path.join(mod, 'mod.json')))
    check(man.get('type') == 'map' and man.get('map', {}).get('mesh') == 'map/level.bmap' and man.get('requires', {}).get('game') == 40,
          'the mod: map.mesh map/level.bmap, requires game 40 (%s)' % man.get('requires'))
    check(open(os.path.join(mod, 'map', 'level.bmap'), 'rb').read() == data, "the mod's map/level.bmap is the converted map")

    def errors(blob):
        p, info = P.validate_archive(blob)
        return p.errors, info
    errs, info = errors(zip_folder(mod))
    check(not errs and 'mesh' in info and 'instances' in info['mesh'], 'it validates as a game-40 map mod: %s' % (errs[:2] or info.get('mesh', '')[:70]))

    def with_manifest(**ch):
        def f(b):
            m = json.loads(b)
            for k, v in ch.items():
                if k == 'game':
                    m['requires']['game'] = v
                elif k == 'mesh':
                    if v is None:
                        m['map'].pop('mesh', None)
                    else:
                        m['map']['mesh'] = v
            return json.dumps(m).encode()
        return {'mod.json': f}
    cases = [
        ('game 39', zip_folder(mod, with_manifest(game=39)), 'game": 40'),
        ('another path', zip_folder(mod, with_manifest(mesh='map/other.bmap')), 'map.mesh'),
        ('the file left out', zip_folder(mod, drop=('map/level.bmap',)), 'not in the archive'),
        ('not named', zip_folder(mod, with_manifest(mesh=None)), 'does not name it'),
        ('damaged', zip_folder(mod, {'map/level.bmap': lambda b: b[:len(b) // 2]}), 'map/level.bmap'),
    ]
    for what, blob, needle in cases:
        errs, _ = errors(blob)
        check(errs and any(needle in e for e in errs), 'refused: %s (%s)' % (what, errs[0][:90] if errs else 'accepted'))


def test_converted(path):
    """A converted BeamNG level: read with the game's checks, every instance's shape there, spawns in
    its bounds, the collision grid's lists in range."""
    m = BR.read(open(path, 'rb').read())
    inst = m['instances']
    lo, hi = np.array(m['lo']), np.array(m['hi'])
    check(len(inst) > 0 and (inst['shape'] < len(m['shapes'])).all(), '%s: %s' % (os.path.basename(path), BR.summary(m)))
    inside = all((lo[[0, 2]] <= np.array(s[1])[[0, 2]]).all() and (np.array(s[1])[[0, 2]] <= hi[[0, 2]]).all() for s in m['spawns'])
    check(m['spawns'] and inside, '%d spawns inside its bounds' % len(m['spawns']))
    ok = all(sizes == sorted(sizes, reverse=True) for sizes in ([sz for sz, _ in s[0]] for s in m['shapes']))
    check(ok, "every shape's detail levels largest first")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        got = test_level(tmp)
        if got:
            data, mod = got
            test_damage(data)
            test_mod(mod, data)
    for p in sys.argv[1:]:
        test_converted(p)
    print('test_beam_level: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
