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
import re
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
        {'class': 'SpawnSphere', 'name': 'spawn_test', 'position': [1, 2, 13], 'rotationMatrix': [0, 1, 0, -1, 0, 0, 0, 0, 1]},
    ]
    with open(os.path.join(lv, 'main', 'MissionGroup', 'items.level.json'), 'w') as f:
        for o in objs:
            f.write(json.dumps(o) + '\n')
    return root


# ---- tests ---------------------------------------------------------------------------------------
def convert(root, out, mod=None, level='testlevel'):
    cmd = [sys.executable, os.path.join(HERE, 'beam_level.py'), '--root', root, '--level', level, '-o', out, '--report', out + '.json']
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
    # straight on an even slope: every dropped sample within 3 cm, so the strip keeps its two ends
    check(len(road) == 2 and (tri_normals(road)[:, 1] > 0).all(), 'the road: %d triangles (straight on an even slope: its ends), all facing up' % len(road))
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
    # turned +90 degrees about z, its -y (a car's front, as BeamNG spawns it) is BeamNG +x: engine -x, yaw +90
    check(sp and abs(sp[0][2] - math.pi / 2) < 1e-3, 'the spawn faces its -y as BeamNG spawns a car: yaw %.3f (1.571)' % (sp and sp[0][2]))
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
    its bounds, the collision grid's lists in range; its road network (NAV1) when it has one."""
    data = open(path, 'rb').read()
    m = BR.read(data)
    inst = m['instances']
    lo, hi = np.array(m['lo']), np.array(m['hi'])
    check(len(inst) > 0 and (inst['shape'] < len(m['shapes'])).all(), '%s: %s' % (os.path.basename(path), BR.summary(m)))
    inside = all((lo[[0, 2]] <= np.array(s[1])[[0, 2]]).all() and (np.array(s[1])[[0, 2]] <= hi[[0, 2]]).all() for s in m['spawns'])
    check(m['spawns'] and inside, '%d spawns inside its bounds' % len(m['spawns']))
    ok = all(sizes == sorted(sizes, reverse=True) for sizes in ([sz for sz, _ in s[0]] for s in m['shapes']))
    check(ok, "every shape's detail levels largest first")
    tags = [t for t, _, _ in sections(data)]
    if 'NAV1' not in tags:
        print('%s: no NAV1 (converted before v84)' % os.path.basename(path))
        return
    roads = read_nav(data)
    nodes = np.concatenate([r for _, r in roads]) if roads else np.zeros((0, 3))
    ok = tags[-2:] == ['NAV1', 'END1'] and all(len(r) >= 2 and d >= 0 for d, r in roads) and np.isfinite(nodes).all() and (nodes[:, 2] >= 0).all()
    check(ok and len(roads) > 0, 'NAV1 before END1: %d roads, %d nodes, radius %.2f..%.2f m' % (
        len(roads), len(nodes), nodes[:, 2].min() if len(nodes) else 0, nodes[:, 2].max() if len(nodes) else 0))


# ---- a level made with a later BeamNG (Pepper Valley's features) ------------------------------------
R90 = [0, 1, 0, -1, 0, 0, 0, 0, 1]  # rotationMatrix (columns): +90 degrees about z, x -> y


def nest_unnamed(xml, names):
    """Each named node's geometry moved into an unnamed child node (a detail level's mesh hung under
    the level's named node, as Pepper Valley's caravans)."""
    for nm in names:
        xml = re.sub(r'(<node id="n\d+" name="%s">)(<instance_geometry.*?</instance_geometry>)(</node>)' % nm, r'\1<node>\2</node>\3', xml)
    return xml


