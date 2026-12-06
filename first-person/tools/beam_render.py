"""Soft-body car render meshes (the MSH1 section of a .sbc, read by native/softbody.h): BeamNG's own
meshes, bound to the car's nodes the way BeamNG binds its flexbodies, so they bend and crumple with
the node-and-beam structure, and drawn by the game's renderer (native/softbody_gl.h).

A vertex of the body is three nodes n0 n1 n2 and coefficients c with
    p = n0 + c0 e1 + c1 e2 + c2 e3,   e1 = n1 - n0, e2 = n2 - n0, e3 = (e1 x e2) / sqrt|e1 x e2|
(beam_convert.bind_points), and a normal covector m = (e1.n, e2.n, e3.n) at rest: the normal of the
bent mesh is m0 (e2 x e3) + m1 (e3 x e1) + m2 (e1 x e2), the inverse transpose of the frame's
deformation. A wheel's vertices are bound the same way to three pseudo-nodes the game places at its
hub (origin, origin + axle, origin + spoke), so c is just the vertex in the wheel's frame.

Each material's texture stages (paint layer included, with the car's paint colour) are baked into
one sRGB texture, ETC2 + EAC compressed with its mip chain (GLES 3 reads it natively): RGB the
colour; A the opacity on glass, the coverage on alpha-tested materials, else how much of the texel
is paint (glossier)."""
import struct

import numpy as np
from PIL import Image

import etcpak

GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC = 0x9279
FLAG_GLASS, FLAG_CUTOUT, FLAG_PAINT, FLAG_TWO_SIDED = 1, 2, 4, 8
SECTION = b'MSH1'
VERT = struct.Struct('<4H3f3h2x2f')  # 36 B: nodes, prop slot (v94; 0 none), coefficients, normal covector (snorm16), uv
MAT = struct.Struct('<iI12f')           # 56 B: texture, flags, colour rgba, base and paint (refl shine metal emissive)
SUB = struct.Struct('<4I')              # first index, count, material, wheel (0xFFFFFFFF: the body)
PROP = '\x00prop'  # v94: a prop's builder domain is (PROP, its index); its vertices are bound to its own three nodes


def _pow2_at_most(n, cap):
    p = 1
    while p * 2 <= min(n, cap):
        p *= 2
    return max(p, 4)


def _resize(img, w, h):
    """A float RGBA image (H,W,4) resampled to w x h."""
    if img.shape[1] == w and img.shape[0] == h:
        return img
    im = Image.fromarray(np.clip(img * 255.0 + 0.5, 0, 255).astype(np.uint8), 'RGBA')
    return np.asarray(im.resize((w, h), Image.BILINEAR), dtype=np.float32) / 255.0


# the dashboard's warning lights (shared by every car, no prefix): dark when off
TELLTALES = {'signal_l', 'signal_r', 'checkengine', 'lowpressure', 'parkingbrake', 'abs', 'lowfuel', 'highbeam', 'battery', 'hazard'}


def lamp_colour(name):
    """BeamNG fills its lamp materials in at run time (empty stages): their lens colour when off.
    Alpha below 1: drawn as glass. None for anything else."""
    low = name.lower()
    if low in TELLTALES:
        return (0.08, 0.08, 0.08, 1.0)
    if any(k in low for k in ('taillight', 'brakelight', 'chmsl')):
        return (0.55, 0.04, 0.03, 0.7)
    if 'signal' in low:
        return (0.85, 0.42, 0.05, 0.7)
    if any(k in low for k in ('headlight', 'lowbeam', 'highbeam', 'parkinglight', 'reverselight', 'foglight', 'light_l', 'light_r')):
        return (0.85, 0.87, 0.9, 0.35)
    if 'licenseplate' in low:
        return (0.88, 0.88, 0.84, 1.0)
    if low == 'mirror' or low.endswith('_mirror'):
        return (0.75, 0.77, 0.8, 1.0)
    return None


