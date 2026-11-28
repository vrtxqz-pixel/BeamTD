"""Minimal DEX reader/writer and Dalvik assembler for the picker bridge.

Generalised from the v4.2 skill's scripts/v4.2/build_picker_dex.py, which
produced the bridge in classes.dex. parse() turns a DEX into symbolic form
(every string/type/field/method index in code becomes the referenced value),
build() writes it back with the same layout the v4.2 builder used: fresh,
sorted id tables, everything re-indexed, SHA-1 and Adler-32 recomputed.
parse(x) -> build() reproduces the v4.2 classes.dex byte for byte.

Only what that DEX contains is supported: no annotations, static values,
debug info or call sites. parse() refuses anything else instead of dropping it.
"""
import hashlib
import struct
import zlib

NO_INDEX = 0xffffffff
KNOWN_MAP = {0x0000, 0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006,
             0x1000, 0x1001, 0x2000, 0x2001, 0x2002}

WIDTH = {i: 1 for i in range(256)}
for _op in [2, 5, 8, 0x13, 0x15, 0x16, 0x19, 0x1a, 0x1c, 0x1f, 0x20, 0x22, 0x23, 0x29,
            *range(0x2d, 0x3e), *range(0x44, 0x6e), *range(0x90, 0xb0), *range(0xd0, 0xe3)]:
    WIDTH[_op] = 2
for _op in [3, 6, 9, 0x14, 0x17, 0x1b, 0x24, 0x25, 0x26, 0x2a, 0x2b, 0x2c,
            *range(0x6e, 0x73), *range(0x74, 0x79)]:
    WIDTH[_op] = 3
WIDTH[0x18] = 5
UNSUPPORTED = {0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x73, 0x79, 0x7a, *range(0xe3, 0x100)}


def ref_kind(op):
    """Which id table the instruction at opcode `op` indexes, or None."""
    if op in (0x1a, 0x1b):
        return 's'
    if op in (0x1c, 0x1f, 0x20, 0x22, 0x23, 0x24, 0x25):
        return 't'
    if 0x52 <= op <= 0x6d:
        return 'f'
    if 0x6e <= op <= 0x72 or 0x74 <= op <= 0x78:
        return 'm'
    return None


def insn_width(w, p):
    """Code units of the instruction (or payload) at w[p]."""
    v = w[p]
    if v == 0x0100:  # packed-switch payload
        return 4 + 2 * w[p + 1]
    if v == 0x0200:  # sparse-switch payload
        return 2 + 4 * w[p + 1]
    if v == 0x0300:  # fill-array-data payload
        n = w[p + 2] | (w[p + 3] << 16)
        return 4 + (n * w[p + 1] + 1) // 2
    op = v & 255
    if op in UNSUPPORTED:
        raise ValueError('unsupported opcode %#x at %d' % (op, p))
    return WIDTH[op]


def uleb(b, o):
    n = s = 0
    while True:
        c = b[o]
        o += 1
        n |= (c & 127) << s
        s += 7
        if c < 128:
            return n, o


def sleb(b, o):
    n = s = 0
    while True:
        c = b[o]
        o += 1
        n |= (c & 127) << s
        s += 7
        if c < 128:
            return (n - (1 << s) if c & 64 else n), o


def U(n):
    out = bytearray()
    while n >= 128:
        out.append((n & 127) | 128)
        n >>= 7
    out.append(n)
    return bytes(out)


def S(n):
    out = bytearray()
    while True:
        c = n & 127
        n >>= 7
        done = (n == 0 and not c & 64) or (n == -1 and c & 64)
        out.append(c if done else c | 128)
        if done:
            return bytes(out)


