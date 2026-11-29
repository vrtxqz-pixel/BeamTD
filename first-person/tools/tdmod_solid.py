"""Solid blocks for converted maps (tdmod_pack.py convert-map, v43).

The engine keeps a piece of the fixed world in place only while it is connected,
shape to shape, to something that reaches outside the box of a hit
(splitBodyIntoIslands after App::splitDamaged; shapesTouch: solid voxels within
(scale a + scale b) / 2 + 4 cm, so only face neighbours touch). Workshop maps
are thousands of small shapes placed with small gaps: in Russian Town 951 parts
of the fixed world (87 M cells, whole building parts and every street light)
touched nothing, so any nearby hit dropped them (user reports on v41/v42: loose
props, toy-like street lights, lag). The built-in Test map is 629 big blocks
that all touch. So, like the Test map:

- shapes of the fixed world that already sit on the world grid (axis-aligned,
  the map's voxel size, placed on the grid) are merged and cut into blocks of
  BLOCK^3 voxels; rotated, finer or off-grid shapes keep their own rotation and
  voxel size (v43 re-gridded them: slanted curbs turned into stairs, user report)
  and take part only as "ghost" cells;
- every part that does not reach the ground gets a one-voxel bridge (straight
  line, at most BRIDGE_M metres) to the nearest other part or the ground; a
  bridge that meets a kept shape also fills the cells it overlaps, so the
  engine sees them touch (a ghost cell next to another shape does not count);
- each loose object's on-grid parts become one shape in its own frame, the
  others stay its own shapes, all bridged to its biggest part.

Engine independent; numpy and scipy only."""
import math

import numpy as np

BLOCK = 64             # voxels per block side (6.4 m at 0.1 m); bigger blocks cost memory (128: 1.05 GB)
PAL_MAX = 250          # colours per palette, leaving room for snow
BRIDGE_M = 1.5         # longest bridge (metres)
BRIDGE_MAX = 40        # longest bridge in voxels at any voxel size (grid padding)
WIDE_M = 4.0           # report: unconnected parts this wide reach outside most hits
HOLD_M = 8.0           # parts this wide hold by themselves (the 6 m test hits cannot contain them)
CANDIDATES = 4000      # voxels per part and direction tried as a bridge start
PASSES = 24            # bridging rounds (each joins every free part to one neighbour)
EPS = 1e-4
GHOST = 1 << 24        # material flag: a voxel of a shape kept as it is (rotated or finer),
MAT_MASK = GHOST - 1   # counted for connectivity only; bridges from it take its material
DIRS = ((0, -1, 0), (1, 0, 0), (-1, 0, 0), (0, 0, 1), (0, 0, -1), (0, 1, 0))  # down first on ties


def is_perm(R):
    return bool(np.all(np.isclose(R, np.round(R), atol=1e-5)))


def on_grid(R, scale, pos, cell):
    """A shape whose voxels are cells of the `cell` grid: axis-aligned, same size, placed
    on the grid. Only these are merged; others keep their own rotation and voxel size
    (re-gridding them turned slanted curbs into stairs, user report on v43)."""
    if not is_perm(R) or abs(scale - cell) > 1e-6:
        return False
    q = np.asarray(pos, dtype=np.float64) / cell
    return bool(np.all(np.abs(q - np.round(q)) < 1e-3))


