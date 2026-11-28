// Obey builder input: a Workshop mod ZIP read like tdmod_pack.Source over
// Python's zipfile (CPython 3.12): ZIP64, prepended-data offsets, overlapped-entry
// (zip bomb) and CRC checks, the converter's caps and path rules, case-insensitive
// lookup and the one-top-folder strip. Streams from the file; never maps the ZIP.
#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "obey_mem.h"

namespace obey {

const uint64_t kLimZip = 512ull << 20;        // LIM_ZIP
const uint64_t kLimEntry = 128ull << 20;      // LIM_ENTRY
const uint64_t kLimTotalRead = 768ull << 20;  // LIM_TOTAL_READ
const uint64_t kMaxCentralDir = 64ull << 20;  // phone-only sanity caps (Python has none)
const size_t kMaxEntries = 200000;

struct ZipEntry {
    char* name;  // original spelling (UTF-8), top folder stripped
    char* key;   // lookup key: name lower-cased
    char* raw;   // the central directory's name bytes, for the local header check
    uint32_t rawLen;
    uint64_t csize, usize, local, end;  // end: where the next entry starts (overlap check)
    uint32_t crc;
    uint16_t method, flags;
};

struct Source {
    int fd = -1;
    uint64_t size = 0;
    Vec<ZipEntry> entries;  // central directory order, directories skipped
    Vec<int32_t> index;     // open-addressing hash of the keys (entry index, -1 = empty)
    char topFolder[256] = "";
    uint64_t readTotal = 0;
    Progress* prog = nullptr;
};

// Python repr() of a str (for %r in messages).
inline void pyRepr(const char* s, char* out, size_t n) {
    if (!n) return;
    bool sq = strchr(s, '\'') != nullptr, dq = strchr(s, '"') != nullptr;
    char q = sq && !dq ? '"' : '\'';
    size_t k = 0;
    auto put = [&](const char* t) { while (*t && k + 1 < n) out[k++] = *t++; };
    char one[2] = {q, 0};
    put(one);
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p) {
        char buf[8];
        unsigned c = *p;
        if (c == '\\') put("\\\\");
        else if (c == (unsigned char)q) { buf[0] = '\\'; buf[1] = q; buf[2] = 0; put(buf); }
        else if (c == '\n') put("\\n");
        else if (c == '\r') put("\\r");
        else if (c == '\t') put("\\t");
        else if (c < 32 || c == 127) { snprintf(buf, sizeof buf, "\\x%02x", c); put(buf); }
        else { buf[0] = (char)c; buf[1] = 0; put(buf); }
    }
    put(one);
    out[k] = 0;
}

// str.lower() for ASCII and the 2-byte Latin-1, Greek and Cyrillic capitals (same
// UTF-8 length); other characters are kept. In place.
inline void lowerUtf8(char* s) {
    unsigned char* p = (unsigned char*)s;
    while (*p) {
        if (*p < 0x80) {
            if (*p >= 'A' && *p <= 'Z') *p = (unsigned char)(*p + 32);
            ++p;
            continue;
        }
        if ((*p & 0xe0) == 0xc0 && (p[1] & 0xc0) == 0x80) {
            unsigned cp = ((p[0] & 0x1fu) << 6) | (p[1] & 0x3fu), lo = cp;
            if ((cp >= 0xc0 && cp <= 0xde && cp != 0xd7) || (cp >= 0x391 && cp <= 0x3a9 && cp != 0x3a2) || (cp >= 0x410 && cp <= 0x42f))
                lo = cp + 0x20;
            else if (cp >= 0x400 && cp <= 0x40f)
                lo = cp + 0x50;
            if (lo != cp) {
                p[0] = (unsigned char)(0xc0 | (lo >> 6));
                p[1] = (unsigned char)(0x80 | (lo & 0x3f));
            }
            p += 2;
            continue;
        }
        ++p;
    }
}

