// Obey builder input: tdmod_pack.parse_xml_bytes for the phone. Python decodes the
// file as UTF-8 with replacement, refuses DTD/ENTITY text, strips a leading XML
// declaration and hands the rest to ElementTree (expat with namespaces). This is a
// strict XML 1.0 parser giving the same tree (tags, attributes in document order,
// values after attribute-value normalisation) and failing where expat fails; error
// wording follows expat ("mismatched tag: line 3, column 2"), positions roughly.
#pragma once
#include "obey_mem.h"

namespace obey {

struct XAttr {
    const char* key;
    const char* val;
};
struct XNode {
    const char* tag;
    XAttr* attrs;
    int nattrs;
    XNode** kids;
    int nkids;
};
struct XDoc {
    XNode* root = nullptr;
    bool replaced = false;  // the file held invalid UTF-8 (replacement characters kept)
    void* blocks = nullptr; // arena
};

inline const char* xattr(const XNode* n, const char* key) {
    for (int i = 0; n && i < n->nattrs; ++i)
        if (!strcmp(n->attrs[i].key, key)) return n->attrs[i].val;
    return nullptr;
}

inline void xmlFree(XDoc& d) {
    void* b = d.blocks;
    while (b) {
        void* next;
        memcpy(&next, b, sizeof next);
        xfree(b);
        b = next;
    }
    d.blocks = nullptr;
    d.root = nullptr;
}

struct XArena {
    XDoc* doc;
    uint8_t* cur = nullptr;
    size_t left = 0;
    void* get(size_t n) {
        n = (n + 15) & ~(size_t)15;
        if (n > left) {
            size_t sz = n + 16 > (64u << 10) ? n + 16 : (64u << 10);
            uint8_t* b = (uint8_t*)xmalloc(sz);
            if (!b) return nullptr;
            memcpy(b, &doc->blocks, sizeof(void*));
            doc->blocks = b;
            cur = b + 16;
            left = sz - 16;
        }
        void* p = cur;
        cur += n;
        left -= n;
        return p;
    }
    char* str(const char* s, size_t n) {
        char* d = (char*)get(n + 1);
        if (d) { memcpy(d, s, n); d[n] = 0; }
        return d;
    }
};

// bytes.decode("utf-8", "replace"): one U+FFFD per maximal invalid subpart.
inline bool utf8Replace(const uint8_t* b, size_t n, Bytes& out, bool* replaced) {
    *replaced = false;
    if (!out.reserve(n + 1)) return false;
    static const uint8_t rep[3] = {0xef, 0xbf, 0xbd};
    for (size_t i = 0; i < n;) {
        uint8_t c = b[i];
        if (c < 0x80) { out.p[out.n++] = c; ++i; continue; }
        size_t need = 0;
        uint8_t lo = 0x80, hi = 0xbf;
        if (c >= 0xc2 && c <= 0xdf) need = 1;
        else if (c >= 0xe0 && c <= 0xef) { need = 2; if (c == 0xe0) lo = 0xa0; if (c == 0xed) hi = 0x9f; }
        else if (c >= 0xf0 && c <= 0xf4) { need = 3; if (c == 0xf0) lo = 0x90; if (c == 0xf4) hi = 0x8f; }
        size_t k = 1;
        bool good = need > 0;
        for (; good && k <= need; ++k) {
            if (i + k >= n) { good = false; break; }
            uint8_t d = b[i + k];
            if (d < (k == 1 ? lo : 0x80) || d > (k == 1 ? hi : 0xbf)) { good = false; break; }
        }
        if (good) {
            if (!out.add(b + i, need + 1)) return false;
            i += need + 1;
        } else {
            if (!out.add(rep, 3)) return false;
            *replaced = true;
            i += need ? (k > 1 ? k : 1) : 1;
        }
    }
    if (!out.reserve(out.n + 1)) return false;
    out.p[out.n] = 0;
    return true;
}

// One code point at s[i] of valid UTF-8; *len its bytes.
inline uint32_t cpAt(const uint8_t* s, size_t i, size_t n, size_t* len) {
    uint8_t c = s[i];
    if (c < 0x80) { *len = 1; return c; }
    size_t k = (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
    if (i + k > n) { *len = 1; return 0xfffd; }
    uint32_t cp = k == 2 ? (c & 0x1fu) : k == 3 ? (c & 0x0fu) : (c & 0x07u);
    for (size_t j = 1; j < k; ++j) cp = cp << 6 | (s[i + j] & 0x3fu);
    *len = k;
    return cp;
}

inline bool xmlChar(uint32_t c) {
    return c == 0x9 || c == 0xa || c == 0xd || (c >= 0x20 && c <= 0xd7ff) || (c >= 0xe000 && c <= 0xfffd) || (c >= 0x10000 && c <= 0x10ffff);
}
inline bool nameStart(uint32_t c) {
    return c == ':' || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xc0 && c <= 0xd6) ||
           (c >= 0xd8 && c <= 0xf6) || (c >= 0xf8 && c <= 0x2ff) || (c >= 0x370 && c <= 0x37d) || (c >= 0x37f && c <= 0x1fff) ||
           (c >= 0x200c && c <= 0x200d) || (c >= 0x2070 && c <= 0x218f) || (c >= 0x2c00 && c <= 0x2fef) ||
           (c >= 0x3001 && c <= 0xd7ff) || (c >= 0xf900 && c <= 0xfdcf) || (c >= 0xfdf0 && c <= 0xfffd) || (c >= 0x10000 && c <= 0xeffff);
}
inline bool nameChar(uint32_t c) {
    return nameStart(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xb7 || (c >= 0x300 && c <= 0x36f) ||
           (c >= 0x203f && c <= 0x2040);
}
inline bool xmlSpace(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// Python's str \s at the start of the text (for the declaration strip): ASCII
// whitespace, \x1c-\x1f, U+0085, U+00A0 and the Unicode space separators.
inline size_t pySpaceAt(const uint8_t* s, size_t i, size_t n) {
    uint8_t c = s[i];
    if (c == ' ' || (c >= 0x09 && c <= 0x0d) || (c >= 0x1c && c <= 0x1f)) return 1;
    size_t len;
    uint32_t cp = cpAt(s, i, n, &len);
    if (cp == 0x85 || cp == 0xa0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) || cp == 0x2028 || cp == 0x2029 ||
        cp == 0x202f || cp == 0x205f || cp == 0x3000)
        return len;
    return 0;
}

struct XmlParser {
    const uint8_t* s;
    size_t n, i = 0;
    XArena arena;
    Err* e;
    const char* name;
    // namespace declarations in scope: (prefix, uri), prefix "" = default
    struct Ns { const char* prefix; const char* uri; int depth; };
    Vec<Ns> ns;
    int depth = 0;

    bool error(const char* what, size_t at) {
        int line = 1;
        size_t col = 0;
        for (size_t k = 0; k < at && k < n;) {
            size_t len;
            uint32_t cp = cpAt(s, k, n, &len);
            if (cp == '\n') { ++line; col = 0; }
            else ++col;
            k += len;
        }
        return fail(*e, "invalid XML in %s: %s: line %d, column %d", name, what, line, (int)col);
    }
    bool starts(const char* t) const { size_t k = strlen(t); return i + k <= n && !memcmp(s + i, t, k); }
    bool startsCase(const char* t) const {
        size_t k = strlen(t);
        if (i + k > n) return false;
        for (size_t j = 0; j < k; ++j) if ((s[i + j] | 32) != (uint8_t)(t[j] | 32)) return false;
        return true;
    }
    // checks the characters of s[a, b) are XML characters
    bool chars(size_t a, size_t b) {
        for (size_t k = a; k < b;) {
            size_t len;
            uint32_t cp = cpAt(s, k, n, &len);
            if (!xmlChar(cp)) return error("not well-formed (invalid token)", k);
            k += len;
        }
        return true;
    }
    // attr: Teardown also reads attribute names that start with a digit, '-' or '.' (its
    // editor writes voxscript colour parameters as 2_Dirt="..."); tdmod_pack.py
    // _swap_attr_starts gives ElementTree the same names.
    bool parseName(size_t* a, size_t* b, bool attr = false) {
        *a = i;
        size_t len;
        if (i >= n) return error("not well-formed (invalid token)", i);
        uint32_t c0 = cpAt(s, i, n, &len);
        if (!(attr ? nameChar(c0) : nameStart(c0))) return error("not well-formed (invalid token)", i);
        i += len;
        while (i < n && nameChar(cpAt(s, i, n, &len))) i += len;
        *b = i;
        return true;
    }
    void skipSpace() { while (i < n && xmlSpace(s[i])) ++i; }
    bool comment() {  // at "<!--"
        size_t at = i;
        i += 4;
        for (;;) {
            if (i + 1 >= n) return error("unclosed token", at);
            if (s[i] == '-' && s[i + 1] == '-') {
                if (i + 2 < n && s[i + 2] == '>') { if (!chars(at + 4, i)) return false; i += 3; return true; }
                return error("not well-formed (invalid token)", i);
            }
            ++i;
        }
    }
    bool pi() {  // at "<?"
        size_t at = i;
        i += 2;
        size_t a, b;
        if (!parseName(&a, &b)) return false;
        if (b - a == 3 && (s[a] | 32) == 'x' && (s[a + 1] | 32) == 'm' && (s[a + 2] | 32) == 'l')
            return error("XML or text declaration not at start of entity", at);
        if (i < n && !xmlSpace(s[i]) && !starts("?>")) return error("not well-formed (invalid token)", i);
        for (;; ++i) {
            if (i + 1 >= n) return error("unclosed token", at);
            if (s[i] == '?' && s[i + 1] == '>') { if (!chars(b, i)) return false; i += 2; return true; }
        }
    }
    // &...; at s[i]; appends the replacement text to out (out may be null)
    bool reference(Bytes* out) {
        size_t at = i;
        ++i;
        if (i < n && s[i] == '#') {
            ++i;
            bool hex = i < n && s[i] == 'x';
            if (hex) ++i;
            uint64_t v = 0;
            size_t digits = 0;
            while (i < n && s[i] != ';') {
                uint8_t c = s[i];
                int d = c >= '0' && c <= '9' ? c - '0' : hex && (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
                if (d < 0) return error("not well-formed (invalid token)", i);
                v = v * (hex ? 16 : 10) + (uint64_t)d;
                if (v > 0x10ffff) v = 0x110000;
                ++digits;
                ++i;
            }
            if (i >= n) return error("unclosed token", at);
            if (!digits) return error("not well-formed (invalid token)", i);
            ++i;
            if (!xmlChar((uint32_t)v)) return error("reference to invalid character number", at);
            if (out) {
                uint8_t u[4];
                size_t k = 0;
                uint32_t cp = (uint32_t)v;
                if (cp < 0x80) u[k++] = (uint8_t)cp;
                else if (cp < 0x800) { u[k++] = (uint8_t)(0xc0 | cp >> 6); u[k++] = (uint8_t)(0x80 | (cp & 0x3f)); }
                else if (cp < 0x10000) { u[k++] = (uint8_t)(0xe0 | cp >> 12); u[k++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3f)); u[k++] = (uint8_t)(0x80 | (cp & 0x3f)); }
                else { u[k++] = (uint8_t)(0xf0 | cp >> 18); u[k++] = (uint8_t)(0x80 | ((cp >> 12) & 0x3f)); u[k++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3f)); u[k++] = (uint8_t)(0x80 | (cp & 0x3f)); }
                if (!out->add(u, k)) return fail(*e, "out of memory");
            }
            return true;
        }
        size_t a, b;
        if (!parseName(&a, &b)) return false;
        if (i >= n || s[i] != ';') return error(i >= n ? "unclosed token" : "not well-formed (invalid token)", i);
        ++i;
        static const char* const names[5] = {"amp", "lt", "gt", "quot", "apos"};
        static const char vals[5] = {'&', '<', '>', '"', '\''};
        for (int k = 0; k < 5; ++k)
            if (strlen(names[k]) == b - a && !memcmp(s + a, names[k], b - a)) {
                if (out && !out->addc(vals[k])) return fail(*e, "out of memory");
                return true;
            }
        return error("undefined entity", at);
    }
    const char* lookupNs(const char* prefix, size_t plen) {
        if (plen == 3 && !memcmp(prefix, "xml", 3)) return "http://www.w3.org/XML/1998/namespace";
        for (size_t k = ns.n; k-- > 0;)
            if (strlen(ns[k].prefix) == plen && !memcmp(ns[k].prefix, prefix, plen)) return ns[k].uri;
        return nullptr;
    }
    // ElementTree's name: "{uri}local", or the plain name.
    const char* qname(const char* raw, bool element, size_t at) {
        const char* colon = strchr(raw, ':');
        const char* uri = nullptr;
        const char* local = raw;
        if (colon) {
            if (colon == raw || !colon[1] || strchr(colon + 1, ':')) { error("not well-formed (invalid token)", at); return nullptr; }
            uri = lookupNs(raw, (size_t)(colon - raw));
            if (!uri || !*uri) { error("unbound prefix", at); return nullptr; }
            local = colon + 1;
        } else if (element) {
            uri = lookupNs("", 0);
        }
        if (!uri || !*uri) return raw;
        size_t ul = strlen(uri), ll = strlen(local);
        char* q = (char*)arena.get(ul + ll + 3);
        if (!q) { fail(*e, "out of memory"); return nullptr; }
        q[0] = '{';
        memcpy(q + 1, uri, ul);
        q[ul + 1] = '}';
        memcpy(q + ul + 2, local, ll + 1);
        return q;
    }

    struct Open { XNode* node; Vec<XNode*> kids; size_t nameA, nameB; size_t nsMark; };

    // At '<' + name start. Pushes the element (or adds an empty one) to the tree.
    bool startTag(Vec<Open>& stack, XNode** root) {
        size_t at = i;
        ++i;
        size_t a, b;
        if (!parseName(&a, &b)) return false;
        struct RawAttr { size_t ka, kb; Bytes val; };
        Vec<RawAttr> raw;
        bool empty = false, ok = true;
        for (;;) {
            size_t ws = i;
            skipSpace();
            if (i >= n) { ok = error("unclosed token", at); break; }
            if (s[i] == '>') { ++i; break; }
            if (s[i] == '/' ) {
                if (i + 1 < n && s[i + 1] == '>') { i += 2; empty = true; break; }
                ok = error(i + 1 >= n ? "unclosed token" : "not well-formed (invalid token)", i);
                break;
            }
            if (ws == i) { ok = error("not well-formed (invalid token)", i); break; }
            RawAttr r = RawAttr();
            if (!(ok = parseName(&r.ka, &r.kb, true))) break;
            skipSpace();
            if (i >= n || s[i] != '=') { ok = error(i >= n ? "unclosed token" : "not well-formed (invalid token)", i); break; }
            ++i;
            skipSpace();
            if (i >= n || (s[i] != '"' && s[i] != '\'')) { ok = error(i >= n ? "unclosed token" : "not well-formed (invalid token)", i); break; }
            uint8_t q = s[i++];
            if (!r.val.reserve(16)) { ok = fail(*e, "out of memory"); break; }
            for (;;) {
                if (i >= n) { ok = error("unclosed token", at); break; }
                uint8_t c = s[i];
                if (c == q) { ++i; break; }
                if (c == '<') { ok = error("not well-formed (invalid token)", i); break; }
                if (c == '&') { if (!(ok = reference(&r.val))) break; continue; }
                if (c == '\r') { if (!(ok = r.val.addc(' ') || fail(*e, "out of memory"))) break; ++i; if (i < n && s[i] == '\n') ++i; continue; }
                if (c == '\n' || c == '\t') { if (!(ok = r.val.addc(' ') || fail(*e, "out of memory"))) break; ++i; continue; }
                size_t len;
                uint32_t cp = cpAt(s, i, n, &len);
                if (!xmlChar(cp)) { ok = error("not well-formed (invalid token)", i); break; }
                if (!(ok = r.val.add(s + i, len) || fail(*e, "out of memory"))) break;
                i += len;
            }
            if (!ok) { r.val.release(); break; }
            for (size_t k = 0; k < raw.n; ++k)
                if (raw[k].kb - raw[k].ka == r.kb - r.ka && !memcmp(s + raw[k].ka, s + r.ka, r.kb - r.ka)) {
                    ok = error("duplicate attribute", r.ka);
                    break;
                }
            if (!ok || !raw.push(r)) { r.val.release(); if (ok) ok = fail(*e, "out of memory"); break; }
        }
        size_t nsMark = ns.n;
        // namespace declarations first (they apply to this element's own names)
        for (size_t k = 0; ok && k < raw.n; ++k) {
            size_t kl = raw[k].kb - raw[k].ka;
            const char* kp = (const char*)s + raw[k].ka;
            bool def = kl == 5 && !memcmp(kp, "xmlns", 5), pre = kl > 6 && !memcmp(kp, "xmlns:", 6);
            if (!def && !pre) continue;
            const char* p = arena.str(def ? "" : kp + 6, def ? 0 : kl - 6);
            const char* u = arena.str(raw[k].val.c_str(), raw[k].val.n);
            if (!p || !u || !ns.push(Ns{p, u, depth + 1})) ok = fail(*e, "out of memory");
            else if (pre && !*u) ok = error("unbound prefix", raw[k].ka);
        }
        XNode* node = ok ? (XNode*)arena.get(sizeof(XNode)) : nullptr;
        if (ok && !node) ok = fail(*e, "out of memory");
        if (ok) {
            memset(node, 0, sizeof *node);
            char* rawTag = arena.str((const char*)s + a, b - a);
            node->tag = rawTag ? qname(rawTag, true, a) : nullptr;
            if (!node->tag) ok = rawTag ? false : fail(*e, "out of memory");
        }
        int na = 0;
        for (size_t k = 0; ok && k < raw.n; ++k) {
            size_t kl = raw[k].kb - raw[k].ka;
            const char* kp = (const char*)s + raw[k].ka;
            if ((kl == 5 && !memcmp(kp, "xmlns", 5)) || (kl > 6 && !memcmp(kp, "xmlns:", 6))) continue;
            ++na;
        }
        if (ok && na) {
            node->attrs = (XAttr*)arena.get(sizeof(XAttr) * (size_t)na);
            if (!node->attrs) ok = fail(*e, "out of memory");
        }
        for (size_t k = 0; ok && k < raw.n; ++k) {
            size_t kl = raw[k].kb - raw[k].ka;
            const char* kp = (const char*)s + raw[k].ka;
            if ((kl == 5 && !memcmp(kp, "xmlns", 5)) || (kl > 6 && !memcmp(kp, "xmlns:", 6))) continue;
            char* rk = arena.str(kp, kl);
            const char* key = rk ? qname(rk, false, raw[k].ka) : nullptr;
            const char* val = arena.str(raw[k].val.c_str(), raw[k].val.n);
            if (!key || !val) { if (rk && key) ok = fail(*e, "out of memory"); else ok = rk ? false : fail(*e, "out of memory"); break; }
            for (int m = 0; m < node->nattrs; ++m)
                if (!strcmp(node->attrs[m].key, key)) { ok = error("duplicate attribute", raw[k].ka); break; }
            if (!ok) break;
            node->attrs[node->nattrs++] = XAttr{key, val};
        }
        for (size_t k = 0; k < raw.n; ++k) raw[k].val.release();
        raw.release();
        if (!ok) return false;
        if (stack.n) {
            if (!stack.back().kids.push(node)) return fail(*e, "out of memory");
        } else {
            *root = node;
        }
        if (empty) {
            ns.n = nsMark;
            return true;
        }
        Open o = Open();
        o.node = node;
        o.nameA = a;
        o.nameB = b;
        o.nsMark = nsMark;
        ++depth;
        return stack.push(o) || fail(*e, "out of memory");
    }
    bool finish(Open& o) {
        if (o.kids.n) {
            o.node->kids = (XNode**)arena.get(sizeof(XNode*) * o.kids.n);
            if (!o.node->kids) return fail(*e, "out of memory");
            memcpy(o.node->kids, o.kids.p, sizeof(XNode*) * o.kids.n);
            o.node->nkids = (int)o.kids.n;
        }
        o.kids.release();
        ns.n = o.nsMark;
        --depth;
        return true;
    }

    // <?xml version="1.x" [encoding="..."] [standalone="yes|no"] ?>, as expat checks it
    bool xmlDecl() {
        size_t at = i;
        i += 5;
        static const char* const keys[3] = {"version", "encoding", "standalone"};
        int next = 0, seen = 0;
        for (;;) {
            size_t ws = i;
            skipSpace();
            if (starts("?>")) { i += 2; break; }
            if (i >= n) return error("unclosed token", at);
            if (ws == i) return error("XML declaration not well-formed", i);
            int k = -1;
            for (int j = next; j < 3 && k < 0; ++j)
                if (starts(keys[j]) && (j > 0 || seen == 0)) k = j;
            if (k < 0 || (k != 0 && seen == 0)) return error("XML declaration not well-formed", i);
            i += strlen(keys[k]);
            skipSpace();
            if (i >= n || s[i] != '=') return error("XML declaration not well-formed", i);
            ++i;
            skipSpace();
            if (i >= n || (s[i] != '"' && s[i] != '\'')) return error("XML declaration not well-formed", i);
            uint8_t q = s[i++];
            size_t v = i;
            while (i < n && s[i] != q) ++i;
            if (i >= n) return error("unclosed token", at);
            size_t vl = i - v;
            const uint8_t* val = s + v;
            ++i;
            bool good = vl > 0;
            if (k == 0) {
                good = vl >= 3 && val[0] == '1' && val[1] == '.';
                for (size_t j = 2; good && j < vl; ++j) good = val[j] >= '0' && val[j] <= '9';
            } else if (k == 1) {
                good = good && ((val[0] | 32) >= 'a' && (val[0] | 32) <= 'z');
                for (size_t j = 1; good && j < vl; ++j)
                    good = ((val[j] | 32) >= 'a' && (val[j] | 32) <= 'z') || (val[j] >= '0' && val[j] <= '9') || val[j] == '.' ||
                           val[j] == '_' || val[j] == '-';
            } else {
                good = (vl == 3 && !memcmp(val, "yes", 3)) || (vl == 2 && !memcmp(val, "no", 2));
            }
            if (!good) return error("XML declaration not well-formed", v);
            next = k + 1;
            ++seen;
        }
        return seen > 0 || error("XML declaration not well-formed", at);
    }

    bool document(XNode** root) {
        // a BOM, then an XML declaration only at the very start
        if (starts("\xef\xbb\xbf")) i += 3;
        if (starts("<?xml") && i + 5 < n && (xmlSpace(s[i + 5]) || s[i + 5] == '?') && !xmlDecl()) return false;
        Vec<Open> stack;
        bool ok = true, done = false;
        while (ok) {
            if (i >= n) {
                if (!*root) ok = error("no element found", i);
                else if (stack.n) ok = error("no element found", i);
                break;
            }
            if (s[i] == '<') {
                if (starts("<!--")) ok = comment();
                else if (starts("<?")) ok = pi();
                else if (starts("<![CDATA[")) {
                    if (!stack.n) { ok = error(done ? "junk after document element" : "syntax error", i); break; }
                    size_t at = i;
                    for (i += 9;; ++i) {
                        if (i + 2 >= n) { ok = error("unclosed CDATA section", at); break; }
                        if (s[i] == ']' && s[i + 1] == ']' && s[i + 2] == '>') { ok = chars(at + 9, i); i += 3; break; }
                    }
                } else if (starts("<!")) {
                    ok = error(done ? "junk after document element" : "syntax error", i);
                } else if (starts("</")) {
                    size_t at = i;
                    i += 2;
                    size_t a, b;
                    if (!(ok = parseName(&a, &b))) break;
                    skipSpace();
                    if (i >= n || s[i] != '>') { ok = error(i >= n ? "unclosed token" : "not well-formed (invalid token)", i); break; }
                    ++i;
                    if (!stack.n) { ok = error("not well-formed (invalid token)", at); break; }
                    Open& o = stack.back();
                    if (o.nameB - o.nameA != b - a || memcmp(s + o.nameA, s + a, b - a)) { ok = error("mismatched tag", a); break; }
                    ok = finish(o);
                    stack.n--;
                    if (!stack.n) done = true;
                } else {
                    size_t len;
                    if (done) { ok = error("junk after document element", i); break; }
                    if (i + 1 >= n || !nameStart(cpAt(s, i + 1, n, &len))) { ok = error("not well-formed (invalid token)", i); break; }
                    ok = startTag(stack, root);
                    if (ok && !stack.n) done = true;
                }
                continue;
            }
            if (!stack.n) {  // outside the root only whitespace
                if (xmlSpace(s[i])) { ++i; continue; }
                ok = error(done ? "junk after document element" : "syntax error", i);
                break;
            }
            if (s[i] == '&') { ok = reference(nullptr); continue; }
            if (s[i] == ']' && starts("]]>")) { ok = error("not well-formed (invalid token)", i); break; }
            size_t len;
            if (!xmlChar(cpAt(s, i, n, &len))) { ok = error("not well-formed (invalid token)", i); break; }
            i += len;
        }
        for (size_t k = 0; k < stack.n; ++k) stack[k].kids.release();
        stack.release();
        ns.release();
        return ok;
    }
};

// parse_xml_bytes(raw, name): the root element, and whether invalid UTF-8 was replaced.
inline bool xmlParse(const uint8_t* d, size_t n, const char* name, XDoc& doc, Err& e) {
    doc = XDoc();
    Bytes text;
    bool replaced = false;
    if (!utf8Replace(d, n, text, &replaced)) { text.release(); return fail(e, "out of memory"); }
    // replaced = "\ufffd" in text: also a U+FFFD the file already held
    static const uint8_t rep[3] = {0xef, 0xbf, 0xbd};
    for (size_t k = 0; !replaced && k + 3 <= text.n; ++k) replaced = !memcmp(text.p + k, rep, 3);
    for (size_t k = 0; k + 2 < text.n; ++k) {
        if (text.p[k] != '<' || text.p[k + 1] != '!') continue;
        static const char* const words[2] = {"doctype", "entity"};
        for (const char* w : words) {
            size_t wl = strlen(w), j = 0;
            while (j < wl && k + 2 + j < text.n && (text.p[k + 2 + j] | 32) == (uint8_t)w[j]) ++j;
            if (j == wl) { text.release(); return fail(e, "DTD/entity declarations are not supported in %s", name); }
        }
    }
    // re.sub(r"^\s*<\?xml[^>]*\?>", "", text)
    size_t start = 0;
    for (size_t k = 0, w; k < text.n && (w = pySpaceAt(text.p, k, text.n)); k += w) start = k + w;
    if (start + 5 <= text.n && !memcmp(text.p + start, "<?xml", 5)) {
        size_t gt = start + 5;
        while (gt < text.n && text.p[gt] != '>') ++gt;
        if (gt < text.n && text.p[gt - 1] == '?' && gt - 1 >= start + 5) {
            memmove(text.p, text.p + gt + 1, text.n - gt - 1);
            text.n -= gt + 1;
            text.p[text.n] = 0;
        }
    }
    XmlParser p;
    p.s = text.p;
    p.n = text.n;
    p.arena.doc = &doc;
    p.e = &e;
    p.name = name;
    XNode* root = nullptr;
    bool ok = p.document(&root);
    text.release();
    if (!ok) { xmlFree(doc); return false; }
    doc.root = root;
    doc.replaced = replaced;
    return true;
}

}  // namespace obey