def raster(dense, scale, R, pos, cell):
    """Voxels of a shape (dense (dz,dy,dx), voxel size `scale`, rotation R and corner
    `pos` in some frame) on that frame's grid of size `cell`: (ijk (n,3) int64, values)."""
    if (is_perm(R) and abs(scale - cell) < 1e-6) or scale < cell * 0.999:
        z, y, x = np.nonzero(dense)
        v = dense[z, y, x]
        loc = (np.stack([x, y, z], 1).astype(np.float64) + 0.5) * scale
        # Centres of a shape placed half a cell off the grid fall exactly on cell borders:
        # a small nudge keeps rounding from sending neighbours to the same cell (holes).
        return np.floor((loc @ R.T + pos) / cell + EPS).astype(np.int64), v
    # Bigger or turned voxels: sample the shape at every grid cell centre it covers.
    dz, dy, dx = dense.shape
    corners = np.array([[a * dx, b * dy, c * dz] for a in (0, 1) for b in (0, 1) for c in (0, 1)], dtype=np.float64) * scale
    w = corners @ R.T + pos
    lo = np.floor(w.min(0) / cell).astype(np.int64)
    hi = np.floor(w.max(0) / cell).astype(np.int64) + 1
    xs, zs = np.arange(lo[0], hi[0]), np.arange(lo[2], hi[2])
    gx, gz = np.meshgrid(xs, zs, indexing="xy")
    gx, gz = gx.ravel(), gz.ravel()
    per = max(1, 2000000 // max(1, len(gx)))
    out_i, out_v = [], []
    for j0 in range(lo[1], hi[1], per):
        js = np.arange(j0, min(hi[1], j0 + per))
        cx = np.tile(gx, len(js))
        cz = np.tile(gz, len(js))
        cy = np.repeat(js, len(gx))
        c = (np.stack([cx, cy, cz], 1).astype(np.float64) + 0.5) * cell
        idx = np.floor((c - pos) @ R / scale + EPS).astype(np.int64)
        ok = (idx >= 0).all(1) & (idx[:, 0] < dx) & (idx[:, 1] < dy) & (idx[:, 2] < dz)
        vv = np.zeros(len(c), dtype=dense.dtype)
        vv[ok] = dense[idx[ok, 2], idx[ok, 1], idx[ok, 0]]
        keep = vv != 0
        out_i.append(np.stack([cx[keep], cy[keep], cz[keep]], 1))
        out_v.append(vv[keep])
    if not out_i:
        return np.zeros((0, 3), np.int64), np.zeros(0, dense.dtype)
    return np.concatenate(out_i), np.concatenate(out_v)


class Materials:
    """Palette entries (34 bytes) shared across palettes: global id 1.. per distinct entry."""

    def __init__(self):
        self.ids, self.entries = {}, [None]

    def lut(self, pal):
        out = np.zeros(256, dtype=np.int32)
        for i in range(1, 256):
            b = bytes(pal[i * 34:(i + 1) * 34])
            g = self.ids.get(b)
            if g is None:
                g = self.ids[b] = len(self.entries)
                self.entries.append(b)
            out[i] = g
        return out


class Voxels:
    """A sparse voxel set on one grid: sorted int64 keys, material ids, later writes win."""

    def __init__(self, ijk, mat):
        self.lo = ijk.min(0) - BRIDGE_MAX - 2
        hi = ijk.max(0) + BRIDGE_MAX + 2
        self.n = hi - self.lo + 1
        self.set(ijk, mat)

    @classmethod
    def from_parts(cls, ii, mm):
        """Voxels(np.concatenate(ii), np.concatenate(mm)) without ever holding all the
        coordinates at once: each part's (n,3) int64 cells are dropped from `ii` as soon as
        its keys are made, and the lists are emptied. A whole map's fixed world at 0.1 m
        (Russian Town with v49's voxagons: 68 M cells) did not fit in 8 GiB otherwise."""
        parts = [p for p in ii if len(p)]
        if not parts:
            return cls(np.concatenate(ii), np.concatenate(mm).astype(np.int32))
        self = cls.__new__(cls)
        self.lo = np.min([p.min(0) for p in parts], 0) - BRIDGE_MAX - 2
        hi = np.max([p.max(0) for p in parts], 0) + BRIDGE_MAX + 2
        self.n = hi - self.lo + 1
        del parts
        for i in range(len(ii)):
            ii[i] = self.key(ii[i])
        k = np.concatenate(ii)
        ii.clear()
        mat = np.concatenate(mm).astype(np.int32, copy=False)
        mm.clear()
        self._set_keys(k, mat)
        return self

    def key(self, ijk):
        k = ijk[:, 0] - self.lo[0]
        k *= self.n[1]
        k += ijk[:, 1] - self.lo[1]
        k *= self.n[2]
        k += ijk[:, 2] - self.lo[2]
        return k

    def coords(self, keys):
        z = keys % self.n[2]
        r = keys // self.n[2]
        return np.stack([r // self.n[1], r % self.n[1], z], 1) + self.lo

    def block_keys(self, keys, block):
        """Each cell's block (floor of its coordinates / block) as one int64 that sorts
        like the (bx, by, bz) rows, computed a slice at a time."""
        b0 = np.floor_divide(self.lo, block)
        nb = np.floor_divide(self.lo + self.n - 1, block) - b0 + 1
        out = np.empty(len(keys), dtype=np.int64)
        for s in range(0, len(keys), 1 << 22):
            b = np.floor_divide(self.coords(keys[s:s + (1 << 22)]), block) - b0
            out[s:s + len(b)] = (b[:, 0] * nb[1] + b[:, 1]) * nb[2] + b[:, 2]
        return out

    def set(self, ijk, mat):
        self._set_keys(self.key(ijk), mat)

    def _set_keys(self, k, mat):
        # Keep the last write of each cell: a stable sort keeps writes to one cell in
        # order, so the last of each run is the last write (np.unique on the reversed
        # keys gave the same, with two more full-size copies).
        order = np.argsort(k, kind="stable")
        k = k[order]
        last = np.empty(len(k), dtype=bool)
        last[-1:] = True
        np.not_equal(k[1:], k[:-1], out=last[:-1])
        self.keys = k[last]
        self.mat = mat[order[last]]

    def find(self, keys):
        """Index of each key in the set, or -1."""
        p = np.searchsorted(self.keys, keys)
        p[p >= len(self.keys)] = 0
        return np.where(self.keys[p] == keys, p, -1)

    def inside(self, ijk):
        q = ijk - self.lo
        return ((q >= 0) & (q < self.n)).all(1)

    def components(self):
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import connected_components
        n = len(self.keys)
        rows, cols = [], []
        for d in ((1, 0, 0), (0, 1, 0), (0, 0, 1)):
            delta = (d[0] * self.n[1] + d[1]) * self.n[2] + d[2]
            j = self.find(self.keys + delta)
            ok = j >= 0
            # A cell of a shape kept as it is only approximates it: next to a merged voxel it
            # may be too far for the engine to count as touching (shapesTouch), so only a
            # ghost connects only to cells of the same kept shape; bridges join the rest.
            gi = self.mat >= GHOST
            a, b = np.nonzero(ok)[0], j[ok]
            ok[ok] &= (~gi[a] & ~gi[b]) | (gi[a] & (self.mat[a] == self.mat[b]))
            rows.append(np.nonzero(ok)[0].astype(np.int32))
            cols.append(j[ok].astype(np.int32))
        r, c = np.concatenate(rows), np.concatenate(cols)
        g = coo_matrix((np.ones(len(r), dtype=np.int8), (r, c)), shape=(n, n))
        return connected_components(g, directed=False)


def connect(vox, anchored, cell, ground=None, rng=None, big=None, ghost_mat=None, hold=None):
    """Bridge parts of `vox` that are not connected to an anchored voxel. `anchored`:
    bool per voxel. `ground(ijk)`: bool, cell touches the ground (also anchored).
    Returns a report; bridge voxels are added to `vox`."""
    rng = rng or np.random.default_rng(3)
    steps = min(BRIDGE_MAX, max(1, int(round(BRIDGE_M / cell))))
    ncomp, lab = vox.components()
    parent = list(range(ncomp + 1))  # ncomp = the ground
    GROUND = ncomp

    def root(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    anch = np.zeros(ncomp + 1, dtype=bool)
    if anchored is None:  # a loose object: everything joins its biggest part
        anchored = lab == int(np.argmax(np.bincount(lab)))
    anch[np.unique(lab[anchored])] = True
    if hold:  # parts this many voxels across are held by themselves: wider than any hit box
        c = vox.coords(vox.keys)
        lo = np.full((ncomp, 3), 1 << 40, dtype=np.int64)
        hi = np.full((ncomp, 3), -(1 << 40), dtype=np.int64)
        np.minimum.at(lo, lab, c)
        np.maximum.at(hi, lab, c)
        del c
        anch[:ncomp] |= (hi - lo + 1).max(1) >= hold
    anch[GROUND] = True
    rep = {"parts": int(ncomp), "parts_connected": int(anch[:ncomp].sum()), "bridges": 0, "bridge_voxels": 0}
    new_i, new_m = [], []
    rep["passes"] = []
    for _ in range(PASSES):
        roots = np.array([root(a) for a in range(ncomp)], dtype=np.int64)
        rooted_anch = np.zeros(ncomp + 1, dtype=bool)
        rooted_anch[roots[anch[:ncomp]]] = True
        free = ~rooted_anch[roots[lab]]
        if not free.any():
            break
        idx = np.nonzero(free)[0]
        # at most CANDIDATES per part: a random sample of each part's voxels
        order = idx[np.lexsort((rng.random(len(idx)), lab[idx]))]
        lb = lab[order]
        start = np.searchsorted(lb, lb, side="left")
        cand = order[(np.arange(len(order)) - start) < CANDIDATES * 2]
        # per part: shortest bridge found (steps, voxel, direction, target, to ground)
        bs = np.full(ncomp + 1, steps + 1, dtype=np.int64)
        bv = np.zeros(ncomp + 1, dtype=np.int64)
        bd = np.zeros(ncomp + 1, dtype=np.int64)
        bt = np.zeros(ncomp + 1, dtype=np.int64)
        bg = np.zeros(ncomp + 1, dtype=bool)
        cijk = vox.coords(vox.keys[cand])
        croot = roots[lab[cand]]
        for di, d in enumerate(DIRS):
            dv = np.array(d, dtype=np.int64)
            nb = vox.find(vox.key(np.clip(cijk + dv, vox.lo, vox.lo + vox.n - 1)))
            # a start: the next cell is empty, or belongs to another part (a ghost next to
            # a merged voxel does not count as touching, so the bridge fills that cell)
            other = np.zeros(len(nb), dtype=bool)
            other[nb >= 0] = roots[lab[nb[nb >= 0]]] != croot[nb >= 0]
            surf = ((nb < 0) | other) & vox.inside(cijk + dv)
            si = np.nonzero(surf)[0]
            alive = np.ones(len(si), dtype=bool)
            for s in range(1, steps + 1):
                if not alive.any():
                    break
                p = cijk[si] + dv * s
                alive &= vox.inside(p)
                k = np.full(len(si), -1, dtype=np.int64)
                k[alive] = vox.find(vox.key(p[alive]))
                tgt = np.full(len(si), -1, dtype=np.int64)
                hit_other = alive & (k >= 0)
                tgt[hit_other] = roots[lab[k[hit_other]]]
                own = hit_other & (tgt == croot[si])
                alive &= ~own  # ran into its own part: try elsewhere
                hit_other &= ~own
                hit_ground = np.zeros(len(si), dtype=bool)
                if ground is not None:
                    hit_ground = alive & ~hit_other & ground(p)
                hit = np.nonzero(hit_other | hit_ground)[0]
                if len(hit):
                    parts, first = np.unique(croot[si[hit]], return_index=True)
                    h = hit[first]
                    better = bs[parts] > s
                    parts, h = parts[better], h[better]
                    bs[parts] = s
                    bv[parts] = cand[si[h]]
                    bd[parts] = di
                    bg[parts] = hit_ground[h]
                    bt[parts] = np.where(hit_ground[h], GROUND, tgt[h])
                alive[hit] = False
        found = np.nonzero(bs[:ncomp] <= steps)[0]
        rep["passes"].append(int(len(found)))
        if not len(found):
            break
        changed = False
        for part in found:
            s, vi, di, target, to_ground = int(bs[part]), int(bv[part]), int(bd[part]), int(bt[part]), bool(bg[part])
            if root(part) == root(target):
                continue
            o = vox.coords(vox.keys[vi:vi + 1])[0]
            dv = np.array(DIRS[di])
            n = s if to_ground else s - 1
            # A ghost cell (a shape kept as it is) only approximates that shape's voxels:
            # the bridge also fills the ghost cells at its ends, so it overlaps the shape
            # and the engine sees the two touch.
            t0 = 0 if vox.mat[vi] & GHOST else 1
            if not to_ground:
                end = vox.find(vox.key((o + dv * s)[None, :]))[0]
                if end >= 0 and vox.mat[end] & GHOST:
                    n = s
            for t in range(t0, n + 1):
                new_i.append(o + dv * t)
                m = vox.mat[vi]
                new_m.append(ghost_mat[m & MAT_MASK] if m >= GHOST and ghost_mat is not None else m & MAT_MASK)
            parent[root(part)] = root(target)
            rep["bridges"] += 1
            rep["bridge_voxels"] += n - t0 + 1
            changed = True
        # anchoring follows the unions
        for a in range(ncomp):
            if anch[a]:
                anch[root(a)] = True
        if not changed:
            break
    roots = np.array([root(a) for a in range(ncomp)], dtype=np.int64)
    ok = np.zeros(ncomp, dtype=bool)
    for a in range(ncomp):
        ok[a] = anch[a] or anch[roots[a]]
    rep["parts_unconnected"] = int((~ok).sum())
    # what is left unconnected but this many voxels across reaches outside most hits
    # (the engine keeps those); report the small ones apart
    c = vox.coords(vox.keys)
    lo = np.full((ncomp, 3), 1 << 40, dtype=np.int64)
    hi = np.full((ncomp, 3), -(1 << 40), dtype=np.int64)
    np.minimum.at(lo, lab, c)
    np.maximum.at(hi, lab, c)
    del c
    wide = (hi - lo + 1).max(1) >= (big or 1 << 30)
    rep["parts_unconnected_small"] = int((~ok & ~wide).sum())
    rep["voxels_unconnected_small"] = int((~ok & ~wide)[lab].sum())
    rep["voxels_unconnected"] = int((~ok[lab]).sum())
    if rep["parts_unconnected"]:
        # the biggest ones, for the report
        bad = np.nonzero(~ok)[0]
        sizes = np.bincount(lab, minlength=ncomp)[bad]
        top = bad[np.argsort(-sizes)[:12]]
        rep["largest_unconnected"] = []
        for a in top:
            c = vox.coords(vox.keys[lab == a])
            rep["largest_unconnected"].append({"voxels": int(len(c)), "min_m": [round(float(x) * cell, 1) for x in c.min(0)],
                                               "max_m": [round(float(x) * cell, 1) for x in c.max(0)]})
    if new_i:
        bi = np.array(new_i, dtype=np.int64)
        bm = np.array(new_m, dtype=vox.mat.dtype)
        # bridges never replace solid voxels, but do fill ghost cells
        at = vox.find(vox.key(bi))
        free = (at < 0) | ((at >= 0) & ((vox.mat[np.maximum(at, 0)] & GHOST) != 0) & (vox.mat[np.maximum(at, 0)] > 0))
        bi, bm = bi[free], bm[free]
        old = vox.coords(vox.keys)
        vox.set(np.concatenate([old, bi]), np.concatenate([vox.mat, bm]))  # later writes win
    return rep


def ground_heights(shapes, cell):
    """Top of the heightmap ground per grid column: (x0, z0, H) with H[z, x] in metres."""
    gs = [s for s in shapes if s.ground and not s.floor and is_perm(np.array(s.R).reshape(3, 3)) and s.R[4] > 0]
    if not gs:
        return None
    lo = np.min([[s.pos[0], s.pos[2]] for s in gs], 0)
    hi = np.max([[s.pos[0] + s.dims[0] * s.scale, s.pos[2] + s.dims[2] * s.scale] for s in gs], 0)
    x0, z0 = int(math.floor(lo[0] / cell)), int(math.floor(lo[1] / cell))
    nx, nz = int(math.ceil(hi[0] / cell)) - x0 + 1, int(math.ceil(hi[1] / cell)) - z0 + 1
    H = np.full((nz, nx), -np.inf, dtype=np.float32)
    for s in gs:
        dz, dy, dx = s.dense.shape
        nzm = s.dense != 0
        has = nzm.any(axis=1)
        top = dy - 1 - np.argmax(nzm[:, ::-1, :], axis=1)
        yt = (s.pos[1] + (top + 1) * s.scale).astype(np.float32)
        yt[~has] = -np.inf
        r = max(1, int(round(s.scale / cell)))
        yt = np.repeat(np.repeat(yt, r, axis=0), r, axis=1)
        ix = int(round(s.pos[0] / cell)) - x0
        iz = int(round(s.pos[2] / cell)) - z0
        sub = H[iz:iz + yt.shape[0], ix:ix + yt.shape[1]]
        np.maximum(sub, yt[:sub.shape[0], :sub.shape[1]], out=sub)
    return x0, z0, H


def ground_test(gh, cell):
    """ijk -> the cell's bottom is at or under the ground surface (touches the ground)."""
    x0, z0, H = gh

    def f(ijk):
        ix, iz = ijk[:, 0] - x0, ijk[:, 2] - z0
        ok = (ix >= 0) & (ix < H.shape[1]) & (iz >= 0) & (iz < H.shape[0])
        out = np.zeros(len(ijk), dtype=bool)
        out[ok] = ijk[ok, 1] * cell <= H[iz[ok], ix[ok]] + 1e-4
        return out
    return f


def quantize(gids, counts, entries, limit):
    """Map a set of material ids to at most `limit` of them (most used kept; others to
    the nearest kept colour of the same kind)."""
    import struct
    order = np.argsort(-counts)
    keep = gids[order[:limit]]
    m = {}

    def feat(g):
        b = entries[g]
        r, gg, bb = struct.unpack_from("<3f", b, 1)
        a = struct.unpack_from("<f", b, 13)[0]
        e = struct.unpack_from("<f", b, 29)[0]
        return np.array([r, gg, bb, 4.0 * (a < 0.999), 4.0 * (e > 0), 0.5 * b[0]])

    kf = np.array([feat(g) for g in keep])
    for g in gids[order[limit:]]:
        d = ((kf - feat(g)) ** 2).sum(1)
        m[int(g)] = int(keep[int(np.argmin(d))])
    return m


class PalettePool:
    """Palettes of at most PAL_MAX entries shared between blocks and objects."""

    def __init__(self):
        self.sets = []

    def place(self, gset):
        best, bi = -1, -1
        for i, p in enumerate(self.sets):
            if len(p | gset) <= PAL_MAX:
                score = len(p & gset)
                if score > best:
                    best, bi = score, i
        if bi < 0:
            self.sets.append(set(gset))
            return len(self.sets) - 1
        self.sets[bi] |= gset
        return bi