def write_level2(root):
    lv = os.path.join(root, 'levels', 'PrefabLevel')
    art = os.path.join(lv, 'art')
    for d in ('main/MissionGroup', 'art/prefabs', 'art/forest', 'art/a', 'art/b', 'forest'):
        os.makedirs(os.path.join(lv, d))
    box = cube((-0.5, -0.5, 0), (0.5, 0.5, 1))
    open(os.path.join(art, 'box.dae'), 'w').write(dae([('box_a100', box, 'box_mat'), ('Colmesh-1', box, 'box_mat')]))
    open(os.path.join(art, 'rock.dae'), 'w').write(nest_unnamed(dae([
        ('rock_a100', box, 'box_mat'), ('rock_a20', box[:2], 'box_mat'), ('colmesh_rock-1', box, 'box_mat')]), ['rock_a100', 'rock_a20']))
    open(os.path.join(art, 'matbox.dae'), 'w').write(dae([('matbox_a100', box, 'dup_mat')]))
    open(os.path.join(art, 'namebox.dae'), 'w').write(dae([('namebox_a100', box, 'byname_mat')]))
    open(os.path.join(art, 'board.dae'), 'w').write(dae([('board_a100', box, 'sponsorboards')]))  # a newer BeamNG's material
    for name, rgb in (('box', (200, 60, 40)), ('road', (40, 40, 40)), ('byname.color', (10, 200, 10)), ('sand', (220, 200, 150)),
                      ('sanddetail', (128, 128, 128))):
        Image.new('RGBA', (8, 8), rgb + (255,)).save(os.path.join(art, name + '.png'))
    mats = {
        'box_mat': {'name': 'box_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/prefablevel/art/box.png'}]},
        'road_mat': {'name': 'road_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/prefablevel/art/road.png'}]},
        # named where the level's later BeamNG had it, shipped by the level in its own folder
        'byname_mat': {'name': 'byname_mat', 'class': 'Material', 'version': 1.5, 'Stages': [{'baseColorMap': '/levels/somewhere_else/art/byname.color.png'}]},
        'sponsors': {'name': 'sponsors', 'class': 'Material', 'Stages': [{'colorMap': 'levels/prefablevel/art/road.png'}]},  # its older equivalent
        'Sand': {'name': 'Sand', 'internalName': 'Sand', 'class': 'TerrainMaterial', 'baseColorBaseTex': 'levels/prefablevel/art/sand.png',
                 'baseColorBaseTexSize': 16, 'baseColorDetailTex': 'levels/prefablevel/art/sanddetail.png', 'baseColorDetailTexSize': 2,
                 'baseColorDetailStrength': [0.5, 0.2], 'detailDistances': [0, 0, 30, 60]},
    }
    json.dump(mats, open(os.path.join(art, 'main.materials.json'), 'w'))
    # the same material twice: the copy whose colour map is there wins over the first in folder order
    json.dump({'dup_mat': {'name': 'dup_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/prefablevel/art/nothere.png'}]}},
              open(os.path.join(art, 'a', 'main.materials.json'), 'w'))
    json.dump({'dup_mat': {'name': 'dup_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/prefablevel/art/box.png'}]}},
              open(os.path.join(art, 'b', 'main.materials.json'), 'w'))
    # v9 terrain (one material map), heights by maxHeight
    h = np.full((N, N), 32768, dtype='<u2')
    open(os.path.join(lv, 't9.ter'), 'wb').write(bytes([9]) + struct.pack('<I', N) + h.tobytes() + bytes(N * N) + struct.pack('<I', 1) + bytes([4]) + b'Sand')
    # prefabs: a .prefab's objects relative to the prefab (its groupPosition is not applied), a
    # .prefab.json's in the level's space round its groupPosition
    open(os.path.join(art, 'prefabs', 'p_box.prefab'), 'w').write(
        '//--- OBJECT WRITE BEGIN ---\n$ThisPrefab = new SimGroup() {\n   canSave = "1";\n   groupPosition = "100 100 100";\n\n'
        '   new TSStatic() {\n      shapeName = "levels/prefablevel/art/box.dae";\n      collisionType = "Collision Mesh";\n'
        '      position = "1 0 0";\n      scale = "1 1 1";\n      rotationMatrix = "1 0 0 0 1 0 0 0 1";\n      isRenderEnabled = "false";\n   };\n};\n'
        '//--- OBJECT WRITE END ---\n')
    with open(os.path.join(art, 'prefabs', 'p_box.prefab.json'), 'w') as f:
        f.write(json.dumps({'name': 'SimGroup_1', 'class': 'SimGroup', 'groupPosition': '50 50 10'}) + '\n')
        f.write(json.dumps({'class': 'TSStatic', '__parent': 'SimGroup_1', 'position': [51, 50, 10], 'rotationMatrix': [1, 0, 0, 0, 1, 0, 0, 0, 1],
                            'shapeName': 'levels/prefablevel/art/box.dae', 'isRenderEnabled': False}) + '\n')
    json.dump({'rock_item': {'name': 'rock_item', 'internalName': 'rock_item', 'class': 'TSForestItemData', 'shapeFile': 'levels/prefablevel/art/rock.dae'}},
              open(os.path.join(art, 'forest', 'managedItemData.json'), 'w'))
    with open(os.path.join(lv, 'forest', 'rock.forest4.json'), 'w') as f:
        for it in ({'type': 'rock_item', 'pos': [0, 10, 8], 'rotationMatrix': [1, 0, 0, 0, 1, 0, 0, 0, 1], 'scale': 1},
                   {'type': 'rock_item', 'pos': [3, 10, 8], 'scale': 2},
                   {'type': 'rock_item', 'pos': [0, 0, -2.5e32], 'scale': 1}):  # an exporter's garbage
            f.write(json.dumps(it) + '\n')
    objs = [
        {'class': 'TerrainBlock', 'name': 'theTerrain', 'terrainFile': 'levels/prefablevel/t9.ter', 'squareSize': SQ, 'position': list(TPOS), 'maxHeight': 100},
        {'class': 'Prefab', 'filename': '/levels/prefablevel/art/prefabs/p_box.prefab', 'position': [20, 0, 10], 'rotationMatrix': R90},
        {'class': 'Prefab', 'filename': '/levels/prefablevel/art/prefabs/p_box.prefab.json', 'position': [-20, 0, 10]},
        {'class': 'TSStatic', 'shapeName': 'levels/prefablevel/art/box.dae', 'position': [30, 30, 10], 'hidden': True},
        {'class': 'SimGroup', 'name': 'HiddenGroup', 'hidden': True},
        {'class': 'TSStatic', '__parent': 'HiddenGroup', 'shapeName': 'levels/prefablevel/art/box.dae', 'position': [32, 30, 10]},
        {'class': 'TSStatic', 'shapeName': 'levels/prefablevel/art/matbox.dae', 'position': [-30, 30, 10]},
        {'class': 'TSStatic', 'shapeName': '/art/shapes/moved/namebox.dae', 'position': [-32, 30, 10]},
        {'class': 'TSStatic', 'shapeName': 'levels/prefablevel/art/board.dae', 'position': [-34, 30, 10]},
        {'class': 'DecalRoad', 'Material': 'road_mat', 'hidden': True, 'nodes': [[-12, 12, 0, 2], [12, 12, 0, 2]]},  # a layout scripts show
        {'class': 'MeshRoad', 'topMaterial': 'road_mat', 'sideMaterial': 'road_mat', 'bottomMaterial': 'road_mat',
         'nodes': [[-10, -10, 12, 4, 1, 0, 0, 1], [10, -10, 12, 4, 1, 0, 0, 1]]},
        {'class': 'MeshRoad', 'topMaterial': 'road_invisible', 'sideMaterial': 'road_invisible', 'bottomMaterial': 'road_invisible',
         'nodes': [[-10, -14, 12, 4, 1, 0, 0, 1], [10, -14, 12, 4, 1, 0, 0, 1]]},
        {'class': 'DecalRoad', 'Material': 'road_mat', 'nodes': [[-12, -12, 0, 2], [-4, -11, 0, 2], [3, -6, 0, 2], [6, 2, 0, 2]]},  # a bend on the terrain
        {'class': 'SpawnSphere', 'name': 'spawn_test', 'position': [1, 2, 13]},
    ]
    with open(os.path.join(lv, 'main', 'MissionGroup', 'items.level.json'), 'w') as f:
        for o in objs:
            f.write(json.dumps(o) + '\n')
    return root