# ---- lamps (v89, the LMP1 section): BeamNG's glowMap -----------------------------------------------
# The electrics a glowMap simpleFunction may name that the game drives (native/softbody.h, enum Elec);
# any other (fog, light bars, shift LEDs, afterFire...) stays 0, so a lamp of only those never lights.
ELECTRICS = ('lowbeam', 'highbeam', 'lowhighbeam', 'brake', 'reverse', 'signal_L', 'signal_R', 'hazard',
             'parkingbrake', 'auto_p', 'auto_r', 'auto_n', 'auto_d')
LAMP_DASH, LAMP_HEAD, LAMP_TAIL, LAMP_REVERSE, LAMP_SIGNAL, LAMP_OTHER = range(6)
# an LMP1 lamp (80 B, native/softbody.h LampDef): material, lit material, group, kind, terms, electrics,
# factors, on / intense strength, light colour, three nodes, coefficients, direction
LAMP = struct.Struct('<HhHBB4B4f2f3f3HH3f3f')
# the light a lamp of each kind casts (linear); dashboard and other lamps only glow
LAMP_LIGHT = {LAMP_HEAD: (1.0, 0.95, 0.82), LAMP_TAIL: (1.0, 0.05, 0.02), LAMP_REVERSE: (1.0, 1.0, 1.0),
              LAMP_SIGNAL: (1.0, 0.5, 0.06)}
LAMP_FLAT = {LAMP_HEAD: (1.0, 0.97, 0.9), LAMP_TAIL: (1.0, 0.08, 0.04), LAMP_REVERSE: (1.0, 1.0, 1.0),
             LAMP_SIGNAL: (1.0, 0.6, 0.1), LAMP_DASH: (0.3, 1.0, 0.4), LAMP_OTHER: (1.0, 0.9, 0.75)}
# v98: other names for those electrics (the ETK K-Series' tail lamps and third brake lamp: "brakelights")
ELECTRIC_ALIASES = {'brakelights': 'brake'}


def lamp_terms(fn):
    """BeamNG's simpleFunction (a string: one electric; a table: electric -> factor) as the (electric,
    factor) pairs the game drives, at most four."""
    if isinstance(fn, str):
        fn = {fn: 1.0}
    if not isinstance(fn, dict):
        return []
    out = []
    for k, f in fn.items():
        try:
            f = float(f)
        except (TypeError, ValueError):
            continue
        k = ELECTRIC_ALIASES.get(k, k)
        if k in ELECTRICS and f != 0:
            out.append((ELECTRICS.index(k), f))
    return out[:4]


def lamp_kind(name, terms):
    """What a lamp is for, from its glowMap key and electrics: the light it casts (LAMP_LIGHT)."""
    low = name.lower()
    names = {ELECTRICS[i] for i, _ in terms}
    # v98: the K-Series' dashboard low-beam telltale is keyed "lowbeam" (no gauge in its name)
    if low in TELLTALES or low == 'lowbeam' or 'gauge' in low or any(n.startswith('auto_') for n in names) or names == {'parkingbrake'}:
        return LAMP_DASH
    if any(k in low for k in ('chmsl', 'parking', 'fog', 'marker', 'running')):
        return LAMP_OTHER
    if 'reverse' in low or names == {'reverse'}:
        return LAMP_REVERSE
    if any(k in low for k in ('signal', 'blinker', 'indicator')):
        return LAMP_SIGNAL
    if 'tail' in low or 'brake' in low:
        return LAMP_TAIL
    if 'head' in low or 'beam' in low or names & {'lowbeam', 'highbeam'}:
        return LAMP_HEAD
    if 'brake' in names:
        return LAMP_TAIL
    if names & {'signal_L', 'signal_R', 'hazard'}:
        return LAMP_SIGNAL
    return LAMP_OTHER


def lamp_usable(entry):
    """A glowMap entry whose "on" material draws something."""
    on = entry.get('on') if isinstance(entry, dict) else None
    return isinstance(on, str) and bool(on) and on not in ('invis', 'glass_invisible')


