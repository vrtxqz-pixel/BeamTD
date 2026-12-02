#!/usr/bin/env python3
"""A BeamNG.drive level as a mesh map for Breakdown (.bmap): BeamNG's own models, terrain, roads and
water drawn as meshes by the game (native/bmap_gl.h), not converted to voxels; its terrain and models'
collision meshes solid for the player and the soft-body cars (native/bmap.h; roads and water are drawn
only). Nothing in it can be destroyed. docs/BEAMNG-MAP.md; tested by tools/test_beam_level.py.

    beam_level.py --root <folder holding levels/<name>/> --level GridMap -o level.bmap [--report r.json]
                  [--mod <folder>]   also writes a map mod folder (mod.json, map/scene.bin, map/level.bmap)

The level's data is the player's own BeamNG copy (content/levels/<name>.zip unzipped); the output
never goes into git or the skill ZIP. Read (BeamNG 0.21):
  main/**/items.level.json   one JSON object a line: TSStatic (a .dae at a position, rotationMatrix,
                             scale), TerrainBlock, DecalRoad, WaterBlock/WaterPlane, SpawnSphere, ...
  forest/*.forest4.json      forest items (type, pos, rotationMatrix, scale); art/forest/
                             managedItemData.cs names each type's shapeFile (TorqueScript datablocks)
  <name>.ter                 v8: version u8, size u32, heights u16 (m = value / 32, plus the block's z),
                             five u8 maps (the first: each vertex's material), material names
  *.materials.json           Materials (as the cars, tools/beam_mesh.py) and TerrainMaterials
A .dae's meshes are its detail levels: the trailing number of a mesh node is the size in pixels from
which it is drawn (rock_a400 near, rock_a10 far); Colmesh-* is the collision mesh (TSStatic
collisionType "Visible Mesh" collides with the visible mesh instead). The level's AI road network
(BeamNG's lua/ge/map.lua: decal roads of drivability above 0, map.json's waypoint segments) goes into
NAV1 for the game's minimap.

Coordinates are the cars' (tools/beam_convert.py to_engine): engine = (-x, z, y) of BeamNG's."""
import argparse, collections, glob, json, math, os, re, shutil, struct, subprocess, sys, time, xml.etree.ElementTree as ET

import numpy as np
from PIL import Image

import beam_jbeam as jb
import beam_mesh as bm
import beam_prefab as bp
import beam_render as br

P = np.array([[-1.0, 0, 0], [0, 0, 1.0], [0, 1.0, 0]])  # BeamNG -> engine, a proper rotation (det +1)
NS = '{http://www.collada.org/2005/11/COLLADASchema}'
VERSION = 1
# material flags (native/bmap.h)
F_GLASS, F_CUTOUT, F_TWO_SIDED, F_DECAL, F_WATER = 1, 2, 8, 16, 32
INST_COLLIDE = 1  # instance flag (native/bmap.h kInstCollide): collides with its shape's SCL1 triangles
NO_MESH = 0xFFFFFFFF  # a detail level that draws nothing (BeamNG's nulldetail)
GL_ETC2_RGB, GL_ETC2_SRGB, GL_ETC2_SRGB_A = 0x9274, 0x9275, 0x9279  # GL_COMPRESSED_RGB8_ETC2, _SRGB8_ETC2, _SRGB8_ALPHA8_ETC2_EAC
# terrain textures, one size each so the game holds them as texture arrays (native/bmap_gl.h)
TER_DIFFUSE, TER_DETAIL = 256, 512
# Torque's TerrainMaterial defaults (diffuseSize, detailSize, detailStrength, detailDistance)
TER_DEFAULTS = (500.0, 5.0, 1.0, 50.0)
COLOR_EFFECT = re.compile(r'^ColorEffectR(\d+)G(\d+)B(\d+)', re.I)  # a Collada exporter's plain colour
# Materials of BeamNG versions newer than the player's data, or whose textures moved there, drawn with an
# older equivalent instead of grey when the level asks for them and finds nothing (Pepper Valley: its sheds,
# sponsor boards, barriers, concrete).
SUBSTITUTES = {'m_metal_wall_corrugate': 'corrugated_modern', 'sponsorboards': 'sponsors', 'm_gm_concrete_plain': 'concrete_plain',
               'barrier_plastic': 'hr_plasticbarrier', 'm_billboardsigns_dealers': 'billboards', 'industrial_trim': 'trim_industrial',
               'm_plastic_trim': 'm_plastic_trim_01', 'm_metal_trim_01': 'ind_metal_trim'}
PLAIN, GLOSSY = (0.02, 0.2, 0.0, 0.0), (0.6, 1.0, 0.0, 0.0)  # G-buffer material (reflectivity, shininess, metal, emissive)
DEFAULT_ROUGH = 0.8  # a material that says nothing of its surface (or an unknown one): matte


def _fnum(v):
    try:
        return float(v) if v is not None and not isinstance(v, bool) else None
    except (TypeError, ValueError):
        return None


def surface_params(mats, name):
    """(roughness, metalness), 0..1 each, of BeamNG material `name`'s first stage. BeamNG 1.5: the
    roughnessMap's mean (its first channel: 1 rough), else roughnessFactor; metallicMap's mean times
    metallicFactor (1 without), else metallicFactor. Older materials: their specular strength (colour, or
    0.6 for a specularMap / pixelSpecular alone) blends roughness from matte (0.85) towards
    sqrt(2 / (specularPower + 2)) (Blinn-Phong to GGX), at most as glossy as 0.45; none: matte."""
    raw = mats.mats.get(name) if name else None
    stages = [s for s in ((raw or {}).get('Stages') or []) if isinstance(s, dict)]
    if not stages:
        return DEFAULT_ROUGH, 0.0
    st, here = stages[0], (raw or {}).get('_dir')

    def mean(key):
        rel = st.get(key)
        tex = getattr(mats, 'texture', None)
        img = tex(rel, 64, here) if tex and isinstance(rel, str) and rel else None
        return float(np.asarray(img)[..., 0].mean()) if img is not None else None
    rough = mean('roughnessMap')
    if rough is None:
        rough = _fnum(st.get('roughnessFactor'))
    if rough is None:
        spec = st.get('specular')
        strength = max((_fnum(c) or 0.0) for c in spec[:3]) if isinstance(spec, (list, tuple)) and spec else (
            0.6 if st.get('specularMap') or st.get('pixelSpecular') else 0.0)
        sp = _fnum(st.get('specularPower'))
        if strength > 0.02 and sp and sp > 0:  # weak specular: rougher; never glossier than 0.45 (shininess 0.3)
            rough = 0.85 + (max(0.45, math.sqrt(2.0 / (sp + 2.0))) - 0.85) * min(1.0, strength)
        else:
            rough = DEFAULT_ROUGH
    mf = _fnum(st.get('metallicFactor'))
    mm = mean('metallicMap')
    metal = mm * (mf if mf is not None else 1.0) if mm is not None else (mf or 0.0)
    return min(1.0, max(0.0, rough)), min(1.0, max(0.0, metal))


def gbuffer_material(rough, metal):
    """The engine's (reflectivity, shininess, metallic, emissive) for a BeamNG roughness and metalness:
    shininess (1 - roughness)^2 (the engine's Fresnel strength, reflection blur and spread), a dielectric's
    reflectivity 0.04 of it, a metal's up to 0.6 more."""
    g = (1.0 - rough) ** 2
    return (round(0.04 * g + 0.6 * metal * (1.0 - rough), 4), round(g, 4), round(metal, 4), 0.0)
# A translucent material with an opacity map is blended as glass; only these names are also glossy. The rest
# are ground overlays (Pepper Valley's tyre marks, dirt edges, worn asphalt, sand drifts, road lines): glossy,
# they mirrored the sky as flat white patches on the phone.
GLASSY = re.compile(r'glass|window|windshield', re.I)


def e3(p):
    """BeamNG points (..., 3) -> engine."""
    p = np.asarray(p, dtype=np.float64)
    return np.stack([-p[..., 0], p[..., 2], p[..., 1]], axis=-1)


def resize_rgba(im, size, method):
    """An RGBA image resized without weighting its colour by alpha. Pillow's RGBA resize does, so a
    texel of alpha 0 turned black, and so did every mip level of a texture whose alpha is 0 (BeamNG's
    alpha is often a mask: Grid Map's buildings and roads were drawn black)."""
    size = (int(size[0]), int(size[1]))
    if im.size == size:
        return im.copy()
    rgb = im.convert('RGB').resize(size, method)
    rgb.putalpha(im.getchannel('A').resize(size, method))
    return rgb


def _resize_plain(img, w, h):
    """beam_render._resize (a material's stages brought to one size) without the alpha weighting."""
    if img.shape[1] == w and img.shape[0] == h:
        return img
    im = Image.fromarray(np.clip(img * 255.0 + 0.5, 0, 255).astype(np.uint8), 'RGBA')
    return np.asarray(resize_rgba(im, (w, h), Image.BILINEAR), dtype=np.float32) / 255.0


br._resize = _resize_plain  # in this converter only: the cars' (beam_convert.py) stay as they were


# ---- files ---------------------------------------------------------------------------------------
class Files:
    """The roots' files by lower-case path (BeamNG's paths ignore case: levels/gridmap/... is GridMap)."""

    def __init__(self, roots):
        self.index = {}
        for r in roots:
            for d, _, fs in os.walk(r):
                for f in fs:
                    rel = os.path.relpath(os.path.join(d, f), r).replace(os.sep, '/').lower()
                    self.index.setdefault(rel, os.path.join(d, f))

    def find(self, path, exts=()):
        if not isinstance(path, str) or not path:
            return None
        p = path.replace('\\', '/').lstrip('/').lower()
        if p in self.index:
            return self.index[p]
        stem = os.path.splitext(p)[0]
        for e in exts:
            if stem + e in self.index:
                return self.index[stem + e]
        return None

    def by_name(self, path, prefer=''):
        """A file of path's file name anywhere in the roots, the `prefer` folder's first: a later
        BeamNG moved shared art (Pepper Valley's /art/shapes/garage_and_dealership/Clutter/*.dae are
        0.21's Utah and Industrial clutter, file for file)."""
        if not isinstance(path, str) or not path:
            return None
        if not hasattr(self, 'names'):
            self.names = collections.defaultdict(list)
            for rel in self.index:
                self.names[rel.rsplit('/', 1)[-1]].append(rel)
        got = self.names.get(path.replace('\\', '/').rsplit('/', 1)[-1].lower())
        if not got:
            return None
        return self.index[min(got, key=lambda r: (not r.startswith(prefer), r))]