def has_box(boxes, lo, hi):
    return any(np.allclose(b[0], lo, atol=1e-3) and np.allclose(b[1], hi, atol=1e-3) for b in boxes)


def test_level2(tmp):
    root = write_level2(os.path.join(tmp, 'beamng2'))
    out = os.path.join(tmp, 'test2.bmap')
    cmd = [sys.executable, os.path.join(HERE, 'beam_level.py'), '--root', root, '--level', 'prefablevel', '-o', out, '--report', out + '.json']
    r = subprocess.run(cmd, capture_output=True, text=True)
    check(r.returncode == 0, 'a later BeamNG level converts (rc %d)%s' % (r.returncode, '' if not r.returncode else ':\n' + (r.stdout + r.stderr)[-1500:]))
    if r.returncode:
        return
    m = BR.read(open(out, 'rb').read())
    rep = json.load(open(out + '.json'))
    inst = m['instances']
    boxes = [(list(lo), list(hi)) for lo, hi in zip(inst['lo'], inst['hi'])]
    check(rep['prefabs'].get('prefabs (.prefab)') == 1 and rep['prefabs'].get('prefabs (.prefab.json)') == 1, 'both prefab files read: %s' % rep['prefabs'])
    check(has_box(boxes, [-20.5, 10, 0.5], [-19.5, 11, 1.5]), '.prefab: its box 1 m along the prefab turned 90 degrees, BeamNG (20, 1, 10)')
    check(has_box(boxes, [18.5, 10, -0.5], [19.5, 11, 0.5]), '.prefab.json: its box 1 m from the group position, BeamNG (-19, 0, 10)')
    hidden_at = [b for b in boxes if abs(b[0][2] - 29.5) < 1e-3 and (abs(b[0][0] + 30.5) < 1e-3 or abs(b[0][0] + 32.5) < 1e-3)]
    check(not hidden_at and rep['tsstatic_flags'].get('hidden (not drawn)') == 2,
          'a hidden object and one in a hidden group are not drawn: %s %s' % (rep['tsstatic_flags'], hidden_at))
    check(rep['skipped'].get('placed more than 1000 km out') == 1, 'a forest item at -2.5e32 m is left out: %s' % rep['skipped'])
    rock = [s for s in m['shapes'] if [round(sz) for sz, _ in s[0]] == [100, 20]]
    check(len(rock) == 1, "rock.dae's detail levels from the unnamed nodes under rock_a100 and rock_a20: %s" % [[round(sz) for sz, _ in s[0]] for s in m['shapes']])
    coll = (inst['flags'] & BR.INST_COLLIDE) != 0
    check(int(coll.sum()) == 4 and len(m['shape_collision']) == 2 and all(len(t) == 12 for t in m['shape_collision'].values()),
          'shape collision: the 2 rocks and the 2 boxes used twice, 2 shapes of 12 triangles (%d, %s)' % (
              int(coll.sum()), {k: len(v) for k, v in m['shape_collision'].items()}))
    big = [i for i in np.nonzero(coll)[0] if np.allclose(inst['hi'][i] - inst['lo'][i], [2, 2, 2], atol=1e-3)]
    check(len(big) == 1 and np.allclose(inst['lo'][big[0]], [-4, 8, 9], atol=1e-3), 'the rock scaled 2 at BeamNG (3, 10, 8): %s' % [inst['lo'][i].tolist() for i in big])
    check(rep['mesh_roads'] == {'built': 2, 'collision only': 1}, 'mesh roads: 2 built, the invisible one collision only: %s' % rep['mesh_roads'])
    t = m['collision']['tris'].reshape(-1, 3, 3)
    top = t[(np.abs(t[..., 1] - 12) < 1e-3).all(1)]
    zc = top[..., 2].mean(1)
    check(((zc > -12) & (zc < -8)).any() and ((zc > -16) & (zc < -12)).any(), 'both mesh roads are solid on top at 12 m (the invisible one too)')
    check('dup_mat' not in rep['materials_untextured'] and 'byname_mat' not in rep['materials_untextured'],
          'textured: the copy of dup_mat whose map is there, byname_mat by its file name (%s)' % rep['materials_untextured'])
    check('/levels/somewhere_else/art/byname.color.png' in rep['textures_found_by_file_name'], 'a colour map found by its file name is reported')
    check(rep['materials_substituted'] == ['sponsorboards -> sponsors'] and 'sponsorboards' not in rep['materials_unknown'],
          "a newer BeamNG's material the data lacks is drawn with its older equivalent: %s" % rep['materials_substituted'])
    names = rep['material_names']
    board = [i for i, nm in enumerate(names) if nm == 'sponsorboards']
    check(board and m['materials']['tex'][board[0]] >= 0, 'and textured (material %s)' % board)
    check(rep['skipped'].get('DecalRoad hidden') == 1 and rep['roads'] == 1, 'a hidden decal road is not drawn: %s, %d drawn' % (rep['skipped'], rep['roads']))
    check(rep['shapes_found_by_file_name'].get('/art/shapes/moved/namebox.dae', '').endswith('namebox.dae') and has_box(boxes, [31.5, 10, 29.5], [32.5, 11, 30.5]),
          'a shape found by its file name: %s' % rep['shapes_found_by_file_name'])
    tm = m['terrain']['materials'] if m['terrain'] else None
    check(tm is not None and len(tm) == 1 and tm['detail'][0] >= 0 and np.allclose(tm['v'][0][:4], [16, 2, 0.5, 60], atol=1e-4),
          'a PBR terrain material: base every 16 m, detail every 2 m at strength 0.5 to 60 m: %s' % (tm['v'][0][:4].tolist() if tm is not None and len(tm) else None))
    check(m['terrain'] is not None and abs(m['terrain']['hmin'] - (TPOS[2] + 50.0)) < 0.01, 'v9 terrain: heights by maxHeight (%.3f m)' % (m['terrain']['hmin'] if m['terrain'] else -1))
    # the bend keeps its samples (simplified within 3 cm, the curve is not), draped on the level ground
    fl = m['materials']['flags']
    bend = []
    for me in m['meshes']:
        p, idx = me['v']['p'], me['idx']
        for mat, first, count in me['subs']:
            if fl[mat] & F_DECAL:
                bend.append(p[idx[first:first + count]].reshape(-1, 3, 3))
    bend = np.concatenate(bend) if bend else np.zeros((0, 3, 3))
    check(len(bend) > 12 and np.abs(bend[..., 1] - (TPOS[2] + 50.0 + 0.03)).max() < 0.01,
          'a bend keeps its samples: %d triangles, all 3 cm over the ground' % len(bend))