def bake_lit(materials, on_name, cap, cutout):
    """A lamp's lit look (sRGB RGBA, rows bottom-up as bake's): the colour map of its "on" material's
    emissive (glow) stage, else of its last textured stage; None when it has none. Opaque, or (cutout:
    a dashboard telltale) the texture's alpha as the shape that glows."""
    info = materials.info(on_name)
    if info is None:
        return None
    raw = materials.mats.get(on_name) or {}
    stages = info['stages']
    for st in [s for s in stages if s.get('emissive') or s.get('glow')] + list(reversed(stages)):
        cm = st.get('colorMap') or st.get('baseColorMap')
        if not (isinstance(cm, str) and cm and not cm.endswith('null.dds')):
            continue
        img = materials.texture(cm, cap, raw.get('_dir'))
        if img is None:
            continue
        h, w = _pow2_at_most(img.shape[0], cap), _pow2_at_most(img.shape[1], cap)
        c = _resize(img, w, h)
        a = c[..., 3:4] if cutout else np.ones((h, w, 1), dtype=np.float32)
        return np.ascontiguousarray(np.concatenate([np.clip(c[..., :3], 0, 1), a], axis=2)[::-1])
    return None


def _switch_on(v):
    """A BeamNG material switch: true, 1, "1" or "true"."""
    if isinstance(v, str):
        return v.strip().lower() in ('1', 'true')
    return bool(v) if isinstance(v, (bool, int, float)) else False


def bake(materials, name, paint, cap, opacity_maps=False):
    """One material's stages as beam_mesh.shade layers them, over the whole texture: (rgba (H,W,4)
    float or None for a plain colour, colour rgba, flags). Rows are bottom first (GL's order, and
    Collada's v up). FLAG_TWO_SIDED is BeamNG's doubleSided: BeamNG culls every other material's back
    faces (a window's outer and inner glass are two one-sided layers), and so does the game.
    opacity_maps (the maps, tools/beam_level.py): a BeamNG 1.5 material's first-stage opacityMap is its
    glass's or cutout's alpha (Pepper Valley's leaves, fences, road lines); the cars keep their colour
    maps' alpha."""
    two = _two_sided(materials, name)
    rgba, colour, flags = _bake(materials, name, paint, cap, opacity_maps)
    return rgba, colour, flags | two


def _two_sided(materials, name):
    if materials.info(name) is None:
        return FLAG_TWO_SIDED  # unknown: both sides rather than holes
    return FLAG_TWO_SIDED if _switch_on((materials.mats.get(name) or {}).get('doubleSided')) else 0