def mutf8_decode(raw):
    units, i = [], 0
    while i < len(raw):
        c = raw[i]
        if c < 0x80:
            units.append(c)
            i += 1
        elif c >> 5 == 6:
            units.append(((c & 31) << 6) | (raw[i + 1] & 63))
            i += 2
        else:
            units.append(((c & 15) << 12) | ((raw[i + 1] & 63) << 6) | (raw[i + 2] & 63))
            i += 3
    return b''.join(struct.pack('>H', u) for u in units).decode('utf-16-be', 'surrogatepass')


def mutf8_encode(s):
    out = bytearray()
    units = s.encode('utf-16-be', 'surrogatepass')
    for j in range(0, len(units), 2):
        u = (units[j] << 8) | units[j + 1]
        if 0 < u < 0x80:
            out.append(u)
        elif u < 0x800:
            out += bytes([0xc0 | (u >> 6), 0x80 | (u & 63)])
        else:
            out += bytes([0xe0 | (u >> 12), 0x80 | ((u >> 6) & 63), 0x80 | (u & 63)])
    return len(units) // 2, bytes(out)


def shorty(ret, args):
    return ''.join('L' if t[0] in 'L[' else t for t in (ret, *args))


class Code:
    """A code item: words with symbolic references and symbolic try blocks.

    refs: [(word position, 's'|'t'|'f'|'m', value)]; a 's' ref of
    const-string/jumbo spans two words. tries: [(start, count,
    [(exception type, handler address)], catch-all address or None)].
    """

    def __init__(self, regs, ins, outs, words, refs, tries):
        self.regs, self.ins, self.outs = regs, ins, outs
        self.words, self.refs, self.tries = list(words), list(refs), list(tries)

    def symbolic(self):
        w = list(self.words)
        for p, kind, x in self.refs:
            w[p] = (kind, x)
            if (self.words[p - 1] & 255) == 0x1b:
                w[p + 1] = None
        return self.regs, self.ins, self.outs, w, self.tries


class Dex:
    def __init__(self):
        self.strings, self.types, self.protos, self.fields, self.methods = [], [], [], [], []
        self.classes = []  # dicts: name flags super interfaces static instance direct virtual
        self.codes = {}    # method key -> Code

    def cls(self, name):
        return next(c for c in self.classes if c['name'] == name)

    def code(self, owner, name):
        hits = [k for k in self.codes if k[0] == owner and k[1] == name]
        if len(hits) != 1:
            raise KeyError('%s.%s: %d code items' % (owner, name, len(hits)))
        return hits[0]


def parse(b):
    b = bytes(b)
    u = lambda o: struct.unpack_from('<I', b, o)[0]
    if b[:4] != b'dex\n' or u(40) != 0x12345678 or u(32) != len(b):
        raise ValueError('not a little-endian DEX file')
    if u(44) or u(48):
        raise ValueError('linked DEX files are not supported')
    m = u(52)
    for j in range(u(m)):
        t = struct.unpack_from('<H', b, m + 4 + 12 * j)[0]
        if t not in KNOWN_MAP:
            raise ValueError('DEX has map item %#06x that this rewriter would drop' % t)
    d = Dex()
    for i in range(u(56)):
        p = u(u(60) + 4 * i)
        n, p = uleb(b, p)
        s = mutf8_decode(b[p:b.index(0, p)])
        if len(s.encode('utf-16-le', 'surrogatepass')) // 2 != n:
            raise ValueError('bad string length')
        d.strings.append(s)
    ss = d.strings
    d.types = [ss[u(u(68) + 4 * i)] for i in range(u(64))]
    ts = d.types

    def tlist(off):
        return tuple(ts[struct.unpack_from('<H', b, off + 4 + 2 * j)[0]] for j in range(u(off))) if off else ()

    for i in range(u(72)):
        sh, re, po = struct.unpack_from('<III', b, u(76) + 12 * i)
        d.protos.append((ts[re], tlist(po)))
    for i in range(u(80)):
        c, t, n = struct.unpack_from('<HHI', b, u(84) + 8 * i)
        d.fields.append((ts[c], ss[n], ts[t]))
    for i in range(u(88)):
        c, p, n = struct.unpack_from('<HHI', b, u(92) + 8 * i)
        d.methods.append((ts[c], ss[n], *d.protos[p]))
    tables = {'s': ss, 't': ts, 'f': d.fields, 'm': d.methods}
    for ci in range(u(96)):
        cl, flags, sup, it, src, ann, cd, sv = struct.unpack_from('<8I', b, u(100) + 32 * ci)
        if ann or sv or src != NO_INDEX:
            raise ValueError('class %s has annotations/static values/source file' % ts[cl])
        c = {'name': ts[cl], 'flags': flags, 'super': ts[sup] if sup != NO_INDEX else None,
             'interfaces': tlist(it), 'static': [], 'instance': [], 'direct': [], 'virtual': []}
        d.classes.append(c)
        if not cd:
            continue
        p, counts = cd, []
        for _ in range(4):
            n, p = uleb(b, p)
            counts.append(n)
        for cat, n in zip(['static', 'instance'], counts[:2]):
            idx = 0
            for _ in range(n):
                delta, p = uleb(b, p)
                idx += delta
                fl, p = uleb(b, p)
                c[cat].append((d.fields[idx], fl))
        for cat, n in zip(['direct', 'virtual'], counts[2:]):
            idx = 0
            for _ in range(n):
                delta, p = uleb(b, p)
                idx += delta
                fl, p = uleb(b, p)
                co, p = uleb(b, p)
                key = d.methods[idx]
                c[cat].append((key, fl))
                if co:
                    d.codes[key] = _parse_code(b, co, ts, tables)
    return d


