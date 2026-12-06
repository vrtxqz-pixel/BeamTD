#!/usr/bin/env python3
"""BeamNG JBeam vehicles for the soft-body converter (tools/beam_convert.py).

Follows BeamNG 0.21's own loader (lua/common/jbeam: slotSystem.lua, tableSchema.lua, links.lua,
variables.lua, expressionParser.lua, sections/nodeBeam.lua; lua/vehicle/jbeam/stage2.lua):
  - relaxed JSON (comments, missing and trailing commas),
  - parts filled depth first into their slots, each child's table rows appended after its
    parent's with the slot's options as a modifier row before them and a reset row after,
  - table rows: a header, then modifier dicts that last until changed and data rows with an
    optional trailing options dict,
  - "$var" values and "$=" expressions (Lua arithmetic, comparisons, and/or/not, math.*, case()),
  - node positions with nodeOffset (x away from the centre line) and nodeMove,
  - beam defaults spring 4300000, damp 580, deform 220000, strength inf; node weight 25.
Wheels are kept as their rows (hub nodes, radius, width, friction, brakes); the tyre nodes BeamNG
generates are not made (the soft-body runtime models the tyre itself).
Engine independent; standard library only."""
import copy, math, os, re

INF = float('inf')
BEAM_NORMAL, BEAM_ANISOTROPIC, BEAM_BOUNDED, BEAM_PRESSURED, BEAM_LBEAM, BEAM_HYDRO, BEAM_SUPPORT = 0, 1, 2, 3, 4, 6, 7
TYPE_IDS = {'NORMAL': 0, 'HYDRO': BEAM_HYDRO, 'ANISOTROPIC': BEAM_ANISOTROPIC, 'TIRESIDE': BEAM_ANISOTROPIC,
            'BOUNDED': BEAM_BOUNDED, 'PRESSURED': BEAM_PRESSURED, 'SUPPORT': BEAM_SUPPORT, 'LBEAM': BEAM_LBEAM,
            'FIXED': 1, 'NONCOLLIDABLE': 2}


class JBeamError(Exception):
    pass


# ---- relaxed JSON -------------------------------------------------------------------------------
_TOK = re.compile(r'''
    (?P<ws>[\s,]+|//[^\n]*|/\*.*?\*/) |
    (?P<str>"(?:[^"\\]|\\.)*") |
    (?P<num>-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?) |
    (?P<lit>true|false|null|nil|-?inf|NaN|-?Infinity) |
    (?P<p>[{}\[\]:])
''', re.S | re.X)
_ESC = {'"': '"', '\\': '\\', '/': '/', 'b': '\b', 'f': '\f', 'n': '\n', 'r': '\r', 't': '\t'}


def _unescape(s):
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == '\\' and i + 1 < len(s):
            n = s[i + 1]
            if n == 'u' and i + 5 < len(s):
                out.append(chr(int(s[i + 2:i + 6], 16)))
                i += 6
                continue
            out.append(_ESC.get(n, n))
            i += 2
            continue
        out.append(c)
        i += 1
    return ''.join(out)


def loads(text):
    """BeamNG's lenient JSON: commas are optional separators, comments are skipped."""
    toks = []
    pos, n = 0, len(text)
    while pos < n:
        m = _TOK.match(text, pos)
        if not m:
            raise JBeamError('bad character %r at %d' % (text[pos], pos))
        pos = m.end()
        k = m.lastgroup
        if k == 'ws':
            continue
        v = m.group(k)
        if k == 'str':
            toks.append(('v', _unescape(v[1:-1])))
        elif k == 'num':
            f = float(v)
            toks.append(('v', int(v) if re.fullmatch(r'-?\d+', v) else f))
        elif k == 'lit':
            toks.append(('v', {'true': True, 'false': False, 'null': None, 'nil': None, 'NaN': float('nan')}.get(
                v, -INF if v.startswith('-') else INF)))
        else:
            toks.append(('p', v))
    it = [0]

    def value():
        if it[0] >= len(toks):
            raise JBeamError('unexpected end')
        t, v = toks[it[0]]
        it[0] += 1
        if t == 'v':
            return v
        if v == '{':
            d = {}
            while True:
                if it[0] >= len(toks):
                    raise JBeamError('unterminated object')
                t, k = toks[it[0]]
                if t == 'p' and k == '}':
                    it[0] += 1
                    return d
                key = value()
                if it[0] < len(toks) and toks[it[0]] == ('p', ':'):
                    it[0] += 1
                d[str(key)] = value()
        if v == '[':
            a = []
            while True:
                if it[0] >= len(toks):
                    raise JBeamError('unterminated array')
                if toks[it[0]] == ('p', ']'):
                    it[0] += 1
                    return a
                a.append(value())
        raise JBeamError('unexpected %r' % v)

    out = value()
    return out