// cp437 (zipfile's default name encoding) to UTF-8; *len: bytes written.
inline char* cp437ToUtf8(const uint8_t* b, size_t n, size_t* len = nullptr) {
    static const uint16_t hi[128] = {
        0xc7, 0xfc, 0xe9, 0xe2, 0xe4, 0xe0, 0xe5, 0xe7, 0xea, 0xeb, 0xe8, 0xef, 0xee, 0xec, 0xc4, 0xc5,
        0xc9, 0xe6, 0xc6, 0xf4, 0xf6, 0xf2, 0xfb, 0xf9, 0xff, 0xd6, 0xdc, 0xa2, 0xa3, 0xa5, 0x20a7, 0x192,
        0xe1, 0xed, 0xf3, 0xfa, 0xf1, 0xd1, 0xaa, 0xba, 0xbf, 0x2310, 0xac, 0xbd, 0xbc, 0xa1, 0xab, 0xbb,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
        0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
        0x3b1, 0xdf, 0x393, 0x3c0, 0x3a3, 0x3c3, 0xb5, 0x3c4, 0x3a6, 0x398, 0x3a9, 0x3b4, 0x221e, 0x3c6, 0x3b5, 0x2229,
        0x2261, 0xb1, 0x2265, 0x2264, 0x2320, 0x2321, 0xf7, 0x2248, 0xb0, 0x2219, 0xb7, 0x221a, 0x207f, 0xb2, 0x25a0, 0xa0};
    char* out = (char*)xmalloc(n * 3 + 1);
    if (!out) return nullptr;
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned cp = b[i] < 0x80 ? b[i] : hi[b[i] - 0x80];
        if (cp < 0x80) out[k++] = (char)cp;
        else if (cp < 0x800) { out[k++] = (char)(0xc0 | (cp >> 6)); out[k++] = (char)(0x80 | (cp & 0x3f)); }
        else { out[k++] = (char)(0xe0 | (cp >> 12)); out[k++] = (char)(0x80 | ((cp >> 6) & 0x3f)); out[k++] = (char)(0x80 | (cp & 0x3f)); }
    }
    out[k] = 0;
    if (len) *len = k;
    return out;
}

// Strict UTF-8 (bytes.decode("utf-8") without errors=...): false on any invalid sequence.
inline bool validUtf8(const uint8_t* b, size_t n) {
    for (size_t i = 0; i < n;) {
        uint8_t c = b[i];
        size_t len = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        if (!len || i + len > n) return false;
        uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1fu) : len == 3 ? (c & 0x0fu) : (c & 0x07u);
        for (size_t k = 1; k < len; ++k) {
            if ((b[i + k] & 0xc0) != 0x80) return false;
            cp = cp << 6 | (b[i + k] & 0x3fu);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10ffff)) ||
            (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        i += len;
    }
    return true;
}

// A ZIP name decoded as zipfile does: UTF-8 when the flag says so, else cp437.
// *len: the decoded length (names may hold NULs). nullptr on invalid UTF-8.
inline char* decodeName(const uint8_t* b, size_t n, bool utf8, size_t* len) {
    if (!utf8) return cp437ToUtf8(b, n, len);
    if (!validUtf8(b, n)) return nullptr;
    if (len) *len = n;
    return xstrndup((const char*)b, n);
}

inline uint32_t keyHash(const char* k) {
    uint32_t h = 2166136261u;
    for (; *k; ++k) h = (h ^ (uint8_t)*k) * 16777619u;
    return h;
}
// Adds entries[i] (already in s.entries) to the key index; false when its key is
// already there.
inline bool indexAdd(Source& s, size_t i, bool* dup, Err& e) {
    *dup = false;
    if ((i + 1) * 2 > s.index.n) {
        size_t cap = 64;
        while ((i + 1) * 2 > cap) cap *= 2;
        s.index.release();
        if (!s.index.resize(cap)) return fail(e, "out of memory");
        for (size_t k = 0; k < cap; ++k) s.index[k] = -1;
        for (size_t k = 0; k < i; ++k) {
            size_t at = keyHash(s.entries[k].key) & (cap - 1);
            while (s.index[at] >= 0) at = (at + 1) & (cap - 1);
            s.index[at] = (int32_t)k;
        }
    }
    size_t mask = s.index.n - 1, at = keyHash(s.entries[i].key) & mask;
    for (; s.index[at] >= 0; at = (at + 1) & mask)
        if (!strcmp(s.entries[(size_t)s.index[at]].key, s.entries[i].key)) { *dup = true; return false; }
    s.index[at] = (int32_t)i;
    return true;
}

