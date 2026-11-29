#!/usr/bin/env python3
"""Icons for the Play | Multiplayer | Mods panel (assets/ui/fp/icon-*.png), white
so the game can tint them: village, city, test cube, lab flask, folder, puzzle
piece, search glass and a play triangle. Same method as make_avatar_art.py
(standard library, 4x4 supersampled coverage).
Usage: make_map_icons.py <assets/ui/fp>"""
import math, os, struct, sys, zlib

SIZE, SS = 128, 4


def png(path, alpha):
    raw = b''.join(b'\0' + bytes(v for a in row for v in (255, 255, 255, a)) for row in alpha)
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', SIZE, SIZE, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def render(inside):
    rows = []
    for y in range(SIZE):
        row = []
        for x in range(SIZE):
            hit = 0
            for sy in range(SS):
                for sx in range(SS):
                    u = (x + (sx + 0.5) / SS) / SIZE * 2 - 1
                    v = (y + (sy + 0.5) / SS) / SIZE * 2 - 1
                    hit += inside(u, v)
            row.append(round(255 * hit / (SS * SS)))
        rows.append(row)
    return rows


def box(u, v, x0, y0, x1, y1): return x0 <= u <= x1 and y0 <= v <= y1
def disc(u, v, cx, cy, r): return (u - cx) ** 2 + (v - cy) ** 2 <= r * r
def tri(u, v, a, b, c):
    def s(p, q, r): return (p[0] - r[0]) * (q[1] - r[1]) - (q[0] - r[0]) * (p[1] - r[1])
    d1, d2, d3 = s((u, v), a, b), s((u, v), b, c), s((u, v), c, a)
    return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))


def village(u, v):
    # A house: roof, walls with a door and a window cut out, a chimney.
    roof = tri(u, v, (-0.8, -0.05), (0.8, -0.05), (0, -0.72))
    walls = box(u, v, -0.6, -0.08, 0.6, 0.72)
    door = box(u, v, -0.15, 0.3, 0.15, 0.72)
    window = box(u, v, 0.27, 0.1, 0.45, 0.28) or box(u, v, -0.45, 0.1, -0.27, 0.28)
    chimney = box(u, v, 0.35, -0.6, 0.5, -0.25)
    return (roof or chimney or walls) and not door and not window


def city(u, v):
    towers = [(-0.8, -0.2, -0.45), (-0.4, -0.7, -0.05), (0.0, -0.35, 0.3), (0.35, -0.85, 0.8)]
    for x0, top, x1 in towers:
        if box(u, v, x0, top, x1, 0.8):
            # Rows of windows.
            wx = (u - x0) / (x1 - x0)
            wy = (v - top) * 7
            return not (0.25 < wx < 0.75 and int(wy) % 2 == 1 and v < 0.6)
    return False


def cube(u, v):
    # An isometric cube, its three faces split by thin gaps.
    t, l, r, c = (0, -0.85), (-0.75, -0.42), (0.75, -0.42), (0, 0.0)
    bl, br, b = (-0.75, 0.43), (0.75, 0.43), (0, 0.86)
    top = tri(u, v, t, l, c) or tri(u, v, t, r, c)
    left = tri(u, v, l, bl, b) or tri(u, v, l, b, c)
    right = tri(u, v, r, br, b) or tri(u, v, r, b, c)
    gap = abs(u) < 0.05 and v > 0 or (abs(v - (-0.42 + 0.42 * (1 - abs(u) / 0.75)) ) < 0.05 and abs(u) < 0.75 and v < 0.05)
    return (top or left or right) and not gap


def flask(u, v):
    neck = box(u, v, -0.17, -0.8, 0.17, -0.2)
    lip = box(u, v, -0.3, -0.85, 0.3, -0.72)
    body = tri(u, v, (-0.17, -0.25), (0.17, -0.25), (0.75, 0.8)) or tri(u, v, (-0.17, -0.25), (0.75, 0.8), (-0.75, 0.8))
    bubble = disc(u, v, -0.15, 0.45, 0.12) or disc(u, v, 0.2, 0.25, 0.08)
    return (neck or lip or body) and not bubble


def folder(u, v):
    tab = box(u, v, -0.8, -0.6, -0.15, -0.35)
    body = box(u, v, -0.8, -0.42, 0.8, 0.65)
    plus = (box(u, v, -0.06, -0.15, 0.06, 0.45) or box(u, v, -0.3, 0.09, 0.3, 0.21))
    return (tab or body) and not plus


def puzzle(u, v):
    base = box(u, v, -0.6, -0.45, 0.55, 0.7)
    knob_top = disc(u, v, -0.02, -0.55, 0.2)
    knob_right = disc(u, v, 0.67, 0.12, 0.2)
    hole_left = disc(u, v, -0.6, 0.12, 0.18)
    return (base or knob_top or knob_right) and not hole_left


def search(u, v):
    ring = disc(u, v, -0.15, -0.15, 0.55) and not disc(u, v, -0.15, -0.15, 0.38)
    # Handle along the diagonal.
    d = (u - v) / math.sqrt(2)
    along = (u + v) / math.sqrt(2)
    handle = abs(d) < 0.11 and 0.45 < along < 1.05
    return ring or handle


def play(u, v):
    return tri(u, v, (-0.5, -0.7), (-0.5, 0.7), (0.75, 0))


ICONS = {"village": village, "city": city, "cube": cube, "flask": flask,
         "folder": folder, "puzzle": puzzle, "search": search, "play": play}

if __name__ == "__main__":
    out = sys.argv[1]
    for name, f in ICONS.items():
        png(os.path.join(out, "icon-%s.png" % name), render(f))
        print("icon-%s.png" % name)