class LevelMaterials(bm.Materials):
    """The cars' material reader with the level's case-insensitive texture paths.

    Two rules for a level made in a later BeamNG than the player's data (Pepper Valley, made with the
    official Johnson Valley installed): a material defined twice keeps the definition whose colour
    maps are there (its own art/shapes/misc backdrop over a copy of West Coast USA's), and a colour
    map missing where the material names it is taken by its file name from the level's own folders
    (Pepper Valley ships Johnson Valley's road textures in art/decalroad but names them at
    levels/johnson_valley/), then from the other roots."""

    def __init__(self, dirs, files, level_prefix=''):
        super().__init__(dirs, [])
        self.files = files
        self.tex = collections.OrderedDict()
        self.by_stem = collections.defaultdict(list)
        for rel in files.index:
            self.by_stem[os.path.splitext(rel.rsplit('/', 1)[-1])[0]].append(rel)
        pre = level_prefix.lower()
        for k in self.by_stem:
            self.by_stem[k].sort(key=lambda r: (not r.startswith(pre), r))
        self.found_by_name = set()
        # every definition of each name, then the one whose colour maps resolve
        cands = collections.defaultdict(list)
        for d in dirs:
            for root, _, names in sorted(os.walk(d)):
                for nm in sorted(names):
                    if not nm.endswith('.materials.json'):
                        continue
                    try:
                        data = jb.loads(open(os.path.join(root, nm), encoding='utf-8', errors='replace').read())
                    except jb.JBeamError:
                        continue
                    for k, m in data.items():
                        if isinstance(m, dict):
                            m = dict(m, _dir=root)
                            cands[m.get('mapTo', k)].append(m)
                            if m.get('mapTo', k) != k:
                                cands[k].append(m)

        def score(m):
            maps = [st.get('colorMap') or st.get('baseColorMap') for st in (m.get('Stages') or []) if isinstance(st, dict)]
            maps = [x for x in maps if isinstance(x, str) and x and not x.startswith('@')]
            return sum(1 for x in maps if files.find(x, ('.dds', '.png', '.jpg', '.jpeg')))
        for key, ms in cands.items():
            if len(ms) > 1:
                best = max(ms, key=score)  # max keeps the first of equal scores
                self.mats[key] = best

    def texture(self, rel, cap=512, here=None):
        if not rel or not isinstance(rel, str) or rel.startswith('@'):
            return None
        key = (rel, cap, here)
        if key in self.tex:
            self.tex.move_to_end(key)
            return self.tex[key]
        img, path = None, None
        exts = ('.dds', '.png', '.jpg', '.jpeg')
        if here and not rel.startswith('/'):  # a bare name is in the material file's folder
            for c in [rel] + [os.path.splitext(rel)[0] + e for e in exts + ('.DDS',)]:
                if os.path.exists(os.path.join(here, c)):
                    path = os.path.join(here, c)
                    break
        path = path or self.files.find(rel, exts)
        if not path:
            stem = os.path.splitext(rel.replace('\\', '/').rsplit('/', 1)[-1].lower())[0]
            got = self.by_stem.get(stem)
            if got:
                path = self.files.index[got[0]]
                self.found_by_name.add(rel)
        if path:
            try:
                im = Image.open(path).convert('RGBA')
                if max(im.size) > cap:
                    im = resize_rgba(im, (min(cap, im.size[0]), min(cap, im.size[1])), Image.BILINEAR)
                img = np.asarray(im, dtype=np.float32) / 255.0
            except Exception:
                img = None
        # the most recent only: a level's hundreds of textures as floats would not fit in memory
        self.tex[key] = img
        while len(self.tex) > 64:
            self.tex.popitem(last=False)
        return img


# ---- the level's objects -----------------------------------------------------------------------
def read_objects(level):
    objs = []
    for f in sorted(glob.glob(os.path.join(level, 'main', '**', 'items.level.json'), recursive=True)):
        for line in open(f, encoding='utf-8', errors='replace'):
            line = line.strip()
            if line:
                try:
                    objs.append(json.loads(line))
                except ValueError:
                    pass
    return objs


def read_forest(level):
    """[(shapeFile, pos, rotationMatrix, scale)] of the forest items."""
    items = {}
    for cs in glob.glob(os.path.join(level, 'art', 'forest', '*.cs')):
        text = open(cs, encoding='utf-8', errors='replace').read()
        for name, body in re.findall(r'datablock\s+TSForestItemData\s*\((\w+)\)\s*\{(.*?)\};', text, re.S):
            kv = dict(re.findall(r'(\w+)\s*=\s*"([^"]*)"', body))
            items[name.lower()] = kv
            if kv.get('internalName'):
                items[kv['internalName'].lower()] = kv
    for js in glob.glob(os.path.join(level, 'art', 'forest', '*.json')):
        try:
            data = json.load(open(js, encoding='utf-8', errors='replace'))
        except ValueError:
            continue
        for k, v in (data.items() if isinstance(data, dict) else []):
            if isinstance(v, dict) and v.get('shapeFile'):
                items.setdefault(k.lower(), v)
                if v.get('internalName'):
                    items.setdefault(str(v['internalName']).lower(), v)
    out, unknown = [], collections.Counter()
    for f in sorted(glob.glob(os.path.join(level, 'forest', '*.forest4.json'))):
        text = open(f, encoding='utf-8', errors='replace').read()
        try:
            rows = json.loads(text) if text.lstrip().startswith('[') else [json.loads(l) for l in text.splitlines() if l.strip()]
        except ValueError:
            continue
        for it in rows:
            kv = items.get(str(it.get('type', '')).lower())
            if not kv:
                unknown[it.get('type')] += 1
                continue
            out.append((kv['shapeFile'], it.get('pos', [0, 0, 0]), it.get('rotationMatrix'), it.get('scale', 1.0),
                        str(kv.get('collidable', '1')).strip().lower() not in ('0', 'false')))
    return out, unknown


def rot3(rm):
    """A rotationMatrix: its nine numbers are the matrix's columns (checked against Grid Map's minimap:
    read as rows, every turned piece points the wrong way)."""
    if isinstance(rm, list) and len(rm) == 9:
        return np.array(rm, dtype=np.float64).reshape(3, 3).T
    return np.eye(3)


def read_ter(path, scale=1.0 / 32.0):
    """heights in metres: Torque's fixed point (1/32 m, BeamNG 0.21: Grid Map, Cliff), or maxHeight / 65535
    when the level gives a maxHeight (later BeamNG)."""
    b = open(path, 'rb').read()
    ver, n = b[0], struct.unpack_from('<I', b, 1)[0]
    if ver not in (7, 8, 9) or not 16 <= n <= 8192:
        raise SystemExit('%s: terrain version %d size %d not understood' % (path, ver, n))
    p = 5
    h = np.frombuffer(b, '<u2', n * n, p).reshape(n, n).astype(np.float64) * scale
    p += 2 * n * n
    layers = np.frombuffer(b, 'u1', n * n, p).reshape(n, n).copy()
    # the material names are last: u32 count, then u8-length strings
    names = []
    for start in range(len(b) - 4, p, -1):
        cnt = struct.unpack_from('<I', b, start)[0]
        if not 1 <= cnt <= 64:
            continue
        q, got = start + 4, []
        try:
            for _ in range(cnt):
                ln = b[q]
                got.append(b[q + 1:q + 1 + ln].decode('ascii'))
                q += 1 + ln
        except (IndexError, UnicodeDecodeError):
            continue
        if q == len(b) and all(got):
            names = got
            break
    return h, layers, names


# ---- shapes --------------------------------------------------------------------------------------
SKIP_NODE = re.compile(r'^(bb__|nulldetail|los|bounds|detail|collision-)', re.I)
COL_NODE = re.compile(r'^(colmesh|col-|collision\d|collision-mesh)', re.I)


