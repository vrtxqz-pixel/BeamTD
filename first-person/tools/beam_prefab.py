"""BeamNG prefabs as level objects (tools/beam_level.py): a Prefab object in a level names a file of
objects, placed by the Prefab's position, rotationMatrix and scale.

  .prefab       a TorqueScript object write: `$ThisPrefab = new SimGroup() { field = "value"; new
                TSStatic() { ... }; };`, a field written again (a road's `Node = "..."`) is a list
  .prefab.json  one JSON object a line, as items.level.json (`__parent` names the group)

Both are read into the level JSON's shape (class, position [3], rotationMatrix [9], scale [3],
shapeName, nodes, ...), so the converter treats a prefab's objects as the level's own.

Placement, measured on Pepper Valley (its 249 prefabs' 2,030 shapes against the terrain under them):
a .prefab's objects are stored relative to the prefab (P + R * (S * c): 92 % within 3 m of the
ground; as stored, none), a .prefab.json's in the level's space round the group's groupPosition G
(P + R * (S * (c - G)): all within 3 m; without G, none on the map)."""
import collections
import json
import math
import re

import numpy as np

_NEW = re.compile(r'^\s*(?:\$\w+\s*=\s*)?new\s+(\w+)\s*\(\s*([^)]*?)\s*\)\s*\{\s*$')
_FIELD = re.compile(r'^\s*([A-Za-z_]\w*)(?:\s*\[\s*([^\]]*)\])?\s*=\s*"((?:[^"\\]|\\.)*)"\s*;\s*$')
_CLOSE = re.compile(r'^\s*\}\s*;\s*$')
VEC_FIELDS = {'position': 3, 'scale': 3, 'rotationMatrix': 9, 'groupPosition': 3}


def parse_torque(text):
    """The objects of a TorqueScript object write: [{'class', 'name', 'fields', 'children'}]. A field
    written more than once is a list of its values, in order."""
    top, stack = [], []
    for line in text.splitlines():
        if not line.strip() or line.lstrip().startswith('//'):
            continue
        m = _NEW.match(line)
        if m:
            o = {'class': m.group(1), 'name': m.group(2).strip().strip('"'), 'fields': {}, 'children': []}
            (stack[-1]['children'] if stack else top).append(o)
            stack.append(o)
            continue
        if _CLOSE.match(line):
            if stack:
                stack.pop()
            continue
        m = _FIELD.match(line)
        if m and stack:
            key = m.group(1) + ('[%s]' % m.group(2) if m.group(2) is not None else '')
            val = m.group(3).replace('\\"', '"').replace('\\\\', '\\')
            f = stack[-1]['fields']
            if key in f:
                f[key] = (f[key] if isinstance(f[key], list) else [f[key]]) + [val]
            else:
                f[key] = val
    return top


def _floats(s, n=None):
    try:
        v = [float(x) for x in str(s).split()]
    except ValueError:
        return None
    return v if n is None or len(v) == n else None


def axis_angle_matrix(ax, ay, az, deg):
    """Torque's rotation field (axis, angle in degrees) as a rotationMatrix (its columns, as the level
    JSON writes it)."""
    n = math.sqrt(ax * ax + ay * ay + az * az)
    if n < 1e-12:
        return [1.0, 0, 0, 0, 1.0, 0, 0, 0, 1.0]
    x, y, z = ax / n, ay / n, az / n
    a = math.radians(deg)
    c, s, t = math.cos(a), math.sin(a), 1 - math.cos(a)
    r = [[t * x * x + c, t * x * y - s * z, t * x * z + s * y],
         [t * x * y + s * z, t * y * y + c, t * y * z - s * x],
         [t * x * z - s * y, t * y * z + s * x, t * z * z + c]]
    return [r[i][j] for j in range(3) for i in range(3)]  # columns


def torque_object(o):
    """A parsed TorqueScript object as a level JSON object (without its children)."""
    d = {'class': o['class']}
    if o['name']:
        d['name'] = o['name']
    for k, v in o['fields'].items():
        if k in VEC_FIELDS and not isinstance(v, list):
            got = _floats(v, VEC_FIELDS[k])
            if got is not None:
                d[k] = got
            continue
        if k == 'rotation' and not isinstance(v, list):
            got = _floats(v, 4)
            if got is not None and 'rotationMatrix' not in o['fields']:
                d['rotationMatrix'] = axis_angle_matrix(*got)
            continue
        if k.lower() == 'node':  # road nodes: "x y z width [depth nx ny nz]"
            d['nodes'] = [x for x in (_floats(s) for s in (v if isinstance(v, list) else [v])) if x]
            continue
        d[k] = v
    if 'scale' in d and isinstance(d['scale'], list) and len(d['scale']) == 1:
        d['scale'] = d['scale'] * 3
    return d


