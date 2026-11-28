#!/usr/bin/env python3
"""render_scene.py - a quick look at a built scene.bin: voxel surfaces splatted with a depth
buffer from a few cameras, foliage and glass left out. Physics checks cannot see a fixed
piece in the wrong place (v47's Cabin passed them all with 926 pieces misplaced); a picture
next to the mod's own preview can.

  python3 tools/render_scene.py <scene.bin> locate
      where the built voxels (wood, plaster, metal, plastic) are, in 5 m cells
  python3 tools/render_scene.py <scene.bin> <out prefix> "x0 x1 y0 y1 z0 z1" "name:ex ey ez:tx ty tz:fov" ...
      renders the voxels inside the box from each camera (eye, target, degrees) to
      <out prefix>_<name>.png
"""
import math
import struct
import sys

import numpy as np
from PIL import Image

import tdmod_scene as S

W, H = 1000, 700
SKIP_TYPES = {9}  # foliage: trees hide what is behind them
SKY = (0.78, 0.84, 0.9)


def qmat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def palettes(scene):
    """Per palette: rgb (256, 3), alpha (256,), material type (256,) (tdmod_scene.py header)."""
    out = []
    for p in scene.palettes:
        a = np.frombuffer(bytes(p[:256 * 34]), dtype=np.uint8).reshape(256, 34)
        rgb = np.stack([np.frombuffer(a[:, 1 + 4 * k:5 + 4 * k].tobytes(), dtype="<f4") for k in range(3)], axis=1)
        alpha = np.frombuffer(a[:, 13:17].tobytes(), dtype="<f4")
        out.append((np.clip(rgb, 0, 1), alpha, a[:, 0].copy()))
    return out


def points(scene, box, only_types=None):
    """Surface voxels inside box (x0 x1 y0 y1 z0 z1): world positions, colours, normals.
    Bodies are in world space, shapes relative to their body."""
    pals = palettes(scene)
    lo, hi = np.array(box[0::2]), np.array(box[1::2])
    P, C, N = [], [], []
    faces = [(0, 0, 1), (0, 0, -1), (0, 1, 0), (0, -1, 0), (1, 0, 0), (-1, 0, 0)]  # (dz, dy, dx)
    dirs = np.array([[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]], dtype=np.float32)

    def visit(e, body):
        if e.type == 1:
            body = (np.array(struct.unpack_from("<3f", e.payload, 1)), qmat(struct.unpack_from("<4f", e.payload, 13)))
        if e.type == 2 and body is not None and e.rle:
            R, t = body[1] @ qmat(e.quat), body[1] @ np.array(e.pos) + body[0]
            d = np.array(e.dims) * e.scale
            corners = np.array([[i, j, k] for i in (0, d[0]) for j in (0, d[1]) for k in (0, d[2])]) @ R.T + t
            if (corners.max(0) < lo).any() or (corners.min(0) > hi).any():
                return
            v = e.voxels()  # (dz, dy, dx)
            filled = v > 0
            pad = np.pad(filled, 1)
            nrm = np.zeros(v.shape + (3,), dtype=np.float32)
            surface = np.zeros(v.shape, dtype=bool)
            for k, (fz, fy, fx) in enumerate(faces):
                open_face = filled & ~pad[1 + fz:1 + fz + v.shape[0], 1 + fy:1 + fy + v.shape[1], 1 + fx:1 + fx + v.shape[2]]
                surface |= open_face
                nrm[open_face] += dirs[k]
            z, y, x = np.nonzero(surface)
            if not len(x):
                return
            w = ((np.stack([x, y, z], 1) + 0.5) * e.scale) @ R.T + t
            rgb, alpha, mtype = pals[e.palette]
            idx = v[z, y, x]
            keep = ((w >= lo) & (w <= hi)).all(1) & (alpha[idx] > 0.9) & ~np.isin(mtype[idx], list(SKIP_TYPES))
            if only_types is not None:
                keep &= np.isin(mtype[idx], list(only_types))
            if not keep.any():
                return
            n = nrm[z, y, x][keep] @ R.T
            P.append(w[keep])
            C.append(rgb[idx[keep]])
            N.append(n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-6))
        for c in e.children:
            visit(c, body)

    for r in scene.roots:
        visit(r, None)
    if not P:
        return np.zeros((0, 3)), np.zeros((0, 3)), np.zeros((0, 3))
    return np.concatenate(P), np.concatenate(C), np.concatenate(N)