class Shape:
    """A .dae's detail levels [(size, Mesh)] (largest size first; 0: no size, drawn at any distance)
    and its collision mesh, both in engine-local coordinates."""

    def __init__(self, path):
        self.path = path
        self.lods, self.col = [], None
        self.ok = False
        try:
            col = bm.Collada(path)
        except Exception as e:
            self.err = str(e)
            return
        root = ET.parse(path).getroot()
        up = root.find('%sasset/%sup_axis' % (NS, NS))
        yup = up is not None and (up.text or '').strip().upper() == 'Y_UP'
        names = []  # mesh nodes, with whether they hang under "bounds"
        nulls = []  # nulldetail<size>: below the next size up nothing is drawn

        def walk(n, under):
            nm = n.get('name') or n.get('id') or ''
            u = under or nm.lower() == 'bounds'
            g = re.match(r'^nulldetail(\d+)$', nm, re.I)
            if g and not u:
                nulls.append(int(g.group(1)))
            if n.findall(NS + 'instance_geometry'):
                names.append((nm, u))
            for ch in n.findall(NS + 'node'):
                walk(ch, u)
        for vs in root.iter(NS + 'visual_scene'):
            for n in vs.findall(NS + 'node'):
                walk(n, False)
        lods, cols = collections.defaultdict(list), []
        self.dropped = 0
        # every node holding geometry (an unnamed one counts as its nearest named parent: a detail
        # level's mesh hung under the level's node), except under "bounds"
        for gi, (own, nm, up_names, _, _) in enumerate(col.geo_nodes):
            if any((x or '').lower() == 'bounds' for x in tuple(up_names) + (own,)):
                continue
            nm = nm or ''
            m = col.geo_mesh(gi)
            if m is None or not len(m.tris):
                continue
            # a corner 100 km out (or not a number) is an exporter's garbage, not a shape: Pepper Valley's
            # rocks have a few at -2.5e32 m, which would draw as a triangle across the whole sky
            keep = np.isfinite(m.tris).all((1, 2)) & (np.abs(m.tris) < 1e5).all((1, 2))
            if not keep.all():
                self.dropped += int((~keep).sum())
                m.tris, m.nrms, m.uvs = m.tris[keep], m.nrms[keep], m.uvs[keep]
                m.mat = [x for x, k in zip(m.mat, keep) if k]
                if not len(m.tris):
                    continue
            if yup:  # Collada Y-up -> BeamNG's Z-up
                fix = np.array([[1.0, 0, 0], [0, 0, -1.0], [0, 1.0, 0]])
                m.tris, m.nrms = m.tris @ fix.T, m.nrms @ fix.T
            if COL_NODE.match(nm):
                cols.append(m)
            elif not SKIP_NODE.match(nm):
                g = re.search(r'(\d+)$', nm)
                lods[int(g.group(1)) if g else 0].append(m)
        for size in sorted(lods, reverse=True):
            self.lods.append((size, merge(lods[size])))
        self.col = merge(cols) if cols else None
        for i, (s, m) in enumerate(self.lods):
            self.lods[i] = (s, to_engine_mesh(m))
        if self.col is not None:
            self.col = to_engine_mesh(self.col)
        self.ok = bool(self.lods)
        if self.ok:
            allp = np.concatenate([m.tris.reshape(-1, 3) for _, m in self.lods])
            self.lo, self.hi = allp.min(0), allp.max(0)
            # a nulldetail smaller than every drawn level: the last level, drawing nothing
            smallest = self.lods[-1][0]
            for size in sorted(set(nulls), reverse=True):
                if size < smallest:
                    self.lods.append((size, None))
                    break


def merge(ms):
    out = bm.Mesh(ms[0].name)
    out.tris = np.concatenate([m.tris for m in ms])
    out.nrms = np.concatenate([m.nrms for m in ms])
    out.uvs = np.concatenate([m.uvs for m in ms])
    out.mat = sum((list(m.mat) for m in ms), [])
    return out


def to_engine_mesh(m):
    m.tris = m.tris @ P.T
    m.nrms = m.nrms @ P.T
    # winding facing the normals (mirrored nodes flip it), as the cars' meshes
    fn = np.cross(m.tris[:, 1] - m.tris[:, 0], m.tris[:, 2] - m.tris[:, 0])
    flip = (fn * m.nrms.sum(1)).sum(1) < 0
    for arr in (m.tris, m.nrms, m.uvs):
        arr[flip, 1], arr[flip, 2] = arr[flip, 2].copy(), arr[flip, 1].copy()
    return m