def read_prefab(text, json_format):
    """(group fields, [objects]) of a prefab file. Nested groups are flattened (their own position,
    if any, is not applied: Torque's SimGroups carry no transform); nested Prefabs are returned as
    objects for the caller to expand."""
    if json_format:
        rows = []
        for line in text.splitlines():
            line = line.strip()
            if line:
                try:
                    rows.append(json.loads(line))
                except ValueError:
                    pass
        groups = [r for r in rows if isinstance(r, dict) and r.get('class') == 'SimGroup']
        top = next((g for g in groups if not g.get('__parent')), groups[0] if groups else {})
        objs = [r for r in rows if isinstance(r, dict) and r.get('class') != 'SimGroup']
        return top, objs
    tops = parse_torque(text)
    if not tops:
        return {}, []
    out = []

    def walk(o):
        for ch in o['children']:
            if ch['class'] == 'SimGroup':
                walk(ch)
            else:
                out.append(torque_object(ch))
    root = tops[0]
    group = torque_object(root) if root['class'] == 'SimGroup' else {}
    if root['class'] != 'SimGroup':
        out.append(torque_object(root))
    else:
        walk(root)
    for extra in tops[1:]:
        if extra['class'] == 'SimGroup':
            walk(extra)
        else:
            out.append(torque_object(extra))
    return group, out


def _mat(rm):
    """A rotationMatrix's nine numbers (the matrix's columns) as a matrix."""
    if isinstance(rm, list) and len(rm) == 9:
        return np.array(rm, dtype=np.float64).reshape(3, 3).T
    return np.eye(3)


def _vec3(v, default):
    if isinstance(v, str):
        v = _floats(v)
    if isinstance(v, (int, float)):
        v = [float(v)] * 3
    if isinstance(v, list) and len(v) == 1:
        v = v * 3
    return np.array(v if isinstance(v, list) and len(v) == 3 else default, dtype=np.float64)


def place(o, P, R, S, G):
    """A prefab's object o in the level: positions and road nodes by P + R * (S * (c - G)), its
    rotation after the prefab's, its scale times the prefab's."""
    o = dict(o)
    if 'position' in o:
        o['position'] = list(P + R @ (S * (_vec3(o['position'], [0, 0, 0]) - G)))
    o['rotationMatrix'] = list((R @ _mat(o.get('rotationMatrix'))).T.reshape(-1))
    o['scale'] = list(_vec3(o.get('scale', [1, 1, 1]), [1, 1, 1]) * S)
    if isinstance(o.get('nodes'), list):
        s = float(np.mean(S))
        nodes = []
        for nd in o['nodes']:
            if not isinstance(nd, list) or len(nd) < 4:
                continue
            p = P + R @ (S * (np.array(nd[:3], dtype=np.float64) - G))
            row = [float(p[0]), float(p[1]), float(p[2]), float(nd[3]) * s]
            if len(nd) >= 8:  # a mesh road's node: depth, then the up normal
                nrm = R @ np.array(nd[5:8], dtype=np.float64)
                row += [float(nd[4]) * s] + [float(v) for v in nrm]
            elif len(nd) > 4:
                row += [float(v) for v in nd[4:]]
            nodes.append(row)
        o['nodes'] = nodes
    return o


def expand(objs, find, depth=0, stats=None):
    """objs with every Prefab replaced by its file's objects placed in the level (nested prefabs in
    turn). find(path) -> the file or None. Returns (objects, stats)."""
    stats = stats if stats is not None else collections.Counter()
    out = []
    for o in objs:
        if o.get('class') != 'Prefab':
            out.append(o)
            continue
        path = find(o.get('filename') or '')
        if not path or depth > 8:
            stats['prefab file missing'] += 1
            continue
        js = path.lower().endswith('.json')
        try:
            group, kids = read_prefab(open(path, encoding='utf-8', errors='replace').read(), js)
        except OSError:
            stats['prefab file missing'] += 1
            continue
        stats['prefabs (.prefab.json)' if js else 'prefabs (.prefab)'] += 1
        G = _vec3(group.get('groupPosition'), [0, 0, 0]) if js else np.zeros(3)
        P = _vec3(o.get('position', [0, 0, 0]), [0, 0, 0])
        R = _mat(o.get('rotationMatrix'))
        S = _vec3(o.get('scale', [1, 1, 1]), [1, 1, 1])
        placed = [place(k, P, R, S, G) for k in kids]
        stats['objects from prefabs'] += sum(1 for k in placed if k.get('class') != 'Prefab')
        out.extend(expand(placed, find, depth + 1, stats)[0])
    return out, stats