# ---- expressions ("$=..."), Lua semantics --------------------------------------------------------
_ETOK = re.compile(r'\s*(?:(?P<num>\d+\.?\d*(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?)|(?P<var>\$[A-Za-z_]\w*)|'
                   r'(?P<name>[A-Za-z_]\w*)|(?P<op>==|~=|<=|>=|\.\.|[-+*/%^<>(),]))')


def _lua_truthy(v):
    return v is not None and v is not False


def _case(sel, *args):
    if isinstance(sel, bool):
        idx = 1 if sel else 0
    elif isinstance(sel, (int, float)):
        idx = int(math.floor(sel))
    else:
        idx = 0
    if 1 <= idx <= len(args) and args[idx - 1] is not None:
        return args[idx - 1]
    return args[-1] if args else None


def _round(x):
    return math.floor(x + 0.5)


_FUNCS = {
    'abs': abs, 'ceil': math.ceil, 'floor': math.floor, 'sqrt': math.sqrt, 'sin': math.sin, 'cos': math.cos,
    'tan': math.tan, 'asin': math.asin, 'acos': math.acos, 'atan': math.atan, 'exp': math.exp, 'log': math.log,
    'min': min, 'max': max, 'pow': math.pow, 'fmod': math.fmod, 'deg': math.degrees, 'rad': math.radians,
    'round': _round, 'square': lambda x: x * x, 'clamp': lambda x, a, b: max(a, min(b, x)),
    'sign': lambda x: (x > 0) - (x < 0), 'case': _case,
    'smoothstep': lambda x: (lambda t: t * t * (3 - 2 * t))(max(0.0, min(1.0, x))),
}
_CONSTS = {'pi': math.pi, 'huge': INF, 'true': True, 'false': False, 'nil': None}


def eval_expr(expr, variables):
    """Evaluates a JBeam "$=..." expression; variables maps "$name" to a value."""
    src = expr[2:] if expr.startswith('$=') else expr
    toks, pos = [], 0
    while pos < len(src):
        if src[pos:].strip() == '':
            break
        m = _ETOK.match(src, pos)
        if not m:
            raise JBeamError('bad expression %r' % expr)
        pos = m.end()
        toks.append((m.lastgroup, m.group(m.lastgroup)))
    i = [0]

    def peek():
        return toks[i[0]] if i[0] < len(toks) else (None, None)

    def take(v=None):
        t = peek()
        if v is not None and t[1] != v:
            raise JBeamError('expected %r in %r' % (v, expr))
        i[0] += 1
        return t

    def primary():
        k, v = take()
        if k == 'num':
            return float(v)
        if k == 'var':
            return variables.get(v)
        if k == 'name':
            if v in ('not',):
                return not _lua_truthy(unary())
            if peek()[1] == '(':
                take('(')
                args = []
                if peek()[1] != ')':
                    args.append(expr_or())
                    while peek()[1] == ',':
                        take(',')
                        args.append(expr_or())
                take(')')
                if v not in _FUNCS:
                    raise JBeamError('unknown function %s' % v)
                return _FUNCS[v](*args)
            if v in _CONSTS:
                return _CONSTS[v]
            raise JBeamError('unknown name %s in %r' % (v, expr))
        if v == '(':
            r = expr_or()
            take(')')
            return r
        if v == '-':
            return -unary()
        raise JBeamError('unexpected %r in %r' % (v, expr))

    def power():
        b = primary()
        if peek()[1] == '^':
            take()
            return b ** unary()
        return b

    def unary():
        k, v = peek()
        if v == '-':
            take()
            return -unary()
        if k == 'name' and v == 'not':
            take()
            return not _lua_truthy(unary())
        return power()

    def mul():
        a = unary()
        while peek()[1] in ('*', '/', '%'):
            op = take()[1]
            b = unary()
            a = a * b if op == '*' else (a / b if op == '/' else math.fmod(a, b))
        return a

    def add():
        a = mul()
        while peek()[1] in ('+', '-'):
            op = take()[1]
            b = mul()
            a = a + b if op == '+' else a - b
        return a

    def cmp():
        a = add()
        while peek()[1] in ('==', '~=', '<', '>', '<=', '>='):
            op = take()[1]
            b = add()
            a = {'==': lambda: a == b, '~=': lambda: a != b, '<': lambda: a < b, '>': lambda: a > b,
                 '<=': lambda: a <= b, '>=': lambda: a >= b}[op]()
        return a

    def expr_and():
        a = cmp()
        while peek() == ('name', 'and'):
            take()
            b = cmp()
            a = b if _lua_truthy(a) else a
        return a

    def expr_or():
        a = expr_and()
        while peek() == ('name', 'or'):
            take()
            b = expr_and()
            a = a if _lua_truthy(a) else b
        return a

    r = expr_or()
    if i[0] != len(toks):
        raise JBeamError('trailing tokens in %r' % expr)
    return r