# ---- the output ----------------------------------------------------------------------------------
class Out:
    def __init__(self, mats, tex_cap):
        self.mats, self.tex_cap = mats, tex_cap
        self.textures, self.materials, self.mat_ids = [], [], {}
        self.meshes, self.shapes, self.instances = [], [], []
        self.scl = {}  # shape -> its collision triangles (engine-local), for the INST_COLLIDE instances
        self.col_tris = []
        self.tex_bytes = 0
        self.missing_tex = set()
        self.untextured = set()  # materials found whose colour map did not load
        self.substituted = set()  # SUBSTITUTES used

    def texture(self, rgba, size=None, linear=False, opaque=False):
        """ETC2 with every mip level. size: resized to size x size first (the terrain's arrays);
        linear: stored as plain RGB, read back as stored (detail maps are offsets, not colours);
        opaque: alpha dropped."""
        a = rgba[..., 3]
        opaque = opaque or linear or a.min() >= 0.995
        im = Image.fromarray(np.clip(rgba * 255.0 + 0.5, 0, 255).astype(np.uint8), 'RGBA')
        if size:
            im = resize_rgba(im, (size, size), Image.LANCZOS)
        w, h = im.size
        w0, h0 = w, h
        levels = []
        import etcpak
        while True:
            lv = im if (w >= 4 and h >= 4) else im.resize((max(4, w), max(4, h)), Image.NEAREST)
            raw = lv.convert('RGBA').tobytes()
            levels.append(etcpak.compress_etc2_rgb(raw, lv.size[0], lv.size[1]) if opaque else etcpak.compress_etc2_rgba(raw, lv.size[0], lv.size[1]))
            if w == 1 and h == 1:
                break
            w, h = max(1, w // 2), max(1, h // 2)
            im = resize_rgba(im, (w, h), Image.BOX)
        fmt = GL_ETC2_RGB if linear else (GL_ETC2_SRGB if opaque else GL_ETC2_SRGB_A)
        self.textures.append((w0, h0, fmt, levels))
        self.tex_bytes += sum(len(lv) for lv in levels)
        return len(self.textures) - 1

    def material(self, name, extra=0, cap=None):
        key = (name, extra)
        if key in self.mat_ids:
            return self.mat_ids[key]
        ce = COLOR_EFFECT.match(name or '') if self.mats.info(name) is None else None
        if extra & (F_DECAL | F_WATER) and self.mats.info(name) is None and extra & F_WATER:
            rgba, colour, flags = None, (0.10, 0.22, 0.25, 0.75), 0
        elif ce:
            rgba, colour, flags = None, tuple(int(v) / 255.0 for v in ce.groups()) + (1.0,), 0
        else:
            rgba, colour, flags = br.bake(self.mats, name, (1, 1, 1, 1), cap or self.tex_cap, opacity_maps=True)
            sub = SUBSTITUTES.get(name)
            if rgba is None and sub and self.mats.info(sub) is not None:
                srgba, scolour, sflags = br.bake(self.mats, sub, (1, 1, 1, 1), cap or self.tex_cap, opacity_maps=True)
                if srgba is not None:
                    # an unknown material's faces stay two-sided (no holes); a found one keeps its own sides
                    two = flags & br.FLAG_TWO_SIDED if self.mats.info(name) is not None else br.FLAG_TWO_SIDED
                    rgba, colour, flags = srgba, scolour, (sflags & ~br.FLAG_TWO_SIDED) | two
                    self.substituted.add('%s -> %s' % (name, sub))
                    ce = True  # drawn: neither unknown nor untextured
        f = (F_GLASS if flags & br.FLAG_GLASS else 0) | (F_CUTOUT if flags & br.FLAG_CUTOUT else 0) | (F_TWO_SIDED if flags & br.FLAG_TWO_SIDED else 0)
        f |= extra
        # BeamNG blends a decal road by its alpha: a translucent one with an opacity map is blended here too
        # (dithered into the G-buffer, blended on the mesh renderer); of the others the game keeps the opaque part
        if f & F_DECAL and not f & F_GLASS and rgba is not None and rgba[..., 3].min() < 0.5:
            f |= F_CUTOUT
        if self.mats.info(name) is None and not ce and not extra & F_WATER:
            self.missing_tex.add(name)
        elif rgba is None and not ce and not extra & F_WATER:
            self.untextured.add(name)
        # alpha only means something for glass and cutouts: the rest are stored as plain RGB (a
        # material's alpha of 0 read back black on some ETC2 decoders, Mesa's among them)
        ti = self.texture(rgba, opaque=not f & (F_GLASS | F_CUTOUT)) if rgba is not None else -1
        base = GLOSSY if f & F_WATER or (f & F_GLASS and not f & F_DECAL and GLASSY.search(name or '')) else self.surface(name, f)
        self.materials.append((ti, f, tuple(colour), base))
        self.mat_ids[key] = len(self.materials) - 1
        return self.mat_ids[key]

    def surface(self, name, flags):
        """The G-buffer material (reflectivity, shininess, metallic, emissive) from BeamNG's own roughness
        and metalness (v85; each material was PLAIN before): a BeamNG 1.5 material's roughnessMap (its
        mean) or roughnessFactor and metallicMap / metallicFactor, an older one's specularPower. The
        engine reflects the sky by reflectivity plus a Fresnel term scaled by shininess, so a rough
        surface gets both near 0 (matte: ground, rock, plants, most walls), a smooth metal a bright,
        sharp reflection tinted by its colour. Decals stay at least as rough as 0.7 (road marks and
        tyre tracks over the terrain: v83's white patches were sky mirrored in them)."""
        rough, metal = surface_params(self.mats, name)
        if flags & F_DECAL:
            rough = max(rough, 0.7)
        return gbuffer_material(rough, metal)

    def mesh(self, m, extra=0):
        """Indexed vertices of a Mesh (engine-local), triangles grouped by material."""
        mids = np.array([self.material(x, extra) for x in m.mat], dtype=np.int64)
        order = np.argsort(mids, kind='stable')
        tris, nrms, uvs, mids = m.tris[order], m.nrms[order], m.uvs[order], mids[order]
        corners = np.concatenate([tris.reshape(-1, 3), nrms.reshape(-1, 3), uvs.reshape(-1, 2)], axis=1)
        q = np.round(corners * np.array([1e4] * 3 + [1e3] * 3 + [1e4] * 2)).astype(np.int64)
        _, first, inv = np.unique(q, axis=0, return_index=True, return_inverse=True)
        verts = corners[first]
        idx = inv.reshape(-1).astype(np.uint32)
        subs = []
        for mid in np.unique(mids):
            w = np.nonzero(mids == mid)[0]
            subs.append((int(mid), int(w[0]) * 3, len(w) * 3))
        p = verts[:, :3]
        c = (p.min(0) + p.max(0)) * 0.5
        r = float(np.sqrt(((p - c) ** 2).sum(1)).max()) if len(p) else 0.0
        self.meshes.append((verts.astype(np.float32), idx, subs, c, r))
        return len(self.meshes) - 1

    def shape(self, lods):
        """lods: [(size, mesh index or NO_MESH)]; returns the shape index."""
        r = max([self.meshes[mi][4] + float(np.linalg.norm(self.meshes[mi][3])) for _, mi in lods if mi != NO_MESH] or [0.0])
        self.shapes.append((lods, r))
        return len(self.shapes) - 1

    def instance(self, shape, A, t, lo, hi, flags=0):
        self.instances.append((shape, A, t, lo, hi, flags))


def write_bmap(path, out, hdr, terrain, col_grid, nav=None):
    """nav: NAV1's payload (nav_section), written last before END1 so the rest is as without it."""
    sec = []

    def section(tag, payload):
        payload += b'\0' * (-len(payload) % 4)
        sec.append(tag + struct.pack('<I', len(payload)) + payload)
    lo, hi, lowest, spawns, default = hdr
    b = struct.pack('<7fI', *lo, *hi, lowest, len(spawns))
    for name, pos, yaw in spawns:
        b += struct.pack('<4f32s', *pos, yaw, name.encode('ascii', 'replace')[:31])
    b += struct.pack('<I', default)
    section(b'HDR1', b)
    b = struct.pack('<I', len(out.textures))
    for w, h, fmt, levels in out.textures:
        b += struct.pack('<4I', w, h, fmt, len(levels))
        for lv in levels:
            b += struct.pack('<I', len(lv)) + lv + b'\0' * (-len(lv) % 4)
    section(b'TEX1', b)
    b = struct.pack('<I', len(out.materials))
    for ti, f, colour, base in out.materials:
        b += struct.pack('<iI8f', ti, f, *colour, *base)
    section(b'MAT1', b)
    parts = [struct.pack('<I', len(out.meshes))]
    for verts, idx, subs, c, r in out.meshes:
        parts.append(struct.pack('<3I4f', len(verts), len(idx), len(subs), *c, r))
        vb = np.zeros(len(verts), dtype=[('p', '<f4', 3), ('n', '<i2', 4), ('uv', '<f4', 2)])
        vb['p'] = verts[:, :3]
        n = verts[:, 3:6] / np.maximum(np.linalg.norm(verts[:, 3:6], axis=1, keepdims=True), 1e-9)
        vb['n'][:, :3] = np.round(n * 32767).astype(np.int16)
        vb['uv'] = verts[:, 6:8]
        parts.append(vb.tobytes())
        parts.append(idx.astype('<u4').tobytes())
        for s in subs:
            parts.append(struct.pack('<3I', *s))
    section(b'MSH1', b''.join(parts))
    b = struct.pack('<I', len(out.shapes))
    for lods, r in out.shapes:
        b += struct.pack('<If', len(lods), r)
        for size, mi in lods:
            b += struct.pack('<fI', float(size), mi)
    section(b'SHP1', b)
    parts = [struct.pack('<I', len(out.instances))]
    for shape, A, t, lo_, hi_, flags in out.instances:
        m = np.concatenate([A, np.asarray(t).reshape(3, 1)], axis=1).astype(np.float32)
        parts.append(struct.pack('<2I', shape, flags) + m.tobytes() + struct.pack('<6f', *lo_, *hi_))
    section(b'INS1', b''.join(parts))
    if out.scl:
        parts = [struct.pack('<I', len(out.scl))]
        for si in sorted(out.scl):
            t3 = np.asarray(out.scl[si], dtype='<f4').reshape(-1, 9)
            parts.append(struct.pack('<2I', si, len(t3)) + t3.tobytes())
        section(b'SCL1', b''.join(parts))
    if terrain is not None:
        n, sq, org, hmin, hscale, h16, layers, ltab = terrain
        b = struct.pack('<If3f2f', n, sq, *org, hmin, hscale) + h16.astype('<u2').tobytes()
        b += b'\0' * (-len(b) % 4)
        b += layers.astype('u1').tobytes()
        b += b'\0' * (-len(b) % 4)
        b += struct.pack('<I', len(ltab))
        for row in ltab:
            b += struct.pack('<2i8f', *row)
        section(b'TER1', b)
    large, tris, org2, cell, dims, start, lst = col_grid
    b = struct.pack('<I', len(large)) + large.astype('<f4').tobytes()
    b += struct.pack('<I', len(tris)) + tris.astype('<f4').tobytes() + struct.pack('<3f2I', org2[0], org2[1], cell, dims[0], dims[1])
    b += start.astype('<u4').tobytes() + lst.astype('<u4').tobytes()
    section(b'COL1', b)
    if nav is not None:
        section(b'NAV1', nav)
    section(b'END1', b'')
    with open(path, 'wb') as f:
        f.write(b'BMAP' + struct.pack('<I', VERSION) + b''.join(sec))


def collision_grid(tris, cell=8.0, big=64.0):
    """World triangles (N,3,3): those wider than `big` metres (Grid Map's 9.8 km ground plane) in a list
    tested always, the rest bucketed by their x/z bounds into cells of `cell` metres.
    Returns (big (B,9), small (N,9), org, cell, dims, start, list)."""
    tris = np.asarray(tris, dtype=np.float32).reshape(-1, 3, 3)
    if len(tris):
        ext = (tris.max(1) - tris.min(1))[:, [0, 2]].max(1)
        large, tris = tris[ext > big], tris[ext <= big]
    else:
        large = np.zeros((0, 3, 3), np.float32)
    if not len(tris):
        return large.reshape(-1, 9).astype(np.float32), np.zeros((0, 9), np.float32), (0.0, 0.0), cell, (1, 1), np.zeros(2, np.uint32), np.zeros(0, np.uint32)
    lo, hi = tris.min(1).astype(np.float64), tris.max(1).astype(np.float64)
    org = (math.floor(lo[:, 0].min() / cell) * cell, math.floor(lo[:, 2].min() / cell) * cell)
    dims = (int(math.ceil((hi[:, 0].max() - org[0]) / cell)) + 1, int(math.ceil((hi[:, 2].max() - org[1]) / cell)) + 1)
    x0 = np.floor((lo[:, 0] - org[0]) / cell).astype(np.int64)
    x1 = np.floor((hi[:, 0] - org[0]) / cell).astype(np.int64)
    z0 = np.floor((lo[:, 2] - org[1]) / cell).astype(np.int64)
    z1 = np.floor((hi[:, 2] - org[1]) / cell).astype(np.int64)
    # every (cell, triangle) pair, without a Python loop (millions of triangles on a large level)
    nx, nz = x1 - x0 + 1, z1 - z0 + 1
    per = nx * nz
    tri_of = np.repeat(np.arange(len(tris), dtype=np.int64), per)
    k = np.arange(int(per.sum()), dtype=np.int64) - np.repeat(np.cumsum(per) - per, per)
    cx = np.repeat(x0, per) + k % np.repeat(nx, per)
    cz = np.repeat(z0, per) + k // np.repeat(nx, per)
    key = cx + dims[0] * cz
    order = np.lexsort((tri_of, key))
    key, tri_of = key[order], tri_of[order]
    counts = np.bincount(key, minlength=dims[0] * dims[1])
    start = np.concatenate([[0], np.cumsum(counts)]).astype(np.uint32)
    return large.reshape(-1, 9).astype(np.float32), tris.reshape(-1, 9).astype(np.float32), org, cell, dims, start, tri_of.astype(np.uint32)


# ---- roads and water ---------------------------------------------------------------------------
def catmull(pts, step, closed=False):
    """Points along a Catmull-Rom spline through pts (N, k), about `step` apart (by the first 3 columns);
    closed: on round to the first point again (a looped road)."""
    if len(pts) < 2:
        return pts
    if closed:
        ext = np.concatenate([pts[-1:], pts, pts[:2]])
    else:
        ext = np.concatenate([pts[:1] * 2 - pts[1:2], pts, pts[-1:] * 2 - pts[-2:-1]])
    out = []
    for i in range(1, len(ext) - 2):
        p0, p1, p2, p3 = ext[i - 1], ext[i], ext[i + 1], ext[i + 2]
        n = max(1, int(math.ceil(np.linalg.norm(p2[:3] - p1[:3]) / step)))
        for k in range(n):
            t = k / n
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t + (-p0 + 3 * p1 - 3 * p2 + p3) * t ** 3))
    out.append(ext[-2])
    return np.array(out)


def simplify_strip(E, s, tol):
    """The samples of a strip (E: (N, 6), its left and right edge points; s: distance along it) to keep
    so that every dropped one is within tol of the straight line between the kept ones round it, on
    both edges (Douglas-Peucker): a straight road on level ground needs its ends only, a bend or a
    bump keeps its 1.5 m samples. Pepper Valley's 5,132 roads: 68 MB of vertices at every sample."""
    n = len(E)
    keep = np.zeros(n, bool)
    keep[0] = keep[-1] = True
    stack = [(0, n - 1)]
    while stack:
        a, b = stack.pop()
        if b - a < 2:
            continue
        i = np.arange(a + 1, b)
        t = ((s[i] - s[a]) / max(s[b] - s[a], 1e-9))[:, None]
        lin = E[a] + (E[b] - E[a]) * t
        err = np.maximum(np.linalg.norm(E[i, :3] - lin[:, :3], axis=1), np.linalg.norm(E[i, 3:] - lin[:, 3:], axis=1))
        k = int(np.argmax(err))
        if err[k] > tol:
            keep[a + 1 + k] = True
            stack += [(a, a + 1 + k), (a + 1 + k, b)]
    return np.nonzero(keep)[0]