def _parse_code(b, co, ts, tables):
    regs, ins, outs, ntry, debug, ln = struct.unpack_from('<HHHHII', b, co)
    if debug:
        raise ValueError('debug info is not supported')
    words = list(struct.unpack_from('<%dH' % ln, b, co + 16))
    refs, p = [], 0
    while p < ln:
        kind = None if words[p] in (0x0100, 0x0200, 0x0300) else ref_kind(words[p] & 255)
        if kind:
            ix = words[p + 1] | (words[p + 2] << 16) if (words[p] & 255) == 0x1b else words[p + 1]
            refs.append((p + 1, kind, tables[kind][ix]))
        p += insn_width(words, p)
    if p != ln:
        raise ValueError('instruction stream overruns its code item')
    tries = []
    if ntry:
        tp = co + 16 + ln * 2 + (2 if ln % 2 else 0)
        hs = tp + ntry * 8
        for j in range(ntry):
            st, cnt, hoff = struct.unpack_from('<IHH', b, tp + j * 8)
            q = hs + hoff
            num, q = sleb(b, q)
            pairs = []
            for _ in range(abs(num)):
                ty, q = uleb(b, q)
                addr, q = uleb(b, q)
                pairs.append((ts[ty], addr))
            ca = None
            if num <= 0:
                ca, q = uleb(b, q)
            tries.append((st, cnt, pairs, ca))
    return Code(regs, ins, outs, words, refs, tries)