# ---- parts and slots ------------------------------------------------------------------------------
class PartDB:
    """Every part of the vehicle folder, then of the common folder (vehicle parts win)."""

    def __init__(self, dirs):
        self.parts, self.files, self.errors = {}, {}, []
        for d in dirs:
            for root, _, names in sorted(os.walk(d)):
                for nm in sorted(names):
                    if not nm.lower().endswith('.jbeam'):
                        continue
                    path = os.path.join(root, nm)
                    try:
                        data = loads(open(path, encoding='utf-8', errors='replace').read())
                    except JBeamError as e:
                        self.errors.append('%s: %s' % (path, e))
                        continue
                    if not isinstance(data, dict):
                        continue
                    for name, part in data.items():
                        if isinstance(part, dict) and name not in self.parts:
                            self.parts[name] = part
                            self.files[name] = path

    def get(self, name):
        p = self.parts.get(name)
        if p is None:
            return None
        p = copy.deepcopy(p)
        p['partName'] = name
        return p


def slot_list(part):
    s = part.get('slots')
    if not isinstance(s, list) or not s or not isinstance(s[0], list):
        return []
    header = s[0]
    out = []
    for row in s[1:]:
        if isinstance(row, dict) or not isinstance(row, list):
            continue
        d = {}
        for k, v in zip(header, row):
            if not isinstance(v, dict):
                d[k] = v
        if row and isinstance(row[-1], dict):
            d.update(copy.deepcopy(row[-1]))
        out.append(d)
    return out


def table_merge(dst, src):
    for k, v in src.items():
        if isinstance(v, dict) and isinstance(dst.get(k), dict):
            table_merge(dst[k], v)
        else:
            dst[k] = copy.deepcopy(v)
    return dst


def _unify(target, source, slot_opts):
    for key, section in source.items():
        if key in ('slots', 'information'):
            continue
        if key not in target:
            target[key] = section
            if isinstance(section, list):
                lso = copy.deepcopy(slot_opts)
                lso['partOrigin'] = source['partName']
                section.insert(1, lso)
                section.append({k: '' for k in lso})
        elif isinstance(target[key], list) and isinstance(section, list):
            lso = copy.deepcopy(slot_opts)
            lso['partOrigin'] = source['partName']
            target[key].append(lso)
            target[key].extend(section[1:])
            target[key].append({k: '' for k in lso})
        elif isinstance(target[key], dict) and isinstance(section, dict):
            t = target[key]
            for k, v in section.items():
                if k.startswith('$') and len(k) > 2 and isinstance(v, (int, float)) and not isinstance(v, bool):
                    real, op = k[2:], k[1]
                    old = t.get(real)
                    if isinstance(old, (int, float)) and not isinstance(old, bool):
                        t[real] = {'+': old + v, '*': old * v, '<': min(old, v), '>': max(old, v)}.get(op, v)
                        if op not in '+*<>':
                            t[k] = v
                    else:
                        t[real] = v
                else:
                    t[k] = v
        elif isinstance(target[key], (list, dict)) or isinstance(section, (list, dict)):
            pass  # a table on one side and a dict on the other: BeamNG mixes them into one Lua table; unused here
        elif key not in ('slotType', 'partName'):
            target[key] = section