def road_mesh(o, height_at):
    """A DecalRoad as a strip draped on the terrain (BeamNG projects it onto the ground), engine coords."""
    nodes = np.array([n[:4] for n in o.get('nodes', []) if isinstance(n, list) and len(n) >= 4], dtype=np.float64)
    if len(nodes) < 2:
        return None
    pts = catmull(nodes, 1.5)
    tl = float(o.get('textureLength', 5) or 5)
    d = np.gradient(pts[:, :2], axis=0)
    d /= np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-9)
    right = np.stack([d[:, 1], -d[:, 0]], axis=1)
    half = np.maximum(pts[:, 3], 0.1)[:, None] * 0.5
    L, R = pts[:, :2] - right * half, pts[:, :2] + right * half
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(pts[:, :2], axis=0), axis=1))])

    def lift(xy, z0):
        h = height_at(xy)
        return np.where(np.isnan(h), z0, h) + 0.03
    zl, zr = lift(L, pts[:, 2]), lift(R, pts[:, 2])
    ks = simplify_strip(np.concatenate([L, zl[:, None], R, zr[:, None]], axis=1), s, 0.03)
    L, R, zl, zr, s = L[ks], R[ks], zl[ks], zr[ks], s[ks]
    tris, uvs = [], []
    for i in range(len(L) - 1):
        a = (L[i, 0], L[i, 1], zl[i]); b = (R[i, 0], R[i, 1], zr[i])
        c = (L[i + 1, 0], L[i + 1, 1], zl[i + 1]); e = (R[i + 1, 0], R[i + 1, 1], zr[i + 1])
        va, vb_, vc, ve = s[i] / tl, s[i] / tl, s[i + 1] / tl, s[i + 1] / tl
        tris += [(a, b, e), (a, e, c)]
        uvs += [((0, va), (1, vb_), (1, ve)), ((0, va), (1, ve), (0, vc))]
    m = bm.Mesh('road')
    m.tris = e3(np.array(tris))
    m.uvs = np.array(uvs, dtype=np.float64)
    m.nrms = bm.face_normals(m.tris)
    up = m.nrms[:, 0, 1] < 0  # face up
    m.nrms[up] *= -1
    m.mat = [o.get('Material') or o.get('material') or ''] * len(m.tris)
    return m


def mesh_road(o):
    """A MeshRoad (BeamNG's solid road: bridges, ramps, invisible walls) along a Catmull-Rom spline
    through its nodes (x y z, width, depth, up normal): [(Mesh in engine coords, material)] for its
    top, sides and ends, and bottom. Cars and the player stand on all of it, as in BeamNG."""
    nodes = np.array([n[:8] for n in o.get('nodes', []) if isinstance(n, list) and len(n) >= 8], dtype=np.float64)
    if len(nodes) < 2:
        return []
    pts = catmull(nodes, 1.5)
    p = pts[:, :3]
    w = np.maximum(pts[:, 3], 0.05)[:, None] * 0.5
    dep = np.maximum(pts[:, 4], 0.0)[:, None]
    up = pts[:, 5:8].copy()
    ln = np.linalg.norm(up, axis=1, keepdims=True)
    up = np.where(ln > 1e-6, up / np.maximum(ln, 1e-9), np.array([0, 0, 1.0]))
    f = np.gradient(p, axis=0)
    f /= np.maximum(np.linalg.norm(f, axis=1, keepdims=True), 1e-9)
    side = np.cross(f, up)
    side /= np.maximum(np.linalg.norm(side, axis=1, keepdims=True), 1e-9)
    TL, TR = p - side * w, p + side * w
    BL, BR = TL - up * dep, TR - up * dep
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))])
    tl = float(o.get('textureLength', 5) or 5)
    v = s / tl
    faces = {'top': [], 'side': [], 'bottom': []}

    def quad(kind, a, b, c, d, n0, n1, uv):
        # a b c d round the quad; n0 the normal at a, d; n1 at b, c (along the road)
        faces[kind].append(((a, b, c), (n0, n1, n1), (uv[0], uv[1], uv[2])))
        faces[kind].append(((a, c, d), (n0, n1, n0), (uv[0], uv[2], uv[3])))
    for i in range(len(p) - 1):
        j = i + 1
        quad('top', TL[i], TR[i], TR[j], TL[j], up[i], up[j], ((0, v[i]), (1, v[i]), (1, v[j]), (0, v[j])))
        if dep[i, 0] > 1e-3 or dep[j, 0] > 1e-3:
            quad('side', TR[i], BR[i], BR[j], TR[j], side[i], side[j], ((v[i], 0), (v[i], 1), (v[j], 1), (v[j], 0)))
            quad('side', TL[j], BL[j], BL[i], TL[i], -side[j], -side[i], ((v[j], 0), (v[j], 1), (v[i], 1), (v[i], 0)))
            quad('bottom', BL[i], BL[j], BR[j], BR[i], -up[i], -up[j], ((0, v[i]), (0, v[j]), (1, v[j]), (1, v[i])))
    if dep[0, 0] > 1e-3:
        quad('side', TL[0], TR[0], BR[0], BL[0], -f[0], -f[0], ((0, 0), (1, 0), (1, 1), (0, 1)))
    if dep[-1, 0] > 1e-3:
        quad('side', TR[-1], TL[-1], BL[-1], BR[-1], f[-1], f[-1], ((0, 0), (1, 0), (1, 1), (0, 1)))
    out = []
    for kind, key in (('top', 'topMaterial'), ('side', 'sideMaterial'), ('bottom', 'bottomMaterial')):
        if not faces[kind]:
            continue
        m = bm.Mesh('meshroad_' + kind)
        m.tris = np.array([t for t, _, _ in faces[kind]], dtype=np.float64)
        m.nrms = np.array([n for _, n, _ in faces[kind]], dtype=np.float64)
        m.uvs = np.array([u for _, _, u in faces[kind]], dtype=np.float64)
        m.mat = [str(o.get(key) or '')] * len(m.tris)
        out.append((to_engine_mesh(m), m.mat[0]))
    return out


def quad_mesh(corners, mat, uv_scale=0.1):
    c = e3(np.array(corners))
    m = bm.Mesh('water')
    m.tris = np.array([[c[0], c[1], c[2]], [c[0], c[2], c[3]]])
    xz = m.tris[..., [0, 2]] * uv_scale
    m.uvs = xz
    m.nrms = np.tile(np.array([0, 1.0, 0]), (2, 3, 1))
    m.mat = [mat, mat]
    return to_engine_mesh_keep(m)


def to_engine_mesh_keep(m):
    fn = np.cross(m.tris[:, 1] - m.tris[:, 0], m.tris[:, 2] - m.tris[:, 0])
    flip = (fn * m.nrms.sum(1)).sum(1) < 0
    for arr in (m.tris, m.nrms, m.uvs):
        arr[flip, 1], arr[flip, 2] = arr[flip, 2].copy(), arr[flip, 1].copy()
    return m


# ---- the road network (NAV1) ---------------------------------------------------------------------
# BeamNG's AI road network, which its Navigation app draws as the minimap, as lua/ge/map.lua builds it
# (loadJsonDecalMap): every DecalRoad of scenetree.findClassObjects with drivability above 0, hidden ones
# and road_invisible AI paths too (map.lua looks at neither), and the level's map.json segments between
# BeamNGWaypoints. No other class (MeshRoads included) is part of it.
def _num(v, default):
    try:
        v = float(v)
    except (TypeError, ValueError):
        return default
    return v if math.isfinite(v) else default


def _on(v):
    return v in (True, 1, '1', 'true', 'True')


def nav_decimate(pts):
    """map.lua's nodes along a DecalRoad's subdivided edges pts (rows of BeamNG x y z width, at least 2):
    an edge kept once it is a width (two radii) from the last kept one, then Douglas-Peucker within
    max(0.0065 r^2, 0.04) squared metres, walked as map.lua walks it. Returns the kept rows."""
    sq = (pts[:, 3] * 0.5) ** 2
    keep = [0]
    for i in range(1, len(pts) - 1):
        d = pts[i, :3] - pts[keep[-1], :3]
        if d @ d >= 4 * min(sq[keep[-1]], sq[i]):
            keep.append(i)
    keep.append(len(pts) - 1)
    p, s2 = pts[keep], sq[keep]
    out, stack, s, e = [0], [], 0, len(p) - 1
    while e is not None:
        if e - s > 1:
            ab = p[s, :3] - p[e, :3]
            an = p[s, :3] - p[s + 1:e, :3]
            t = np.clip((an @ ab) / (ab @ ab + 1e-30), 0.0, 1.0)
            d2 = ((an - t[:, None] * ab) ** 2).sum(1)
            k = int(np.argmax(d2))
            if d2[k] > max(0.0065 * s2[s + 1 + k], 0.04):
                stack.append(e)
                e = s + 1 + k
                continue
        out.append(e)
        s = e
        e = stack.pop() if stack else None
    return p[out]


def nav_names(text):
    """map.json's node list as a string ("wp_1-wp_5, wp_9"): the names, a range taking the first one's prefix."""
    names = []
    for part in text.split(','):
        ends = part.split('-')
        if len(ends) == 1:
            names.append(ends[0].strip())
        elif len(ends) == 2:
            pre, a, b = re.search(r'\D+', ends[0]), re.search(r'\d+', ends[0]), re.search(r'\d+', ends[1])
            if pre and a and b:
                names += ['%s%d' % (pre.group().strip(), k) for k in range(int(a.group()), int(b.group()) + 1)]
    return names