def _bake(materials, name, paint, cap, opacity_maps=False):
    info = materials.info(name)
    raw = materials.mats.get(name) or {}
    if info is None:
        return None, (0.6, 0.6, 0.6, 1.0), 0
    stages = info['stages']
    glass = info['glass']
    cutout = bool(raw.get('alphaTest')) and not glass
    imgs, lost = [], []
    for st in stages:
        cm = st.get('colorMap') or st.get('baseColorMap')
        named = isinstance(cm, str) and bool(cm) and not cm.endswith('null.dds')
        img = materials.texture(cm, cap, raw.get('_dir')) if named else None
        imgs.append(img)
        lost.append(named and img is None)  # a texture of another vehicle, or made by the game at run time
    om = stages[0].get('opacityMap') if opacity_maps and stages and (glass or cutout) else None
    op = materials.texture(om, cap, raw.get('_dir')) if isinstance(om, str) and om and not om.endswith('null.dds') else None
    pv = np.array(paint[:3], dtype=np.float32)

    def stage_colour(st, i):
        dc = st.get('diffuseColor')
        if opacity_maps and not (isinstance(dc, list) and dc):
            dc = st.get('baseColorFactor')  # BeamNG 1.5's (the maps): Pepper Valley's decals and some asphalt
        dcv = np.array((list(dc) + [1, 1, 1, 1])[:3], dtype=np.float32) if isinstance(dc, list) and dc else np.ones(3, dtype=np.float32)
        if lost[i]:
            dcv = dcv * 0.3  # a missing map: a dark neutral, not the white under it
        return dcv * (pv if st.get('instanceDiffuse') else 1.0)

    sizes = [im.shape[:2] for im in imgs if im is not None] + ([op.shape[:2]] if op is not None else [])
    lamp = lamp_colour(name)
    if not sizes and lamp is not None:
        return None, lamp, FLAG_GLASS if lamp[3] < 1.0 else 0
    if not sizes:
        c = stage_colour(stages[0], 0) if stages else np.array([0.6, 0.6, 0.6], dtype=np.float32)
        a = 0.4 if glass else 1.0
        flags = (FLAG_GLASS if glass else 0) | (FLAG_PAINT if stages and stages[0].get('instanceDiffuse') else 0)
        return None, (float(c[0]), float(c[1]), float(c[2]), a), flags
    h = _pow2_at_most(max(s[0] for s in sizes), cap)
    w = _pow2_at_most(max(s[1] for s in sizes), cap)
    out = np.ones((h, w, 3), dtype=np.float32) * 0.6
    alpha = np.ones((h, w), dtype=np.float32)
    pm = np.zeros((h, w), dtype=np.float32)
    opa = _resize(op, w, h)[..., 0].copy() if op is not None else None  # its first channel
    if opa is not None:
        try:
            opa *= min(max(float(stages[0].get('opacityFactor', 1.0)), 0.0), 1.0)  # a decal's strength (Pepper Valley 0.44-0.85)
        except (TypeError, ValueError):
            pass
    for i, st in enumerate(stages):
        idf = 1.0 if st.get('instanceDiffuse') else 0.0
        if imgs[i] is None:
            if i == 0:
                out[:] = stage_colour(st, i)
                pm[:] = idf
                if opa is not None:
                    alpha = opa
            continue
        c = _resize(imgs[i], w, h).copy()
        c[..., :3] *= stage_colour(st, i)
        if idf:
            c[..., 3] = np.clip(c[..., 3] * 2.0, 0.0, 1.0)  # the paint layer's mask tops out at 0.5
        a = opa if i == 0 and opa is not None else c[..., 3]
        if i == 0:
            out = c[..., :3].copy()
            alpha = a.copy() if (glass or cutout) else np.ones_like(a)
            pm[:] = idf
        else:
            out = out * (1 - a[..., None]) + c[..., :3] * a[..., None]
            pm = pm * (1 - a) + idf * a
    rgba = np.concatenate([np.clip(out, 0, 1), (alpha if (glass or cutout) else pm)[..., None]], axis=2)[::-1]
    flags = (FLAG_GLASS if glass else 0) | (FLAG_CUTOUT if cutout else 0) | (FLAG_PAINT if not (glass or cutout) and pm.max() > 0.01 else 0)
    return np.ascontiguousarray(rgba), (1.0, 1.0, 1.0, 1.0), flags