# ---- BeamNG 1.5's opacity maps (tools/beam_render.py) ----------------------------------------------
def test_opacity_map(tmp):
    import beam_mesh as BM
    import beam_render as BRR
    d = os.path.join(tmp, 'opacity')
    os.makedirs(d)
    Image.new('RGBA', (8, 8), (40, 120, 30, 255)).save(os.path.join(d, 'leaves_b.color.png'))
    op = Image.new('L', (8, 8), 0)
    op.paste(255, (4, 0, 8, 8))  # opaque on the right half only
    op.save(os.path.join(d, 'leaves_o.data.png'))
    json.dump({'leaves': {'name': 'leaves', 'mapTo': 'leaves', 'version': 1.5, 'alphaTest': True, 'alphaRef': 127,
                          'Stages': [{'baseColorMap': 'leaves_b.color.png', 'opacityMap': 'leaves_o.data.png'}, {}, {}, {}]}},
              open(os.path.join(d, 'main.materials.json'), 'w'))
    mats = BM.Materials([d], [tmp])
    rgba, _, flags = BRR.bake(mats, 'leaves', (1, 1, 1, 1), 64, opacity_maps=True)
    a = rgba[..., 3] if rgba is not None else None
    check(a is not None and bool(flags & BRR.FLAG_CUTOUT) and a[:, :3].max() < 0.1 and a[:, 5:].min() > 0.9,
          "a cutout's opacity map is its alpha (BeamNG 1.5): cut out where it is black")
    rgba, _, _ = BRR.bake(mats, 'leaves', (1, 1, 1, 1), 64)
    check(rgba is not None and rgba[..., 3].min() > 0.99, "without opacity_maps (the cars) the colour map's alpha, as before")


