#!/usr/bin/env python3
"""BeamNG vehicle meshes for the soft-body converter (tools/beam_convert.py): Collada geometry
placed by its scene nodes, the vehicle's materials (*.materials.json, matched by mapTo) and their
textures, sampled per point the way BeamNG layers them: each stage's colour map times its
diffuseColor (times the paint colour where instanceDiffuse is set), drawn over the stages below it
by the map's alpha. numpy + Pillow (DXT1/DXT5/BC5/BC7 DDS)."""
import os, re, xml.etree.ElementTree as ET
import numpy as np
from PIL import Image

import beam_jbeam as jb

NS = '{http://www.collada.org/2005/11/COLLADASchema}'


def _floats(text):
    return np.array(text.split(), dtype=np.float64) if text and text.strip() else np.zeros(0)


def _ints(text):
    return np.array(text.split(), dtype=np.int64) if text and text.strip() else np.zeros(0, dtype=np.int64)


class Mesh:
    """Triangles of one scene node: positions (T,3,3) in its parent's space, normals (T,3,3) in the
    same space (unit; the face normal where the file has none), uvs (T,3,2), materials."""

    def __init__(self, name):
        self.name = name
        self.tris = np.zeros((0, 3, 3))
        self.nrms = np.zeros((0, 3, 3))
        self.uvs = np.zeros((0, 3, 2))
        self.mat = []  # per-triangle material name
        self.world = np.eye(4)  # v94: the node's matrix (its origin and axes: a prop turns about them)
        self.unit = 1.0


def face_normals(tris):
    n = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    return np.repeat(n[:, None, :], 3, axis=1)


