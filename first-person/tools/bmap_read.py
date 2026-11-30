"""Reads a BeamNG mesh map (.bmap: tools/beam_level.py writes it, native/bmap.h reads it in the game)
with the game's checks: every count, size and index against the file. tools/tdmod_pack.py validates a
map mod's map/level.bmap with it; tools/test_beam_level.py reads the converter's output with it.

    bmap_read.py level.bmap      prints what the file holds"""
import struct
import sys

import numpy as np

VERSION = 1
ETC2 = {0x9274: 8, 0x9275: 8, 0x9279: 16}  # GL_COMPRESSED_RGB8_ETC2, _SRGB8_ETC2, _SRGB8_ALPHA8_ETC2_EAC: bytes a block
NO_MESH = 0xFFFFFFFF
INST_COLLIDE = 1  # instance flag: collides with its shape's SCL1 triangles (native/bmap.h kInstCollide)
VERT = np.dtype([('p', '<f4', 3), ('n', '<i2', 4), ('uv', '<f4', 2)])
LIMITS = dict(tex=4096, tex_size=8192, levels=14, mat=8192, mesh=65536, vert=1 << 24, idx=3 << 24, sub=4096, shape=65536,
              lod=16, inst=1 << 20, spawn=64, terrain=8192, ter_mat=255, tri=1 << 24, cells=1 << 24)


class BmapError(ValueError):
    pass


class Cur:
    def __init__(self, b, what):
        self.b, self.at, self.what = b, 0, what

    def take(self, n):
        if n < 0 or self.at + n > len(self.b):
            raise BmapError('%s runs past its section' % self.what)
        s = self.b[self.at:self.at + n]
        self.at += n
        return s

    def u32(self, n=1):
        v = struct.unpack('<%dI' % n, self.take(4 * n))
        return v[0] if n == 1 else v

    def f32(self, n=1):
        v = struct.unpack('<%df' % n, self.take(4 * n))
        return v[0] if n == 1 else v

    def arr(self, dtype, count):
        dt = np.dtype(dtype)
        return np.frombuffer(self.take(dt.itemsize * count), dtype=dt, count=count)

    def pad4(self):
        self.take(-self.at % 4)


def _finite(a, what):
    a = np.asarray(a, dtype=np.float64)
    if a.size and (not np.isfinite(a).all() or np.abs(a).max() > 1e7):
        raise BmapError('%s is not a number' % what)


