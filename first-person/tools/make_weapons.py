#!/usr/bin/env python3
"""Author the six first-person weapon models.

Writes MagicaVoxel .vox files (assets/vox/tool/<name>.vox, replacing the identical
placeholders the APK ships), weapon-bar icons (assets/ui/fp/<name>-icon.png), and
native/weapons_gen.h, which the shim draws in 3D in front of the camera.
Model axes: x right, y up, z forward along the barrel.
Usage: make_weapons.py <out-assets-dir> <out-header>"""
import math, os, struct, sys
import numpy as np
from PIL import Image, ImageDraw

C = {
    'wood': (122, 74, 40), 'wood_d': (92, 54, 30), 'steel': (70, 72, 78), 'steel_d': (42, 43, 48),
    'steel_l': (128, 132, 140), 'grip': (30, 30, 32), 'red': (176, 36, 30), 'yellow': (214, 172, 40),
    'olive': (78, 92, 52), 'olive_d': (56, 66, 38), 'tape': (150, 146, 136), 'brass': (190, 150, 70),
    'black': (24, 24, 26), 'green': (60, 200, 80),
}


def model(size):
    return np.zeros(size, dtype=object)


def box(m, x0, x1, y0, y1, z0, z1, col):
    m[x0:x1, y0:y1, z0:z1] = col


