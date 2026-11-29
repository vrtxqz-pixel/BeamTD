// The levels a Workshop map ZIP can start (map loader, v52), for the import screen: main.xml
// when it builds something, the scenes the mod's Lua starts with StartLevel (the Lua is read
// as text and never runs), then the other top-level scene XMLs (the Boeing 737's menu builds
// its scene name in code). A StartLevel whose layers are not written out offers each of the
// scene's layers that its script names ([TDWF] Widestreet's menu: day, sunset, night). The
// first level is the default; tools/obey_cli.cpp --levels prints them.
#pragma once
#include <strings.h>

#include "obey_xml.h"
#include "obey_zip.h"

namespace obey {

const int kMaxLevels = 16;
const size_t kMaxLevelLua = 4u << 20;  // a bigger .lua is not read

struct Level {
    char scene[256];   // the scene XML inside the mod
    char layers[128];  // the layers it starts with (StartLevel's third argument)
};
struct Levels {
    Level l[kMaxLevels];
    int n;
};

inline bool levelAdd(Levels& out, const char* scene, const char* layers) {
    for (int i = 0; i < out.n; ++i)
        if (!strcmp(out.l[i].scene, scene) && !strcmp(out.l[i].layers, layers)) return true;
    if (out.n >= kMaxLevels || strlen(scene) >= sizeof out.l[0].scene || strlen(layers) >= sizeof out.l[0].layers) return false;
    snprintf(out.l[out.n].scene, sizeof out.l[0].scene, "%s", scene);
    snprintf(out.l[out.n].layers, sizeof out.l[0].layers, "%s", layers);
    ++out.n;
    return true;
}

inline bool levelWordChar(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }

// A Lua string literal at s[i] ('...' or "..."), escapes kept as written. Returns the index
// after it, or 0 when it does not close on its line.
inline size_t luaString(const uint8_t* s, size_t n, size_t i, size_t* a, size_t* b) {
    uint8_t q = s[i];
    for (size_t j = i + 1; j < n && s[j] != '\n'; ++j) {
        if (s[j] == '\\') { ++j; continue; }
        if (s[j] == q) { *a = i + 1; *b = j; return j + 1; }
    }
    return 0;
}

// Comments and strings skipped: the next code byte at or after i.
inline size_t luaSkip(const uint8_t* s, size_t n, size_t i) {
    while (i < n) {
        if (s[i] == '-' && i + 1 < n && s[i + 1] == '-') {
            if (i + 3 < n && s[i + 2] == '[' && s[i + 3] == '[') {
                const uint8_t* e = (const uint8_t*)memmem(s + i + 4, n - i - 4, "]]", 2);
                i = e ? (size_t)(e - s) + 2 : n;
            } else {
                while (i < n && s[i] != '\n') ++i;
            }
            continue;
        }
        return i;
    }
    return n;
}

struct LevelArg {
    bool present, literal;
    size_t a, b;  // the literal's text
};

// The arguments 2 and 3 of the StartLevel call whose '(' is at s[i].
inline void startLevelArgs(const uint8_t* s, size_t n, size_t i, LevelArg* args) {
    int depth = 0, arg = 0;
    size_t start = i + 1;
    memset(args, 0, sizeof(LevelArg) * 3);
    for (size_t j = i + 1; j < n;) {
        j = luaSkip(s, n, j);
        if (j >= n) break;
        uint8_t c = s[j];
        if (c == '"' || c == '\'') {
            size_t a, b, k = luaString(s, n, j, &a, &b);
            if (!k) break;
            j = k;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') ++depth;
        if ((c == ')' || c == ']' || c == '}') && depth) { --depth; ++j; continue; }
        if (depth == 0 && (c == ',' || c == ')')) {
            if (arg < 3) {
                // the argument is a literal when it is one string and nothing else
                size_t p = start;
                while (p < j && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) ++p;
                LevelArg& A = args[arg];
                A.present = p < j;
                if (A.present && (s[p] == '"' || s[p] == '\'')) {
                    size_t a, b, k = luaString(s, n, p, &a, &b);
                    while (k && k < j && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n')) ++k;
                    if (k == j) { A.literal = true; A.a = a; A.b = b; }
                }
            }
            ++arg;
            start = j + 1;
            if (c == ')') break;
        }
        ++j;
    }
}

// Does the scene build anything at all (a geometry element anywhere in its own XML)?
inline bool sceneHasGeometry(const XNode* e) {
    static const char* const tags[] = {"vox", "voxbox", "voxagon", "voxscript", "instance"};
    for (const char* t : tags)
        if (!strcmp(e->tag, t)) return true;
    for (int k = 0; k < e->nkids; ++k)
        if (sceneHasGeometry(e->kids[k])) return true;
    return false;
}
inline void sceneLayers(const XNode* e, Bytes& names) {  // names: NUL-separated
    const char* spec = xattr(e, "layer");
    for (const char* p = spec; p && *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
        const char* q = p;
        while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') ++q;
        if (*p == '-') ++p;
        if (q > p) { names.add(p, (size_t)(q - p)); names.add("", 1); }
        p = q;
    }
    for (int k = 0; k < e->nkids; ++k) sceneLayers(e->kids[k], names);
}
inline bool levelReadXml(Source& src, int idx, XDoc& doc, Err& e) {
    Bytes raw;
    bool ok = sourceRead(src, idx, raw, e) && xmlParse(raw.p, raw.n, src.entries[(size_t)idx].name, doc, e);
    raw.release();
    return ok;
}

// levelsOf(zip): out.n == 0 when the ZIP holds no scene at all (the build then reports why).
inline bool levelsOf(const char* zipPath, Levels& out, Err& e, size_t budget = 128u << 20) {
    memReset(budget, nullptr);
    out.n = 0;
    Source src;
    if (!sourceOpen(src, zipPath, e)) { sourceClose(src); return false; }
    int mi = sourceFind(src, "main.xml");
    if (mi >= 0) {
        XDoc doc;
        Err xe = Err();
        if (!levelReadXml(src, mi, doc, xe) || sceneHasGeometry(doc.root)) levelAdd(out, src.entries[(size_t)mi].name, "");
        xmlFree(doc);
    }
    // Lua files in name order
    Vec<int> luas;
    for (size_t i = 0; i < src.entries.n; ++i) {
        const char* k = src.entries[i].key;
        size_t l = strlen(k);
        if (l > 4 && !strcmp(k + l - 4, ".lua") && src.entries[i].usize <= kMaxLevelLua && !luas.push((int)i)) { luas.release(); sourceClose(src); return oom(e); }
    }
    sortStable(luas.p, luas.n, [&](int a, int b) { return strcmp(src.entries[(size_t)a].name, src.entries[(size_t)b].name) < 0; });
    bool ok = true;
    for (size_t li = 0; ok && li < luas.n && out.n < kMaxLevels; ++li) {
        Bytes lua;
        Err le = Err();
        if (!sourceRead(src, luas[li], lua, le)) { lua.release(); continue; }
        const uint8_t* s = lua.p;
        size_t n = lua.n;
        for (size_t i = 0; i < n;) {
            i = luaSkip(s, n, i);
            if (i >= n) break;
            if (s[i] == '"' || s[i] == '\'') {
                size_t a, b, k = luaString(s, n, i, &a, &b);
                i = k ? k : i + 1;
                continue;
            }
            if (n - i < 10 || memcmp(s + i, "StartLevel", 10) || (i && levelWordChar(s[i - 1])) || (i + 10 < n && levelWordChar(s[i + 10]))) { ++i; continue; }
            size_t p = i + 10;
            while (p < n && (s[p] == ' ' || s[p] == '\t')) ++p;
            i += 10;
            if (p >= n || s[p] != '(') continue;
            LevelArg args[3];
            startLevelArgs(s, n, p, args);
            if (!args[1].literal) continue;
            // "MOD/<path>.xml": the mod's own scene
            char path[300];
            size_t len = args[1].b - args[1].a;
            if (len < 8 || len >= sizeof path || strncasecmp((const char*)s + args[1].a, "MOD/", 4)) continue;
            memcpy(path, s + args[1].a + 4, len - 4);
            path[len - 4] = 0;
            int si = sourceFind(src, path);
            size_t pl = strlen(path);
            if (si < 0 || pl < 5 || strcasecmp(path + pl - 4, ".xml") || si == mi) continue;
            const char* scene = src.entries[(size_t)si].name;
            if (args[2].literal) {
                char lay[128];
                size_t ll = args[2].b - args[2].a;
                if (ll < sizeof lay) {
                    memcpy(lay, s + args[2].a, ll);
                    lay[ll] = 0;
                    levelAdd(out, scene, lay);
                }
                continue;
            }
            if (!args[2].present) { levelAdd(out, scene, ""); continue; }
            // layers built in code: the scene's layers its script names, in the script's order
            XDoc doc;
            Err xe = Err();
            Bytes names;
            if (levelReadXml(src, si, doc, xe)) sceneLayers(doc.root, names);
            xmlFree(doc);
            int added = 0;
            for (size_t q = 0; q < n && out.n < kMaxLevels;) {
                q = luaSkip(s, n, q);
                if (q >= n) break;
                if (s[q] != '"' && s[q] != '\'') { ++q; continue; }
                size_t a, b, k = luaString(s, n, q, &a, &b);
                if (!k) { ++q; continue; }
                for (size_t w = a; w < b;) {
                    while (w < b && !levelWordChar(s[w])) ++w;
                    size_t w0 = w;
                    while (w < b && levelWordChar(s[w])) ++w;
                    if (w == w0 || w - w0 >= 128) continue;
                    for (size_t z = 0; z < names.n;) {
                        size_t zl = strlen((const char*)names.p + z);
                        if (zl == w - w0 && !memcmp(names.p + z, s + w0, zl)) {
                            char lay[128];
                            memcpy(lay, s + w0, zl);
                            lay[zl] = 0;
                            added += levelAdd(out, scene, lay);
                            break;
                        }
                        z += zl + 1;
                    }
                }
                q = k;
            }
            names.release();
            if (!added) levelAdd(out, scene, "");
        }
        lua.release();
    }
    luas.release();
    // the other top-level scene XMLs, in name order
    Vec<int> xs;
    for (size_t i = 0; i < src.entries.n; ++i) {
        const char* nm = src.entries[i].name;
        size_t l = strlen(nm);
        if (!strchr(nm, '/') && l > 4 && !strcasecmp(nm + l - 4, ".xml") && (int)i != mi && !xs.push((int)i)) ok = oom(e);
    }
    sortStable(xs.p, xs.n, [&](int a, int b) { return strcmp(src.entries[(size_t)a].name, src.entries[(size_t)b].name) < 0; });
    for (size_t k = 0; ok && k < xs.n && out.n < kMaxLevels; ++k) {
        XDoc doc;
        Err xe = Err();
        if (levelReadXml(src, xs[k], doc, xe) && doc.root && !strcmp(doc.root->tag, "scene") && sceneHasGeometry(doc.root)) {
            bool have = false;
            for (int q = 0; q < out.n && !have; ++q) have = !strcmp(out.l[q].scene, src.entries[(size_t)xs[k]].name);
            if (!have) levelAdd(out, src.entries[(size_t)xs[k]].name, "");
        }
        xmlFree(doc);
    }
    xs.release();
    sourceClose(src);
    return ok;
}

}  // namespace obey