def assemble(db, main_name, config_parts, log=None):
    """The main part with every chosen part merged into it (slotSystem.fillSlots_rec + unifyParts)."""
    main = db.get(main_name)
    if main is None:
        raise JBeamError('no main part %s' % main_name)
    chosen = {}

    def fill(cur, slot_opts, level):
        if level > 50:
            raise JBeamError('parts nest over 50 levels')
        for slot in slot_list(cur):
            stype = slot.get('type')
            opts = copy.deepcopy(slot_opts)
            table_merge(opts, {k: v for k, v in slot.items() if k not in ('type', 'default', 'description')})
            user = config_parts.get(stype)
            if user == 'none':
                user = ''
            default = slot.get('default')
            if default == 'none':
                default = ''
            if user == '':
                chosen[stype] = ''
                continue
            part, pname = None, None
            if user:
                part, pname = db.get(user), user
                if part is None and log:
                    log('slot %s: part %s not found, default used' % (stype, user))
                if part is not None and part.get('slotType') != stype:
                    part = None
            if part is None and default is not None:
                if default == '':
                    chosen[stype] = ''
                    continue
                part, pname = db.get(default), default
            if part is None or part.get('slotType') != stype:
                continue
            if opts.get('coreSlot') is True:
                del opts['coreSlot']
            chosen[stype] = pname
            fill(part, opts, level + 1)
            _unify(cur, part, opts)

    fill(main, {}, 0)
    return main, chosen


# ---- tables ---------------------------------------------------------------------------------------
def _special(v):
    if isinstance(v, dict):
        return {k: _special(x) for k, x in v.items()}
    if isinstance(v, list):
        return [_special(x) for x in v]
    if isinstance(v, str):
        if v == 'FLT_MAX':
            return INF
        if v == 'MINUS_FLT_MAX':
            return -INF
        if '|' in v:
            parts = v.split('|')[1:]
            ival = 0
            for p in parts:
                if p.startswith('NM_'):
                    continue  # node material: only its name is kept (nodeMaterialName)
                ival |= TYPE_IDS.get(p, 0)
            return ival
    return v


def process_table(rows, keyed=False):
    """A JBeam table into a list of row dicts (or a dict by id when keyed); later ids replace earlier."""
    if not isinstance(rows, list) or not rows or not isinstance(rows[0], list):
        return {} if keyed else []
    header = list(rows[0])
    hs = len(header)
    opts = {}
    out = {} if keyed else []
    for row in rows[1:]:
        if isinstance(row, dict):
            for k, v in row.items():
                if isinstance(v, str) and v.startswith('|NM_'):
                    opts['nodeMaterialName'] = v[4:]
            table_merge(opts, _special(row))
            continue
        if not isinstance(row, list):
            continue
        new = copy.deepcopy(opts)
        cells = list(row)
        if len(cells) > hs and isinstance(cells[-1], dict):
            table_merge(new, _special(cells.pop()))
        for k, v in zip(header, cells):
            new[k] = _special(v)
        if keyed:
            rid = new.get('id', new.get('name'))
            if rid is None:
                continue
            out[str(rid)] = new
        else:
            out.append(new)
    return out


# ---- variables ------------------------------------------------------------------------------------
def collect_variables(vehicle, user_vars):
    vals = {}
    for row in process_table(vehicle.get('variables', [])):
        name = row.get('name')
        if isinstance(name, str) and name.startswith('$'):
            vals[name] = row.get('default')
    for k, v in (user_vars or {}).items():
        vals[k if k.startswith('$') else '$' + k] = v
    return vals