# ---- v83: ground overlays (Pepper Valley's tyre marks, dirt edges, lines) are blended and matte -------
def test_decal_overlay(tmp):
    import beam_level as BLV
    import beam_mesh as BM
    d = os.path.join(tmp, 'overlay')
    os.makedirs(d)
    Image.new('RGBA', (8, 8), (200, 200, 200, 255)).save(os.path.join(d, 'marks_b.color.png'))
    op = Image.new('L', (8, 8), 0)
    op.paste(255, (4, 0, 8, 8))
    op.save(os.path.join(d, 'marks_o.data.png'))
    stage = {'baseColorMap': 'marks_b.color.png', 'opacityMap': 'marks_o.data.png', 'baseColorFactor': [0.5, 0.5, 0.5, 0.8],
             'opacityFactor': 0.6}
    json.dump({'m_tread_marks': {'name': 'm_tread_marks', 'mapTo': 'm_tread_marks', 'version': 1.5, 'translucent': True,
                                 'Stages': [stage, {}, {}, {}]},
               'm_window_glass': {'name': 'm_window_glass', 'mapTo': 'm_window_glass', 'version': 1.5, 'translucent': True,
                                  'Stages': [dict(stage), {}, {}, {}]}},
              open(os.path.join(d, 'main.materials.json'), 'w'))
    out = BLV.Out(BM.Materials([d], [tmp]), 64)
    ti, f, _, base = out.materials[out.material('m_tread_marks', BLV.F_DECAL)]
    check(f & BLV.F_GLASS and not f & BLV.F_CUTOUT and base[0] < 0.01 and base[1] <= 0.1 and tuple(base) != BLV.GLOSSY,
          'a translucent decal road is blended by its opacity and matte, not glossy (it mirrored the sky white): flags %d, material %s' % (f, tuple(base)))
    from beam_render import bake
    rgba, _, _ = bake(out.mats, 'm_tread_marks', (1, 1, 1, 1), 64, opacity_maps=True)
    check(abs(float(rgba[..., 0].max()) - 0.5 * 200 / 255) < 0.02 and abs(float(rgba[..., 3].max()) - 0.6) < 0.02 and rgba[..., 3].min() < 0.01,
          "its baseColorFactor tints it and opacityFactor scales its opacity (BeamNG 1.5): colour %.2f, opacity %.2f" % (
              rgba[..., 0].max(), rgba[..., 3].max()))
    _, f, _, base = out.materials[out.material('m_window_glass')]
    check(f & BLV.F_GLASS and tuple(base) == BLV.GLOSSY, 'a window (glass by its name) stays glossy')