// Source.clean: backslashes to slashes; absolute, drive-letter, ".." and NUL paths
// refused; empty and "." parts dropped.
inline bool cleanPath(const char* s, char* out, size_t n, Err& e) {
    size_t len = strlen(s);
    char* t = (char*)xmalloc(len + 1);
    if (!t) return fail(e, "out of memory");
    for (size_t i = 0; i <= len; ++i) t[i] = s[i] == '\\' ? '/' : s[i];
    bool bad = t[0] == '/' || (((t[0] | 32) >= 'a' && (t[0] | 32) <= 'z') && t[1] == ':');
    for (const char* p = t; !bad && *p;) {
        const char* q = strchr(p, '/');
        size_t k = q ? (size_t)(q - p) : strlen(p);
        if (k == 2 && p[0] == '.' && p[1] == '.') bad = true;
        p += k + (q ? 1 : 0);
    }
    if (bad) {
        char r[200];
        pyRepr(s, r, sizeof r);
        xfree(t);
        return fail(e, "unsafe path %s", r);
    }
    size_t k = 0;
    bool ok = true;
    for (const char* p = t; *p;) {
        const char* q = strchr(p, '/');
        size_t m = q ? (size_t)(q - p) : strlen(p);
        if (m && !(m == 1 && p[0] == '.')) {
            if (k + (k ? 1 : 0) + m + 1 > n) { ok = false; break; }
            if (k) out[k++] = '/';
            memcpy(out + k, p, m);
            k += m;
        }
        p += m + (q ? 1 : 0);
    }
    if (n) out[ok ? k : 0] = 0;
    xfree(t);
    return ok || fail(e, "path too long");
}

inline bool preadAll(int fd, void* buf, size_t n, uint64_t off) {
    uint8_t* b = (uint8_t*)buf;
    while (n) {
        ssize_t k = pread(fd, b, n, (off_t)off);
        if (k <= 0) return false;
        b += k;
        n -= (size_t)k;
        off += (uint64_t)k;
    }
    return true;
}

inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
inline uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
inline uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

inline void sourceClose(Source& s) {
    for (size_t i = 0; i < s.entries.n; ++i) {
        xfree(s.entries[i].name);
        xfree(s.entries[i].key);
        xfree(s.entries[i].raw);
    }
    s.entries.release();
    s.index.release();
    if (s.fd >= 0) close(s.fd);
    s.fd = -1;
}

// zipfile._EndRecData (+ _EndRecData64): central directory size and offset, and
// where the end record sits.
inline bool endRecord(Source& s, uint64_t* cdSize, uint64_t* cdOff, uint64_t* location, Err& e) {
    if (s.size < 22) return fail(e, "File is not a zip file");
    size_t tailN = (size_t)(s.size < 65535 + 22 ? s.size : 65535 + 22);
    uint8_t* tail = (uint8_t*)xmalloc(tailN);
    if (!tail) return fail(e, "out of memory");
    uint64_t base = s.size - tailN;
    bool ok = preadAll(s.fd, tail, tailN, base);
    int64_t at = -1;
    if (ok && rd32(tail + tailN - 22) == 0x06054b50 && rd16(tail + tailN - 2) == 0) at = (int64_t)(tailN - 22);
    for (size_t i = tailN - 22 + 1; ok && at < 0 && i-- > 0;)
        if (rd32(tail + i) == 0x06054b50) at = (int64_t)i;
    if (!ok || at < 0) { xfree(tail); return fail(e, "File is not a zip file"); }
    const uint8_t* r = tail + at;
    *cdSize = rd32(r + 12);
    *cdOff = rd32(r + 16);
    *location = base + (uint64_t)at;
    xfree(tail);
    if (*location >= 20) {  // ZIP64: the locator right before the end record
        uint8_t loc[20];
        if (!preadAll(s.fd, loc, 20, *location - 20)) return fail(e, "Unknown I/O error");
        if (rd32(loc) == 0x07064b50) {
            if (rd32(loc + 4) != 0 || rd32(loc + 16) > 1) return fail(e, "zipfiles that span multiple disks are not supported");
            if (*location < 20 + 56) return fail(e, "Corrupt zip64 end of central directory locator");
            uint64_t offset = *location - 20 - 56, reloff = rd64(loc + 8), extrasz;
            if (reloff > offset) return fail(e, "Corrupt zip64 end of central directory locator");
            uint8_t rec[56];
            if (!preadAll(s.fd, rec, 56, reloff)) return fail(e, "Unknown I/O error");
            extrasz = offset - reloff;
            if (rd32(rec) != 0x06064b50 && reloff != offset) {
                if (!preadAll(s.fd, rec, 56, offset)) return fail(e, "Unknown I/O error");
                extrasz = 0;
            }
            if (rd32(rec) != 0x06064b50) return fail(e, "Zip64 end of central directory record not found");
            *cdSize = rd64(rec + 40);
            *cdOff = rd64(rec + 48);
            *location = offset - extrasz;
        }
    }
    return true;
}

inline int sourceFind(const Source& s, const char* name) {
    if (!s.index.n) return -1;
    size_t n = strlen(name);
    char stack[512];
    char* key = n < sizeof stack ? stack : (char*)xmalloc(n + 1);
    if (!key) return -1;
    memcpy(key, name, n + 1);
    lowerUtf8(key);
    int found = -1;
    size_t mask = s.index.n - 1;
    for (size_t at = keyHash(key) & mask; s.index[at] >= 0; at = (at + 1) & mask)
        if (!strcmp(s.entries[(size_t)s.index[at]].key, key)) { found = s.index[at]; break; }
    if (key != stack) xfree(key);
    return found;
}