def nav_roads(objs, level):
    """The level's road network: ([(drivability, rows of engine x, z, radius)], counts). A gated road
    keeps its own drivability, as BeamNG 0.36 does (it marks it private for routing); 0.22's map.lua set
    it to 0.001, which would draw 454 of Pepper Valley's 486 roads (a 0.3x level) as dirt tracks. A road
    hiddenInNavi (BeamNG 0.3x: kept for the AI, not shown on the navigation map) is left out."""
    roads, st = [], collections.Counter()
    for o in objs:
        if o.get('class') != 'DecalRoad':
            continue
        # absent: BeamNG's default -1 (levels write 0 and 1 but never -1): the tyre marks, lines and dirt
        drv = _num(o.get('drivability'), -1.0)
        if not drv > 0:
            continue
        if _on(o.get('hiddenInNavi')):
            st['skipped: hiddenInNavi'] += 1
            continue
        nodes = np.array([n[:4] for n in o.get('nodes', []) if isinstance(n, list) and len(n) >= 4
                          and all(isinstance(v, (int, float)) for v in n[:4])], dtype=np.float64).reshape(-1, 4)
        if len(nodes) < 2:
            st['skipped: under 2 nodes'] += 1
            continue
        if not np.isfinite(nodes).all() or np.abs(nodes[:, :3]).max() > 1e6:
            st['skipped: more than 1000 km out'] += 1
            continue
        looped = _on(o.get('looped')) and len(nodes) > 2
        if o.get('useSubdivisions', True) in (False, 0, '0', 'false', 'False'):
            rows = np.concatenate([nodes, nodes[:1]]) if looped else nodes  # its own nodes, as map.lua takes them unsubdivided
        else:
            # the default: map.lua follows the road's subdivided spline (its edges), here as it is drawn
            rows = nav_decimate(catmull(nodes, 1.5, closed=looped))
        roads.append((drv, np.stack([-rows[:, 0], rows[:, 1], np.maximum(rows[:, 3], 0.0) * 0.5], axis=1)))
        st['decal roads'] += 1
        st['gated (private; drivability kept)'] += _on(o.get('gatedRoad'))
        st['looped (closed)'] += looped
    wps = {}
    for o in objs:
        pos, name = o.get('position', [0, 0, 0]), o.get('name')
        if o.get('class') != 'BeamNGWaypoint' or not isinstance(name, str) or name in wps or _on(o.get('excludeFromMap')):
            continue
        if not (isinstance(pos, list) and len(pos) == 3 and all(abs(_num(v, 1e30)) < 1e6 for v in pos)):
            continue
        sc = o.get('scale', [1, 1, 1])
        sc = sc if isinstance(sc, list) and sc else [sc]
        wps[name] = (-float(pos[0]), float(pos[1]), max(0.0, max(_num(v, 1.0) for v in sc)))  # getSceneWaypointRadius
    mj = os.path.join(level, 'map.json')
    data = {}
    if os.path.exists(mj):
        try:
            data = jb.loads(open(mj, encoding='utf-8', errors='replace').read())
        except (jb.JBeamError, ValueError, RecursionError):
            st['map.json unreadable'] += 1
    segs = data.get('segments') if isinstance(data, dict) else None
    for v in segs.values() if isinstance(segs, dict) else []:
        if not isinstance(v, dict):
            continue
        if _on(v.get('hiddenInNavi')):
            st['skipped: hiddenInNavi'] += 1
            continue
        names = nav_names(v['nodes']) if isinstance(v.get('nodes'), str) else v.get('nodes')
        pts = []
        for nm in names if isinstance(names, list) else []:
            if not isinstance(nm, str) or nm not in wps:
                break  # map.lua: "waypoint not found", the rest of the segment is dropped
            pts.append(wps[nm])
        if len(pts) < 2:
            st['skipped: map.json segment without 2 waypoints'] += 1
            continue
        roads.append((max(0.0, _num(v.get('drivability'), 1.0)), np.array(pts)))
        st['map.json segments'] += 1
        st['gated (private; drivability kept)'] += _on(v.get('gatedRoad'))
    for drv, _ in roads:
        st['drivability <= 0.1' if drv <= 0.1 else ('drivability 0.1-0.9' if drv < 0.9 else 'drivability >= 0.9')] += 1
    return roads, st


def nav_section(roads):
    """NAV1's payload (native/bmap.h): u32 roads, each u32 nodes, f32 drivability, nodes * (x, z, radius) f32."""
    parts = [struct.pack('<I', len(roads))]
    for drv, rows in roads:
        parts.append(struct.pack('<If', len(rows), drv) + np.ascontiguousarray(rows, dtype='<f4').tobytes())
    return b''.join(parts)