# ---- v84: the road network for the minimap (NAV1), as BeamNG's lua/ge/map.lua builds it ------------
def sections(data):
    """[(tag, payload offset, length)] of a .bmap in file order, END1 last."""
    out, at = [], 8
    while at + 8 <= len(data):
        tag, ln = data[at:at + 4].decode('latin-1'), struct.unpack_from('<I', data, at + 4)[0]
        out.append((tag, at + 8, ln))
        at += 8 + ln
        if tag == 'END1':
            break
    return out


def read_nav(data):
    """NAV1's roads: [(drivability, (nodes, 3) engine x, z, radius)], or None without it."""
    got = [s for s in sections(data) if s[0] == 'NAV1']
    if not got:
        return None
    _, at, ln = got[0]
    roads, p = [], at + 4
    for _ in range(struct.unpack_from('<I', data, at)[0]):
        k, drv = struct.unpack_from('<If', data, p)
        roads.append((drv, np.frombuffer(data, '<f4', k * 3, p + 8).reshape(k, 3).astype(np.float64)))
        p += 8 + 12 * k
    return roads if p == at + ln else None


NAV_LOOP = [[100, 0, 0, 4], [140, 0, 0, 4], [140, 40, 0, 4], [100, 40, 0, 4]]
NAV_CURVE = [[0, 100, 0, 4], [40, 100, 0, 4], [40, 140, 0, 4], [0, 140, 0, 4]]


