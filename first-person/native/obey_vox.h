// Obey builder: MagicaVoxel files as tdmod_pack.parse_vox / vox_instances / oriented /
// vox_geometry read them, and the scene's voxel RLE (tdmod_scene.rle_encode).
#pragma once
#include "obey_py.h"

namespace obey {

const int64_t kMib = 1 << 20;
const int64_t kLimDense = 24 * kMib;  // MAX_DENSE

// A Python number that may be an int or a float (int-only arithmetic keeps ints: no -0.0).
struct PyNum {
    bool isInt;
    int64_t i;
    double d;
    double f() const { return isInt ? (double)i : d; }
};
inline PyNum pnI(int64_t v) { return PyNum{true, v, 0.0}; }
inline PyNum pnF(double v) { return PyNum{false, 0, v}; }
inline PyNum pnAdd(PyNum a, PyNum b) { return a.isInt && b.isInt ? pnI(a.i + b.i) : pnF(a.f() + b.f()); }
inline PyNum pnSub(PyNum a, PyNum b) { return a.isInt && b.isInt ? pnI(a.i - b.i) : pnF(a.f() - b.f()); }
inline PyNum pnNeg(PyNum a) { return a.isInt ? pnI(-a.i) : pnF(-a.d); }
inline bool pnLess(PyNum a, PyNum b) { return a.f() < b.f(); }  // small ints: exact

// ---- parse_vox -------------------------------------------------------------------------
struct VStr {
    char* p = nullptr;  // decoded (utf-8 "replace"), may hold NULs
    size_t n = 0;
    bool set = false;
};
inline void vsFree(VStr& s) { xfree(s.p); s = VStr(); }

struct VModel {
    int dims[3];
    uint8_t* pts;  // x y z colour, count * 4
    int64_t count;
};
enum { kTrn = 1, kGrp = 2, kShp = 3 };
struct VNode {
    int32_t nid;
    uint8_t type;
    bool hidden;  // attr _hidden == "1"
    VStr name;    // attr _name
    int32_t child, layer;  // trn
    VStr r, t;             // trn frame 0: _r, _t
    Vec<int32_t> kids;     // grp children
    bool hasModel;         // shp: models[0]
    int32_t model;
};
struct VMat {
    VStr type, alpha, emit, flux;
};
struct Vox {
    Vec<VModel> models;
    Vec<VNode> nodes;      // first-insertion order (a dict)
    Vec<int32_t> layerIds;
    Vec<uint8_t> layerHidden;
    VMat mats[256];        // ids 1..255 (only those are read)
    uint8_t rgba[1024];
    bool hasRgba = false;
    bool frozen = false;   // warning "VOX animation frozen at first frame"
    int pi;
    Vec<int32_t> slots;    // nid -> index into nodes (open addressing, -1 empty)
};
inline void nodeFree(VNode& n) {
    vsFree(n.name);
    vsFree(n.r);
    vsFree(n.t);
    n.kids.release();
}
inline void voxFree(Vox* v) {
    if (!v) return;
    for (size_t i = 0; i < v->models.n; ++i) xfree(v->models[i].pts);
    v->models.release();
    for (size_t i = 0; i < v->nodes.n; ++i) nodeFree(v->nodes[i]);
    v->nodes.release();
    v->layerIds.release();
    v->layerHidden.release();
    v->slots.release();
    for (int i = 0; i < 256; ++i) {
        vsFree(v->mats[i].type);
        vsFree(v->mats[i].alpha);
        vsFree(v->mats[i].emit);
        vsFree(v->mats[i].flux);
    }
    xfree(v);
}

struct VReader {
    const uint8_t* d;
    size_t n, pos;
    Err* e;
    bool i(int32_t* out) {
        if (pos + 4 > n) return fail(*e, "truncated VOX data");
        uint32_t u = (uint32_t)d[pos] | (uint32_t)d[pos + 1] << 8 | (uint32_t)d[pos + 2] << 16 | (uint32_t)d[pos + 3] << 24;
        *out = (int32_t)u;
        pos += 4;
        return true;
    }
    // s(): raw bytes of the string
    bool s(const uint8_t** p, size_t* len) {
        int32_t k = 0;
        if (!i(&k)) return false;
        if (k < 0 || k > kMib || pos + (size_t)k > n) return fail(*e, "invalid VOX string");
        *p = d + pos;
        *len = (size_t)k;
        pos += (size_t)k;
        return true;
    }
    // d(): keeps the values of the wanted keys (the last one wins, as in a dict)
    bool dict(const char* const* keys, VStr* vals, int nkeys) {
        int32_t k = 0;
        if (!i(&k)) return false;
        if (k < 0 || k > 4096) return fail(*e, "invalid VOX dictionary");
        for (int32_t j = 0; j < k; ++j) {
            const uint8_t *kp = nullptr, *vp = nullptr;
            size_t kl = 0, vl = 0;
            if (!s(&kp, &kl) || !s(&vp, &vl)) return false;
            for (int w = 0; w < nkeys; ++w) {
                if (strlen(keys[w]) == kl && !memcmp(keys[w], kp, kl)) {
                    vsFree(vals[w]);
                    vals[w].p = decodeReplace(vp, vl, &vals[w].n);
                    if (!vals[w].p) return fail(*e, "out of memory");
                    vals[w].set = true;
                }
            }
        }
        return true;
    }
};

inline bool vsIs(const VStr& s, const char* v) { return s.set && s.n == strlen(v) && !memcmp(s.p, v, s.n); }

inline size_t nodeSlot(const Vox* v, int32_t nid, bool* found) {
    size_t mask = v->slots.n - 1, at = ((uint32_t)nid * 2654435761u) & mask;
    while (v->slots[at] >= 0) {
        if (v->nodes[(size_t)v->slots[at]].nid == nid) { *found = true; return at; }
        at = (at + 1) & mask;
    }
    *found = false;
    return at;
}
inline int findNode(const Vox* v, int32_t nid) {
    if (!v->slots.n) return -1;
    bool f;
    size_t at = nodeSlot(v, nid, &f);
    return f ? v->slots[at] : -1;
}

// tdmod_pack.display_order: MagicaVoxel's IMAP chunk shows colour index imap[s - 1] in palette
// slot s, and Teardown takes a colour's material row (glass 1-8, ...) and the hole slot 255 from
// that slot. Voxels, colours and MATL entries are renumbered into slot order; only a
// permutation that keeps index 0 last counts, anything else keeps the file order.
inline void displayOrder(Vox* v, const uint8_t imap[256]) {
    if (imap[255] != 0) return;
    bool seen[256] = {}, ident = true;
    for (int s = 0; s < 256; ++s) {
        if (seen[imap[s]]) return;
        seen[imap[s]] = true;
        if (s < 255 && imap[s] != s + 1) ident = false;
    }
    if (ident) return;
    uint8_t slot[256] = {};
    for (int s = 0; s < 255; ++s) slot[imap[s]] = (uint8_t)(s + 1);
    for (size_t i = 0; i < v->models.n; ++i) {
        VModel& m = v->models[i];
        for (int64_t k = 0; k < m.count; ++k) m.pts[4 * k + 3] = slot[m.pts[4 * k + 3]];
    }
    uint8_t rgba[1024];
    memcpy(rgba, v->rgba, sizeof rgba);
    for (int s = 0; s < 255; ++s) memcpy(v->rgba + 4 * s, rgba + 4 * (imap[s] - 1), 4);
    // every id 1..255 moves to exactly one slot, so each owned string keeps one owner
    VMat mats[256];
    memcpy((void*)mats, (const void*)v->mats, sizeof mats);
    for (int s = 0; s < 255; ++s) v->mats[s + 1] = mats[imap[s]];
}

// tdmod_pack.parse_vox. Returns nullptr with e set.
inline Vox* parseVox(const uint8_t* a, size_t nTotal, Err& e, const Progress* prog = nullptr) {
    if (nTotal < 4 || memcmp(a, "VOX ", 4)) { fail(e, "not a MagicaVoxel file"); return nullptr; }
    Vox* v = (Vox*)xcalloc(sizeof(Vox));  // all-zero is the empty state of every member
    if (!v) { fail(e, "out of memory"); return nullptr; }
    v->pi = -1;
    Vec<int32_t>& slots = v->slots;  // nodes may be overwritten: a dict keeps the first position
    auto slotOf = [&](int32_t nid, bool* found) { return nodeSlot(v, nid, found); };
    auto grow = [&]() {
        if (slots.n && v->nodes.n * 2 < slots.n) return true;
        size_t ns = slots.n ? slots.n * 2 : 64;
        slots.release();
        if (!slots.resize(ns)) return false;
        for (size_t i = 0; i < ns; ++i) slots[i] = -1;
        for (size_t i = 0; i < v->nodes.n; ++i) {
            bool f;
            slots[slotOf(v->nodes[i].nid, &f)] = (int32_t)i;
        }
        return true;
    };
    int dims[3];
    bool haveDims = false;
    uint8_t imap[256] = {};
    bool haveImap = false;
    size_t p = 8;
    bool ok = true;
    while (ok && p < nTotal) {
        if (p + 12 > nTotal) { ok = fail(e, "truncated VOX chunk"); break; }
        const uint8_t* t = a + p;
        uint64_t n = rd32(a + p + 4), kids = rd32(a + p + 8);
        if (p + 12 + n + kids > nTotal) { ok = fail(e, "VOX chunk outside file"); break; }
        VReader r{a + p + 12, (size_t)n, 0, &e};
        p += 12 + (size_t)n;
        if (!memcmp(t, "SIZE", 4)) {
            int32_t x = 0, y = 0, z = 0;
            ok = r.i(&x) && r.i(&y) && r.i(&z);
            if (ok && (x < 1 || x > 256 || y < 1 || y > 256 || z < 1 || z > 256)) ok = fail(e, "unsupported VOX model dimensions");
            if (ok) { dims[0] = x; dims[1] = y; dims[2] = z; haveDims = true; }
        } else if (!memcmp(t, "XYZI", 4)) {
            int32_t count;
            ok = r.i(&count);
            if (ok && (!haveDims || count < 0 || 4 + (int64_t)count * 4 != (int64_t)n)) ok = fail(e, "invalid XYZI chunk");
            if (!ok) break;
            const uint8_t* q = r.d + 4;
            for (int32_t k = 0; k < count && ok; ++k) {
                if (q[4 * k] >= dims[0] || q[4 * k + 1] >= dims[1] || q[4 * k + 2] >= dims[2] || !q[4 * k + 3])
                    ok = fail(e, "invalid voxel coordinate or colour index");
                if (!(k & 0xFFFFF) && cancelled(prog)) ok = cancelErr(e);
            }
            if (!ok) break;
            VModel m;
            memcpy(m.dims, dims, sizeof dims);
            m.count = count;
            m.pts = count ? (uint8_t*)xmalloc((size_t)count * 4) : nullptr;
            if (count && !m.pts) { ok = fail(e, "out of memory"); break; }
            if (count) memcpy(m.pts, q, (size_t)count * 4);
            if (!v->models.push(m)) { xfree(m.pts); ok = fail(e, "out of memory"); }
        } else if (!memcmp(t, "RGBA", 4)) {
            // 1,020 bytes: 255 colours for palette indices 1..255, the unused last entry left
            // out by some exporters ([TDWF] Widestreet); Teardown loads them
            if (n != 1024 && n != 1020) { ok = fail(e, "invalid RGBA chunk"); break; }
            memset(v->rgba, 0, sizeof v->rgba);
            memcpy(v->rgba, r.d, (size_t)n);
            v->hasRgba = true;
        } else if (!memcmp(t, "MATL", 4)) {
            int32_t mid;
            static const char* const keys[] = {"_type", "_alpha", "_emit", "_flux"};
            VStr vals[4];
            ok = r.i(&mid) && r.dict(keys, vals, 4);
            if (ok && mid >= 1 && mid <= 255) {
                VMat& m = v->mats[mid];  // v.mats[mid] = d(): replaces the whole dict
                vsFree(m.type); vsFree(m.alpha); vsFree(m.emit); vsFree(m.flux);
                m.type = vals[0]; m.alpha = vals[1]; m.emit = vals[2]; m.flux = vals[3];
            } else {
                for (int w = 0; w < 4; ++w) vsFree(vals[w]);
            }
        } else if (!memcmp(t, "IMAP", 4)) {
            haveImap = n == 256;  // imap = bytes(data) if n == 256 else None
            if (haveImap) memcpy(imap, r.d, 256);
        } else if (!memcmp(t, "LAYR", 4)) {
            int32_t lid;
            static const char* const keys[] = {"_hidden"};
            VStr val[1];
            ok = r.i(&lid) && r.dict(keys, val, 1);
            if (ok) {
                bool hid = vsIs(val[0], "1");
                size_t k = 0;
                while (k < v->layerIds.n && v->layerIds[k] != lid) ++k;
                if (k == v->layerIds.n) ok = v->layerIds.push(lid) && v->layerHidden.push((uint8_t)hid);
                else v->layerHidden[k] = (uint8_t)hid;
                if (!ok) fail(e, "out of memory");
            }
            vsFree(val[0]);
        } else if (!memcmp(t, "nTRN", 4) || !memcmp(t, "nGRP", 4) || !memcmp(t, "nSHP", 4)) {
            VNode nd;
            memset((void*)&nd, 0, sizeof nd);
            static const char* const akeys[] = {"_hidden", "_name"};
            VStr attr[2];
            ok = r.i(&nd.nid) && r.dict(akeys, attr, 2);
            nd.hidden = vsIs(attr[0], "1");
            vsFree(attr[0]);
            nd.name = attr[1];
            if (ok && t[1] == 'T') {
                nd.type = kTrn;
                int32_t reserved = 0, nf = 0;
                ok = r.i(&nd.child) && r.i(&reserved) && r.i(&nd.layer) && r.i(&nf);
                if (ok && (nf < 1 || nf > 4096)) ok = fail(e, "invalid VOX frame count");
                static const char* const fkeys[] = {"_r", "_t"};
                for (int32_t f = 0; f < nf && ok; ++f) {
                    VStr fv[2];
                    ok = r.dict(fkeys, fv, 2);
                    if (f == 0) { nd.r = fv[0]; nd.t = fv[1]; }
                    else { vsFree(fv[0]); vsFree(fv[1]); }
                }
                if (ok && nf > 1) v->frozen = true;
            } else if (ok && t[1] == 'G') {
                nd.type = kGrp;
                int32_t k;
                ok = r.i(&k);
                if (ok && (k < 0 || k > 100000)) ok = fail(e, "invalid VOX group");
                for (int32_t j = 0; j < k && ok; ++j) {
                    int32_t c;
                    ok = r.i(&c);
                    if (ok && !nd.kids.push(c)) ok = fail(e, "out of memory");
                }
            } else if (ok) {
                nd.type = kShp;
                int32_t k;
                ok = r.i(&k);
                if (ok && (k < 0 || k > 100000)) ok = fail(e, "invalid VOX shape node");
                for (int32_t j = 0; j < k && ok; ++j) {
                    int32_t mi = 0;
                    VStr none[1];
                    ok = r.i(&mi) && r.dict(nullptr, none, 0);
                    if (ok && j == 0) { nd.hasModel = true; nd.model = mi; }
                }
            }
            if (!ok) { nodeFree(nd); break; }
            if (!grow()) { nodeFree(nd); ok = fail(e, "out of memory"); break; }
            bool found;
            size_t at = slotOf(nd.nid, &found);
            if (found) {
                nodeFree(v->nodes[(size_t)slots[at]]);
                v->nodes[(size_t)slots[at]] = nd;
            } else if (v->nodes.push(nd)) {
                slots[at] = (int32_t)(v->nodes.n - 1);
            } else {
                nodeFree(nd);
                ok = fail(e, "out of memory");
            }
        }
    }
    if (ok && (!v->models.n || !v->hasRgba)) ok = fail(e, "VOX file needs models and an explicit RGBA palette");
    if (!ok) { voxFree(v); return nullptr; }
    if (haveImap) displayOrder(v, imap);
    return v;
}

// ---- vox_instances --------------------------------------------------------------------
struct VInst {
    int64_t model;   // as in the file (Python indexes negative ids from the end)
    int R[9];        // ints
    bool tInt;       // t is the int vector [0, 0, 0]
    double t[3];
};
inline void mulI(const int* a, const int* b, int* o) {
    for (int i = 0; i < 9; ++i) o[i] = a[(i / 3) * 3] * b[i % 3] + a[(i / 3) * 3 + 1] * b[i % 3 + 3] + a[(i / 3) * 3 + 2] * b[i % 3 + 6];
}
const int kI3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
const int kC3[9] = {1, 0, 0, 0, 0, 1, 0, -1, 0};

// tdmod_pack.rot_vox: crash = a ValueError/OverflowError in Python (not a ConvertError).
inline bool rotVox(const VStr& s, int* m, Err& e) {
    double f;
    if (!pyFloat(Str{s.p, s.n}, &f)) {
        char rep[200];
        pyRepr(s.p, rep, sizeof rep);
        return fatal(e, "could not convert string to float: %s", rep);
    }
    if (f != f) return fatal(e, "cannot convert float NaN to integer");
    if (isinf(f)) return fatal(e, "cannot convert float infinity to integer");
    // int(): bits 0..6 of a huge integral double are zero
    int64_t a = fabs(f) < 4.0e18 ? (int64_t)f : 0;
    int i = (int)(a & 3), j = (int)((a >> 2) & 3);
    if (i == j || i > 2 || j > 2) return fail(e, "invalid VOX rotation byte");
    int k = 3 - i - j, ax[3] = {i, j, k};
    for (int q = 0; q < 9; ++q) m[q] = 0;
    for (int r = 0; r < 3; ++r) m[r * 3 + ax[r]] = (a >> (4 + r)) & 1 ? -1 : 1;
    return true;
}

struct InstWalk {
    const Vox* v;
    Vec<VInst>* out;
    int steps;
    Err* e;
    Vec<int32_t> path;
    bool walk(int32_t nid, const int* R, bool tInt, const double* t, bool strip) {
        if (++steps > 100000 || path.n > 128) return fail(*e, "cyclic or oversized VOX graph");
        for (size_t i = 0; i < path.n; ++i)
            if (path[i] == nid) return fail(*e, "cyclic or oversized VOX graph");
        int ni = findNode(v, nid);
        if (ni < 0) return fail(*e, "missing VOX graph node");
        const VNode& n = v->nodes[(size_t)ni];
        if (n.hidden) return true;
        if (n.type == kTrn) {
            for (size_t k = 0; k < v->layerIds.n; ++k)
                if (v->layerIds[k] == n.layer && v->layerHidden[k]) return true;
        }
        if (!path.push(nid)) return fail(*e, "out of memory");
        bool ok = true;
        if (n.type == kTrn) {
            int r[9], R2[9];
            if (n.r.set && n.r.n) ok = rotVox(n.r, r, *e);
            else memcpy(r, kI3, sizeof r);
            if (ok) {
                mulI(R, r, R2);
                double t2[3];
                bool t2Int = tInt && strip;
                if (strip) {  // tt = [0, 0, 0] (ints): t + R*tt keeps t's type
                    for (int i = 0; i < 3; ++i) t2[i] = t[i];
                } else {
                    double tt[3];
                    ok = nums(Str{n.t.p, n.t.n}, n.t.set, 3, 0.0, tt, *e);
                    for (int i = 0; ok && i < 3; ++i) {
                        double mv = (double)R[i * 3] * tt[0] + (double)R[i * 3 + 1] * tt[1] + (double)R[i * 3 + 2] * tt[2];
                        t2[i] = (tInt ? 0.0 : t[i]) + mv;  // int 0 + float = float
                    }
                }
                if (ok) ok = walk(n.child, R2, t2Int, t2, false);
            }
        } else if (n.type == kGrp) {
            for (size_t k = 0; k < n.kids.n && ok; ++k) ok = walk(n.kids[k], R, tInt, t, false);
        } else {
            if (!n.hasModel || n.model >= (int64_t)v->models.n) ok = fail(*e, "invalid VOX model reference");
            else {
                VInst in;
                in.model = n.model;
                memcpy(in.R, R, sizeof in.R);
                in.tInt = tInt;
                for (int i = 0; i < 3; ++i) in.t[i] = tInt ? 0.0 : t[i];
                if (!out->push(in)) ok = fail(*e, "out of memory");
            }
        }
        path.n--;
        return ok;
    }
};

// tdmod_pack.vox_instances(v, name); name: nullptr or "" = none.
inline bool voxInstances(const Vox* v, const char* name, Vec<VInst>& out, Err& e) {
    InstWalk w{v, &out, 0, &e, Vec<int32_t>()};
    double z[3] = {0, 0, 0};
    bool ok;
    if (name && *name) {
        size_t nl = strlen(name);
        int match = -1, nm = 0;
        for (size_t i = 0; i < v->nodes.n; ++i) {
            const VStr& s = v->nodes[i].name;
            if (s.set && s.n == nl && !memcmp(s.p, name, nl)) { if (!nm) match = (int)i; ++nm; }
        }
        if (!nm) return fail(e, "named VOX object not found: %s", name);
        if (nm > 1) return fail(e, "ambiguous named VOX object: %s", name);
        ok = w.walk(v->nodes[(size_t)match].nid, kI3, true, z, true);
    } else if (v->nodes.n) {
        Vec<uint8_t> ref;  // nodes some trn/grp points at
        if (!ref.resize(v->nodes.n)) return fail(e, "out of memory");
        for (size_t j = 0; j < v->nodes.n; ++j) {
            const VNode& n = v->nodes[j];
            if (n.type == kTrn) { int k = findNode(v, n.child); if (k >= 0) ref[(size_t)k] = 1; }
            for (size_t c = 0; c < n.kids.n; ++c) { int k = findNode(v, n.kids[c]); if (k >= 0) ref[(size_t)k] = 1; }
        }
        int root = -1, nroots = 0;
        for (size_t i = 0; i < v->nodes.n; ++i)
            if (!ref[i]) { if (!nroots) root = (int)i; ++nroots; }
        ref.release();
        if (nroots != 1) return fail(e, "ambiguous VOX graph root");
        ok = w.walk(v->nodes[(size_t)root].nid, kI3, true, z, false);
    } else if (v->models.n == 1) {
        VInst in;
        in.model = 0;
        memcpy(in.R, kI3, sizeof in.R);
        in.tInt = true;
        in.t[0] = in.t[1] = in.t[2] = 0.0;
        ok = out.push(in) || fail(e, "out of memory");
    } else {
        ok = fail(e, "multiple VOX models without a scene graph");
    }
    w.path.release();
    return ok;
}

// models[i] with Python's negative indexing; IndexError is a crash.
inline const VModel* voxModel(const Vox* v, int64_t i, Err& e) {
    int64_t n = (int64_t)v->models.n;
    if (i < 0) i += n;
    if (i < 0 || i >= n) { fatal(e, "list index out of range"); return nullptr; }
    return &v->models[(size_t)i];
}

// ---- oriented / vox_geometry --------------------------------------------------------------
struct Orient {
    int axes[3], sign[3], dims[3];
    PyNum corner[3];
};
inline bool oriented(const VModel& m, const VInst& in, Orient& o, Err& e) {
    int M[9];
    mulI(kC3, in.R, M);
    for (int r = 0; r < 3; ++r) {
        int c = 0;
        while (c < 3 && abs(M[r * 3 + c]) != 1) ++c;
        if (c == 3) return fail(e, "VOX rotation is not axis aligned");
        o.axes[r] = c;
    }
    for (int r = 0; r < 3; ++r) {
        o.sign[r] = M[r * 3 + o.axes[r]];
        o.dims[r] = m.dims[o.axes[r]];
    }
    for (int i = 0; i < 3; ++i) {
        PyNum center = in.tInt ? pnI(0)
                               : pnF((double)kC3[i * 3] * in.t[0] + (double)kC3[i * 3 + 1] * in.t[1] + (double)kC3[i * 3 + 2] * in.t[2]);
        int64_t d = o.dims[i];
        int64_t k = o.sign[i] > 0 ? floordiv(d, 2) : -floordiv(-d, 2);
        o.corner[i] = pnSub(center, pnI(k));
    }
    return true;
}

// vox_geometry: a dense (dz, dy, dx) grid; first source voxel wins per cell.
struct Dense {
    int dims[3];
    int64_t offset[3];
    uint8_t* d;  // xcalloc'd, dims[0] * dims[1] * dims[2]
};
// The lowest and highest voxel of a non-empty model in its oriented frame, as voxGeometry places them.
inline bool voxExtent(const VModel& m, const Orient& o, int64_t mn[3], int64_t mx[3], Err& e, const Progress* prog = nullptr) {
    for (int i = 0; i < 3; ++i) { mn[i] = INT64_MAX; mx[i] = INT64_MIN; }
    for (int64_t k = 0; k < m.count; ++k) {
        for (int i = 0; i < 3; ++i) {
            int64_t c = m.pts[4 * k + o.axes[i]];
            if (o.sign[i] <= 0) c = o.dims[i] - 1 - c;
            if (c < mn[i]) mn[i] = c;
            if (c > mx[i]) mx[i] = c;
        }
        if (!(k & 0xFFFFF) && cancelled(prog)) return cancelErr(e);
    }
    return true;
}

inline bool voxGeometry(const VModel& m, const Orient& o, int step, Dense& g, bool* empty, Err& e, const Progress* prog = nullptr) {
    *empty = m.count == 0;
    g.d = nullptr;
    if (*empty) return true;
    int64_t mn[3], mx[3];
    if (!voxExtent(m, o, mn, mx, e, prog)) return false;
    auto coord = [&](int64_t k, int i) -> int64_t {
        int64_t c = m.pts[4 * k + o.axes[i]];
        return o.sign[i] > 0 ? c : o.dims[i] - 1 - c;
    };
    int64_t dims[3];
    for (int i = 0; i < 3; ++i) dims[i] = -floordiv(-(mx[i] - mn[i] + 1), step);
    if (dims[0] * dims[1] * dims[2] > kLimDense) return fatal(e, "individual voxel grid exceeds 24 MiB");
    g.d = (uint8_t*)xcalloc((size_t)(dims[0] * dims[1] * dims[2]));
    if (!g.d) return fatal(e, "out of memory");
    for (int i = 0; i < 3; ++i) { g.dims[i] = (int)dims[i]; g.offset[i] = mn[i]; }
    for (int64_t k = 0; k < m.count; ++k) {
        if (!(k & 0xFFFFF) && cancelled(prog)) { xfree(g.d); g.d = nullptr; return cancelErr(e); }
        int64_t x = floordiv(coord(k, 0) - mn[0], step), y = floordiv(coord(k, 1) - mn[1], step), z = floordiv(coord(k, 2) - mn[2], step);
        uint8_t& cell = g.d[x + dims[0] * (y + dims[1] * z)];
        if (!cell) cell = m.pts[4 * k + 3];
    }
    return true;
}

// ---- RLE (tdmod_scene.rle_encode): (count - 1, value) pairs, runs of at most 256 ---------------
inline bool rleEncode(const uint8_t* d, size_t n, uint8_t** out, size_t* outLen) {
    size_t pairs = 0;
    for (size_t i = 0; i < n;) {
        size_t j = i + 1;
        while (j < n && d[j] == d[i] && j - i < 256) ++j;
        ++pairs;
        i = j;
    }
    uint8_t* o = (uint8_t*)xmalloc(pairs ? pairs * 2 : 1);
    if (!o) return false;
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        size_t j = i + 1;
        while (j < n && d[j] == d[i] && j - i < 256) ++j;
        o[k++] = (uint8_t)(j - i - 1);
        o[k++] = d[i];
        i = j;
    }
    *out = o;
    *outLen = k;
    return true;
}
inline void rleDecode(const uint8_t* rle, size_t len, uint8_t* d) {
    size_t k = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        size_t c = (size_t)rle[i] + 1;
        memset(d + k, rle[i + 1], c);
        k += c;
    }
}

}  // namespace obey