def build(d):
    """Writes `d` as a DEX 035 file in the v4.2 builder's layout."""
    STR, TYPES, PROTOS = set(d.strings), set(d.types), set(d.protos)
    FIELDS, METHODS = set(d.fields), set(d.methods)
    for c in d.classes:
        TYPES.update([c['name'], *c['interfaces']] + ([c['super']] if c['super'] else []))
        for cat in ('static', 'instance'):
            FIELDS.update(f for f, _ in c[cat])
        for cat in ('direct', 'virtual'):
            METHODS.update(m for m, _ in c[cat])
    for code in d.codes.values():
        for _, kind, x in code.refs:
            {'s': STR, 't': TYPES, 'f': FIELDS, 'm': METHODS}[kind].add(x)
        for _, _, pairs, _ in code.tries:
            TYPES.update(t for t, _ in pairs)
    for owner, name, typ in FIELDS:
        TYPES.update([owner, typ])
        STR.add(name)
    for owner, name, ret, args in METHODS:
        TYPES.update([owner, ret, *args])
        STR.add(name)
        PROTOS.add((ret, tuple(args)))
    for ret, args in PROTOS:
        TYPES.update([ret, *args])
    STR.update(TYPES)
    for ret, args in PROTOS:
        STR.add(shorty(ret, args))

    strings = sorted(STR, key=lambda s: s.encode('utf-16-be', 'surrogatepass'))
    si = {s: i for i, s in enumerate(strings)}
    types = sorted(TYPES, key=lambda t: si[t])
    ti = {t: i for i, t in enumerate(types)}
    protos = sorted(PROTOS, key=lambda p: (ti[p[0]], tuple(ti[x] for x in p[1])))
    pi = {p: i for i, p in enumerate(protos)}
    fields = sorted(FIELDS, key=lambda f: (ti[f[0]], si[f[1]], ti[f[2]]))
    fi = {f: i for i, f in enumerate(fields)}
    methods = sorted(METHODS, key=lambda m: (ti[m[0]], si[m[1]], pi[(m[2], m[3])]))
    mi = {m: i for i, m in enumerate(methods)}
    idx = {'s': si, 't': ti, 'f': fi, 'm': mi}
    if max(len(types), len(protos), len(fields), len(methods)) > 65536:
        raise ValueError('id table over 65536 entries')

    codes = {}
    for key, c in d.codes.items():
        w = list(c.words)
        for p, kind, x in c.refs:
            n = idx[kind][x]
            if (w[p - 1] & 255) == 0x1b:
                w[p], w[p + 1] = n & 65535, n >> 16
            elif n > 65535:
                raise ValueError('index %d does not fit a 16-bit operand' % n)
            else:
                w[p] = n
        codes[key] = (c.regs, c.ins, c.outs, w, c.tries)

    classes = sorted(d.classes, key=lambda c: ti[c['name']])
    nstr, nt, np_, nf, nm, nc = map(len, [strings, types, protos, fields, methods, classes])
    so = 112
    to = so + 4 * nstr
    po = to + 4 * nt
    fo = po + 12 * np_
    mo = fo + 8 * nf
    co = mo + 8 * nm
    dataoff = (co + 32 * nc + 3) & ~3
    out = bytearray(dataoff)
    sections = []

    def align():
        out.extend(b'\0' * ((-len(out)) % 4))

    tlists = {p[1] for p in protos if p[1]} | {c['interfaces'] for c in classes if c['interfaces']}
    tl = {}
    if tlists:
        align()
        start = len(out)
        for args in sorted(tlists):
            align()
            tl[args] = len(out)
            out.extend(struct.pack('<I', len(args)))
            out.extend(struct.pack('<%dH' % len(args), *(ti[x] for x in args)))
        sections.append((0x1001, len(tlists), start))
    code_offsets = {}
    align()
    start = len(out)
    for key in sorted(codes, key=lambda k: mi[k]):
        regs, ins, outs, w, tr = codes[key]
        align()
        code_offsets[key] = len(out)
        out.extend(struct.pack('<HHHHII', regs, ins, outs, len(tr), 0, len(w)))
        out.extend(struct.pack('<%dH' % len(w), *w))
        if tr:
            if len(w) % 2:
                out.extend(b'\0\0')
            handlers = bytearray(U(len(tr)))
            offs = []
            for st, cnt, pairs, ca in tr:
                offs.append(len(handlers))
                handlers.extend(S(len(pairs) if ca is None else -len(pairs)))
                for ty, addr in pairs:
                    handlers.extend(U(ti[ty]) + U(addr))
                if ca is not None:
                    handlers.extend(U(ca))
            for (st, cnt, pa, ca), off in zip(tr, offs):
                out.extend(struct.pack('<IHH', st, cnt, off))
            out.extend(handlers)
    if codes:
        sections.append((0x2001, len(codes), start))
    class_offsets = {}
    start = len(out)
    for c in classes:
        class_offsets[c['name']] = len(out)
        for cat in ['static', 'instance', 'direct', 'virtual']:
            out.extend(U(len(c[cat])))
        for cat in ['static', 'instance']:
            prev = 0
            for f, fl in sorted(c[cat], key=lambda p: fi[p[0]]):
                ix = fi[f]
                out.extend(U(ix - prev) + U(fl))
                prev = ix
        for cat in ['direct', 'virtual']:
            prev = 0
            for m, fl in sorted(c[cat], key=lambda p: mi[p[0]]):
                ix = mi[m]
                out.extend(U(ix - prev) + U(fl) + U(code_offsets.get(m, 0)))
                prev = ix
    sections.append((0x2000, len(classes), start))
    stro = []
    start = len(out)
    for s in strings:
        n, raw = mutf8_encode(s)
        stro.append(len(out))
        out.extend(U(n) + raw + b'\0')
    sections.append((0x2002, len(strings), start))
    align()
    mapoff = len(out)
    items = [(0, 1, 0), (1, nstr, so), (2, nt, to), (3, np_, po), (4, nf, fo), (5, nm, mo),
             (6, nc, co), *sections, (0x1000, 1, mapoff)]
    items.sort(key=lambda v: v[2])
    out.extend(struct.pack('<I', len(items)))
    for typ, n, off in items:
        out.extend(struct.pack('<HHII', typ, 0, n, off))
    for i, o in enumerate(stro):
        struct.pack_into('<I', out, so + 4 * i, o)
    for i, t in enumerate(types):
        struct.pack_into('<I', out, to + 4 * i, si[t])
    for i, (ret, args) in enumerate(protos):
        struct.pack_into('<III', out, po + 12 * i, si[shorty(ret, args)], ti[ret], tl.get(args, 0))
    for i, (owner, name, t) in enumerate(fields):
        struct.pack_into('<HHI', out, fo + 8 * i, ti[owner], ti[t], si[name])
    for i, (owner, name, ret, args) in enumerate(methods):
        struct.pack_into('<HHI', out, mo + 8 * i, ti[owner], pi[(ret, args)], si[name])
    for i, c in enumerate(classes):
        sup = ti[c['super']] if c['super'] else NO_INDEX
        struct.pack_into('<8I', out, co + 32 * i, ti[c['name']], c['flags'], sup,
                         tl.get(c['interfaces'], 0), NO_INDEX, 0, class_offsets[c['name']], 0)
    out[:8] = b'dex\n035\0'
    struct.pack_into('<20I', out, 32, len(out), 112, 0x12345678, 0, 0, mapoff, nstr, so, nt, to,
                     np_, po, nf, fo, nm, mo, nc, co, len(out) - dataoff, dataoff)
    out[12:32] = hashlib.sha1(out[32:]).digest()
    struct.pack_into('<I', out, 8, zlib.adler32(bytes(out[12:])) & 0xffffffff)
    return bytes(out)