def write_level_nav(root):
    """A level with each kind of road map.lua meets (BeamNG y tells them apart): drawn, invisible, hidden,
    gated, curved, looped, decals that are not roads, a mesh road, waypoints joined by map.json."""
    lv = os.path.join(root, 'levels', 'NavLevel')
    art = os.path.join(lv, 'art')
    os.makedirs(os.path.join(lv, 'main', 'MissionGroup'))
    os.makedirs(art)
    Image.new('RGBA', (8, 8), (40, 40, 40, 255)).save(os.path.join(art, 'road.png'))
    json.dump({'road_mat': {'name': 'road_mat', 'mapTo': 'road_mat', 'class': 'Material', 'Stages': [{'colorMap': 'levels/navlevel/art/road.png'}, {}, {}, {}]}},
              open(os.path.join(art, 'main.materials.json'), 'w'))
    road = lambda y, **kw: dict({'class': 'DecalRoad', 'Material': 'road_mat', 'nodes': [[-10, y, 0, 4], [10, y, 0, 4]]}, **kw)  # noqa: E731
    objs = [
        {'class': 'SimGroup', 'name': 'layouts', 'hidden': True},
        road(0, drivability=1, useSubdivisions=False, nodes=[[-10, 0, 0, 8], [0, 0, 0, 8], [10, 5, 0, 6]]),  # its own nodes
        road(20),                                    # no drivability: BeamNG's -1, a decal (tyre marks, lines)
        road(30, drivability=0),                     # 0: not a road
        road(40, drivability=0.5, Material='road_invisible'),  # an AI path: a road, not drawn
        road(50, drivability=1, hidden=True),        # hidden: still a road to map.lua
        road(60, drivability=0.8, __parent='layouts'),  # in a hidden group: the same
        road(70, drivability=1, gatedRoad=True, Material='road_invisible'),  # private: its drivability kept
        road(90, drivability=1, hiddenInNavi=True),  # BeamNG 0.3x: not on the navigation map
        {'class': 'DecalRoad', 'Material': 'road_invisible', 'drivability': 1, 'nodes': NAV_CURVE},  # subdivided (the default)
        {'class': 'DecalRoad', 'Material': 'road_invisible', 'drivability': 1, 'looped': True, 'nodes': NAV_LOOP},
        {'class': 'DecalRoad', 'Material': 'road_invisible', 'drivability': 1, 'nodes': [[0, 200, 0, 4]]},  # one node
        {'class': 'MeshRoad', 'topMaterial': 'road_mat', 'drivability': 1, 'nodes': [[-10, 80, 0, 4, 1, 0, 0, 1], [10, 80, 0, 4, 1, 0, 0, 1]]},
        {'class': 'BeamNGWaypoint', 'name': 'wp_1', 'position': [200, 0, 0], 'scale': [3, 3, 3]},
        {'class': 'BeamNGWaypoint', 'name': 'wp_2', 'position': [200, 50, 0], 'scale': [2, 5, 2]},
        {'class': 'BeamNGWaypoint', 'name': 'wp_3', 'position': [250, 50, 0]},
        {'class': 'BeamNGWaypoint', 'name': 'wp_x', 'position': [300, 0, 0], 'excludeFromMap': True},
        {'class': 'SpawnSphere', 'name': 'spawn', 'position': [0, 0, 1]},
    ]
    with open(os.path.join(lv, 'main', 'MissionGroup', 'items.level.json'), 'w') as f:
        for o in objs:
            f.write(json.dumps(o) + '\n')
    json.dump({'segments': {'a': {'nodes': ['wp_1', 'wp_2', 'wp_3'], 'drivability': 0.5}, 'b': {'nodes': ['wp_3', 'wp_1']},
                            'c': {'nodes': ['wp_2', 'wp_x', 'wp_1']},  # wp_x is excluded: the segment stops there
                            'd': {'nodes': 'wp_1-wp_3', 'gatedRoad': True}}},
              open(os.path.join(lv, 'map.json'), 'w'))
    return root


def poly_dist(p, rows):
    """Distance from point p (x, z) to the polyline through rows' x, z."""
    a, b = rows[:-1, :2], rows[1:, :2]
    ab = b - a
    t = np.clip(((p - a) * ab).sum(1) / np.maximum((ab * ab).sum(1), 1e-12), 0, 1)
    return float(np.linalg.norm(a + ab * t[:, None] - p, axis=1).min())