// Source(path) for a ZIP file.
// stripTop: a mod inside one top folder is rooted there (PC game data packs keep it).
inline bool sourceOpen(Source& s, const char* path, Err& e, bool stripTop = true) {
    struct stat st;
    s.fd = open(path, O_RDONLY | O_CLOEXEC);
    if (s.fd < 0 || fstat(s.fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        sourceClose(s);
        return fail(e, "%s is neither a folder nor a ZIP file", path);
    }
    s.size = (uint64_t)st.st_size;
    uint64_t cdSize = 0, cdOff = 0, location = 0;
    Err probe = Err();
    if (!endRecord(s, &cdSize, &cdOff, &location, probe)) {
        bool notZip = !strcmp(probe.msg, "File is not a zip file");
        sourceClose(s);
        return notZip ? fail(e, "%s is neither a folder nor a ZIP file", path) : fail(e, "%s", probe.msg);
    }
    if (s.size > kLimZip) { sourceClose(s); return fail(e, "ZIP exceeds 512 MiB"); }
    if (location < cdSize + cdOff) { sourceClose(s); return fail(e, "Bad offset for central directory"); }
    uint64_t concat = location - cdSize - cdOff, start = cdOff + concat;
    if (cdSize > kMaxCentralDir || start + cdSize > s.size) { sourceClose(s); return fail(e, "Truncated central directory"); }
    uint8_t* cd = (uint8_t*)xmalloc(cdSize ? cdSize : 1);
    if (!cd || !preadAll(s.fd, cd, (size_t)cdSize, start)) { xfree(cd); sourceClose(s); return fail(e, "Truncated central directory"); }
    Vec<ZipEntry> raw;  // every entry, directories included (zipfile's filelist)
    bool ok = true;
    for (uint64_t p = 0; ok && p < cdSize;) {
        if (p + 46 > cdSize) { ok = fail(e, "Truncated central directory"); break; }
        const uint8_t* c = cd + p;
        if (rd32(c) != 0x02014b50) { ok = fail(e, "Bad magic number for central directory"); break; }
        uint32_t nl = rd16(c + 28), xl = rd16(c + 30), cl = rd16(c + 32);
        if (p + 46 + nl + xl + cl > cdSize) { ok = fail(e, "Truncated central directory"); break; }
        if (raw.n >= kMaxEntries) { ok = fail(e, "the ZIP holds more than %d files", (int)kMaxEntries); break; }
        if (c[6] > 63) { ok = fail(e, "zip file version %.1f", c[6] / 10.0); break; }
        const uint8_t* nm = c + 46;
        ZipEntry z = ZipEntry();
        z.flags = rd16(c + 8);
        z.method = rd16(c + 10);
        z.crc = rd32(c + 16);
        z.csize = rd32(c + 20);
        z.usize = rd32(c + 24);
        z.local = rd32(c + 42);
        z.name = decodeName(nm, nl, (z.flags & 0x800) != 0, nullptr);  // C string: ends at the first NUL
        z.raw = xstrndup((const char*)nm, nl);
        z.rawLen = nl;
        if (!z.name || !z.raw) {
            ok = z.name ? fail(e, "out of memory") : fail(e, "'utf-8' codec can't decode a file name in the ZIP");
            xfree(z.name);
            xfree(z.raw);
            break;
        }
        // _decodeExtra: ZIP64 sizes/offset and the Info-ZIP Unicode path (0x7075)
        uint32_t nameCrc = (uint32_t)crc32(0, nm, nl);
        for (const uint8_t *x = c + 46 + nl, *xe = x + xl; ok && xe - x >= 4;) {
            uint32_t tp = rd16(x), ln = rd16(x + 2);
            if (ln + 4 > (uint32_t)(xe - x)) { ok = fail(e, "Corrupt extra field %04x (size=%u)", tp, ln); break; }
            const uint8_t* d = x + 4;
            uint32_t left = ln;
            if (tp == 0x0001) {
                if (z.usize == 0xffffffffu) {
                    if (left < 8) { ok = fail(e, "Corrupt zip64 extra field. File size not found."); break; }
                    z.usize = rd64(d); d += 8; left -= 8;
                }
                if (z.csize == 0xffffffffu) {
                    if (left < 8) { ok = fail(e, "Corrupt zip64 extra field. Compress size not found."); break; }
                    z.csize = rd64(d); d += 8; left -= 8;
                }
                if (z.local == 0xffffffffu) {
                    if (left < 8) { ok = fail(e, "Corrupt zip64 extra field. Header offset not found."); break; }
                    z.local = rd64(d);
                }
            } else if (tp == 0x7075) {
                if (ln < 5) { ok = fail(e, "Corrupt unicode path extra field (0x7075)"); break; }
                if (d[0] == 1 && rd32(d + 1) == nameCrc && ln > 5) {
                    if (!validUtf8(d + 5, ln - 5)) { ok = fail(e, "Corrupt unicode path extra field (0x7075): invalid utf-8 bytes"); break; }
                    xfree(z.name);
                    z.name = xstrndup((const char*)d + 5, ln - 5);
                    if (!z.name) { ok = fail(e, "out of memory"); break; }
                }
            }
            x += 4 + ln;
        }
        z.local += concat;
        if (!ok || !raw.push(z)) {
            if (ok) ok = fail(e, "out of memory");
            xfree(z.name);
            xfree(z.raw);
            break;
        }
        p += 46 + nl + xl + cl;
    }
    xfree(cd);
    // _end_offset: the next entry's header (by offset), or the central directory.
    if (ok) {
        Vec<size_t> order;
        ok = order.resize(raw.n) || fail(e, "out of memory");
        for (size_t i = 0; ok && i < raw.n; ++i) order[i] = i;
        if (ok && !sortStable(order.p, order.n, [&](size_t a, size_t b) { return raw[a].local > raw[b].local; }))
            ok = fail(e, "out of memory");
        uint64_t endOff = start;
        for (size_t i = 0; ok && i < order.n; ++i) {
            raw[order[i]].end = endOff;
            endOff = raw[order[i]].local;
        }
        order.release();
    }
    // Source.__init__, entry by entry: skip directories, clean the name, refuse
    // encrypted, oversized and (case-insensitively) duplicate entries.
    for (size_t i = 0; i < raw.n; ++i) {
        ZipEntry z = raw[i];
        size_t len = strlen(z.name);
        char* clean = nullptr;
        if (ok && !(len && z.name[len - 1] == '/')) {
            clean = (char*)xmalloc(len + 1);
            if (!clean) ok = fail(e, "out of memory");
            if (ok) ok = cleanPath(z.name, clean, len + 1, e);
            if (ok && (z.flags & 1)) ok = fail(e, "encrypted ZIP entries are not supported: %s", clean);
            if (ok && z.usize > kLimEntry) ok = fail(e, "ZIP entry %s is over 128 MiB", clean);
            if (ok) {
                xfree(z.name);
                z.name = clean;
                clean = nullptr;
                z.key = xstrdup(z.name);
                if (z.key) lowerUtf8(z.key);
                bool dup = false;
                ok = (z.key && s.entries.push(z)) || fail(e, "out of memory");
                if (ok && !indexAdd(s, s.entries.n - 1, &dup, e)) {
                    if (dup) fail(e, "ambiguous duplicate archive path: %s", z.name);
                    s.entries.n--;
                    ok = false;
                }
                if (ok) continue;
            }
        }
        xfree(clean);
        xfree(z.name);
        xfree(z.key);
        xfree(z.raw);
    }
    raw.release();
    if (!ok) { sourceClose(s); return false; }
    // _strip_top_folder: everything inside one folder -> that folder is the mod root.
    bool one = stripTop && s.entries.n > 0;
    size_t topLen = 0;
    for (size_t i = 0; one && i < s.entries.n; ++i) {
        const char* slash = strchr(s.entries[i].key, '/');
        if (!slash) { one = false; break; }
        size_t k = (size_t)(slash - s.entries[i].key);
        if (i == 0) topLen = k;
        else if (k != topLen || memcmp(s.entries[i].key, s.entries[0].key, k)) one = false;
    }
    if (one) {
        snprintf(s.topFolder, sizeof s.topFolder, "%.*s", (int)topLen, s.entries[0].name);
        for (size_t i = 0; i < s.entries.n; ++i) {
            ZipEntry& z = s.entries[i];
            memmove(z.name, z.name + topLen + 1, strlen(z.name + topLen + 1) + 1);
            memmove(z.key, z.key + topLen + 1, strlen(z.key + topLen + 1) + 1);
        }
        s.index.release();
        for (size_t i = 0; i < s.entries.n; ++i) {
            bool dup = false;
            if (!indexAdd(s, i, &dup, e) && !dup) { sourceClose(s); return false; }
        }
    }
    return true;
}

// Source.read: the entry's bytes (zipfile checks: local header, name, overlap,
// method, size, CRC), counted against the 768 MiB read budget.
inline bool sourceRead(Source& s, int idx, Bytes& out, Err& e) {
    out.n = 0;
    if (idx < 0 || (size_t)idx >= s.entries.n) return fail(e, "missing file");
    const ZipEntry& z = s.entries[(size_t)idx];
    uint8_t h[30];
    if (!preadAll(s.fd, h, 30, z.local)) return fail(e, "Truncated file header");
    if (rd32(h) != 0x04034b50) return fail(e, "Bad magic number for file header");
    uint32_t nl = rd16(h + 26), xl = rd16(h + 28);
    if (z.flags & 0x20) return fail(e, "compressed patched data (flag bit 5)");
    if (z.flags & 0x40) return fail(e, "strong encryption (flag bit 6)");
    uint8_t* nm = (uint8_t*)xmalloc(nl ? nl : 1);
    if (!nm || !preadAll(s.fd, nm, nl, z.local + 30)) { xfree(nm); return fail(e, "Truncated file header"); }
    // zipfile: the header's name, decoded by the header's own flag, must equal the
    // directory's name decoded by the directory's flag.
    size_t la = 0, lb = 0;
    char* a = decodeName((const uint8_t*)z.raw, z.rawLen, (z.flags & 0x800) != 0, &la);
    char* b = decodeName(nm, nl, (rd16(h + 6) & 0x800) != 0, &lb);
    bool same = a && b && la == lb && !memcmp(a, b, la);
    xfree(a);
    xfree(b);
    xfree(nm);
    char rn[200];
    pyRepr(z.name, rn, sizeof rn);
    if (!same) return fail(e, "File name in directory %s and header differ.", rn);
    uint64_t data = z.local + 30 + nl + xl;
    if (data + z.csize > z.end) return fail(e, "Overlapped entries: %s (possible zip bomb)", rn);
    if (z.method != 0 && z.method != 8) return fail(e, "That compression method is not supported (%u): %s", z.method, z.name);
    if (!out.reserve((size_t)z.usize + 1)) return fail(e, "out of memory");
    uLong crc = crc32(0, nullptr, 0);
    if (z.method == 0) {
        uint64_t n = z.csize < z.usize ? z.csize : z.usize;
        for (uint64_t done = 0; done < n;) {
            size_t k = (size_t)(n - done < (1u << 20) ? n - done : (1u << 20));
            if (!preadAll(s.fd, out.p + done, k, data + done)) return fail(e, "Truncated file: %s", z.name);
            done += k;
            if (cancelled(s.prog)) return cancelErr(e);
        }
        out.n = (size_t)n;
    } else {
        z_stream zs;
        memset(&zs, 0, sizeof zs);
        zs.zalloc = zAlloc;
        zs.zfree = zFree;
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return fail(e, "out of memory");
        static const size_t kChunk = 256u << 10;
        uint8_t* in = (uint8_t*)xmalloc(kChunk);
        bool ok = in != nullptr;
        if (!ok) fail(e, "out of memory");
        uint64_t left = z.csize;
        int r = Z_OK;
        while (ok && r != Z_STREAM_END) {
            if (!zs.avail_in && left) {
                size_t k = (size_t)(left < kChunk ? left : kChunk);
                if (!preadAll(s.fd, in, k, data + (z.csize - left))) { ok = fail(e, "Truncated file: %s", z.name); break; }
                left -= k;
                zs.next_in = in;
                zs.avail_in = (uInt)k;
            }
            size_t room = (size_t)z.usize - out.n;
            zs.next_out = out.p + out.n;
            zs.avail_out = (uInt)(room < (1u << 30) ? room : (1u << 30));
            size_t before = out.n;
            r = inflate(&zs, Z_NO_FLUSH);
            out.n = before + ((room < (1u << 30) ? room : (1u << 30)) - zs.avail_out);
            if (r == Z_STREAM_END) break;
            if (r == Z_BUF_ERROR && out.n == z.usize) break;  // produced the declared size (zipfile stops there)
            if (r != Z_OK && r != Z_BUF_ERROR) { ok = fail(e, "Error -3 while decompressing data: invalid stream (%s)", z.name); break; }
            if (r == Z_BUF_ERROR && !zs.avail_in && !left) { ok = fail(e, "Compressed file ended before the end-of-stream marker was reached"); break; }
            if (cancelled(s.prog)) { ok = cancelErr(e); break; }
        }
        inflateEnd(&zs);
        xfree(in);
        if (!ok) return false;
    }
    if (out.n != z.usize) return fail(e, "Bad size for file %s", z.name);
    for (size_t done = 0; done < out.n;) {
        size_t k = out.n - done < (1u << 30) ? out.n - done : (1u << 30);
        crc = crc32(crc, out.p + done, (uInt)k);
        done += k;
    }
    if ((uint32_t)crc != z.crc) return fail(e, "Bad CRC-32 for file %s", rn);
    out.p[out.n] = 0;
    s.readTotal += out.n;
    if (s.readTotal > kLimTotalRead) return fatal(e, "read budget of 768 MiB exceeded");
    return true;
}

inline bool sourceReadName(Source& s, const char* name, Bytes& out, Err& e) {
    int i = sourceFind(s, name);
    if (i < 0) return fail(e, "missing file %s", name);
    return sourceRead(s, i, out, e);
}

// Source.resolve: LEVEL/ and MOD/ prefixes, else relative to the context file;
// then the mod root. Returns the entry's original spelling.
inline bool sourceResolve(const Source& s, const char* ref, const char* context, const char* levelDir, const char* modDir,
                          char* out, size_t n, Err& e) {
    if (!ref || !*ref) return fail(e, "missing file reference");
    const char* prefix;
    size_t prefixLen;
    if (!strncmp(ref, "LEVEL/", 6)) { prefix = levelDir; prefixLen = strlen(levelDir); ref += 6; }
    else if (!strncmp(ref, "MOD/", 4)) { prefix = modDir; prefixLen = strlen(modDir); ref += 4; }
    else {
        const char* slash = strrchr(context, '/');
        prefix = context;
        prefixLen = slash ? (size_t)(slash - context) + 1 : 0;
    }
    size_t rl = strlen(ref), ml = strlen(modDir);
    size_t cap = (prefixLen > ml ? prefixLen : ml) + rl + 1;
    char* cand = (char*)xmalloc(cap);
    char* clean = (char*)xmalloc(cap);
    if (!cand || !clean) { xfree(cand); xfree(clean); return fail(e, "out of memory"); }
    bool found = false;
    for (int pass = 0; pass < 2 && !found; ++pass) {
        const char* pre = pass ? modDir : prefix;
        size_t pl = pass ? ml : prefixLen;
        memcpy(cand, pre, pl);
        memcpy(cand + pl, ref, rl + 1);
        Err ignore = Err();
        if (!cleanPath(cand, clean, cap, ignore)) continue;
        int i = sourceFind(s, clean);
        if (i >= 0) {
            snprintf(out, n, "%s", s.entries[(size_t)i].name);
            found = true;
        }
    }
    xfree(cand);
    xfree(clean);
    return found || fail(e, "missing asset (probably desktop game data): %s", ref);
}

// ---- SHA-256 ----------------------------------------------------------------------
struct Sha256 {
    uint32_t h[8];
    uint8_t buf[64];
    uint64_t len;
    size_t fill;
};
inline void shaInit(Sha256& c) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(c.h, iv, sizeof iv);
    c.len = 0;
    c.fill = 0;
}
inline void shaBlock(Sha256& c, const uint8_t* p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    auto ror = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c.h[0], b = c.h[1], cc = c.h[2], d = c.h[3], e = c.h[4], f = c.h[5], g = c.h[6], hh = c.h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c.h[0] += a; c.h[1] += b; c.h[2] += cc; c.h[3] += d; c.h[4] += e; c.h[5] += f; c.h[6] += g; c.h[7] += hh;
}
inline void shaUpdate(Sha256& c, const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    c.len += n;
    while (n) {
        if (!c.fill && n >= 64) { shaBlock(c, p); p += 64; n -= 64; continue; }
        size_t k = 64 - c.fill < n ? 64 - c.fill : n;
        memcpy(c.buf + c.fill, p, k);
        c.fill += k; p += k; n -= k;
        if (c.fill == 64) { shaBlock(c, c.buf); c.fill = 0; }
    }
}
inline void shaFinal(Sha256& c, uint8_t out[32]) {
    uint64_t bits = c.len * 8;
    uint8_t pad = 0x80;
    shaUpdate(c, &pad, 1);
    uint8_t z = 0;
    while (c.fill != 56) shaUpdate(c, &z, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; ++i) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
    shaUpdate(c, lenb, 8);
    for (int i = 0; i < 8; ++i) for (int k = 0; k < 4; ++k) out[4 * i + k] = (uint8_t)(c.h[i] >> (24 - 8 * k));
}
inline bool sha256(const void* d, size_t n, uint8_t out[32]) {
    Sha256 c;
    shaInit(c);
    shaUpdate(c, d, n);
    shaFinal(c, out);
    return true;
}
inline void hexOf(const uint8_t* d, size_t n, char* out) {
    static const char* hx = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[2 * i] = hx[d[i] >> 4]; out[2 * i + 1] = hx[d[i] & 15]; }
    out[2 * n] = 0;
}
// The ZIP's identity for the build cache; stage kHashing, cancellable.
inline bool sha256File(const char* path, Progress* p, char hex[65]) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) { if (fd >= 0) close(fd); return false; }
    setStage(p, kHashing, (int64_t)st.st_size);
    static const size_t kChunk = 1u << 20;
    uint8_t* buf = (uint8_t*)malloc(kChunk);  // outside the build budget: hashing runs before it
    if (!buf) { close(fd); return false; }
    Sha256 c;
    shaInit(c);
    int64_t done = 0;
    bool ok = true;
    for (;;) {
        if (cancelled(p)) { ok = false; break; }
        ssize_t k = read(fd, buf, kChunk);
        if (k < 0) { ok = false; break; }
        if (!k) break;
        shaUpdate(c, buf, (size_t)k);
        done += k;
        setDone(p, done);
    }
    free(buf);
    close(fd);
    if (!ok) return false;
    uint8_t d[32];
    shaFinal(c, d);
    hexOf(d, 32, hex);
    return true;
}