def etc2_levels(rgba):
    """ETC2 + EAC blocks of a float RGBA image (power-of-two sides) and its mips down to 1x1."""
    im = Image.fromarray(np.clip(rgba * 255.0 + 0.5, 0, 255).astype(np.uint8), 'RGBA')
    w, h = im.size
    levels = []
    while True:
        lv = im if (w >= 4 and h >= 4) else im.resize((max(4, w), max(4, h)), Image.NEAREST)
        levels.append(etcpak.compress_etc2_rgba(lv.tobytes(), lv.size[0], lv.size[1]))
        if w == 1 and h == 1:
            break
        w, h = max(1, w // 2), max(1, h // 2)
        im = im.resize((w, h), Image.BOX)
    return levels


def frame_covectors(npos, nodes, normals):
    """m = (e1.n, e2.n, e3.n) for each vertex's rest frame, normalised."""
    a, b, c = npos[nodes[:, 0]], npos[nodes[:, 1]], npos[nodes[:, 2]]
    e1, e2 = b - a, c - a
    cr = np.cross(e1, e2)
    ln = np.linalg.norm(cr, axis=1, keepdims=True)
    e3 = np.where(ln > 1e-9, cr / np.sqrt(np.maximum(ln, 1e-18)), 0.0)
    m = np.stack([(e1 * normals).sum(1), (e2 * normals).sum(1), (e3 * normals).sum(1)], axis=1)
    return m / np.maximum(np.linalg.norm(m, axis=1, keepdims=True), 1e-12)


def skin(npos, nodes, coef, cov):
    """Positions and unit normals of bound vertices for node positions npos (the game's formula)."""
    a, b, c = npos[nodes[:, 0]], npos[nodes[:, 1]], npos[nodes[:, 2]]
    e1, e2 = b - a, c - a
    cr = np.cross(e1, e2)
    ln = np.linalg.norm(cr, axis=1, keepdims=True)
    e3 = np.where(ln > 1e-9, cr / np.sqrt(np.maximum(ln, 1e-18)), 0.0)
    p = a + coef[:, :1] * e1 + coef[:, 1:2] * e2 + coef[:, 2:3] * e3
    n = cov[:, :1] * np.cross(e2, e3) + cov[:, 1:2] * np.cross(e3, e1) + cov[:, 2:3] * cr
    return p, n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


class Builder:
    """Collects the triangles of every flexbody, then dedupes, binds and packs them."""

    def __init__(self):
        self.parts = []  # (domain key, wheel or None, positions (T,3,3), normals (T,3,3), uvs (T,3,2), material ids (T,))
        self.mat_ids = {}

    def material(self, name):
        if name not in self.mat_ids:
            self.mat_ids[name] = len(self.mat_ids)
        return self.mat_ids[name]

    def add(self, domain, wheel, tris, nrms, uvs, mats):
        ids = np.array([self.material(m) for m in mats], dtype=np.int64)
        # winding facing the normals (mirrored flexbodies and Collada nodes flip it)
        fn = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
        zero = np.linalg.norm(nrms, axis=2) < 1e-6
        if zero.any():  # v98: a vertex without a normal (two in the Civetta Bolide's meshes) takes its triangle's
            nrms = nrms.copy()
            fl = np.linalg.norm(fn, axis=1, keepdims=True)
            unit = np.where(fl > 1e-12, fn / np.maximum(fl, 1e-12), np.array([0.0, 0.0, 1.0]))  # no area (the Bolide's two): up, draws nothing
            nrms[zero] = np.repeat(unit[:, None, :], 3, axis=1)[zero]
        flip = (fn * nrms.sum(1)).sum(1) < 0
        tris, nrms, uvs = tris.copy(), nrms.copy(), uvs.copy()
        for arr in (tris, nrms, uvs):
            arr[flip, 1], arr[flip, 2] = arr[flip, 2].copy(), arr[flip, 1].copy()
        self.parts.append((domain, wheel, tris, nrms, uvs, ids))

    def build(self, bind, wheel_frames, npos, step):
        """Unique vertices bound to nodes: bind(points, {domain: idxs}) -> (nodes, coef) for the body;
        wheel_frames[w] = (origin, rows) maps a car point into wheel w's frame; npos the rest nodes."""
        n_nodes = len(npos)
        doms = {}
        P, N, U, D, W, M = [], [], [], [], [], []
        for domain, wheel, tris, nrms, uvs, ids in self.parts:
            k = doms.setdefault((domain, wheel), len(doms))
            t = len(tris)
            P.append(tris.reshape(-1, 3)); N.append(nrms.reshape(-1, 3)); U.append(uvs.reshape(-1, 2))
            D.append(np.full(t * 3, k)); W.append(np.full(t * 3, -1 if wheel is None else wheel)); M.append(np.repeat(ids, 3))
        P, N, U, D, W, M = (np.concatenate(x) for x in (P, N, U, D, W, M))
        key = np.concatenate([D[:, None], np.round(P * 2e4), np.round(N * 1e3), np.round(U * 4e4), M[:, None]], axis=1).astype(np.int64)
        uniq, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
        inv = inv.reshape(-1)
        vp, vn, vu, vd, vw = P[first], N[first], U[first], D[first], W[first]
        vn /= np.maximum(np.linalg.norm(vn, axis=1, keepdims=True), 1e-12)
        step('render mesh: %d triangles, %d vertices' % (len(P) // 3, len(vp)))
        nodes = np.zeros((len(vp), 3), dtype=np.int64)
        coef = np.zeros((len(vp), 3))
        cov = np.zeros((len(vp), 3))
        body = np.nonzero(vw < 0)[0]
        dom_of = {k: dm for (dm, wh), k in doms.items() if wh is None}
        sets = {}
        for i in body:
            sets.setdefault(dom_of[vd[i]], []).append(i)
        bn, bc = bind(vp[body], {dm: np.searchsorted(body, np.array(ix)) for dm, ix in sets.items()})
        nodes[body], coef[body] = bn, bc
        cov[body] = frame_covectors(npos, nodes[body], vn[body])
        for w, (o, R) in enumerate(wheel_frames):
            sel = np.nonzero(vw == w)[0]
            nodes[sel] = n_nodes + 3 * w + np.arange(3)
            coef[sel] = (vp[sel] - o) @ R.T
            cov[sel] = vn[sel] @ R.T
        # v94: a prop's vertices (domain (PROP, k)) carry its slot, k + 1
        prop = np.zeros(len(vp), dtype=np.int64)
        for (dm, wh), k in doms.items():
            if isinstance(dm, tuple) and len(dm) == 2 and dm[0] == PROP:
                prop[vd == k] = dm[1] + 1
        return dict(pos=vp, nrm=vn, uv=vu, wheel=vw, nodes=nodes, coef=coef, cov=cov, tris=inv.reshape(-1, 3), mat=M[::3], prop=prop)


def pack(mesh, materials_out, textures):
    """The MSH1 section: textures, materials, vertices, indices, submeshes (material order)."""
    order = np.argsort(mesh['mat'], kind='stable')
    tris = mesh['tris'][order]
    tmat = mesh['mat'][order]
    twh = mesh['wheel'][tris[:, 0]]
    subs, start = [], 0
    for k in range(1, len(tris) + 1):
        if k == len(tris) or tmat[k] != tmat[start]:
            subs.append((start * 3, (k - start) * 3, int(tmat[start]), 0xFFFFFFFF if twh[start] < 0 else int(twh[start])))
            start = k
    out = bytearray(SECTION)
    out += struct.pack('<5I', len(textures), len(materials_out), len(mesh['pos']), len(tris) * 3, len(subs))
    for w, h, levels in textures:
        out += struct.pack('<4I', w, h, GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, len(levels))
        for lv in levels:
            out += struct.pack('<I', len(lv)) + lv + b'\0' * (-len(lv) % 4)
    for tex, flags, colour, base, paintp in materials_out:
        out += MAT.pack(tex, flags, *colour, *base, *paintp)
    cov = np.clip(np.round(mesh['cov'] * 32767), -32767, 32767).astype(np.int64)
    prop = mesh.get('prop')
    for i in range(len(mesh['pos'])):
        out += VERT.pack(*[int(x) for x in mesh['nodes'][i]], int(prop[i]) if prop is not None else 0, *[float(x) for x in mesh['coef'][i]],
                         *[int(x) for x in cov[i]], float(mesh['uv'][i][0]), float(mesh['uv'][i][1]))
    out += tris.astype('<u4').tobytes()
    for s in subs:
        out += SUB.pack(*s)
    return bytes(out), len(subs)