class Collada:
    def __init__(self, path):
        self.path = path
        root = ET.parse(path).getroot()
        # <asset><unit meter="0.01"/>: the common wheels, tyres and hubcaps are modelled in centimetres
        self.unit = 1.0
        u = root.find('%sasset/%sunit' % (NS, NS))
        if u is not None:
            try:
                self.unit = float(u.get('meter', '1'))
            except ValueError:
                self.unit = 1.0
        self.materials = {}
        for m in root.iter(NS + 'material'):
            self.materials[m.get('id')] = m.get('name') or re.sub(r'-material$', '', m.get('id', ''))
        self.geoms = {}
        for g in root.iter(NS + 'geometry'):
            self.geoms[g.get('id')] = g
        self.nodes = {}
        # every node holding geometry, in file order (the cars' lookup by name keeps the first of a
        # name): (its name or None, the nearest name up its parents, the names up its parents, world
        # matrix, instance_geometry elements). A level's shape can hang each detail level's mesh in an
        # unnamed node under the level's named one (Pepper Valley's caravans: s_motorhome_01_L450).
        self.geo_nodes = []
        for vs in root.iter(NS + 'visual_scene'):
            for n in vs.findall(NS + 'node'):
                self._walk(n, np.eye(4))

    def _walk(self, node, parent, up=()):
        m = np.eye(4)
        for ch in node:
            tag = ch.tag.replace(NS, '')
            if tag == 'matrix':
                m = m @ _floats(ch.text).reshape(4, 4)
            elif tag == 'translate':
                t = np.eye(4)
                t[:3, 3] = _floats(ch.text)
                m = m @ t
            elif tag == 'scale':
                s = np.eye(4)
                s[0, 0], s[1, 1], s[2, 2] = _floats(ch.text)
                m = m @ s
            elif tag == 'rotate':
                ax = _floats(ch.text)
                a = np.radians(ax[3])
                k = ax[:3] / (np.linalg.norm(ax[:3]) or 1)
                K = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
                r = np.eye(4)
                r[:3, :3] = np.eye(3) + np.sin(a) * K + (1 - np.cos(a)) * (K @ K)
                m = m @ r
        world = parent @ m
        name = node.get('name') or node.get('id')
        insts = node.findall(NS + 'instance_geometry')
        if insts and name not in self.nodes:
            self.nodes[name] = (world, insts)
        if insts:
            self.geo_nodes.append((name, name or next((a for a in reversed(up) if a), None), up, world, insts))
        for ch in node.findall(NS + 'node'):
            self._walk(ch, world, up + (name,))

    def mesh(self, name):
        if name not in self.nodes:
            return None
        world, insts = self.nodes[name]
        return self._build(name, world, insts)

    def geo_mesh(self, i):
        """The mesh of geo_nodes[i], named by the nearest name up from it."""
        name, eff, up, world, insts = self.geo_nodes[i]
        return self._build(eff or '', world, insts)

    def _build(self, name, world, insts):
        out = Mesh(name)
        out.world, out.unit = world, self.unit
        tris, nrms, uvs, mats = [], [], [], []
        for inst in insts:
            g = self.geoms.get(inst.get('url', '').lstrip('#'))
            if g is None:
                continue
            binds = {}
            for im in inst.iter(NS + 'instance_material'):
                binds[im.get('symbol')] = self.materials.get(im.get('target', '').lstrip('#'), im.get('symbol'))
            t, nn, u, mm = self._geometry(g, binds)
            if len(t):
                tris.append(t)
                nrms.append(nn)
                uvs.append(u)
                mats += mm
        if not tris:
            return out
        t = np.concatenate(tris)
        h = np.concatenate([t, np.ones(t.shape[:2] + (1,))], axis=2)
        out.tris = (h @ world.T)[:, :, :3] * self.unit
        # normals by the inverse transpose of the node's matrix (row vectors: n @ inv(W))
        try:
            nw = np.concatenate(nrms) @ np.linalg.inv(world[:3, :3])
            nw /= np.maximum(np.linalg.norm(nw, axis=2, keepdims=True), 1e-12)
        except np.linalg.LinAlgError:
            nw = face_normals(out.tris)
        out.nrms = nw
        out.uvs = np.concatenate(uvs)
        out.mat = mats
        return out

    def _geometry(self, g, binds):
        mesh = g.find(NS + 'mesh')
        if mesh is None:
            return np.zeros((0, 3, 3)), np.zeros((0, 3, 3)), np.zeros((0, 3, 2)), []
        sources = {}
        for s in mesh.findall(NS + 'source'):
            fa = s.find(NS + 'float_array')
            acc = s.find('%stechnique_common/%saccessor' % (NS, NS))
            stride = int(acc.get('stride', '1')) if acc is not None else 1
            if fa is not None:
                sources[s.get('id')] = _floats(fa.text).reshape(-1, stride)
        verts, vnorms = {}, {}
        for v in mesh.findall(NS + 'vertices'):
            for inp in v.findall(NS + 'input'):
                if inp.get('semantic') == 'POSITION':
                    verts[v.get('id')] = inp.get('source', '').lstrip('#')
                elif inp.get('semantic') == 'NORMAL':
                    vnorms[v.get('id')] = inp.get('source', '').lstrip('#')
        T, N, U, M = [], [], [], []
        for prim in list(mesh.findall(NS + 'triangles')) + list(mesh.findall(NS + 'polylist')) + list(mesh.findall(NS + 'polygons')):
            inputs = prim.findall(NS + 'input')
            if not inputs:
                continue
            stride = max(int(i.get('offset', '0')) for i in inputs) + 1
            pos_src = uv_src = nrm_src = None
            pos_off = uv_off = nrm_off = 0
            uv_set = None
            for i in inputs:
                sem, src, off = i.get('semantic'), i.get('source', '').lstrip('#'), int(i.get('offset', '0'))
                if sem == 'VERTEX':
                    pos_src, pos_off = verts.get(src, src), off
                    if src in vnorms and nrm_src is None:
                        nrm_src, nrm_off = vnorms[src], off
                elif sem == 'NORMAL':
                    nrm_src, nrm_off = src, off
                elif sem == 'TEXCOORD':
                    st = int(i.get('set', '0'))
                    if uv_set is None or st < uv_set:
                        uv_src, uv_off, uv_set = src, off, st
            if pos_src not in sources:
                continue
            P = sources[pos_src][:, :3]
            UVs = sources.get(uv_src)
            ptxt = prim.find(NS + 'p')
            if ptxt is None:
                continue
            idx = _ints(ptxt.text).reshape(-1, stride)
            tag = prim.tag.replace(NS, '')
            if tag == 'triangles':
                corners = idx.reshape(-1, 3, stride)
            else:
                vc = prim.find(NS + 'vcount')
                counts = _ints(vc.text) if vc is not None else np.full(len(idx) // 3, 3)
                fan = []
                start = 0
                for c in counts:
                    for k in range(1, int(c) - 1):
                        fan.append((start, start + k, start + k + 1))
                    start += int(c)
                corners = idx[np.array(fan, dtype=np.int64)] if fan else np.zeros((0, 3, stride), dtype=np.int64)
            if not len(corners):
                continue
            tri = P[corners[:, :, pos_off]]
            T.append(tri)
            NS_ = sources.get(nrm_src) if nrm_src else None
            if NS_ is not None and NS_.shape[1] >= 3 and corners[:, :, nrm_off].max() < len(NS_):
                N.append(NS_[corners[:, :, nrm_off]][:, :, :3])
            else:
                N.append(face_normals(tri))
            if UVs is not None:
                U.append(UVs[corners[:, :, uv_off]][:, :, :2])
            else:
                U.append(np.zeros((len(corners), 3, 2)))
            M += [binds.get(prim.get('material'), prim.get('material') or '')] * len(corners)
        if not T:
            return np.zeros((0, 3, 3)), np.zeros((0, 3, 3)), np.zeros((0, 3, 2)), []
        return np.concatenate(T), np.concatenate(N), np.concatenate(U), M


class MeshLibrary:
    """Every Collada file of the vehicle folder, then of the common folder; a mesh is found by its
    node name (BeamNG's flexbody "mesh"). The files are indexed by their node names once and parsed
    one at a time (a parsed Collada tree is many times its file size)."""

    _NODE = re.compile(rb'<node\b[^>]*?\bname="([^"]+)"')

    def __init__(self, dirs):
        self.files = []
        for d in dirs:
            for root, _, names in sorted(os.walk(d)):
                for nm in sorted(names):
                    if nm.lower().endswith('.dae'):
                        self.files.append(os.path.join(root, nm))
        self.index = {}
        for f in self.files:
            with open(f, 'rb') as fh:
                data = fh.read()
            for m in self._NODE.finditer(data):
                self.index.setdefault(m.group(1).decode('utf-8', 'replace'), f)
            del data

    def find_many(self, names):
        """{name: Mesh} for the names found (each parsed file is dropped before the next)."""
        by_file = {}
        for n in names:
            f = self.index.get(n)
            if f:
                by_file.setdefault(f, []).append(n)
        out = {}
        for f in self.files:
            if f not in by_file:
                continue
            col = Collada(f)
            for n in by_file[f]:
                m = col.mesh(n)
                if m is not None and len(m.tris):
                    out[n] = m
            del col
        return out


class Materials:
    """BeamNG materials by the name a mesh uses (mapTo), with textures loaded on first use."""

    def __init__(self, dirs, game_roots):
        self.mats = {}
        self.roots = list(game_roots)  # folders that hold "vehicles/" (texture paths are relative to them)
        for d in dirs:
            for root, _, names in sorted(os.walk(d)):
                for nm in sorted(names):
                    if nm.endswith('.materials.json'):
                        try:
                            data = jb.loads(open(os.path.join(root, nm), encoding='utf-8', errors='replace').read())
                        except jb.JBeamError:
                            continue
                        for k, m in data.items():
                            if isinstance(m, dict):
                                m = dict(m, _dir=root)  # a bare texture name is in this folder
                                key = m.get('mapTo', k)
                                if key not in self.mats:
                                    self.mats[key] = m
                                if k not in self.mats:
                                    self.mats[k] = m
        self.tex = {}

    def locate(self, rel, here=None):
        """The file texture() would read for rel (v93: the detail maps read its DDS header), or None."""
        if not rel or not isinstance(rel, str) or rel.startswith('@'):
            return None
        base = rel.lstrip('/')
        stem, _ = os.path.splitext(base)
        for r in ([here] if here else []) + self.roots:
            for c in [os.path.join(r, base)] + [os.path.join(r, stem + ext) for ext in ('.dds', '.DDS', '.png', '.jpg')]:
                if os.path.exists(c):
                    return c
        return None

    def texture(self, rel, cap=512, here=None):
        if not rel or not isinstance(rel, str) or rel.startswith('@'):  # '@...': made by the game at run time
            return None
        if (rel, cap, here) in self.tex:
            return self.tex[(rel, cap, here)]
        img = None
        base = rel.lstrip('/')
        stem, _ = os.path.splitext(base)
        cands = []
        for r in ([here] if here else []) + self.roots:
            cands.append(os.path.join(r, base))
            for ext in ('.dds', '.DDS', '.png', '.jpg'):
                cands.append(os.path.join(r, stem + ext))
        for c in cands:
            if os.path.exists(c):
                try:
                    im = Image.open(c).convert('RGBA')
                    if max(im.size) > cap:
                        im = im.resize((min(cap, im.size[0]), min(cap, im.size[1])), Image.BILINEAR)
                    img = np.asarray(im, dtype=np.float32) / 255.0
                except Exception:
                    img = None
                break
        self.tex[(rel, cap, here)] = img
        return img

    def info(self, name):
        """(stages, glass, emissive) for a material name."""
        m = self.mats.get(name)
        if m is None:
            return None
        stages = [s for s in (m.get('Stages') or []) if isinstance(s, dict)]
        low = name.lower()
        # a cracked windshield ("*_windshield_dmg") is glass too: its colour map's alpha is the opacity
        glass = bool(m.get('translucent')) and ('glass' in low or 'windshield' in low or any('opacityMap' in s for s in stages))
        return {'stages': stages, 'glass': glass, 'name': name}


def sample(img, uv):
    """Bilinear-free nearest sample of an RGBA float image at uvs (N,2), wrapping."""
    h, w = img.shape[:2]
    x = np.mod(np.floor(uv[:, 0] * w), w).astype(np.int64)
    y = np.mod(np.floor(uv[:, 1] * h), h).astype(np.int64)
    # Collada v runs up; images are stored top row first
    y = (h - 1) - y
    return img[y, x]


def shade(materials, name, uv, paint):
    """RGBA (N,4) of material `name` at uvs, with BeamNG's stage layering and the paint colour."""
    n = len(uv)
    out = np.ones((n, 4), dtype=np.float32) * np.array([0.6, 0.6, 0.6, 1.0], dtype=np.float32)
    info = materials.info(name)
    if info is None:
        return out, False
    # stage 0 is the base layer: a null map is plain white (times its diffuseColor); every later
    # stage is drawn over what is below it by its map's alpha
    for i, st in enumerate(info['stages']):
        cm = st.get('colorMap') or st.get('baseColorMap')
        img = None if (isinstance(cm, str) and cm.endswith('null.dds')) else materials.texture(cm)
        dc = st.get('diffuseColor')
        dcv = np.array((list(dc) + [1, 1, 1, 1])[:3], dtype=np.float32) if isinstance(dc, list) and dc else np.ones(3, dtype=np.float32)
        if img is None:
            if i == 0:
                out[:, :3] = dcv * (np.array(paint[:3], dtype=np.float32) if st.get('instanceDiffuse') else 1.0)
            continue
        c = sample(img, uv).copy()
        c[:, :3] *= dcv
        if st.get('instanceDiffuse'):
            c[:, :3] *= np.array(paint[:3], dtype=np.float32)
            # the paint layer's mask tops out at alpha 0.5 (hatch_c.dds and kin): 0.5 is full paint
            c[:, 3] = np.clip(c[:, 3] * 2.0, 0.0, 1.0)
        a = c[:, 3:4]
        if i == 0:
            out[:, :3] = c[:, :3]
            out[:, 3] = a[:, 0] if info['glass'] else 1.0
        else:
            out[:, :3] = out[:, :3] * (1 - a) + c[:, :3] * a
    out[:, :3] = np.clip(out[:, :3], 0, 1)
    return out, info['glass']