def resolve_value(v, variables):
    if isinstance(v, dict):
        return {k: resolve_value(x, variables) for k, x in v.items()}
    if isinstance(v, list):
        return [resolve_value(x, variables) for x in v]
    if isinstance(v, str) and v.startswith('$'):
        if v.startswith('$='):
            try:
                return eval_expr(v, variables)
            except (JBeamError, TypeError, ValueError, ZeroDivisionError):
                return None
        if v in variables:
            return variables[v]
    return v


def num(v, default):
    return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else default


# ---- the vehicle ---------------------------------------------------------------------------------
class Vehicle:
    pass


def build_vehicle(db, main_name, config, log=None):
    """Resolves a vehicle and config (.pc dict) into nodes, beams, hydros, torsion bars, wheels,
    flexbodies, ref nodes and the powertrain sections."""
    log = log or (lambda m: None)
    main, chosen = assemble(db, main_name, config.get('parts', {}), log)
    variables = collect_variables(main, config.get('vars', {}))
    v = Vehicle()
    v.chosen = chosen
    v.variables = variables
    v.options = {k: x for k, x in main.items() if not isinstance(x, (list, dict))}
    opt_node_weight = num(resolve_value(v.options.get('nodeWeight'), variables), 25.0)

    # nodes (keyed by id; a later part's node of the same name replaces the earlier)
    nodes_tab = process_table(main.get('nodes', []), keyed=True)
    v.nodes, v.node_index = [], {}
    for nid, row in nodes_tab.items():
        row = resolve_value(row, variables)
        try:
            x, y, z = float(row['posX']), float(row['posY']), float(row['posZ'])
        except (KeyError, TypeError, ValueError):
            log('node %s: bad position' % nid)
            continue
        off = row.get('nodeOffset')
        if isinstance(off, dict) and all(isinstance(off.get(a), (int, float)) for a in 'xyz'):
            x += math.copysign(1.0, x) * off['x'] if x != 0 else 0.0
            y += off['y']
            z += off['z']
        mv = row.get('nodeMove')
        if isinstance(mv, dict) and all(isinstance(mv.get(a), (int, float)) for a in 'xyz'):
            x, y, z = x + mv['x'], y + mv['y'], z + mv['z']
        groups = row.get('group', [])
        if isinstance(groups, str):
            groups = [groups] if groups else []
        n = {
            'id': nid, 'pos': (x, y, z), 'weight': num(row.get('nodeWeight'), opt_node_weight),
            'collision': row.get('collision') is not False, 'selfCollision': row.get('selfCollision') is True,
            'friction': num(row.get('frictionCoef'), 1.0), 'fixed': row.get('fixed') is True,
            'groups': [g for g in groups if isinstance(g, str) and g],
            'material': row.get('nodeMaterialName', ''), 'part': row.get('partOrigin', ''),
        }
        v.node_index[nid] = len(v.nodes)
        v.nodes.append(n)

    def ni(name):
        return v.node_index.get(str(name)) if name is not None else None

    # beams
    opt = {'beamSpring': num(resolve_value(v.options.get('beamSpring'), variables), 4300000.0),
           'beamDamp': num(resolve_value(v.options.get('beamDamp'), variables), 580.0),
           'beamDeform': num(resolve_value(v.options.get('beamDeform'), variables), 220000.0),
           'beamStrength': num(resolve_value(v.options.get('beamStrength'), variables), INF)}
    v.beams, missing = [], []
    for row in process_table(main.get('beams', [])):
        row = resolve_value(row, variables)
        a, b = ni(row.get('id1:')), ni(row.get('id2:'))
        if a is None or b is None or a == b:
            if row.get('optional') is not True:
                missing.append('%s-%s' % (row.get('id1:'), row.get('id2:')))
            continue
        bt = row.get('beamType', 0)
        bt = bt if isinstance(bt, int) and not isinstance(bt, bool) else 0
        beam = {'n': (a, b), 'type': bt}
        for k in ('beamSpring', 'beamDamp', 'beamDeform', 'beamStrength'):
            beam[k] = num(row.get(k), opt[k])
        for k in ('beamPrecompression', 'beamLongBound', 'beamShortBound', 'beamLimitSpring', 'beamLimitDamp',
                  'beamLimitDampRebound', 'beamDampRebound', 'beamDampFast', 'beamDampReboundFast',
                  'beamDampVelocitySplit', 'springExpansion', 'dampExpansion', 'deformLimit', 'deformLimitExpansion',
                  'precompressionRange', 'longBoundRange', 'shortBoundRange', 'beamLongExtent', 'transitionZone',
                  'boundZone', 'dampCutoffHz'):
            if isinstance(row.get(k), (int, float)) and not isinstance(row.get(k), bool):
                beam[k] = float(row[k])
        bg = row.get('breakGroup')
        beam['breakGroup'] = [g for g in (bg if isinstance(bg, list) else [bg]) if isinstance(g, str) and g]
        dg = row.get('deformGroup')
        beam['deformGroup'] = dg if isinstance(dg, str) else ''
        beam['deformationTriggerRatio'] = num(row.get('deformationTriggerRatio'), 0.0)
        beam['disable'] = row.get('disableMeshBreaking') is True and False
        beam['part'] = row.get('partOrigin', '')
        v.beams.append(beam)
    v.missing_beams = missing

    # collision triangles: BeamNG's skin that other vehicles' nodes collide with (NONCOLLIDABLE ones
    # are for the aerodynamics only); one with a break group goes when that group breaks
    v.triangles = []
    for row in process_table(main.get('triangles', [])):
        row = resolve_value(row, variables)
        ids = [ni(row.get(k)) for k in ('id1:', 'id2:', 'id3:')]
        if any(i is None for i in ids) or len(set(ids)) < 3:
            continue
        if str(row.get('triangleType', '')).upper() == 'NONCOLLIDABLE':
            continue
        bg = row.get('breakGroup')
        v.triangles.append({'n': tuple(ids), 'breakGroup': [g for g in (bg if isinstance(bg, list) else [bg]) if isinstance(g, str) and g]})

    # hydros (steering and the like): beams whose length follows an input
    v.hydros = []
    for row in process_table(main.get('hydros', [])):
        row = resolve_value(row, variables)
        a, b = ni(row.get('id1:')), ni(row.get('id2:'))
        if a is None or b is None or a == b:
            continue
        h = {'n': (a, b), 'input': row.get('inputSource', 'steering') or 'steering',
             'factor': num(row.get('inputFactor'), 1.0), 'inRate': num(row.get('inRate'), 2.0),
             'outRate': num(row.get('outRate'), num(row.get('inRate'), 2.0)), 'inLimit': num(row.get('inLimit'), 0.0),
             'outLimit': num(row.get('outLimit'), 2.0), 'autoCenterRate': num(row.get('autoCenterRate'), num(row.get('inRate'), 2.0)),
             'beamSpring': num(row.get('beamSpring'), opt['beamSpring']), 'beamDamp': num(row.get('beamDamp'), opt['beamDamp']),
             'beamDeform': num(row.get('beamDeform'), opt['beamDeform']), 'beamStrength': num(row.get('beamStrength'), opt['beamStrength']),
             'beamPrecompression': num(row.get('beamPrecompression'), 1.0), 'steeringWheelLock': num(row.get('steeringWheelLock'), 0.0)}
        # hydros.lua: a beam hydro's length ratio is centred on 1; "factor" (or extentFactor) sets both
        # extents (1 -/+ |factor|) and the input's direction (stage2.lua does the same for torsion hydros)
        if isinstance(row.get('inExtent'), (int, float)):
            h['inLimit'] = float(row['inExtent'])
        if isinstance(row.get('outExtent'), (int, float)):
            h['outLimit'] = float(row['outExtent'])
        fac = row.get('extentFactor', row.get('factor'))
        if isinstance(fac, (int, float)) and not isinstance(fac, bool):
            h['inLimit'], h['outLimit'] = 1.0 - abs(fac), 1.0 + abs(fac)
            h['factor'] = 1.0 if fac >= 0 else -1.0
        bg = row.get('breakGroup')
        h['breakGroup'] = [g for g in (bg if isinstance(bg, list) else [bg]) if isinstance(g, str) and g]
        v.hydros.append(h)

    # torsion bars (anti-roll bars): four nodes, an angular spring about the middle two
    v.torsionbars = []
    for row in process_table(main.get('torsionbars', [])):
        row = resolve_value(row, variables)
        ids = [ni(row.get(k)) for k in ('id1:', 'id2:', 'id3:', 'id4:')]
        if any(x is None for x in ids):
            continue
        bg = row.get('breakGroup')
        v.torsionbars.append({'n': tuple(ids), 'spring': num(row.get('spring'), 0.0), 'damp': num(row.get('damp'), 0.0),
                              'deform': num(row.get('deform'), INF), 'strength': num(row.get('strength'), INF),
                              'breakGroup': [g for g in (bg if isinstance(bg, list) else [bg]) if isinstance(g, str) and g]})

    # wheels: hub nodes and the tyre's options (no tyre nodes are generated)
    v.wheels = []
    for sec in ('pressureWheels', 'hubWheels', 'monoHubWheels'):
        for row in process_table(main.get(sec, [])):
            row = resolve_value(row, variables)
            if not row.get('name'):
                continue
            a, b = ni(row.get('node1:')), ni(row.get('node2:'))
            if a is None or b is None:
                log('wheel %s: hub node missing' % row.get('name'))
                continue
            arm = ni(row.get('nodeArm:'))
            v.wheels.append({
                'name': str(row['name']), 'section': sec, 'n1': a, 'n2': b, 'arm': arm if arm is not None else -1,
                'dir': num(row.get('wheelDir'), 1.0), 'radius': num(row.get('radius'), 0.5),
                'hubRadius': num(row.get('hubRadius'), num(row.get('radius'), 0.5) * 0.65),
                'width': num(row.get('tireWidth'), num(row.get('hubWidth'), 0.2)),
                'friction': num(row.get('frictionCoef'), 1.0), 'slidingFriction': num(row.get('slidingFrictionCoef'), num(row.get('frictionCoef'), 1.0)),
                'brakeTorque': num(row.get('brakeTorque'), 0.0), 'parkingTorque': num(row.get('parkingTorque'), 0.0),
                'pressurePSI': num(row.get('pressurePSI'), 30.0), 'hasTire': row.get('hasTire') is not False,
                'tireNodeWeight': num(row.get('nodeWeight'), 0.15), 'numRays': int(num(row.get('numRays'), 16)),
                'hubGroup': row.get('hubGroup', ''), 'group': row.get('group', ''),
                'breakGroup': [g for g in (row.get('breakGroup') if isinstance(row.get('breakGroup'), list) else [row.get('breakGroup')]) if isinstance(g, str) and g],
            })

    # flexbodies: meshes skinned onto node groups
    v.flexbodies = []
    for row in process_table(main.get('flexbodies', [])):
        row = resolve_value(row, variables)
        mesh = row.get('mesh')
        if not isinstance(mesh, str) or not mesh:
            continue
        groups = row.get('[group]:', [])
        if isinstance(groups, str):
            groups = [groups]
        fb = {'mesh': mesh, 'groups': [g for g in groups if isinstance(g, str)],
              'pos': row.get('pos'), 'rot': row.get('rot'), 'scale': row.get('scale'),
              'nodeOffset': row.get('nodeOffset'), 'nodeMove': row.get('nodeMove'),
              'ignoreNodeOffset': row.get('ignoreNodeOffset') is True, 'deformGroup': row.get('deformGroup', ''),
              'deformMaterialBase': row.get('deformMaterialBase', ''), 'deformMaterialDamaged': row.get('deformMaterialDamaged', ''),
              'deformSound': row.get('deformSound', ''), 'deformVolume': num(row.get('deformVolume'), 1.0),
              'part': row.get('partOrigin', '')}
        v.flexbodies.append(fb)

    # ref nodes: the vehicle's frame
    v.ref = {}
    for row in process_table(main.get('refNodes', [])):
        for k in ('ref:', 'back:', 'left:', 'up:', 'leftCorner:', 'rightCorner:'):
            i = ni(row.get(k))
            if i is not None:
                v.ref[k[:-1]] = i

    # camerasInternal (v93): BeamNG's inside cameras (the "dash" one is the driver's eye), each held by
    # up to six nodes of the cab
    v.cameras = []
    for row in process_table(main.get('camerasInternal', [])):
        row = resolve_value(row, variables)
        kind = row.get('type')
        try:
            pos = [float(row.get('x')), float(row.get('y')), float(row.get('z'))]
        except (TypeError, ValueError):
            continue
        ids = [ni(row.get('id%d:' % k)) for k in range(1, 7)]
        ids = [i for i in ids if i is not None]
        if isinstance(kind, str) and len(set(ids)) >= 3:
            v.cameras.append({'type': kind, 'pos': pos, 'fov': num(row.get('fov'), 65.0), 'nodes': ids})

    # props (v94): BeamNG's moving meshes (the steering wheel, the gauges' needles, the pedals, the stalks), each
    # in the frame of three nodes and turned by an electrics value (lua/vehicle/props.lua: clamp(value x
    # multiplier, min, max) + offset, times "rotation" degrees about the mesh's origin, and "translation" metres)
    v.props = []
    for row in process_table(main.get('props', [])):
        row = resolve_value(row, variables)
        ids = [ni(row.get(k)) for k in ('idRef:', 'idX:', 'idY:')]
        mesh, func = row.get('mesh'), row.get('func')
        if not isinstance(mesh, str) or not mesh or not isinstance(func, str) or any(i is None for i in ids) or len(set(ids)) < 3:
            continue

        def vec(key):
            d = row.get(key)
            return [float(d.get(a, 0) or 0) for a in 'xyz'] if isinstance(d, dict) else [0.0, 0.0, 0.0]
        v.props.append({'func': func, 'mesh': mesh, 'nodes': ids, 'rotation': vec('rotation'), 'translation': vec('translation'),
                        'baseRotation': vec('baseRotation'),
                        'min': num(row.get('min'), 0.0), 'max': num(row.get('max'), 0.0), 'offset': num(row.get('offset'), 0.0),
                        'multiplier': num(row.get('multiplier'), 1.0)})
    # the steering wheel's turn at full lock, degrees (hydros.lua: electrics.steering = -input x steeringWheelLock)
    v.steer_lock = next((h['steeringWheelLock'] for h in v.hydros if h['input'] in ('steering', 'steering_input') and h['steeringWheelLock'] > 0), 450.0)

    # rails (dict of named node polylines) and slide nodes held on them: the steering rack slides
    # between the Covet's subframe nodes this way, and nothing else keeps it from swinging
    rails = main.get('rails') if isinstance(main.get('rails'), dict) else {}
    v.rails = {}
    for name, r in rails.items():
        if not isinstance(r, dict):
            continue
        links = [ni(x) for x in (r.get('links:') or []) if isinstance(x, str)]
        if len(links) >= 2 and all(x is not None for x in links):
            v.rails[name] = {'nodes': links, 'looped': r.get('looped') is True, 'capped': r.get('capped') is not False}
    v.slidenodes = []
    for row in process_table(main.get('slidenodes', [])):
        row = resolve_value(row, variables)
        nd = ni(row.get('id:'))
        rail = v.rails.get(row.get('railName'))
        if nd is None or rail is None or nd in rail['nodes']:
            continue
        v.slidenodes.append({'node': nd, 'rail': rail['nodes'], 'looped': rail['looped'], 'capped': rail['capped'],
                             'attached': row.get('attached') is not False, 'tolerance': num(row.get('tolerance'), 0.0),
                             'spring': num(row.get('spring'), opt['beamSpring']), 'strength': num(row.get('strength'), INF)})

    # powertrain: device rows plus the sections named after devices
    v.powertrain = []
    for row in process_table(main.get('powertrain', [])):
        row = resolve_value(row, variables)
        if row.get('name'):
            v.powertrain.append(row)
    v.sections = {k: resolve_value(x, variables) for k, x in main.items() if isinstance(x, dict)}
    v.info = main.get('information', {})
    return v