class Asm:
    """Dalvik assembler with labels (adapted from the v4.2 builder's Code)."""

    def __init__(self, regs, ins):
        self.regs, self.ins = regs, ins
        self.words, self.labels, self.fix, self.refs, self.tries, self.outs = [], {}, [], [], [], 0

    def e(self, *v):
        self.words.extend(v)
        return self

    def label(self, n):
        assert n not in self.labels, n
        self.labels[n] = len(self.words)
        return self

    def ref(self, kind, x, op):
        self.e(op)
        self.refs.append((len(self.words), kind, x))
        return self.e(0)

    def string(self, r, s):
        return self.ref('s', s, 0x1a | (r << 8))

    def new(self, r, t):
        return self.ref('t', t, 0x22 | (r << 8))

    def new_array(self, a, size, t):
        assert a < 16 and size < 16
        return self.ref('t', t, 0x23 | (a << 8) | (size << 12))

    def const(self, r, n):
        if -32768 <= n <= 32767:
            return self.e(0x13 | (r << 8), n & 65535)
        return self.e(0x14 | (r << 8), n & 65535, (n >> 16) & 65535)

    def const_wide(self, r, n):
        if -32768 <= n <= 32767:
            return self.e(0x16 | (r << 8), n & 65535)  # const-wide/16
        assert -2 ** 31 <= n < 2 ** 31
        return self.e(0x17 | (r << 8), n & 65535, (n >> 16) & 65535)  # const-wide/32

    def mv(self, a, b, obj=False):
        assert a < 16 and b < 16
        return self.e((7 if obj else 1) | (a << 8) | (b << 12))

    def result(self, r, obj=False, wide=False):
        return self.e((0xc if obj else 0xb if wide else 0xa) | (r << 8))

    def move_exception(self, r):
        return self.e(0xd | (r << 8))

    def ret(self):
        return self.e(0xe)

    def get(self, d, o, f):
        assert d < 16 and o < 16
        return self.ref('f', f, 0x54 | (d << 8) | (o << 12))  # iget-object

    def binop2(self, op, a, b):
        """12x binop/2addr, e.g. 0xb0 add-int, 0xbb add-long, 0xc4 shr-long."""
        assert a < 16 and b < 16
        return self.e(op | (a << 8) | (b << 12))

    def cmp_long(self, a, b, c):
        return self.e(0x31 | (a << 8), b | (c << 8))

    def call(self, kind, method, regs):
        assert len(regs) <= 5 and all(r < 16 for r in regs), (method, regs)
        words = len(method[3]) + sum(t in ('J', 'D') for t in method[3]) + (kind != 'static')
        assert words == len(regs), (method, regs)
        self.outs = max(self.outs, len(regs))
        op = {'virtual': 0x6e, 'super': 0x6f, 'direct': 0x70, 'static': 0x71, 'interface': 0x72}[kind]
        rs = list(regs) + [0] * 5
        self.e(op | (len(regs) << 12) | ((rs[4] if len(regs) == 5 else 0) << 8))
        self.refs.append((len(self.words), 'm', method))
        return self.e(0, rs[0] | (rs[1] << 4) | (rs[2] << 8) | (rs[3] << 12))

    def go(self, label):
        p = len(self.words)
        self.e(0x29, 0)  # goto/16
        self.fix.append((p, p + 1, label))
        return self

    def cond(self, op, a, label, b=None):
        p = len(self.words)
        ops = {'eqz': 0x38, 'nez': 0x39, 'ltz': 0x3a, 'gez': 0x3b, 'gtz': 0x3c, 'lez': 0x3d,
               'eq': 0x32, 'ne': 0x33, 'lt': 0x34, 'ge': 0x35, 'gt': 0x36, 'le': 0x37}
        if b is None:
            self.e(ops[op] | (a << 8), 0)
        else:
            assert a < 16 and b < 16
            self.e(ops[op] | (a << 8) | (b << 12), 0)
        self.fix.append((p, p + 1, label))
        return self

    def throw_reg(self, r):
        return self.e(0x27 | (r << 8))

    def catch(self, start, end, handler, typ='Ljava/lang/Exception;'):
        self.tries.append((start, end, handler, typ))
        return self

    def code(self):
        w = list(self.words)
        for st, p, l in self.fix:
            w[p] = (self.labels[l] - st) & 65535
        tries = [(self.labels[st], self.labels[en] - self.labels[st], [(typ, self.labels[ha])], None)
                 for st, en, ha, typ in self.tries]
        for (a, n, _, _), (b, _, _, _) in zip(tries, tries[1:]):
            assert n > 0 and a + n <= b, 'try blocks must be sorted and disjoint'
        return Code(self.regs, self.ins, self.outs, w, self.refs, tries)