# ---- main ----------------------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--root', action='append', required=True, help='folder holding levels/<name>/ (the unzipped level); more roots for shared art')
    ap.add_argument('--level', required=True)
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--report')
    ap.add_argument('--tex-cap', type=int, default=512)
    ap.add_argument('--mod', help='also write a map mod folder here')
    ap.add_argument('--mod-id')
    ap.add_argument('--mod-name', help="the mod's name in the game (default: BeamNG <level>)")
    ap.add_argument('--mod-author', help='who made the level (default: BeamNG (converted))')
    ap.add_argument('--mod-description', help="what the level is and where it came from")
    a = ap.parse_args()
    t0 = time.time()

    def step(msg):
        print('[%6.1fs] %s' % (time.time() - t0, msg), file=sys.stderr, flush=True)
    files = Files(a.root)
    level = next((os.path.join(r, 'levels', d) for r in a.root if os.path.isdir(os.path.join(r, 'levels'))
                  for d in os.listdir(os.path.join(r, 'levels')) if d.lower() == a.level.lower()), None)
    if not level:
        raise SystemExit('levels/%s not found in the roots' % a.level)
    objs = read_objects(level)
    objs, pstats = bp.expand(objs, files.find)
    by_class = collections.Counter(o.get('class') for o in objs)
    step('%d objects: %s' % (len(objs), ', '.join('%s %d' % kv for kv in by_class.most_common(8))))
    if pstats:
        step('prefabs: %s' % ', '.join('%s %d' % kv for kv in sorted(pstats.items())))
    mat_dirs = sorted({os.path.dirname(p) for p in glob.glob(os.path.join(level, '**', '*.materials.json'), recursive=True)})
    mats = LevelMaterials([level] + [r for r in a.root[1:]], files, 'levels/%s/' % os.path.basename(level))
    out = Out(mats, a.tex_cap)
    rep = {'level': a.level, 'objects': dict(by_class), 'prefabs': dict(pstats), 'skipped': collections.Counter(),
           'missing_shapes': collections.Counter(), 'missing_shape_instances': collections.Counter(),
           'garbage_triangles_dropped': {}, 'shapes_found_by_file_name': {}}

    # terrain
    terrain, height_at, ter_lo, ter_hi = None, (lambda xy: np.full(len(xy), np.nan)), None, None
    tb = next((o for o in objs if o.get('class') == 'TerrainBlock'), None)
    if tb:
        tpath = files.find(tb.get('terrainFile', ''))
        tj = {}
        for p in glob.glob(os.path.join(level, '*.terrain.json')):
            try:
                got = json.load(open(p, encoding='utf-8', errors='replace'))
                tj = got[0] if isinstance(got, list) and got and isinstance(got[0], dict) else (got if isinstance(got, dict) else {})
            except ValueError:
                pass
        maxh = tb.get('maxHeight') or tj.get('maxHeight')
        h, layers, names = read_ter(tpath, float(maxh) / 65535.0 if maxh else 1.0 / 32.0)
        n = h.shape[0]
        sq = float(tb.get('squareSize', 1) or 1)
        bx, by, bz = (float(v) for v in tb.get('position', [0, 0, 0]))
        hw = h + bz  # BeamNG z of each vertex, [y index, x index]

        def height_at(xy, hw=hw, n=n, sq=sq, bx=bx, by=by):
            xy = np.atleast_2d(xy)
            fx, fy = (xy[:, 0] - bx) / sq, (xy[:, 1] - by) / sq
            inside = (fx >= 0) & (fy >= 0) & (fx <= n - 1) & (fy <= n - 1)
            i0 = np.clip(np.floor(fx).astype(int), 0, n - 2); j0 = np.clip(np.floor(fy).astype(int), 0, n - 2)
            tx, ty = np.clip(fx - i0, 0, 1), np.clip(fy - j0, 0, 1)
            z = (hw[j0, i0] * (1 - tx) * (1 - ty) + hw[j0, i0 + 1] * tx * (1 - ty) + hw[j0 + 1, i0] * (1 - tx) * ty + hw[j0 + 1, i0 + 1] * tx * ty)
            return np.where(inside, z, np.nan)
        # engine layout: column c = n-1-i (engine x rises with it), row j (engine z rises with it)
        he = hw[:, ::-1]
        hmin, hmax = float(he.min()), float(he.max())
        hscale = max((hmax - hmin) / 65535.0, 1e-4)
        h16 = np.round((he - hmin) / hscale).astype(np.uint16)
        org = (-(bx + (n - 1) * sq), hmin, by)
        lt = []
        tmats = {}
        for d in [level] + a.root[1:]:
            for p in glob.glob(os.path.join(d, '**', '*.materials.json'), recursive=True):
                try:
                    data = jb.loads(open(p, encoding='utf-8', errors='replace').read())
                except jb.JBeamError:
                    continue
                for k, m in data.items():
                    if isinstance(m, dict) and m.get('class') == 'TerrainMaterial':
                        tmats.setdefault(str(m.get('internalName', k)).lower(), m)
        for nm in names:
            tm = tmats.get(nm.lower(), {})
            # BeamNG 0.21's terrain materials name a diffuse and a detail map; later ones (PBR, v1.5) a
            # base colour tiled every baseColorBaseTexSize metres and grey-centred detail and macro
            # overlays added to it (base + (detail - 0.5) * 2 * strength): the same two layers the game
            # draws (the macro overlay is not drawn)
            v15 = not tm.get('diffuseMap') and bool(tm.get('baseColorBaseTex'))
            diff = mats.texture(tm.get('diffuseMap') or tm.get('baseColorBaseTex'), 512)
            det = mats.texture(tm.get('detailMap') or tm.get('baseColorDetailTex'), 512)
            # one size each kind: the game holds them as two texture arrays (bmap_gl.h)
            di = out.texture(np.ascontiguousarray(diff[::-1]), TER_DIFFUSE) if diff is not None else -1
            de = out.texture(np.ascontiguousarray(det[::-1]), TER_DETAIL, linear=True) if det is not None else -1
            avg = diff.reshape(-1, 4).mean(0) if diff is not None else np.array([0.5, 0.5, 0.5, 1.0])

            def num(k, d, i=0):
                v = tm.get(k)
                if isinstance(v, list):
                    v = v[i] if len(v) > i else None
                try:
                    v = float(v)
                except (TypeError, ValueError):
                    return d
                return v if v > 0 else d
            if v15:
                # detailDistances: [start fade in, near, far, end fade out]; BeamNG samples detail to 250 m
                lt.append((di, de, num('baseColorBaseTexSize', TER_DEFAULTS[0]), num('baseColorDetailTexSize', TER_DEFAULTS[1]),
                           num('baseColorDetailStrength', TER_DEFAULTS[2]), min(num('detailDistances', 60.0, 3), 250.0),
                           float(avg[0]), float(avg[1]), float(avg[2]), 1.0))
                continue
            lt.append((di, de, num('diffuseSize', TER_DEFAULTS[0]), num('detailSize', TER_DEFAULTS[1]),
                       num('detailStrength', TER_DEFAULTS[2]), num('detailDistance', TER_DEFAULTS[3]),
                       float(avg[0]), float(avg[1]), float(avg[2]), 1.0))
        terrain = (n, sq, org, hmin, hscale, h16, layers[:, ::-1], lt)
        ter_lo = np.array([org[0], hmin, org[2]])
        ter_hi = np.array([org[0] + (n - 1) * sq, hmax, org[2] + (n - 1) * sq])
        rep['terrain'] = {'size': n, 'square': sq, 'materials': names, 'height_range_m': [round(hmin, 2), round(hmax, 2)]}
        step('terrain %d x %d at %.0f m, heights %.1f..%.1f, materials %s' % (n, n, sq, hmin, hmax, ', '.join(names)))

    # shapes and instances (TSStatic, forest items)
    shapes = {}

    def shape_of(name, as_collision=None):
        key = (name or '').lower()
        if key not in shapes:
            path = files.find(name or '')
            if not path:
                path = files.by_name(name or '', 'levels/%s/' % os.path.basename(level).lower())
                if path:
                    rep['shapes_found_by_file_name'][name] = os.path.relpath(path, os.path.dirname(os.path.dirname(os.path.dirname(path))))
            s = Shape(path) if path and path.lower().endswith('.dae') else None
            if s is None or not s.ok:
                rep['missing_shapes'][name] += 1
                shapes[key] = None
            else:
                lods = [(size, out.mesh(m) if m is not None else NO_MESH) for size, m in s.lods]
                shapes[key] = (out.shape(lods), s)
                if s.dropped:
                    rep['garbage_triangles_dropped'][name] = s.dropped
        return shapes[key]
    col = []
    placed = []
    hidden = collections.Counter()
    # hidden objects (and everything in a hidden group) are not drawn until a script shows them:
    # Pepper Valley's drag-strip lights and timing boards
    hidden_groups = {o.get('name') for o in objs if o.get('class') == 'SimGroup' and o.get('hidden') in (True, 1, '1', 'true') and o.get('name')}
    parent = {o.get('name'): o.get('__parent') for o in objs if o.get('class') == 'SimGroup' and o.get('name')}

    def in_hidden(o):
        p, seen = o.get('__parent'), 0
        while p and seen < 64:
            if p in hidden_groups:
                return True
            p, seen = parent.get(p), seen + 1
        return False
    for o in objs:
        if o.get('class') == 'TSStatic':
            sc = o.get('scale', [1, 1, 1])
            if o.get('hidden') in (True, 1, '1', 'true') or in_hidden(o):
                hidden['hidden (not drawn)'] += 1
                continue
            if o.get('isRenderEnabled') in (False, 0, '0', 'false'):
                hidden['isRenderEnabled false (drawn: every object of some levels says so)'] += 1
            placed.append((o.get('shapeName'), o.get('position', [0, 0, 0]), o.get('rotationMatrix'),
                           np.array(sc if isinstance(sc, list) else [sc] * 3, dtype=np.float64), str(o.get('collisionType', 'Collision Mesh')), False))
    forest, unknown = read_forest(level)
    for sf, pos, rm, sc, collide in forest:
        placed.append((sf, pos, rm, np.array([float(sc)] * 3), 'Collision Mesh' if collide else 'None', True))
    rep['forest_items'] = len(forest)
    rep['forest_unknown_types'] = dict(unknown)
    rep['tsstatic_flags'] = dict(hidden)
    lowest = 1e30
    inst_col = 0
    # how often each shape stands with its collision mesh: a shape used more than once (a forest's
    # rocks, a level's barriers and posts) collides through its instances (SCL1), one used once is
    # written out as world triangles (COL1)
    uses = collections.Counter(str(nm or '').lower() for nm, _, _, _, ct, _ in placed if not ct.lower().startswith(('visible', 'none')))
    for name, pos, rm, sc, coltype, is_forest in placed:
        pv = np.array(pos if isinstance(pos, list) and len(pos) == 3 else [0, 0, 0], dtype=np.float64)
        if not np.isfinite(pv).all() or np.abs(pv).max() > 1e6:
            # Pepper Valley's forest has 21 items at z = -2.5e32 m: nowhere anyone could see them
            rep['skipped']['placed more than 1000 km out'] += 1
            continue
        got = shape_of(name)
        if got is None:
            rep['missing_shape_instances'][str(name)] += 1
            continue
        si, s = got
        A = P @ rot3(rm) @ np.diag(sc) @ P.T
        t = e3(np.array(pos, dtype=np.float64))
        corners = np.array([[x, y, z] for x in (s.lo[0], s.hi[0]) for y in (s.lo[1], s.hi[1]) for z in (s.lo[2], s.hi[2])])
        wc = corners @ A.T + t
        cm = s.col if not coltype.lower().startswith('visible') else s.lods[0][1]
        collides = coltype.lower() != 'none' and cm is not None and len(cm.tris)
        if collides and cm is s.col and (is_forest or uses[str(name or '').lower()] > 1):
            # each shape's collision mesh once, each instance tested through its own matrix (Pepper
            # Valley's forest alone: about 45 million triangles if every item's were written out)
            out.scl.setdefault(si, cm.tris)
            out.instance(si, A, t, wc.min(0), wc.max(0), INST_COLLIDE)
            inst_col += 1
            continue
        out.instance(si, A, t, wc.min(0), wc.max(0))
        if collides:
            col.append((cm.tris @ A.T + t).astype(np.float32))
    rep['instances_colliding_by_shape'] = inst_col
    step('collision: %d instances through their shape (%d shapes, %d triangles), %d triangles written out' % (
        inst_col, len(out.scl), sum(len(v) for v in out.scl.values()), sum(len(c) for c in col)))
    step('placed %d instances of %d shapes (%d missing: %s)' % (len(out.instances), sum(1 for v in shapes.values() if v), len(rep['missing_shapes']),
                                                                 ', '.join(str(k) for k in list(rep['missing_shapes'])[:4])))
    # decal roads and water
    roads = sorted((o for o in objs if o.get('class') == 'DecalRoad'), key=lambda o: float(o.get('renderPriority', 10) or 10))
    nroads = 0
    for o in roads:
        mname = o.get('Material') or o.get('material') or ''
        if not mname or 'invisible' in mname.lower() or mats.info(mname) is None:
            rep['skipped']['DecalRoad (%s)' % (mname or 'no material')] += 1
            continue
        # hidden: a layout the level's scripts show (Pepper Valley's 55, among them a race track's 26 BlankWhite
        # guides: 75,000 m2 drawn as plain grey bands across the desert)
        if o.get('hidden') in (True, 1, '1', 'true') or in_hidden(o):
            rep['skipped']['DecalRoad hidden'] += 1
            continue
        m = road_mesh(o, height_at)
        if m is None:
            continue
        mi = out.mesh(m, F_DECAL)
        si = out.shape([(0, mi)])
        lo_, hi_ = m.tris.reshape(-1, 3).min(0), m.tris.reshape(-1, 3).max(0)
        out.instance(si, np.eye(3), np.zeros(3), lo_, hi_)
        nroads += 1
    rep['roads'] = nroads
    # mesh roads: solid on every face (as in BeamNG), drawn where their material shows (Pepper Valley:
    # 54 of 97 are road_invisible, ramps and walls only the cars feel)
    nmr, nmr_inv = 0, 0
    for o in objs:
        if o.get('class') != 'MeshRoad' or o.get('hidden') in (True, 1, '1', 'true') or in_hidden(o):
            continue
        parts = mesh_road(o)
        if not parts:
            continue
        drawn = []
        for m, mname in parts:
            col.append(m.tris.astype(np.float32))
            if mname and 'invisible' not in mname.lower() and mats.info(mname) is not None:
                drawn.append(m)
        nmr += 1
        if not drawn:
            nmr_inv += 1
            continue
        mm = merge(drawn)
        mi = out.mesh(mm)
        si = out.shape([(0, mi)])
        out.instance(si, np.eye(3), np.zeros(3), mm.tris.reshape(-1, 3).min(0), mm.tris.reshape(-1, 3).max(0))
    rep['mesh_roads'] = {'built': nmr, 'collision only': nmr_inv}
    nwater = 0
    for o in objs:
        c = o.get('class')
        if c not in ('WaterBlock', 'WaterPlane'):
            continue
        pos = np.array(o.get('position', [0, 0, 0]), dtype=np.float64)
        if c == 'WaterPlane':
            if ter_lo is None:
                continue
            lo2, hi2 = -ter_hi[0] - 2000, -ter_lo[0] + 2000  # BeamNG x range (engine x is -x)
            ylo, yhi = ter_lo[2] - 2000, ter_hi[2] + 2000
            corners = [(lo2, ylo, pos[2]), (hi2, ylo, pos[2]), (hi2, yhi, pos[2]), (lo2, yhi, pos[2])]
        else:
            sc = np.array(o.get('scale', [10, 10, 1]), dtype=np.float64)
            R = rot3(o.get('rotationMatrix'))
            cs = np.array([[-0.5, -0.5, 0], [0.5, -0.5, 0], [0.5, 0.5, 0], [-0.5, 0.5, 0]]) * np.array([sc[0], sc[1], 0])
            corners = [tuple(pos + R @ c_) for c_ in cs]
        m = quad_mesh(corners, o.get('waterMaterial') or 'water', 0.05)
        mi = out.mesh(m, F_WATER)
        si = out.shape([(0, mi)])
        out.instance(si, np.eye(3), np.zeros(3), m.tris.reshape(-1, 3).min(0), m.tris.reshape(-1, 3).max(0))
        nwater += 1
    rep['water'] = nwater
    step('roads %d (skipped %s), mesh roads %s, water %d' % (nroads, dict(rep['skipped']), rep['mesh_roads'], nwater))
    nav, nst = nav_roads(objs, level)
    rep['nav'] = dict(nst, roads=len(nav), nodes=int(sum(len(r) for _, r in nav)))
    step('navigation roads (NAV1, the minimap): %d roads, %d nodes (%s)' % (
        rep['nav']['roads'], rep['nav']['nodes'], ', '.join('%s %d' % kv for kv in sorted(nst.items()))))

    # spawns, bounds, collision
    spawns = []
    for o in objs:
        if o.get('class') == 'SpawnSphere':
            R = rot3(o.get('rotationMatrix'))
            # A car's front is its -y; BeamNG's player spawn (lua/ge/spawn.lua) turns the spawn's rotation by
            # 180 degrees twice, so the car faces the sphere's -y (Pepper Valley: 16 of 20 spawns open that way).
            fwd = P @ (R @ np.array([0, -1.0, 0]))
            yaw = math.atan2(-fwd[0], -fwd[2])
            spawns.append((str(o.get('name') or 'spawn'), tuple(e3(np.array(o.get('position', [0, 0, 0]), dtype=np.float64))), yaw))
    info = {}
    if os.path.exists(os.path.join(level, 'info.json')):
        try:
            info = json.load(open(os.path.join(level, 'info.json'), encoding='utf-8', errors='replace'))
        except ValueError:
            info = {}
    default = next((i for i, s in enumerate(spawns) if s[0] == info.get('defaultSpawnPointName')), 0)
    if not spawns:
        spawns = [('origin', (0.0, 2.0, 0.0), 0.0)]
    tris = np.concatenate(col) if col else np.zeros((0, 3, 3))
    grid = collision_grid(tris)
    allb = [np.array([i[3] for i in out.instances]).min(0), np.array([i[4] for i in out.instances]).max(0)] if out.instances else [np.zeros(3), np.zeros(3)]
    lo_, hi_ = allb
    if ter_lo is not None:
        lo_, hi_ = np.minimum(lo_, ter_lo), np.maximum(hi_, ter_hi)
    inst_lo = min((float(i[3][1]) for i in out.instances if i[5] & INST_COLLIDE), default=1e30)
    lowest = float(min(ter_lo[1] if ter_lo is not None else 1e30, tris[..., 1].min() if len(tris) else 1e30, inst_lo))
    step('collision: %d triangles (%d large, always tested), the rest in %d x %d cells of %.0f m' % (len(tris), len(grid[0]), grid[4][0], grid[4][1], grid[3]))
    write_bmap(a.out, out, (tuple(lo_), tuple(hi_), lowest, spawns, default), terrain, grid, nav_section(nav))
    size = os.path.getsize(a.out)
    tri_lod0 = sum(len(out.meshes[out.shapes[i[0]][0][0][1]][1]) // 3 for i in out.instances if out.shapes[i[0]][0][0][1] != NO_MESH)
    rep.update({'bytes': size, 'textures': len(out.textures), 'texture_bytes': out.tex_bytes, 'materials': len(out.materials),
                'meshes': len(out.meshes), 'shapes': len(out.shapes), 'instances': len(out.instances), 'triangles_lod0': tri_lod0,
                'collision_triangles': int(len(tris)), 'spawns': [(s[0], [round(v, 2) for v in s[1]]) for s in spawns],
                'default_spawn': spawns[default][0], 'bounds': [[round(v, 1) for v in lo_], [round(v, 1) for v in hi_]],
                'materials_unknown': sorted(out.missing_tex), 'materials_untextured': sorted(out.untextured),
                'materials_substituted': sorted(out.substituted),
                'material_names': [k[0] for k, _ in sorted(out.mat_ids.items(), key=lambda kv: kv[1])],
                'textures_found_by_file_name': sorted(mats.found_by_name), 'seconds': round(time.time() - t0, 1)})
    rep['skipped'] = dict(rep['skipped'])
    rep['missing_shapes'] = dict(rep['missing_shapes'])
    rep['missing_shape_instances'] = dict(rep['missing_shape_instances'])
    step('%s: %.1f MB (textures %d, %.1f MB; meshes %d; instances %d; %d triangles at full detail)' % (
        a.out, size / 1e6, len(out.textures), out.tex_bytes / 1e6, len(out.meshes), len(out.instances), tri_lod0))
    if a.report:
        json.dump(rep, open(a.report, 'w'), indent=1)
    if a.mod:
        write_mod(a, level, info, spawns[default], objs, step)


def write_mod(a, level, info, spawn, objs, step):
    """A map mod: mod.json, map/level.bmap and map/scene.bin, a near-empty engine scene (the player's
    spawn and the sky; tools/tdmod_pack.py convert-map builds it from a generated main.xml)."""
    here = os.path.dirname(os.path.abspath(__file__))
    mod = os.path.abspath(a.mod)
    os.makedirs(os.path.join(mod, 'map'), exist_ok=True)
    shutil.copyfile(a.out, os.path.join(mod, 'map', 'level.bmap'))
    src = os.path.join(mod, '.scene-src')
    os.makedirs(src, exist_ok=True)
    name, pos, yaw = spawn
    li = next((o for o in objs if o.get('class') == 'LevelInfo'), {})
    fog = li.get('fogColor', [0.74, 0.82, 0.93, 1])[:3]
    sky = next((o for o in objs if o.get('class') == 'ScatterSky'), {})
    az, el = math.radians(float(sky.get('azimuth', 290) or 290)), math.radians(float(sky.get('elevation', 50) or 50))
    sun = e3(np.array([math.sin(az) * math.cos(el), math.cos(az) * math.cos(el), math.sin(el)]))
    xml = ('<scene version="5">\n'
           '  <environment template="sunny" sunDir="%.3f %.3f %.3f" fogColor="%.3f %.3f %.3f" fogParams="40 1500 0.9 2"/>\n'
           '  <spawnpoint pos="%.2f %.2f %.2f" rot="0 %.1f 0"/>\n'
           # the engine's scene needs some voxels (convert-map refuses none): one 10 cm voxel, 3 m under the
           # ground at the spawn, hidden by the BeamNG map and below anything the player stands on
           '  <voxbox pos="%.2f %.2f %.2f" size="1 1 1" color="0.3 0.3 0.3"/>\n'
           '</scene>\n') % (sun[0], sun[1], sun[2], fog[0], fog[1], fog[2], pos[0], pos[1] + 0.2, pos[2], math.degrees(yaw),
                            pos[0], pos[1] - 3.0, pos[2])
    open(os.path.join(src, 'main.xml'), 'w').write(xml)
    r = subprocess.run([sys.executable, os.path.join(here, 'tdmod_pack.py'), 'convert-map', src, '-o', os.path.join(src, 'out'), '--no-floor',
                        '--spawn', '%.2f %.2f %.2f' % (pos[0], pos[1] + 0.2, pos[2])], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit('convert-map failed:\n' + r.stdout[-2000:] + r.stderr[-2000:])
    shutil.copyfile(os.path.join(src, 'out', 'map', 'scene.bin'), os.path.join(mod, 'map', 'scene.bin'))
    prev = None
    for p in info.get('previews', []) if isinstance(info.get('previews'), list) else []:
        if os.path.exists(os.path.join(level, p)):
            prev = os.path.join(level, p)
            break
    if prev:
        im = Image.open(prev).convert('RGB')
        im.thumbnail((640, 360))
        im.save(os.path.join(mod, 'preview.jpg'), quality=85)
    title = re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', os.path.basename(level)).replace('_', ' ').title()
    mid = a.mod_id or ('beamng-' + re.sub(r'[^a-z0-9-]', '-', os.path.basename(level).lower()))[:32]
    m = {'format': 1, 'id': mid, 'name': (a.mod_name or 'BeamNG ' + title)[:40], 'version': '1.0.0', 'author': (a.mod_author or 'BeamNG (converted)')[:64],
         'type': 'map',
         'description': (a.mod_description or "BeamNG.drive's %s as BeamNG's own models: terrain, buildings, roads and props drawn as meshes, "
                         "not voxels, and indestructible. Converted from the player's own BeamNG data." % title)[:300],
         'tags': ['BeamNG', 'Test'], 'requires': {'game': 40},
         'map': {'scene': 'map/scene.bin', 'mesh': 'map/level.bmap', 'category': 'test'}}
    if prev:
        m['preview'] = 'preview.jpg'
    json.dump(m, open(os.path.join(mod, 'mod.json'), 'w'), indent=1)
    shutil.rmtree(src)
    step('mod folder %s (%s)' % (mod, mid))


if __name__ == '__main__':
    main()