def test_nav(tmp):
    root = write_level_nav(os.path.join(tmp, 'beamng-nav'))
    out = os.path.join(tmp, 'nav.bmap')
    rc, log = convert(root, out, level='navlevel')
    check(rc == 0, 'the road network level converts (rc %d)%s' % (rc, '' if rc == 0 else ':\n' + log[-1500:]))
    if rc:
        return
    data = open(out, 'rb').read()
    rep = json.load(open(out + '.json'))
    tags = [t for t, _, _ in sections(data)]
    check(tags[-2:] == ['NAV1', 'END1'], 'NAV1 is written last, before END1: %s' % tags)
    try:
        BR.read(data)
        ok = True
    except BR.BmapError as e:
        ok = str(e)
    check(ok is True, "the game's checks read the map with NAV1 (%s)" % ok)
    roads = read_nav(data) or []
    check('navigation roads (NAV1' in log and rep['nav']['roads'] == len(roads) == 10 and rep['nav']['nodes'] == sum(len(r) for _, r in roads)
          and rep['nav']['decal roads'] == 7 and rep['nav']['map.json segments'] == 3,
          'NAV1: 7 decal roads and 3 map.json segments, logged and reported: %s' % rep['nav'])
    at = lambda bx, by: [(d, r) for d, r in roads if poly_dist(np.array([-bx, by]), r) < 0.5]  # noqa: E731 (BeamNG x, y)
    main = at(0, 0)
    check(len(main) == 1 and main[0][0] == 1.0 and np.allclose(main[0][1], [[10, 0, 4], [0, 0, 4], [-10, 5, 3]]),
          'a road told not to subdivide: its nodes, BeamNG (x, y) at engine (-x, y), radius half its width: %s' % (main and main[0][1].tolist()))
    check(not at(0, 20) and not at(0, 30) and not at(0, 80) and not at(0, 90) and not at(0, 200),
          'not roads: a decal without drivability (BeamNG -1) or at 0, a mesh road, hiddenInNavi, a one-node road')
    got = [(round(d, 3), len(r)) for d, r in at(0, 40) + at(0, 50) + at(0, 60) + at(0, 70)]
    check(got == [(0.5, 2), (1.0, 2), (0.8, 2), (1.0, 2)],
          'roads all the same: road_invisible (0.5), hidden, in a hidden group (0.8), gated (its drivability kept): %s' % got)
    starting = lambda bx, by: [r for _, r in roads if np.allclose(r[0, :2], [-bx, by], atol=1e-3)]  # noqa: E731
    cur = starting(0, 100)
    if cur:
        r = cur[0]
        far = max(poly_dist(np.array([-x, y]), r) for x, y, _, _ in NAV_CURVE)
        # its right side bulges to BeamNG x 45 between (40, 100) and (40, 140), as the drawn road does
        check(len(r) > 6 and np.allclose(r[-1], [0, 140, 2]) and np.allclose(r[:, 2], 2) and far < 0.5 and poly_dist(np.array([-45.0, 120.0]), r) < 0.5,
              'a curved road (subdivided, the default) follows its spline: %d nodes, ends kept, its corners within %.2f m' % (len(r), far))
    else:
        check(False, 'the curved road is there')
    loop = starting(100, 0)
    if loop:
        r = loop[0]
        length = np.linalg.norm(np.diff(r[:, :2], axis=0), axis=1).sum()
        far = max(poly_dist(np.array([-x, y]), r) for x, y, _, _ in NAV_LOOP)
        check(np.allclose(r[0], r[-1]) and length > 150 and far < 0.5 and poly_dist(np.array([-95.0, 20.0]), r) < 0.5,
              'a looped road closes: back to its start, %.0f m round, its closing side there' % length)
    else:
        check(False, 'the looped road is there')
    wp = sorted((round(d, 3), r.tolist()) for d, r in roads if r[0, 0] <= -199)
    want = sorted([(0.5, [[-200, 0, 3], [-200, 50, 5], [-250, 50, 1]]), (1.0, [[-200, 0, 3], [-200, 50, 5], [-250, 50, 1]]),
                   (1.0, [[-250, 50, 1], [-200, 0, 3]])])
    check(wp == want, 'map.json: waypoints joined (radius: their largest scale), a range as a string, gated kept, a segment '
          'stopped at an excluded waypoint: %s' % wp)
    check(rep['roads'] == 4 and rep['skipped'] == {'DecalRoad (road_invisible)': 5, 'DecalRoad hidden': 2},
          'what is drawn is as before: %d roads, skipped %s' % (rep['roads'], rep['skipped']))
    # a map without NAV1 (as before v84) reads as one with it, less the roads
    secs = sections(data)
    nav = [s for s in secs if s[0] == 'NAV1'][0]
    stripped = data[:nav[1] - 8] + data[nav[1] + nav[2]:]
    try:
        a, b = BR.summary(BR.read(stripped)), BR.summary(BR.read(data))
    except BR.BmapError as e:
        a, b = str(e), None
    check(a == b and read_nav(stripped) is None, 'without NAV1 the same map otherwise (%s)' % a)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        got = test_level(tmp)
        if got:
            data, mod = got
            test_damage(data)
            test_mod(mod, data)
        test_level2(tmp)
        test_opacity_map(tmp)
        test_decal_overlay(tmp)
        test_nav(tmp)
    for p in sys.argv[1:]:
        test_converted(p)
    print('test_beam_level: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