def cyl(m, cx, cy, r, z0, z1, col):
    for x in range(m.shape[0]):
        for y in range(m.shape[1]):
            if (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 <= r * r:
                m[x, y, z0:z1] = col


def shotgun():
    m = model((7, 12, 64))
    box(m, 2, 5, 1, 7, 0, 14, 'wood')            # stock
    box(m, 2, 5, 3, 7, 14, 18, 'wood_d')         # wrist
    box(m, 1, 6, 4, 9, 18, 30, 'steel_d')        # receiver
    box(m, 3, 4, 1, 4, 20, 23, 'grip')           # trigger
    box(m, 2, 5, 2, 4, 19, 26, 'steel')          # guard
    box(m, 2, 5, 8, 11, 28, 64, 'steel')         # barrel
    box(m, 3, 4, 9, 10, 63, 64, 'black')         # bore
    box(m, 1, 6, 5, 8, 34, 48, 'wood')           # pump
    box(m, 3, 4, 11, 12, 60, 62, 'steel_l')      # bead sight
    return m


def gun():
    m = model((5, 13, 62))
    box(m, 1, 4, 2, 7, 0, 12, 'grip')            # stock
    box(m, 1, 4, 4, 7, 12, 18, 'grip')
    box(m, 0, 5, 4, 9, 18, 36, 'steel_d')        # receiver
    box(m, 1, 4, 0, 4, 20, 24, 'grip')           # pistol grip
    box(m, 1, 4, 0, 4, 28, 32, 'steel')          # magazine
    box(m, 1, 4, -1 + 1, 1, 29, 33, 'steel')
    box(m, 1, 4, 5, 8, 36, 50, 'olive_d')        # handguard
    box(m, 2, 3, 6, 7, 50, 62, 'steel')          # barrel
    box(m, 1, 4, 9, 12, 22, 34, 'black')         # scope
    box(m, 2, 3, 12, 13, 26, 30, 'steel_l')
    box(m, 1, 4, 10, 11, 21, 22, 'steel_l')
    return m


# Blocky mallet in the style of the user's reference: speckled blue-grey stone head,
# thick square oak handle with lengthwise grain.
STONE = [(76, 86, 106), (88, 99, 120), (100, 111, 132), (114, 125, 146), (62, 70, 88)]
OAK = [(112, 76, 44), (124, 86, 50), (136, 96, 56), (98, 66, 38)]
for i, c in enumerate(STONE):
    C['stone%d' % i] = c
for i, c in enumerate(OAK):
    C['oak%d' % i] = c
SLEDGE_HANDLE = (6, 10, 3, 7)  # x0, x1, y0, y1: the handle's square cross-section


def sledge():
    rng = np.random.default_rng(7)  # fixed seed: identical model every build
    m = model((16, 10, 58))
    hx0, hx1, hy0, hy1 = SLEDGE_HANDLE
    for x in range(hx0, hx1):
        for y in range(hy0, hy1):
            base = rng.choice([0, 1, 1, 2])           # one grain shade per column
            for z in range(0, 48):
                r = rng.random()
                shade = 3 if r < 0.05 else 2 if r < 0.09 else base
                m[x, y, z] = 'oak%d' % shade
    box(m, hx0, hx1, hy0, hy1, 0, 1, 'oak3')      # end grain
    # Head: mostly mid greys in 2x2 blotches, with darker speckles.
    blot = rng.random((8, 5, 6))
    for x in range(16):
        for y in range(10):
            for z in range(47, 58):
                v = blot[x // 2, y // 2, (z - 47) // 2] * 0.7 + rng.random() * 0.3
                shade = 4 if v < 0.16 else 0 if v < 0.36 else 1 if v < 0.62 else 2 if v < 0.86 else 3
                m[x, y, z] = 'stone%d' % shade
    return m


def pipebomb():
    m = model((8, 8, 24))
    cyl(m, 4, 4, 3.0, 2, 22, 'steel')
    cyl(m, 4, 4, 3.6, 0, 3, 'steel_d')           # end caps
    cyl(m, 4, 4, 3.6, 21, 24, 'steel_d')
    box(m, 3, 5, 3, 5, 23, 24, 'brass')
    m[4, 7, 10:14] = 'tape'
    return m


def bomb():
    m = model((14, 10, 18))
    for i, cx in enumerate((2.5, 7, 11.5)):
        cyl_m = model((14, 10, 18))
        cyl(cyl_m, cx, 4, 2.4, 1, 17, 'red')
        m[cyl_m != 0] = 'red'
    box(m, 0, 14, 0, 9, 5, 7, 'tape')            # tape bands
    box(m, 0, 14, 0, 9, 11, 13, 'tape')
    box(m, 3, 11, 7, 10, 6, 12, 'black')         # timer
    box(m, 4, 7, 9, 10, 7, 11, 'green')
    box(m, 8, 10, 9, 10, 9, 11, 'yellow')
    return m


def rocket():
    m = model((10, 14, 66))
    cyl(m, 5, 9, 4.2, 0, 60, 'olive')
    cyl(m, 5, 9, 4.6, 0, 3, 'olive_d')
    cyl(m, 5, 9, 4.6, 57, 61, 'olive_d')
    cyl(m, 5, 9, 2.5, 60, 66, 'red')             # warhead poking out
    box(m, 3, 7, 1, 5, 22, 26, 'grip')           # grips
    box(m, 3, 7, 1, 5, 36, 40, 'grip')
    box(m, 6, 9, 13, 14, 40, 44, 'black')        # sight
    box(m, 7, 8, 13, 14, 30, 32, 'black')
    box(m, 5, 6, 0, 5, 2, 4, 'yellow')           # band
    return m


def missile():
    """The rocket in flight (not a weapon): olive body, red warhead, fins, dark nozzle."""
    m = model((7, 7, 22))
    cyl(m, 3.5, 3.5, 1.9, 2, 18, 'olive')
    cyl(m, 3.5, 3.5, 1.4, 18, 21, 'red')
    cyl(m, 3.5, 3.5, 0.8, 21, 22, 'red')
    cyl(m, 3.5, 3.5, 1.4, 0, 2, 'steel_d')
    box(m, 3, 4, 0, 7, 1, 5, 'olive_d')  # fins
    box(m, 0, 7, 3, 4, 1, 5, 'olive_d')
    return m


C['pgrey'] = (192, 192, 192)


def player():
    """Other players in multiplayer, from the user's drawing: a grey round head
    with a black outline, dot eyes and a smile, on a grey box body with black
    edges. 1.8 m tall at 0.05 m voxels; the face looks along +z."""
    m = model((13, 36, 10))
    # Body box, black along its 12 edges so the front reads as an outlined rectangle.
    x0, x1, y0, y1, z0, z1 = 0, 13, 0, 23, 1, 8
    for x in range(x0, x1):
        for y in range(y0, y1):
            for z in range(z0, z1):
                edges = (x in (x0, x1 - 1)) + (y in (y0, y1 - 1)) + (z in (z0, z1 - 1))
                m[x, y, z] = 'black' if edges >= 2 else 'pgrey'
    # Head: an ellipsoid with a black outline, like the drawing.
    cx, cy, cz, rx, ry, rz = 6.5, 29.5, 4.5, 6.2, 6.2, 4.6
    for x in range(13):
        for y in range(23, 36):
            for z in range(10):
                dx, dy, dz = (x + 0.5 - cx) / rx, (y + 0.5 - cy) / ry, (z + 0.5 - cz) / rz
                if dx * dx + dy * dy + dz * dz <= 1.0:
                    m[x, y, z] = 'pgrey'
    # Outline: every head column on the edge of the disk seen from the front.
    def inside(x, y):
        return 0 <= x < 13 and 23 <= y < 36 and any(m[x, y, z] for z in range(10))
    for x in range(13):
        for y in range(23, 36):
            if inside(x, y) and not all(inside(x + a, y + b) for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                for z in range(10):
                    if m[x, y, z]:
                        m[x, y, z] = 'black'
    # Face on the front of the head: two eyes and a smile.
    face = [(4, 31), (8, 31),                                   # eyes
            (4, 27), (5, 26), (6, 26), (7, 26), (8, 27)]        # smile
    for fx, fy in face:
        zs = [z for z in range(10) if m[fx, fy, z]]
        if zs:
            m[fx, fy, max(zs)] = 'black'
    return m


WEAPONS = [('sledge', sledge), ('gun', gun), ('shotgun', shotgun),
           ('pipebomb', pipebomb), ('bomb', bomb), ('rocket', rocket)]
# Drawn in the world only: the in-flight rocket and other players; appended
# after the weapons in the header (kMissileModel, kPlayerModel).
EXTRA_MODELS = [('missile', missile), ('player', player)]

# Where each model sits in front of the camera (metres, camera looks down -z):
# offset of the model's origin, yaw toward screen centre, pitch, voxel size.
POSE = {
    'sledge': ((0.36, -0.52, -0.60), -0.25, 1.25, 0.010),
    'gun': ((0.17, -0.22, -0.18), 0.10, 0.03, 0.012),
    'shotgun': ((0.17, -0.22, -0.16), 0.10, 0.03, 0.012),
    'pipebomb': ((0.20, -0.22, -0.40), 0.6, 0.5, 0.012),
    'bomb': ((0.16, -0.24, -0.40), 0.5, 0.35, 0.014),
    'rocket': ((0.22, -0.27, -0.04), 0.07, 0.02, 0.011),
    'missile': ((0, 0, 0), 0, 0, 0.02),
    'player': ((0, 0, 0), 0, 0, 0.05),
}


def write_vox(path, m):
    names = sorted({v for v in m.flat if v})
    pal = {n: i + 1 for i, n in enumerate(names)}
    vox = [(x, z, y, pal[m[x, y, z]]) for x, y, z in zip(*np.nonzero(m != 0))]  # .vox is z-up
    size = struct.pack('<3I', m.shape[0], m.shape[2], m.shape[1])
    xyzi = struct.pack('<I', len(vox)) + b''.join(struct.pack('<4B', *v) for v in vox)
    rgba = b''.join(struct.pack('<4B', *C[n], 255) for n in names) + b'\0\0\0\xff' * (256 - len(names))
    chunk = lambda cid, data: cid + struct.pack('<II', len(data), 0) + data
    body = chunk(b'SIZE', size) + chunk(b'XYZI', xyzi) + chunk(b'RGBA', rgba)
    open(path, 'wb').write(b'VOX ' + struct.pack('<I', 150) + b'MAIN' + struct.pack('<II', 0, len(body)) + body)
    return len(vox)


FACES = [((1, 0, 0), [(1, 0, 0), (1, 1, 0), (1, 1, 1), (1, 0, 1)]),
         ((-1, 0, 0), [(0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)]),
         ((0, 1, 0), [(0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)]),
         ((0, -1, 0), [(0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)]),
         ((0, 0, 1), [(0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)]),
         ((0, 0, -1), [(0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)])]
LIGHT = np.array([0.45, 0.8, 0.4]) / np.linalg.norm([0.45, 0.8, 0.4])


def render(m, offset, yaw, pitch, vsize, W, H, fov=60.0, ss=2, pivot=(0, 0, 0)):
    W2, H2 = W * ss, H * ss
    img = Image.new('RGBA', (W2, H2), (0, 0, 0, 0))
    dr = ImageDraw.Draw(img)
    f = (H2 / 2) / math.tan(math.radians(fov) / 2)
    cy, sy, cp, sp = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch)
    # model z (forward) maps to camera -z; yaw turns the muzzle toward the centre (left), pitch raises it.
    def xf(p):
        x, y, z = (p[0] - pivot[0]) * vsize, (p[1] - pivot[1]) * vsize, -(p[2] - pivot[2]) * vsize
        y, z = y * cp - z * sp, y * sp + z * cp
        x, z = x * cy + z * sy, -x * sy + z * cy
        return np.array([x + offset[0], y + offset[1], z + offset[2]])
    def rot(n):
        return xf(np.add(n, pivot)) - xf(pivot)
    polys = []
    filled = m != 0
    sx, sy_, sz = m.shape
    for x, y, z in zip(*np.nonzero(filled)):
        for n, quad in FACES:
            nx, ny, nz = x + n[0], y + n[1], z + n[2]
            if 0 <= nx < sx and 0 <= ny < sy_ and 0 <= nz < sz and filled[nx, ny, nz]:
                continue
            pts = [xf((x + a, y + b, z + c)) for a, b, c in quad]
            if max(p[2] for p in pts) > -0.02:  # behind the near plane
                continue
            centre = sum(pts) / 4
            wn = rot(n) / vsize
            if np.dot(wn, -centre) <= 0:
                continue
            base = np.array(C[m[x, y, z]], dtype=float)
            shade = 0.62 + 0.55 * max(0.0, float(np.dot(wn, LIGHT)))
            col = tuple(int(min(255, c * shade)) for c in base) + (255,)
            scr = [(W2 / 2 + f * p[0] / -p[2], H2 / 2 - f * p[1] / -p[2]) for p in pts]
            polys.append((np.linalg.norm(centre), scr, col))
    polys.sort(key=lambda t: -t[0])
    for _, scr, col in polys:
        dr.polygon(scr, fill=col)
    return img.resize((W, H), Image.LANCZOS)


def icon(m, size=96):
    span = max(m.shape)
    # Side-on view: rotate model so the barrel runs left-right.
    pv = render(m, (0, 0, -span * 2.6), -math.pi / 2 + 0.35, 0.35, 1.0, size * 2, size * 2, fov=30,
                pivot=tuple(s / 2 for s in m.shape))
    pv = pv.crop(pv.getbbox() or (0, 0, 1, 1))
    pv.thumbnail((size, size), Image.LANCZOS)
    out = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    out.paste(pv, ((size - pv.width) // 2, (size - pv.height) // 2))
    return out


def write_header(path):
    """Voxels, palette and pose for the native 3D weapon renderer (fp_shim.cpp)."""
    lines = ['// Generated by tools/make_weapons.py - do not edit.', '#pragma once', '#include <stdint.h>',
             'struct WeaponModel { int sx, sy, sz; int count; const uint8_t* vox; const uint8_t* rgb;',
             '  float ox, oy, oz, yaw, pitch, vsize; };', '']
    for name, fn in WEAPONS + EXTRA_MODELS:
        m = fn()
        names = sorted({v for v in m.flat if v})
        pal = {n: i for i, n in enumerate(names)}
        vox = [(x, y, z, pal[m[x, y, z]]) for x, y, z in zip(*np.nonzero(m != 0))]
        flat = ','.join('%d,%d,%d,%d' % v for v in vox)
        rgb = ','.join('%d,%d,%d' % C[n] for n in names)
        lines.append('static const uint8_t kVox_%s[] = {%s};' % (name, flat))
        lines.append('static const uint8_t kRgb_%s[] = {%s};' % (name, rgb))
    lines.append('static const WeaponModel kWeapons[] = {')
    for name, fn in WEAPONS + EXTRA_MODELS:
        m = fn()
        (ox, oy, oz), yaw, pitch, vs = POSE[name]
        lines.append('  {%d, %d, %d, %d, kVox_%s, kRgb_%s, %sf, %sf, %sf, %sf, %sf, %sf},' % (
            m.shape[0], m.shape[1], m.shape[2], int(np.count_nonzero(m != 0)), name, name,
            *(repr(float(v)) for v in (ox, oy, oz, yaw, pitch, vs))))
    lines.append('};')
    lines.append('static const int kModelCount = %d;  // weapons first, then extra in-world models' % (len(WEAPONS) + len(EXTRA_MODELS)))
    open(path, 'w').write('\n'.join(lines) + '\n')


def main(out, header):
    os.makedirs(out + '/vox/tool', exist_ok=True)
    os.makedirs(out + '/ui/fp', exist_ok=True)
    for name, fn in WEAPONS:
        m = fn()
        n = write_vox('%s/vox/tool/%s.vox' % (out, name), m)
        icon(m).save('%s/ui/fp/%s-icon.png' % (out, name), optimize=True)
        print(name, 'voxels', n)
    write_header(header)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