// Teardown's data folder holds vox/, brush/, prefab/ and voxscript/ (BUILT-IN/vox/... is
// data/vox/...). A data pack is a ZIP of some of them, the folders at its top or under up to two
// folders (data/, Teardown/data/) (tools/tdmod_pack.py DATA_DIRS, data_root, DataPacks).
const int kMaxDataPacks = 8;
struct DataPacks {
    Source src[kMaxDataPacks];
    char root[kMaxDataPacks][1024];
    int n;  // opened
};

// data_root: the shallowest folder holding a data folder, then the first in byte order.
inline bool dataRoot(const Source& s, char* root, size_t n) {
    static const char* const dirs[4] = {"vox", "brush", "prefab", "voxscript"};
    int best = -1;
    root[0] = 0;
    for (size_t i = 0; i < s.entries.n; ++i) {
        const char* k = s.entries[i].key;
        const char* part = k;
        for (int depth = 0; depth < 3; ++depth) {
            const char* slash = strchr(part, '/');
            if (!slash) break;  // the last part is the file name
            size_t len = (size_t)(slash - part);
            bool hit = false;
            for (const char* d : dirs) hit = hit || (strlen(d) == len && !memcmp(part, d, len));
            if (!hit) { part = slash + 1; continue; }
            size_t rl = (size_t)(part - k);
            if (rl < n) {
                char cand[1024];
                memcpy(cand, k, rl);
                cand[rl] = 0;
                if (best < 0 || depth < best || (depth == best && strcmp(cand, root) < 0)) {
                    memcpy(root, cand, rl + 1);
                    best = depth;
                }
            }
            break;
        }
    }
    return best >= 0;
}