def render(P, C, N, eye, target, fov, path):
    eye, target = np.array(eye, dtype=float), np.array(target, dtype=float)
    f = (target - eye) / np.linalg.norm(target - eye)
    r = np.cross(f, [0, 1, 0])
    r /= np.linalg.norm(r)
    u = np.cross(r, f)
    rel = P - eye
    d = rel @ f
    ok = d > 0.3
    rel, d, col, nr = rel[ok], d[ok], C[ok], N[ok]
    foc = (W / 2) / math.tan(math.radians(fov) / 2)
    sx = W / 2 + foc * (rel @ r) / d
    sy = H / 2 - foc * (rel @ u) / d
    light = np.array([0.45, 0.8, 0.35]) / np.linalg.norm([0.45, 0.8, 0.35])
    col = np.clip(col * (0.35 + 0.65 * np.clip(nr @ light, 0, 1))[:, None] * 1.15, 0, 1)
    rad = np.clip(foc * 0.1 / d * 0.6, 0.5, 6)  # a voxel's footprint in pixels
    zbuf = np.full(H * W, np.inf)
    cbuf = np.empty((H * W, 3))
    cbuf[:] = SKY
    for ox in range(-6, 7):
        for oy in range(-6, 7):
            m = (abs(ox) <= rad) & (abs(oy) <= rad)
            px, py = (sx[m] + ox).astype(int), (sy[m] + oy).astype(int)
            ins = (px >= 0) & (px < W) & (py >= 0) & (py < H)
            pix, dd, cc = py[ins] * W + px[ins], d[m][ins], col[m][ins]
            o = np.lexsort((dd, pix))  # by pixel, nearest first
            pix, dd, cc = pix[o], dd[o], cc[o]
            first = np.ones(len(pix), dtype=bool)
            first[1:] = pix[1:] != pix[:-1]
            pix, dd, cc = pix[first], dd[first], cc[first]
            nearer = dd < zbuf[pix]
            zbuf[pix[nearer]] = dd[nearer]
            cbuf[pix[nearer]] = cc[nearer]
    Image.fromarray((cbuf.reshape(H, W, 3) * 255).astype(np.uint8)).save(path)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    scene = S.load(open(argv[1], "rb").read())
    if argv[2] == "locate":
        P, _, _ = points(scene, [-1e5, 1e5] * 3, only_types={2, 4, 5, 10})
        if not len(P):
            print("no built voxels")
            return 1
        print("built voxels", len(P), "bounds", P.min(0).round(1), P.max(0).round(1))
        cell = np.floor(P[:, [0, 2]] / 5).astype(int)
        keys, counts = np.unique(cell, axis=0, return_counts=True)
        for k in np.argsort(-counts)[:12]:
            m = (cell == keys[k]).all(1)
            print("  x %5d..%5d z %5d..%5d: %7d voxels, y %.1f..%.1f" % (
                keys[k][0] * 5, keys[k][0] * 5 + 5, keys[k][1] * 5, keys[k][1] * 5 + 5, counts[k], P[m, 1].min(), P[m, 1].max()))
        return 0
    if len(argv) < 5:
        print(__doc__)
        return 2
    P, C, N = points(scene, [float(a) for a in argv[3].split()])
    print("surface voxels", len(P))
    for cam in argv[4:]:
        name, e, t, fov = cam.split(":")
        out = "%s_%s.png" % (argv[2], name)
        render(P, C, N, [float(a) for a in e.split()], [float(a) for a in t.split()], float(fov), out)
        print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