def read(data):
    """The map as a dict of numpy arrays and lists; BmapError says what is wrong."""
    b = bytes(data)
    if len(b) < 16 or b[:4] != b'BMAP':
        raise BmapError('not a BeamNG mesh map (.bmap)')
    ver = struct.unpack_from('<I', b, 4)[0]
    if ver != VERSION:
        raise BmapError('unknown .bmap version %d' % ver)
    secs, at = {}, 8
    while True:
        if len(b) - at < 8:
            raise BmapError('the file ends without END1')
        tag = b[at:at + 4].decode('latin-1')
        ln = struct.unpack_from('<I', b, at + 4)[0]
        at += 8
        if ln % 4 or ln > len(b) - at:
            raise BmapError('a section runs past the end of the file')
        if tag == 'END1':
            break
        if tag in secs:
            raise BmapError('a section is there twice')
        secs[tag] = b[at:at + ln]
        at += ln
    for t in ('HDR1', 'TEX1', 'MAT1', 'MSH1', 'SHP1', 'INS1', 'COL1'):
        if t not in secs:
            raise BmapError('a section is missing (%s)' % t)
    out = {}
    c = Cur(secs['HDR1'], 'HDR1')
    hdr = c.f32(7)
    ns = c.u32()
    _finite(hdr, 'HDR1')
    if ns > LIMITS['spawn']:
        raise BmapError('HDR1 is damaged')
    spawns = []
    for _ in range(ns):
        pos = c.f32(4)
        name = c.take(32).split(b'\0')[0].decode('ascii', 'replace')
        _finite(pos, 'a spawn point')
        spawns.append((name, pos[:3], pos[3]))
    default = c.u32()
    out.update(lo=hdr[:3], hi=hdr[3:6], lowest=hdr[6], spawns=spawns, default=default if default < ns else 0)
    c = Cur(secs['TEX1'], 'TEX1')
    tex = []
    for i in range(c.u32()):
        if i >= LIMITS['tex']:
            raise BmapError('TEX1 is damaged')
        w, h, fmt, lv = c.u32(4)
        if not (0 < w <= LIMITS['tex_size'] and 0 < h <= LIMITS['tex_size'] and fmt in ETC2 and 0 < lv <= LIMITS['levels']):
            raise BmapError('a texture is damaged (%d)' % i)
        levels = []
        for l in range(lv):
            lw, lh = w >> l, h >> l
            if not lw and not lh:
                raise BmapError('a texture has too many levels (%d)' % i)
            sz = c.u32()
            if sz != ((max(lw, 1) + 3) // 4) * ((max(lh, 1) + 3) // 4) * ETC2[fmt]:
                raise BmapError('a texture level has the wrong size (%d)' % i)
            levels.append(c.take(sz))
            c.pad4()
        tex.append((w, h, fmt, levels))
    out['textures'] = tex
    c = Cur(secs['MAT1'], 'MAT1')
    nm = c.u32()
    if nm > LIMITS['mat']:
        raise BmapError('MAT1 is damaged')
    mats = c.arr([('tex', '<i4'), ('flags', '<u4'), ('colour', '<f4', 4), ('base', '<f4', 4)], nm)
    if nm and ((mats['tex'] < -1).any() or (mats['tex'] >= len(tex)).any()):
        raise BmapError('a material names a texture that is not there')
    _finite(mats['colour'], 'a material')
    out['materials'] = mats
    c = Cur(secs['MSH1'], 'MSH1')
    meshes = []
    for i in range(c.u32()):
        if i >= LIMITS['mesh']:
            raise BmapError('MSH1 is damaged')
        nv, ni, nsub = c.u32(3)
        centre_r = c.f32(4)
        if nv > LIMITS['vert'] or ni > LIMITS['idx'] or ni % 3 or nsub > LIMITS['sub']:
            raise BmapError('a mesh is damaged (%d)' % i)
        v = c.arr(VERT, nv)
        idx = c.arr('<u4', ni)
        subs = c.arr('<u4', nsub * 3).reshape(-1, 3)
        _finite(v['p'], 'a mesh vertex')
        _finite(v['uv'], 'a mesh vertex')
        if ni and idx.max() >= nv:
            raise BmapError('a mesh index is out of range (%d)' % i)
        for mat, first, count in subs:
            if mat >= nm or first % 3 or count % 3 or first + count > ni:
                raise BmapError('a submesh is out of range (%d)' % i)
        meshes.append(dict(v=v, idx=idx, subs=subs, centre=centre_r[:3], r=centre_r[3]))
    out['meshes'] = meshes
    c = Cur(secs['SHP1'], 'SHP1')
    shapes = []
    for i in range(c.u32()):
        if i >= LIMITS['shape']:
            raise BmapError('SHP1 is damaged')
        nl = c.u32()
        r = c.f32()
        if not 0 < nl <= LIMITS['lod']:
            raise BmapError('a shape is damaged (%d)' % i)
        lods = [(c.f32(), c.u32()) for _ in range(nl)]
        sizes = [s for s, _ in lods]
        if any(m != NO_MESH and m >= len(meshes) for _, m in lods) or sizes != sorted(sizes, reverse=True) or min(sizes) < 0:
            raise BmapError("a shape's detail level is damaged (%d)" % i)
        shapes.append((lods, r))
    out['shapes'] = shapes
    c = Cur(secs['INS1'], 'INS1')
    ni = c.u32()
    if ni > LIMITS['inst']:
        raise BmapError('INS1 is damaged')
    inst = c.arr([('shape', '<u4'), ('flags', '<u4'), ('m', '<f4', (3, 4)), ('lo', '<f4', 3), ('hi', '<f4', 3)], ni)
    if ni and (inst['shape'] >= len(shapes)).any():
        raise BmapError('an instance names a shape that is not there')
    _finite(inst['m'], 'an instance')
    if ni and (inst['flags'] & ~np.uint32(INST_COLLIDE)).any():
        raise BmapError("an instance's flags are not understood")
    out['instances'] = inst
    # SCL1: the collision meshes of the shapes the INST_COLLIDE instances collide with (shape-local)
    scl = {}
    if 'SCL1' in secs:
        c = Cur(secs['SCL1'], 'SCL1')
        ns = c.u32()
        if ns > len(shapes):
            raise BmapError('SCL1 is damaged')
        total = 0
        for _ in range(ns):
            si, nt = c.u32(), c.u32()
            if si >= len(shapes) or si in scl or not nt or nt > LIMITS['tri']:
                raise BmapError('SCL1 is damaged')
            total += nt
            if total > LIMITS['tri']:
                raise BmapError('SCL1 is damaged')
            t = c.arr('<f4', nt * 9).reshape(nt, 9)
            _finite(t, 'a collision triangle')
            scl[si] = t
    if ni:
        coll = (inst['flags'] & INST_COLLIDE) != 0
        if coll.any() and any(int(s) not in scl for s in np.unique(inst['shape'][coll])):
            raise BmapError('an instance collides with a shape without SCL1 triangles')
    out['shape_collision'] = scl
    out['terrain'] = None
    if 'TER1' in secs:
        c = Cur(secs['TER1'], 'TER1')
        n = c.u32()
        sq = c.f32()
        org = c.f32(3)
        hmin, hscale = c.f32(2)
        if not 2 <= n <= LIMITS['terrain'] or not sq > 0.01:
            raise BmapError('TER1 is damaged')
        h = c.arr('<u2', n * n).reshape(n, n)
        c.pad4()
        layer = c.arr('u1', n * n).reshape(n, n)
        c.pad4()
        nt = c.u32()
        if nt > LIMITS['ter_mat']:
            raise BmapError('TER1 is damaged')
        tm = c.arr([('diffuse', '<i4'), ('detail', '<i4'), ('v', '<f4', 8)], nt)
        if nt and ((tm['diffuse'] < -1).any() or (tm['diffuse'] >= len(tex)).any() or (tm['detail'] < -1).any() or (tm['detail'] >= len(tex)).any()):
            raise BmapError('a terrain material names a texture that is not there')
        out['terrain'] = dict(n=n, sq=sq, org=org, hmin=hmin, hscale=hscale, h=h, layer=layer, materials=tm)
    c = Cur(secs['COL1'], 'COL1')
    nl = c.u32()
    if nl > LIMITS['tri']:
        raise BmapError('COL1 is damaged')
    large = c.arr('<f4', nl * 9).reshape(-1, 3, 3)
    nt = c.u32()
    if nt > LIMITS['tri']:
        raise BmapError('COL1 is damaged')
    tris = c.arr('<f4', nt * 9).reshape(-1, 3, 3)
    ox, oz, cell = c.f32(3)
    dx, dz = c.u32(2)
    if not (cell >= 0.5 and 0 < dx <= 65536 and 0 < dz <= 65536 and dx * dz <= LIMITS['cells']):
        raise BmapError("COL1's grid is damaged")
    start = c.arr('<u4', dx * dz + 1)
    if start[0] != 0 or (np.diff(start.astype(np.int64)) < 0).any():
        raise BmapError("COL1's grid is damaged")
    lst = c.arr('<u4', int(start[-1]))
    if len(lst) and lst.max() >= nt:
        raise BmapError("COL1's grid names a triangle that is not there")
    _finite(large, 'a collision triangle')
    _finite(tris, 'a collision triangle')
    out['collision'] = dict(large=large, tris=tris, org=(ox, oz), cell=cell, dims=(dx, dz), start=start, list=lst)
    return out


def summary(m):
    t = m['terrain']
    lod0 = sum(len(m['meshes'][m['shapes'][s][0][0][1]]['idx']) // 3 for s in m['instances']['shape'] if m['shapes'][s][0][0][1] != NO_MESH)
    ncol = int(((m['instances']['flags'] & INST_COLLIDE) != 0).sum()) if len(m['instances']) else 0
    return ('%d textures, %d materials, %d meshes, %d shapes, %d instances, %d triangles at full detail, terrain %s, %d + %d collision triangles, '
            '%d instances colliding through %d shapes (%d triangles), %d spawns'
            % (len(m['textures']), len(m['materials']), len(m['meshes']), len(m['shapes']), len(m['instances']), lod0,
               ('%d x %d at %.1f m' % (t['n'], t['n'], t['sq'])) if t else 'none', len(m['collision']['large']), len(m['collision']['tris']),
               ncol, len(m['shape_collision']), sum(len(v) for v in m['shape_collision'].values()), len(m['spawns'])))


if __name__ == '__main__':
    for path in sys.argv[1:]:
        try:
            print('%s: %s' % (path, summary(read(open(path, 'rb').read()))))
        except BmapError as e:
            print('%s: %s' % (path, e))
            sys.exit(1)