inline void dataClose(DataPacks& d) {
    for (int i = 0; i < d.n; ++i) sourceClose(d.src[i]);
    d.n = 0;
}

// DataPacks(paths); d zero-filled. dataClose closes what opened, also after a failure.
inline bool dataOpen(DataPacks& d, const char* const* paths, int count, Progress* prog, Err& e) {
    if (count > kMaxDataPacks) return fail(e, "more than %d PC game data files", kMaxDataPacks);
    for (int i = 0; i < count; ++i) {
        Source& s = d.src[d.n];
        s.fd = -1;
        s.prog = prog;
        if (!sourceOpen(s, paths[i], e, false)) { sourceClose(s); return false; }
        ++d.n;
        if (!dataRoot(s, d.root[d.n - 1], sizeof d.root[0])) {
            const char* base = strrchr(paths[i], '/');
            return fail(e, "%s holds no PC game data folder (vox, brush, prefab or voxscript)", base ? base + 1 : paths[i]);
        }
    }
    return true;
}

// DataPacks.find: the entry of <root><rest> in the first pack holding it (*pack), or -1.
inline int dataFind(const DataPacks& d, const char* rest, int* pack) {
    size_t rl = strlen(rest);
    for (int i = 0; i < d.n; ++i) {
        size_t pl = strlen(d.root[i]);
        char* key = (char*)xmalloc(pl + rl + 1);
        if (!key) return -1;
        memcpy(key, d.root[i], pl);
        memcpy(key + pl, rest, rl + 1);
        int idx = sourceFind(d.src[i], key);
        xfree(key);
        if (idx >= 0) {
            *pack = i;
            return idx;
        }
    }
    return -1;
}

}  // namespace obey
