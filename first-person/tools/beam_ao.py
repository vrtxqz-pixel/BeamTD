"""v93: per-vertex ambient occlusion for a converted car (tools/beam_convert.py, the LOK1 section).

On the rest mesh, from each vertex a little out along its normal, cosine-weighted rays over its hemisphere
march through an occupancy grid of the car's other surfaces (glass left out: light comes in through the
windows) and a ground plane at the tyres' bottom; a hit at distance d occludes 1 - d / reach. A body
vertex sees the whole car at rest (the wheels darken their wells); a wheel's vertices only their own
wheel, so the shading turns with it. The result: 0 (closed in) to 1 (open), one byte a vertex."""
import math

import numpy as np


def _directions(n):
    """n cosine-weighted unit directions about +z (a Fibonacci spiral over the disc, lifted)."""
    k = np.arange(n) + 0.5
    r = np.sqrt(k / n)
    a = k * math.pi * (3.0 - math.sqrt(5.0))
    x, y = r * np.cos(a), r * np.sin(a)
    return np.stack([x, y, np.sqrt(np.maximum(0.0, 1.0 - x * x - y * y))], axis=1)


def _grid(tris, lo, cell, dims):
    """Occupancy (uint8) of triangles (t, 3, 3) sampled at half a cell."""
    g = np.zeros(dims, dtype=np.uint8)
    if not len(tris):
        return g
    e = np.maximum(np.linalg.norm(tris[:, 1] - tris[:, 0], axis=1),
                   np.maximum(np.linalg.norm(tris[:, 2] - tris[:, 1], axis=1), np.linalg.norm(tris[:, 0] - tris[:, 2], axis=1)))
    sub = np.clip(np.ceil(e / (cell * 0.5)).astype(np.int64), 1, 400)
    for s in np.unique(sub):
        sel = tris[sub == s]
        i, j = np.meshgrid(np.arange(s + 1), np.arange(s + 1), indexing='ij')
        keep = (i + j) <= s
        w1, w2 = (i[keep] / s), (j[keep] / s)
        w0 = 1.0 - w1 - w2
        for c0 in range(0, len(sel), max(1, 400000 // len(w0))):
            t = sel[c0:c0 + max(1, 400000 // len(w0))]
            p = (t[:, None, 0] * w0[None, :, None] + t[:, None, 1] * w1[None, :, None] + t[:, None, 2] * w2[None, :, None]).reshape(-1, 3)
            c = np.floor((p - lo) / cell).astype(np.int64)
            ok = np.all((c >= 0) & (c < np.array(dims)), axis=1)
            c = c[ok]
            g[c[:, 0], c[:, 1], c[:, 2]] = 1
    return g


def _march(g, lo, cell, P, N, dirs, reach, ground):
    """AO of points P (normals N) against grid g; ground: plane height or None."""
    dims = np.array(g.shape)
    out = np.ones(len(P))
    step = cell * 0.5
    ts = np.arange(cell * 1.5, reach, step)
    for c0 in range(0, len(P), 1024):
        p, nv = P[c0:c0 + 1024], N[c0:c0 + 1024]
        # a frame round each normal
        a = np.where(np.abs(nv[:, 0:1]) < 0.9, np.array([[1.0, 0, 0]]), np.array([[0, 1.0, 0]]))
        t1 = np.cross(nv, a)
        t1 /= np.maximum(np.linalg.norm(t1, axis=1, keepdims=True), 1e-12)
        t2 = np.cross(nv, t1)
        d = dirs[None, :, 0:1] * t1[:, None] + dirs[None, :, 1:2] * t2[:, None] + dirs[None, :, 2:3] * nv[:, None]  # (v, r, 3)
        o = p + nv * (cell * 1.5)
        hit = np.full(d.shape[:2], np.inf)
        for t in ts:
            q = o[:, None, :] + d * t
            c = np.floor((q - lo) / cell).astype(np.int64)
            ok = np.all((c >= 0) & (c < dims), axis=2)
            cc = np.where(ok[..., None], c, 0)
            occ = ok & (g[cc[..., 0], cc[..., 1], cc[..., 2]] > 0)
            hit = np.where(occ & np.isinf(hit), t, hit)
        if ground is not None:
            dy = d[..., 1]
            tg = np.where(dy < -1e-3, (o[:, None, 1] - ground) / np.maximum(-dy, 1e-3), np.inf)
            tg = np.where(tg < 0, 0.0, tg)
            hit = np.minimum(hit, tg)
        occl = np.where(hit < reach, 1.0 - hit / reach, 0.0)
        out[c0:c0 + 1024] = 1.0 - occl.mean(axis=1)
    return out


def bake(pos, nrm, tris, tri_mat, vert_wheel, glass_mats, ground, cell=0.03, rays=32, reach=0.9, step=print):
    """Per-vertex AO bytes (len(pos)). tri_mat: each triangle's material id; glass_mats: ids left out of
    the occluders; vert_wheel: each vertex's wheel (-1: the body); ground: the tyres' bottom (y)."""
    pos, nrm = np.asarray(pos, dtype=np.float64), np.asarray(nrm, dtype=np.float64)
    tris = np.asarray(tris)
    dirs = _directions(rays)
    tw = vert_wheel[tris[:, 0]]
    solid = ~np.isin(tri_mat, np.array(sorted(glass_mats) or [-1]))
    ao = np.ones(len(pos))

    def region(sel_tris, verts, use_ground):
        T = pos[tris[sel_tris]]
        if not len(T) or not len(verts):
            return
        lo = np.minimum(T.reshape(-1, 3).min(0), pos[verts].min(0)) - reach - cell
        hi = np.maximum(T.reshape(-1, 3).max(0), pos[verts].max(0)) + reach + cell
        dims = tuple(int(x) for x in np.ceil((hi - lo) / cell) + 1)
        g = _grid(T, lo, cell, dims)
        ao[verts] = _march(g, lo, cell, pos[verts], nrm[verts], dirs, reach, ground if use_ground else None)

    body_v = np.nonzero(vert_wheel < 0)[0]
    region(np.nonzero(solid)[0], body_v, True)
    for w in sorted(set(int(x) for x in np.unique(vert_wheel) if x >= 0)):
        region(np.nonzero(solid & (tw == w))[0], np.nonzero(vert_wheel == w)[0], False)
    step('ambient occlusion: %d vertices, mean %.2f (body %.2f), %.0f %% under 0.5' % (
        len(pos), ao.mean() if len(ao) else 1, ao[body_v].mean() if len(body_v) else 1, 100.0 * (ao < 0.5).mean() if len(ao) else 0))
    return np.clip(np.round(ao * 255), 0, 255).astype(np.uint8)


# ---- detail maps (LOK1 v2) ------------------------------------------------------------------------
# BeamNG's normal and spec maps, as one linear RGBA texture a material: RG the normal's x and y (OpenGL
# Y+, as BeamNG's legacy materials want them), B the spec map (gloss of the surface), A 1. The DDS
# channel layouts (docs.beamng.com/modding/materials/legacy_normals): BC5U x = R, y = G; ATI2 (3Dc, which
# Pillow reads as BC5) x = G, y = R; DXT5 (DXT5nm) x = A, y = G; anything else x = R, y = G.
def _fourcc(path):
    try:
        with open(path, 'rb') as f:
            h = f.read(148)
    except OSError:
        return None
    if len(h) < 128 or h[:4] != b'DDS ':
        return None
    cc = h[84:88]
    if cc == b'DX10' and len(h) >= 132:
        return 'BC5' if int.from_bytes(h[128:132], 'little') in (82, 83, 84) else 'DX10'
    return cc.decode('latin-1')


def detail_rgba(materials, name, cap):
    """The detail texture (float RGBA, power-of-two sides) of material `name`, or None without a normal map."""
    from PIL import Image
    raw = materials.mats.get(name) or {}
    info = materials.info(name)
    if not info:
        return None
    for st in info['stages']:
        nm = st.get('normalMap')
        if not (isinstance(nm, str) and nm and not nm.endswith('null.dds')):
            continue
        path = materials.locate(nm, raw.get('_dir'))
        if not path:
            continue
        try:
            im = Image.open(path)
            im.load()
            im = im.convert('RGBA')
        except Exception:
            continue
        w = 1 << max(2, min(int(cap).bit_length() - 1, (max(im.size[0], 4) - 1).bit_length()))
        h = 1 << max(2, min(int(cap).bit_length() - 1, (max(im.size[1], 4) - 1).bit_length()))
        a = np.asarray(im.resize((w, h), Image.BILINEAR), dtype=np.float32) / 255.0
        cc = _fourcc(path)
        if cc == 'ATI2':
            x, y = a[..., 1], a[..., 0]
        elif cc == 'DXT5':
            x, y = a[..., 3], a[..., 1]
        else:
            x, y = a[..., 0], a[..., 1]
        spec = np.full((h, w), 0.5, dtype=np.float32)
        sm = st.get('specularMap')
        if isinstance(sm, str) and sm and not sm.endswith('null.dds'):
            sp = materials.texture(sm, max(w, h), raw.get('_dir'))
            if sp is not None:
                spec = np.asarray(Image.fromarray((sp[..., 0] * 255).astype(np.uint8), 'L').resize((w, h), Image.BILINEAR), dtype=np.float32) / 255.0
        rgba = np.stack([x, y, spec, np.ones_like(x)], axis=-1)
        return rgba[::-1].copy()  # rows bottom first, as the colour bake (GL's v)
    return None
