// Teardown Mobile mods (.tdmod, docs/TDMOD-FORMAT.md), game side. Engine
// independent; tools/test_mods.cpp runs it on the desktop.
//
// An archive is checked completely (central directory, names, sizes, the
// manifest, the scene) before anything is written. Files go only to
// <files>/mods/<id>/ and the map's scene to <files>/user_maps/map_1NNN.bin, the
// one private path the engine's patched asset reader opens. Nothing a mod ships
// is executed: format 1 has no scripts, and scenes are data for the engine.
#pragma once
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "bmap.h"
#undef far  // zconf.h defines it empty; the shim uses it as a name
#undef near

namespace tdmod {

const int kGameBuild = 40;  // what mod.json's requires.game is compared with (39: fog, solid, vehicles; 40: map.mesh)
const int kFormat = 1;
// Sized for maps built at the mod's own 0.1 m voxels (the largest test map: 18 MiB
// compressed, 88 MiB expanded); the picker copies up to 512 MiB.
const size_t kMaxArchive = 300u << 20;
const size_t kMaxFile = 256u << 20, kMaxTotal = 300u << 20;
const size_t kMaxScene = 256u << 20, kMaxSceneExpanded = 512u << 20;
const size_t kMaxMesh = 256u << 20;  // map/level.bmap (a BeamNG map, native/bmap.h; Grid Map: 31 MB)
const int kMaxEntries = 64, kMaxFiles = 32, kMaxName = 96;
const int kSlotFirst = 1000, kSlotLast = 1999;
const int kMaxMods = 64;

const int kMaxVehicles = 255, kMaxVehicleWheels = 6;  // car::kMaxCars; format 1 map.vehicles lists cars of 3 to 6 wheels (car::kMaxWheels is higher)

struct Err { char msg[200] = ""; };
// snprintf through va_list: paths are bounded and checked by length, not by -Wformat-truncation.
inline int pathf(char* out, size_t n, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = vsnprintf(out, n, fmt, a);
    va_end(a);
    return r;
}
inline bool fail(Err& e, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(e.msg, sizeof e.msg, fmt, a);
    va_end(a);
    return false;
}

struct Manifest {
    int format = 0, requiresGame = 0, ntags = 0;
    char id[33] = "", name[41] = "", version[16] = "", author[33] = "", type[12] = "";
    char desc[301] = "", tags[5][17] = {}, preview[16] = "", scene[32] = "", category[12] = "other";
    // map.mesh (game 40): map/level.bmap, a BeamNG map drawn and collided as meshes (bmap_glue.h)
    char mesh[32] = "";
    float snow = 0;
    bool snowOnGround = false;
    // map.weather.fog (game 39): written into the scene's own fog at install, drawn
    // by the engine. start/end metres, density 0..1, exponent of the falloff.
    bool fog = false;
    float fogColor[3] = {0.70f, 0.74f, 0.80f}, fogStart = 15, fogEnd = 220, fogDensity = 0.9f, fogExponent = 2;
    // map.solid (game 39): the fixed world never breaks into falling pieces.
    bool solid = false;
    // map.vehicles (game 39): drivable cars, each [chassis body, wheel bodies...]
    // as scene body indices (a loose chassis, static wheel bodies).
    int nVehicles = 0;
    int vehicle[kMaxVehicles][1 + kMaxVehicleWheels] = {};
    int vehicleWheels[kMaxVehicles] = {};
};

// ---- names -------------------------------------------------------------------
inline bool nameOk(const char* n, size_t len) {
    if (len == 0 || len > (size_t)kMaxName || n[0] == '/') return false;
    int depth = 0;
    size_t part = 0;
    for (size_t i = 0; i <= len; ++i) {
        char c = i < len ? n[i] : '/';
        if (c == '/') {
            size_t plen = i - part;
            if (i < len || plen) {  // a trailing '/' (directory entry) ends without an empty last part
                if (plen == 0) return false;
                if (plen == 1 && n[part] == '.') return false;
                if (plen == 2 && n[part] == '.' && n[part + 1] == '.') return false;
            }
            if (i < len && i + 1 < len) ++depth;
            part = i + 1;
            continue;
        }
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return depth <= 3;
}

// The files format 1 allows, with their size limits; 0: not allowed.
inline size_t allowedSize(const char* n) {
    if (!strcmp(n, "mod.json")) return 16u << 10;
    if (!strcmp(n, "preview.png") || !strcmp(n, "preview.jpg")) return 1u << 20;
    if (!strcmp(n, "README.txt") || !strcmp(n, "LICENSE.txt")) return 64u << 10;
    if (!strcmp(n, "map/scene.bin")) return kMaxScene;
    if (!strcmp(n, "map/level.bmap")) return kMaxMesh;
    return 0;
}

inline bool sameIgnoringCase(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

// ---- the archive ---------------------------------------------------------------
struct Entry { char name[kMaxName + 1]; uint16_t method; uint32_t crc, csize, usize, data; };
struct Archive { Entry e[kMaxFiles]; int n = 0; };

inline uint16_t u16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
inline uint32_t u32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

inline bool readArchive(const uint8_t* d, size_t n, Archive& a, Err& e) {
    a.n = 0;
    if (n > kMaxArchive) return fail(e, "the file is bigger than %u MB", (unsigned)(kMaxArchive >> 20));
    if (n < 22) return fail(e, "not a .tdmod (too short to be a ZIP)");
    // End of central directory: the last record, within the last 64 KiB + 22 bytes.
    size_t eocd = (size_t)-1;
    size_t lo = n > 65557 ? n - 65557 : 0;
    for (size_t p = n - 22 + 1; p-- > lo;)
        if (u32(d + p) == 0x06054b50 && p + 22 + u16(d + p + 20) == n) { eocd = p; break; }
    if (eocd == (size_t)-1) return fail(e, "not a .tdmod (no ZIP directory found)");
    const uint8_t* z = d + eocd;
    if (u16(z + 4) || u16(z + 6)) return fail(e, "split (multi-part) ZIPs are not supported");
    unsigned count = u16(z + 10);
    uint32_t cdSize = u32(z + 12), cdOff = u32(z + 16);
    if (u16(z + 8) != count || count == 0xffff || cdSize == 0xffffffffu || cdOff == 0xffffffffu)
        return fail(e, "ZIP64 archives are not supported");
    if (count > (unsigned)kMaxEntries) return fail(e, "too many files in the archive (%u, at most %d)", count, kMaxFiles);
    if ((uint64_t)cdOff + cdSize > eocd) return fail(e, "damaged ZIP directory");
    size_t p = cdOff, total = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (p + 46 > (size_t)cdOff + cdSize || u32(d + p) != 0x02014b50) return fail(e, "damaged ZIP directory");
        const uint8_t* c = d + p;
        unsigned host = c[5], flags = u16(c + 8), method = u16(c + 10);
        uint32_t crc = u32(c + 16), csize = u32(c + 20), usize = u32(c + 24);
        unsigned nl = u16(c + 28), xl = u16(c + 30), cl = u16(c + 32);
        uint32_t ext = u32(c + 38), local = u32(c + 42);
        if (p + 46 + nl + xl + cl > (size_t)cdOff + cdSize) return fail(e, "damaged ZIP directory");
        char name[kMaxName + 2];
        if (nl > (unsigned)kMaxName) return fail(e, "a file name is longer than %d characters", kMaxName);
        memcpy(name, c + 46, nl);
        name[nl] = 0;
        for (unsigned k = 0; k < nl; ++k)
            if (name[k] == '\\') return fail(e, "'%s': backslashes are not allowed in names", name);
        if (!nameOk(name, nl)) return fail(e, "'%s': unsafe or invalid file name", name);
        if (host == 3 && ((ext >> 16) & 0170000) == 0120000) return fail(e, "'%s': links are not allowed", name);
        if (flags & 0x41) return fail(e, "'%s': encrypted files are not allowed", name);
        p += 46 + nl + xl + cl;
        if (name[nl - 1] == '/') continue;  // a directory entry
        size_t limit = allowedSize(name);
        if (!limit) {
            const char* dot = strrchr(name, '.');
            if (dot && (!strcmp(dot, ".so") || !strcmp(dot, ".dex") || !strcmp(dot, ".apk") || !strcmp(dot, ".jar")))
                return fail(e, "'%s': native code and apps are not allowed in mods", name);
            if (dot && !strcmp(dot, ".lua")) return fail(e, "'%s': this game version does not run mod scripts", name);
            return fail(e, "'%s': not a file a format 1 mod may contain", name);
        }
        if (method != 0 && method != 8) return fail(e, "'%s': unsupported compression", name);
        if (csize == 0xffffffffu || usize == 0xffffffffu || local == 0xffffffffu) return fail(e, "ZIP64 archives are not supported");
        if (usize > limit || usize > kMaxFile) return fail(e, "'%s' is too big (%u bytes, at most %u)", name, usize, (unsigned)limit);
        if (method == 0 && csize != usize) return fail(e, "'%s': damaged entry", name);
        total += usize;
        if (total > kMaxTotal) return fail(e, "the mod unpacks to more than %u MB", (unsigned)(kMaxTotal >> 20));
        if (a.n >= kMaxFiles) return fail(e, "too many files in the archive (at most %d)", kMaxFiles);
        for (int k = 0; k < a.n; ++k)
            if (sameIgnoringCase(a.e[k].name, name)) return fail(e, "'%s' is in the archive twice", name);
        // The local header: same name, data inside the file and before the directory.
        if ((uint64_t)local + 30 > cdOff || u32(d + local) != 0x04034b50) return fail(e, "'%s': damaged entry", name);
        unsigned lnl = u16(d + local + 26), lxl = u16(d + local + 28);
        uint64_t data = (uint64_t)local + 30 + lnl + lxl;
        if (lnl != nl || memcmp(d + local + 30, name, nl) || data + csize > cdOff) return fail(e, "'%s': damaged entry", name);
        Entry& en = a.e[a.n++];
        memcpy(en.name, name, nl + 1);
        en.method = (uint16_t)method;
        en.crc = crc;
        en.csize = csize;
        en.usize = usize;
        en.data = (uint32_t)data;
    }
    // Entries must not share bytes (an overlapping "ZIP bomb").
    for (int i = 0; i < a.n; ++i)
        for (int k = i + 1; k < a.n; ++k) {
            const Entry &x = a.e[i], &y = a.e[k];
            if (x.data < y.data + y.csize && y.data < x.data + x.csize) return fail(e, "damaged ZIP (entries overlap)");
        }
    return true;
}

inline const Entry* find(const Archive& a, const char* name) {
    for (int i = 0; i < a.n; ++i) if (!strcmp(a.e[i].name, name)) return &a.e[i];
    return nullptr;
}

// Unpacks one entry into out (en.usize bytes), checking its size and CRC.
inline bool unpack(const uint8_t* d, const Entry& en, uint8_t* out, Err& e) {
    if (en.method == 0) {
        memcpy(out, d + en.data, en.usize);
    } else {
        z_stream s;
        memset(&s, 0, sizeof s);
        if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return fail(e, "out of memory");
        s.next_in = (Bytef*)(d + en.data);
        s.avail_in = en.csize;
        s.next_out = out;
        s.avail_out = en.usize;
        int r = inflate(&s, Z_FINISH);
        bool ok = r == Z_STREAM_END && s.total_out == en.usize;
        inflateEnd(&s);
        if (!ok) return fail(e, "'%s': damaged or bigger than stated", en.name);
    }
    if ((uint32_t)crc32(0, out, en.usize) != en.crc) return fail(e, "'%s': damaged (checksum)", en.name);
    return true;
}

// The scene: a zlib stream (the built-in maps end without a marker) that
// expands to at most kMaxSceneExpanded.
inline bool checkScene(const uint8_t* b, size_t n, Err& e) {
    if (n < 64) return fail(e, "map/scene.bin is not a map scene");
    if ((b[0] & 0x0f) != 8 || ((b[0] << 8) | b[1]) % 31) return fail(e, "map/scene.bin is not a map scene (convert it with tdmod_pack.py)");
    z_stream s;
    memset(&s, 0, sizeof s);
    if (inflateInit(&s) != Z_OK) return fail(e, "out of memory");
    static uint8_t sink[65536];
    s.next_in = (Bytef*)b;
    s.avail_in = (uInt)n;
    int r = Z_OK;
    while (r == Z_OK) {
        s.next_out = sink;
        s.avail_out = sizeof sink;
        r = inflate(&s, Z_NO_FLUSH);
        if (s.total_out > kMaxSceneExpanded) {
            inflateEnd(&s);
            return fail(e, "the map scene expands to more than %u MB", (unsigned)(kMaxSceneExpanded >> 20));
        }
        if (r == Z_BUF_ERROR && s.avail_in == 0) { r = Z_STREAM_END; break; }  // ends without a marker
    }
    size_t out = s.total_out;
    inflateEnd(&s);
    if (r != Z_STREAM_END) return fail(e, "map/scene.bin is damaged");
    if (out < 0x200) return fail(e, "map/scene.bin is too small to be a map");
    return true;
}

// map.weather.fog: the scene's own fog (header: 104 bytes, sky name, then a 130-byte
// block with the fog colour at +81 and start/end/density/exponent at +97; see
// tools/tdmod_scene.py), so the engine draws it like a built-in map's. Streamed in
// 1 MiB pieces: a map at 0.1 m voxels expands to hundreds of MB and must never be in
// memory whole. A scene that already holds this fog (every obey build) is passed on
// unchanged. put(data, n) takes the resulting zlib stream; false = it could not.
template <class Put>
inline bool patchFogStream(const uint8_t* b, size_t n, const float color[3], const float params[4], Put put, Err& e) {
    const size_t kHead = 64u << 10, kPiece = 1u << 20;
    uint8_t* head = (uint8_t*)malloc(kHead);
    uint8_t* piece = (uint8_t*)malloc(kPiece);
    uint8_t* zbuf = (uint8_t*)malloc(kPiece);
    z_stream s, z;
    memset(&s, 0, sizeof s);
    memset(&z, 0, sizeof z);
    bool ok = head && piece && zbuf;
    if (!ok) fail(e, "not enough memory");
    bool sInit = ok && inflateInit(&s) == Z_OK;
    if (ok && !sInit) ok = fail(e, "out of memory");
    auto done = [&](bool r) {
        if (sInit) inflateEnd(&s);
        deflateEnd(&z);  // Z_STREAM_ERROR when never started: harmless
        free(head);
        free(piece);
        free(zbuf);
        return r;
    };
    if (!ok) return done(false);
    auto putOr = [&](const uint8_t* d, size_t k) {
        if (put(d, k)) return true;
        if (!e.msg[0]) fail(e, "cannot write to the game's storage (full?)");
        return false;
    };
    // The head: what fits in kHead (the fog block sits a few hundred bytes in).
    s.next_in = (Bytef*)b;
    s.avail_in = (uInt)n;
    s.next_out = head;
    s.avail_out = (uInt)kHead;
    int r = Z_OK;
    while (r == Z_OK && s.avail_out) {
        r = inflate(&s, Z_NO_FLUSH);
        if (r == Z_BUF_ERROR && s.avail_in == 0) r = Z_STREAM_END;  // ends without a marker
    }
    bool ended = r == Z_STREAM_END;
    if (r != Z_OK && !ended) return done(fail(e, "map/scene.bin is damaged"));
    size_t hlen = kHead - s.avail_out;
    size_t sky = 104;
    while (sky < hlen && head[sky]) ++sky;
    size_t mid = sky + 1;
    if (mid + 130 > hlen) return done(fail(e, ended ? "map/scene.bin is too small to be a map" : "map/scene.bin is damaged"));
    if (!memcmp(head + mid + 81, color, 12) && !memcmp(head + mid + 97, params, 16)) return done(putOr(b, n));
    memcpy(head + mid + 81, color, 12);
    memcpy(head + mid + 97, params, 16);
    if (deflateInit(&z, 6) != Z_OK) return done(fail(e, "out of memory"));
    // Compresses d (k bytes); Z_FINISH ends the stream.
    auto feed = [&](const uint8_t* d, size_t k, int flush) {
        z.next_in = (Bytef*)d;
        z.avail_in = (uInt)k;
        int zr;
        do {
            z.next_out = zbuf;
            z.avail_out = (uInt)kPiece;
            zr = deflate(&z, flush);
            if (zr == Z_STREAM_ERROR) return fail(e, "cannot compress the map");
            size_t got = kPiece - z.avail_out;
            if (got && !putOr(zbuf, got)) return false;
        } while (z.avail_out == 0);
        return flush != Z_FINISH || zr == Z_STREAM_END || fail(e, "cannot compress the map");
    };
    if (!feed(head, hlen, ended ? Z_FINISH : Z_NO_FLUSH)) return done(false);
    size_t total = hlen;
    while (!ended) {
        s.next_out = piece;
        s.avail_out = (uInt)kPiece;
        r = inflate(&s, Z_NO_FLUSH);
        if (r == Z_BUF_ERROR && s.avail_in == 0) r = Z_STREAM_END;
        if (r != Z_OK && r != Z_STREAM_END) return done(fail(e, "map/scene.bin is damaged"));
        ended = r == Z_STREAM_END;
        size_t got = kPiece - s.avail_out;
        total += got;
        if (total > kMaxSceneExpanded) return done(fail(e, "the map scene expands to more than %u MB", (unsigned)(kMaxSceneExpanded >> 20)));
        if (!feed(piece, got, ended ? Z_FINISH : Z_NO_FLUSH)) return done(false);
    }
    return done(true);
}

// patchFogStream into memory; *out is malloc'd.
inline bool patchFog(const uint8_t* b, size_t n, const float color[3], const float params[4], uint8_t** out, size_t* outN, Err& e) {
    uint8_t* p = nullptr;
    size_t len = 0, cap = 0;
    bool ok = patchFogStream(b, n, color, params, [&](const uint8_t* d, size_t k) {
        if (len + k > cap) {
            size_t nc = cap ? cap : (1u << 20);
            while (nc < len + k) nc *= 2;
            uint8_t* g = (uint8_t*)realloc(p, nc);
            if (!g) return fail(e, "not enough memory");
            p = g;
            cap = nc;
        }
        memcpy(p + len, d, k);
        len += k;
        return true;
    }, e);
    if (!ok) { free(p); return false; }
    *out = p;
    *outN = len;
    return true;
}

// ---- mod.json ---------------------------------------------------------------------
// A small strict JSON reader: the whole document must be valid; the keys this
// game knows are kept, others are skipped.
struct Json {
    const char* p;
    const char* end;
    Err* e;
    int depth = 0;
    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool str(char* out, size_t n, bool multiline) {  // out may be null: skip
        ws();
        if (p >= end || *p != '"') return fail(*e, "mod.json: expected a string");
        ++p;
        size_t k = 0;
        while (p < end && *p != '"') {
            char c = *p++;
            if ((unsigned char)c < 0x20) return fail(*e, "mod.json: control character in a string");
            if (c == '\\') {
                if (p >= end) break;
                char x = *p++;
                if (x == 'n') c = '\n';
                else if (x == 't') c = ' ';
                else if (x == '"' || x == '\\' || x == '/') c = x;
                else if (x == 'r') continue;
                else if (x == 'u') {
                    if (end - p < 4) return fail(*e, "mod.json: bad escape");
                    unsigned v = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = *p++;
                        v = v * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 99);
                        if (v > 0xffff) return fail(*e, "mod.json: bad escape");
                    }
                    if (v >= 0x80) return fail(*e, "mod.json: text must be plain ASCII");
                    c = (char)v;
                } else return fail(*e, "mod.json: bad escape");
            }
            if ((unsigned char)c >= 0x80) return fail(*e, "mod.json: text must be plain ASCII");
            if (c == '\n' && !multiline) return fail(*e, "mod.json: line breaks are only allowed in the description");
            if (out) {
                if (k + 1 >= n) return fail(*e, "mod.json: a text is too long");
                out[k++] = c;
            }
        }
        if (p >= end) return fail(*e, "mod.json: unterminated string");
        ++p;
        if (out) out[k] = 0;
        return true;
    }
    bool num(double* v) {
        ws();
        char buf[32];
        size_t k = 0;
        while (p < end && k < sizeof buf - 1 && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) buf[k++] = *p++;
        buf[k] = 0;
        char* q;
        double d = strtod(buf, &q);
        if (!k || *q) return fail(*e, "mod.json: bad number");
        if (v) *v = d;
        return true;
    }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if ((size_t)(end - p) < n || memcmp(p, w, n)) return fail(*e, "mod.json: invalid JSON");
        p += n;
        return true;
    }
    bool skip() {
        ws();
        if (p >= end) return fail(*e, "mod.json: invalid JSON");
        if (*p == '"') return str(nullptr, 0, true);
        if (*p == '{' || *p == '[') {
            char close = *p == '{' ? '}' : ']';
            bool obj = *p == '{';
            if (++depth > 8) return fail(*e, "mod.json: nested too deeply");
            ++p;
            ws();
            if (p < end && *p == close) { ++p; --depth; return true; }
            for (;;) {
                if (obj) {
                    if (!str(nullptr, 0, true)) return false;
                    ws();
                    if (p >= end || *p++ != ':') return fail(*e, "mod.json: invalid JSON");
                }
                if (!skip()) return false;
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == close) { ++p; --depth; return true; }
                return fail(*e, "mod.json: invalid JSON");
            }
        }
        if (*p == 't') return lit("true");
        if (*p == 'f') return lit("false");
        if (*p == 'n') return lit("null");
        return num(nullptr);
    }
    // Calls on(key) for each key of an object at p; on() reads the value or returns -1 to skip it.
    template <class F>
    bool object(F on) {
        ws();
        if (p >= end || *p != '{') return fail(*e, "mod.json: expected an object");
        ++p;
        ws();
        if (p < end && *p == '}') { ++p; return true; }
        for (;;) {
            char key[32];
            ws();
            const char* save = p;
            if (!str(key, sizeof key, false)) {  // a long unknown key: skip it
                p = save;
                if (!str(nullptr, 0, false)) return false;
                key[0] = 0;
            }
            ws();
            if (p >= end || *p++ != ':') return fail(*e, "mod.json: invalid JSON");
            int r = on(key);
            if (r == 0) return false;
            if (r < 0 && !skip()) return false;
            ws();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == '}') { ++p; return true; }
            return fail(*e, "mod.json: invalid JSON");
        }
    }
    bool boolean(bool* v) {
        ws();
        if (p < end && *p == 't') { *v = true; return lit("true"); }
        if (p < end && *p == 'f') { *v = false; return lit("false"); }
        return fail(*e, "mod.json: expected true or false");
    }
    // A list of at most max numbers: how many, or -1 (error set).
    int numbers(double* out, int max) {
        ws();
        if (p >= end || *p != '[') return fail(*e, "mod.json: expected a list of numbers"), -1;
        ++p;
        ws();
        int n = 0;
        if (p < end && *p == ']') { ++p; return 0; }
        for (;;) {
            if (n >= max) return fail(*e, "mod.json: list of numbers is too long"), -1;
            if (!num(&out[n++])) return -1;
            ws();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == ']') { ++p; return n; }
            return fail(*e, "mod.json: invalid JSON"), -1;
        }
    }
};

inline bool printable(const char* s, bool multiline) {
    for (; *s; ++s) if (!((*s >= 0x20 && *s < 0x7f) || (multiline && *s == '\n'))) return false;
    return true;
}
inline bool idOk(const char* s) {
    size_t n = strlen(s);
    if (n < 3 || n > 32) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && i > 0);
        if (!ok) return false;
    }
    return true;
}
inline bool versionOk(const char* s) {
    int parts = 0, digits = 0;
    for (;; ++s) {
        if (*s >= '0' && *s <= '9') { if (++digits > 4) return false; continue; }
        if (!digits) return false;
        ++parts;
        digits = 0;
        if (*s == 0) break;
        if (*s != '.') return false;
    }
    return parts >= 1 && parts <= 3;
}

inline bool parseManifest(const char* js, size_t n, Manifest& m, Err& e) {
    m = Manifest();
    Json j{js, js + n, &e};
    bool haveFormat = false, haveRequires = false, haveMap = false;
    double v;
    // A string field; a too-long text gets the field's own message.
    auto S = [&](char* o, size_t n, bool ml, const char* tooLong) -> int {
        e.msg[0] = 0;
        if (j.str(o, n, ml)) return 1;
        if (strstr(e.msg, "too long")) fail(e, "%s", tooLong);
        return 0;
    };
    bool ok = j.object([&](const char* k) -> int {
        if (!strcmp(k, "format")) { if (!j.num(&v)) return 0; m.format = (int)v; haveFormat = v == (int)v; return 1; }
        if (!strcmp(k, "id")) return S(m.id, sizeof m.id, false, "mod.json: id is too long (at most 32)");
        if (!strcmp(k, "name")) return S(m.name, sizeof m.name, false, "mod.json: name is too long (at most 40)");
        if (!strcmp(k, "version")) return S(m.version, sizeof m.version, false, "mod.json: bad version");
        if (!strcmp(k, "author")) return S(m.author, sizeof m.author, false, "mod.json: author is too long (at most 32)");
        if (!strcmp(k, "type")) return S(m.type, sizeof m.type, false, "mod.json: unknown type");
        if (!strcmp(k, "description")) return S(m.desc, sizeof m.desc, true, "mod.json: description is too long (at most 300)");
        if (!strcmp(k, "preview")) return S(m.preview, sizeof m.preview, false, "mod.json: preview must be preview.png or preview.jpg");
        if (!strcmp(k, "tags")) {
            j.ws();
            if (j.p >= j.end || *j.p != '[') return fail(e, "mod.json: tags must be a list"), 0;
            ++j.p;
            j.ws();
            if (j.p < j.end && *j.p == ']') { ++j.p; return 1; }
            for (;;) {
                if (m.ntags >= 5) return fail(e, "mod.json: at most 5 tags"), 0;
                if (!j.str(m.tags[m.ntags], sizeof m.tags[0], false)) return fail(e, "mod.json: a tag is too long (at most 16)"), 0;
                ++m.ntags;
                j.ws();
                if (j.p < j.end && *j.p == ',') { ++j.p; continue; }
                if (j.p < j.end && *j.p == ']') { ++j.p; return 1; }
                return fail(e, "mod.json: invalid JSON"), 0;
            }
        }
        if (!strcmp(k, "requires")) {
            haveRequires = true;
            return j.object([&](const char* rk) -> int {
                if (!strcmp(rk, "game")) { if (!j.num(&v)) return 0; m.requiresGame = (int)v; return 1; }
                return -1;
            }) ? 1 : 0;
        }
        if (!strcmp(k, "map")) {
            haveMap = true;
            return j.object([&](const char* mk) -> int {
                if (!strcmp(mk, "scene")) return S(m.scene, sizeof m.scene, false, "mod.json: map.scene must be map/scene.bin");
                if (!strcmp(mk, "mesh")) return S(m.mesh, sizeof m.mesh, false, "mod.json: map.mesh must be map/level.bmap");
                if (!strcmp(mk, "category")) return S(m.category, sizeof m.category, false, "mod.json: unknown map.category");
                if (!strcmp(mk, "solid")) return j.boolean(&m.solid) ? 1 : 0;
                if (!strcmp(mk, "vehicles")) {
                    // [[chassis, wheel, wheel, wheel...], ...]
                    j.ws();
                    if (j.p >= j.end || *j.p != '[') return fail(e, "mod.json: map.vehicles must be a list"), 0;
                    ++j.p;
                    j.ws();
                    if (j.p < j.end && *j.p == ']') { ++j.p; return 1; }
                    for (;;) {
                        if (m.nVehicles >= kMaxVehicles) return fail(e, "mod.json: at most %d map.vehicles", kMaxVehicles), 0;
                        double list[1 + kMaxVehicleWheels];
                        int n = j.numbers(list, 1 + kMaxVehicleWheels);
                        if (n < 0) return 0;
                        if (n < 4) return fail(e, "mod.json: a vehicle is [chassis, and 3 to %d wheels]", kMaxVehicleWheels), 0;
                        for (int k = 0; k < n; ++k) {
                            if (!(list[k] >= 1 && list[k] < 65536) || list[k] != (int)list[k])
                                return fail(e, "mod.json: vehicle body numbers must be whole numbers 1 to 65535"), 0;
                            m.vehicle[m.nVehicles][k] = (int)list[k];
                        }
                        m.vehicleWheels[m.nVehicles++] = n - 1;
                        j.ws();
                        if (j.p < j.end && *j.p == ',') { ++j.p; continue; }
                        if (j.p < j.end && *j.p == ']') { ++j.p; return 1; }
                        return fail(e, "mod.json: invalid JSON"), 0;
                    }
                }
                if (!strcmp(mk, "weather")) {
                    return j.object([&](const char* wk) -> int {
                        if (!strcmp(wk, "snow")) { if (!j.num(&v)) return 0; m.snow = (float)v; return 1; }
                        if (!strcmp(wk, "snowonground")) return j.boolean(&m.snowOnGround) ? 1 : 0;
                        if (!strcmp(wk, "fog")) {
                            m.fog = true;
                            return j.object([&](const char* fk) -> int {
                                if (!strcmp(fk, "color")) {
                                    double c[3];
                                    if (j.numbers(c, 3) != 3) return fail(e, "mod.json: fog color is [red, green, blue], 0 to 1"), 0;
                                    for (int k = 0; k < 3; ++k) m.fogColor[k] = (float)c[k];
                                    return 1;
                                }
                                if (!strcmp(fk, "start")) { if (!j.num(&v)) return 0; m.fogStart = (float)v; return 1; }
                                if (!strcmp(fk, "end")) { if (!j.num(&v)) return 0; m.fogEnd = (float)v; return 1; }
                                if (!strcmp(fk, "density")) { if (!j.num(&v)) return 0; m.fogDensity = (float)v; return 1; }
                                if (!strcmp(fk, "exponent")) { if (!j.num(&v)) return 0; m.fogExponent = (float)v; return 1; }
                                return -1;
                            }) ? 1 : 0;
                        }
                        return -1;
                    }) ? 1 : 0;
                }
                return -1;
            }) ? 1 : 0;
        }
        return -1;
    });
    if (!ok) return false;
    j.ws();
    if (j.p != j.end) return fail(e, "mod.json: extra text after the manifest");
    if (!haveFormat) return fail(e, "mod.json: format is missing");
    if (m.format != kFormat) return fail(e, m.format > kFormat ? "this mod needs a newer game (format %d)" : "mod.json: unknown format %d", m.format);
    if (!idOk(m.id)) return fail(e, "mod.json: id must be 3-32 of a-z 0-9 - (not starting with -)");
    if (!m.name[0] || !printable(m.name, false)) return fail(e, "mod.json: name is missing");
    if (!versionOk(m.version)) return fail(e, "mod.json: version must look like 1.2.3");
    if (!m.author[0] || !printable(m.author, false)) return fail(e, "mod.json: author is missing");
    if (!printable(m.desc, true)) return fail(e, "mod.json: bad description");
    for (int i = 0; i < m.ntags; ++i) {
        if (!m.tags[i][0]) return fail(e, "mod.json: empty tag");
        for (const char* t = m.tags[i]; *t; ++t)
            if (!((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9') || *t == ' '))
                return fail(e, "mod.json: tags may use letters, digits and spaces only");
    }
    if (m.preview[0] && strcmp(m.preview, "preview.png") && strcmp(m.preview, "preview.jpg"))
        return fail(e, "mod.json: preview must be preview.png or preview.jpg");
    if (!haveRequires || m.requiresGame <= 0) return fail(e, "mod.json: requires.game is missing");
    if (m.requiresGame > kGameBuild) return fail(e, "this mod needs game version %d or newer (this is %d)", m.requiresGame, kGameBuild);
    if (!strcmp(m.type, "vehicle") || !strcmp(m.type, "tool") || !strcmp(m.type, "script") || !strcmp(m.type, "pack"))
        return fail(e, "%s mods need a newer game", m.type);
    if (strcmp(m.type, "map")) return fail(e, "mod.json: unknown type '%s'", m.type);
    if (!haveMap || strcmp(m.scene, "map/scene.bin")) return fail(e, "mod.json: map.scene must be map/scene.bin");
    if (m.mesh[0] && strcmp(m.mesh, "map/level.bmap")) return fail(e, "mod.json: map.mesh must be map/level.bmap");
    if (m.mesh[0] && m.requiresGame < 40) return fail(e, "mod.json: map.mesh needs \"requires\": {\"game\": 40}");
    const char* cats[] = {"village", "city", "test", "lab", "other"};
    bool cat = false;
    for (const char* c : cats) cat = cat || !strcmp(m.category, c);
    if (!cat) return fail(e, "mod.json: map.category must be village, city, test, lab or other");
    if (!(m.snow >= 0 && m.snow <= 1)) return fail(e, "mod.json: map.weather.snow must be 0 to 1");
    if (m.fog) {
        for (float c : m.fogColor)
            if (!(c >= 0 && c <= 1)) return fail(e, "mod.json: map.weather.fog.color values must be 0 to 1");
        if (!(m.fogStart >= 0 && m.fogEnd > m.fogStart && m.fogEnd <= 5000)) return fail(e, "mod.json: map.weather.fog needs 0 <= start < end <= 5000");
        if (!(m.fogDensity >= 0 && m.fogDensity <= 1)) return fail(e, "mod.json: map.weather.fog.density must be 0 to 1");
        if (!(m.fogExponent >= 0.1f && m.fogExponent <= 16)) return fail(e, "mod.json: map.weather.fog.exponent must be 0.1 to 16");
    }
    return true;
}

// Everything about an archive in memory, without writing anything.
inline bool check(const uint8_t* d, size_t n, Archive& a, Manifest& m, Err& e) {
    if (!readArchive(d, n, a, e)) return false;
    const Entry* mj = find(a, "mod.json");
    if (!mj) return fail(e, "mod.json is missing");
    char* js = (char*)malloc(mj->usize + 1);
    if (!js) return fail(e, "out of memory");
    bool ok = unpack(d, *mj, (uint8_t*)js, e) && parseManifest(js, mj->usize, m, e);
    free(js);
    if (!ok) return false;
    if (m.preview[0] && !find(a, m.preview)) return fail(e, "mod.json names %s, which is not in the archive", m.preview);
    if (!find(a, m.scene)) return fail(e, "%s is missing", m.scene);
    if (m.mesh[0] && !find(a, m.mesh)) return fail(e, "mod.json names %s, which is not in the archive", m.mesh);
    return true;
}

// ---- files ----------------------------------------------------------------------
inline void join(char* out, size_t n, const char* a, const char* b, const char* c = nullptr) {
    pathf(out, n, c ? "%s/%s/%s" : "%s/%s", a, b, c);
}
inline bool writeFile(const char* path, const void* b, size_t n) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(b, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (!ok) remove(path);
    return ok;
}
inline size_t readFile(const char* path, char* out, size_t n) {  // text, NUL-terminated
    FILE* f = fopen(path, "rb");
    if (!f) { out[0] = 0; return 0; }
    size_t k = fread(out, 1, n - 1, f);
    fclose(f);
    out[k] = 0;
    return k;
}
// Removes a mod folder: its files and the one "map" subfolder, nothing else.
inline void removeTree(const char* dir) {
    DIR* d = opendir(dir);
    if (d) {
        struct dirent* de;
        char p[512];
        while ((de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            pathf(p, sizeof p, "%s/%s", dir, de->d_name);
            struct stat st;
            if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) removeTree(p);
            else remove(p);
        }
        closedir(d);
    }
    rmdir(dir);
}

struct Installed {
    Manifest m;
    int slot = 0;
    bool enabled = true;
    long sceneBytes = 0;
};

inline bool readState(const char* modDir, int* slot, bool* enabled) {
    char p[512], s[128];
    pathf(p, sizeof p, "%s/state.txt", modDir);
    if (!readFile(p, s, sizeof s)) return false;
    int sl = 0, en = 1;
    if (sscanf(s, "slot=%d enabled=%d", &sl, &en) < 1) return false;
    *slot = sl;
    *enabled = en != 0;
    return sl >= kSlotFirst && sl <= kSlotLast;
}
inline bool writeState(const char* modDir, int slot, bool enabled) {
    char p[512], s[64], tmp[520];
    pathf(p, sizeof p, "%s/state.txt", modDir);
    pathf(tmp, sizeof tmp, "%s.tmp", p);
    int n = pathf(s, sizeof s, "slot=%d enabled=%d\n", slot, enabled ? 1 : 0);
    return writeFile(tmp, s, (size_t)n) && rename(tmp, p) == 0;
}
inline void scenePath(const char* files, int slot, char* out, size_t n) {
    pathf(out, n, "%s/user_maps/map_%04d.bin", files, slot);
}

// The installed mods, sorted by name. Folders that do not read back are skipped.
inline int list(const char* files, Installed* out, int max) {
    char dir[512];
    pathf(dir, sizeof dir, "%s/mods", files);
    DIR* d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent* de;
    while ((de = readdir(d)) && n < max) {
        if (!idOk(de->d_name)) continue;  // also skips .tmp-* and .old-*
        char md[600], p[700];
        pathf(md, sizeof md, "%s/%s", dir, de->d_name);
        Installed& it = out[n];
        it = Installed();
        if (!readState(md, &it.slot, &it.enabled)) continue;
        pathf(p, sizeof p, "%s/mod.json", md);
        char* js = (char*)malloc(16 << 10);
        if (!js) break;
        size_t len = readFile(p, js, 16 << 10);
        Err e;
        bool ok = len && parseManifest(js, len, it.m, e) && !strcmp(it.m.id, de->d_name);
        free(js);
        if (!ok) continue;
        scenePath(files, it.slot, p, sizeof p);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        it.sceneBytes = (long)st.st_size;
        ++n;
    }
    closedir(d);
    for (int i = 1; i < n; ++i)  // insertion sort by name
        for (int k = i; k > 0 && strcasecmp(out[k - 1].m.name, out[k].m.name) > 0; --k) {
            Installed t = out[k];
            out[k] = out[k - 1];
            out[k - 1] = t;
        }
    return n;
}

// Installs (or updates) the archive at path. On success m is its manifest.
inline bool install(const char* path, const char* files, Manifest& m, Err& e) {
    FILE* f = fopen(path, "rb");
    if (!f) return fail(e, "cannot open the file");
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || (size_t)size > kMaxArchive) {
        fclose(f);
        return size > 0 ? fail(e, "the file is bigger than %u MB", (unsigned)(kMaxArchive >> 20)) : fail(e, "the file is empty");
    }
    uint8_t* d = (uint8_t*)malloc((size_t)size);
    if (!d) { fclose(f); return fail(e, "not enough memory"); }
    bool ok = fread(d, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) { free(d); return fail(e, "cannot read the file"); }
    Archive* a = (Archive*)malloc(sizeof(Archive));
    if (!a) { free(d); return fail(e, "not enough memory"); }
    ok = check(d, (size_t)size, *a, m, e);

    char mods[512], tmp[600], final_[600], old[600], p[700], scene[600], sceneTmp[620];
    pathf(mods, sizeof mods, "%s/mods", files);
    pathf(tmp, sizeof tmp, "%s/.tmp-%s", mods, m.id);
    pathf(final_, sizeof final_, "%s/%s", mods, m.id);
    pathf(old, sizeof old, "%s/.old-%s", mods, m.id);
    int slot = 0;
    if (ok) {
        mkdir(mods, 0700);
        pathf(p, sizeof p, "%s/user_maps", files);
        mkdir(p, 0700);
        // An update keeps its slot; a new mod takes the lowest free one.
        bool en = true;
        if (!readState(final_, &slot, &en)) {
            Installed* all = (Installed*)malloc(sizeof(Installed) * kMaxMods);
            int n = all ? list(files, all, kMaxMods) : 0;
            if (!all) ok = fail(e, "not enough memory");
            else if (n >= kMaxMods) ok = fail(e, "too many mods installed (at most %d); delete one first", kMaxMods);
            for (int s = kSlotFirst; ok && !slot && s <= kSlotLast; ++s) {
                bool used = false;
                for (int i = 0; i < n; ++i) used = used || all[i].slot == s;
                if (!used) slot = s;
            }
            free(all);
        }
        if (ok && !slot) ok = fail(e, "no free map slot");
    }
    if (ok) {
        removeTree(tmp);
        removeTree(old);
        if (mkdir(tmp, 0700) != 0) ok = fail(e, "cannot write to the game's storage");
    }
    scenePath(files, slot, scene, sizeof scene);
    pathf(sceneTmp, sizeof sceneTmp, "%s.tmp", scene);
    for (int i = 0; ok && i < a->n; ++i) {
        const Entry& en = a->e[i];
        uint8_t* buf = (uint8_t*)malloc(en.usize ? en.usize : 1);
        if (!buf) { ok = fail(e, "not enough memory"); break; }
        ok = unpack(d, en, buf, e);
        bool isScene = !strcmp(en.name, m.scene);
        if (ok && isScene) ok = checkScene(buf, en.usize, e);
        if (ok && m.mesh[0] && !strcmp(en.name, m.mesh)) {  // read back whole, as the game will read it
            bmap::Map bm;
            char why[160] = "";
            if (!bmap::read(buf, en.usize, bm, why, sizeof why)) ok = fail(e, "%s is damaged: %s", m.mesh, why);
            bmap::release(bm);
        }
        if (ok && isScene && m.fog) {
            // Straight into the slot's file, never the whole expanded scene in memory.
            const float params[4] = {m.fogStart, m.fogEnd, m.fogDensity, m.fogExponent};
            FILE* sf = fopen(sceneTmp, "wb");
            if (!sf) {
                ok = fail(e, "cannot write to the game's storage (full?)");
            } else {
                ok = patchFogStream(buf, en.usize, m.fogColor, params, [&](const uint8_t* q, size_t k) { return fwrite(q, 1, k, sf) == k; }, e);
                if (fclose(sf) != 0 && ok) ok = fail(e, "cannot write to the game's storage (full?)");
            }
        } else if (ok) {
            // Only the fixed names of allowedSize() get here; map/ is the one subfolder.
            if (isScene) pathf(p, sizeof p, "%s", sceneTmp);
            else pathf(p, sizeof p, "%s/%s", tmp, en.name);
            if (!isScene && !strncmp(en.name, "map/", 4)) {  // map/level.bmap: its folder, with or without a directory entry
                char sub[620];
                pathf(sub, sizeof sub, "%s/map", tmp);
                mkdir(sub, 0700);
            }
            if (!writeFile(p, buf, en.usize)) ok = fail(e, "cannot write to the game's storage (full?)");
        }
        free(buf);
    }
    if (ok) ok = writeState(tmp, slot, true) || fail(e, "cannot write to the game's storage");
    if (ok) {
        rename(final_, old);  // may not exist
        if (rename(tmp, final_) != 0) { rename(old, final_); ok = fail(e, "cannot write to the game's storage"); }
    }
    if (ok && rename(sceneTmp, scene) != 0) ok = fail(e, "cannot write to the game's storage");
    if (!ok) { removeTree(tmp); remove(sceneTmp); }
    removeTree(old);
    free(a);
    free(d);
    return ok;
}

inline bool setEnabled(const char* files, const char* id, bool on) {
    if (!idOk(id)) return false;
    char md[600];
    pathf(md, sizeof md, "%s/mods/%s", files, id);
    int slot;
    bool was;
    return readState(md, &slot, &was) && writeState(md, slot, on);
}

inline bool removeMod(const char* files, const char* id) {
    if (!idOk(id)) return false;
    char md[600], scene[600];
    pathf(md, sizeof md, "%s/mods/%s", files, id);
    int slot;
    bool en;
    if (!readState(md, &slot, &en)) return false;
    scenePath(files, slot, scene, sizeof scene);
    remove(scene);
    removeTree(md);
    return true;
}

}  // namespace tdmod
