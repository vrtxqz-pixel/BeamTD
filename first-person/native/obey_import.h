// Workshop map ZIPs on the phone (map loader rewrite step 3, "obey the mod"). The
// file the Android picker copied in is hashed, built by native/obey_build.h (or
// taken from the cache), packed as a .tdmod and installed through tdmod::install
// like any other map mod. Engine independent; tools/test_obey_import.cpp runs it
// on the desktop.
//
// Cache: files/obey/<zip sha256>-b<builder version>-v<voxel step>[-l<level hash>][-d<data hash>].tdmod
// plus the build report (.txt); the level part names a scene other than main.xml or start layers
// (obey_levels.h), the data part the player's PC game data packs (dataList). The newest kKeepCached builds are kept, so picking the
// same ZIP again (or after deleting the map) installs in seconds.
#pragma once
#include <dirent.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>

#include "mods.h"
#include "obey_build.h"
#include "obey_levels.h"

namespace obeyimp {

const int kStep = 1;                         // 0.1 m: the mod's own voxels, nothing resampled
const int kKeepCached = 3;
const uint64_t kBuildSpare = 256ull << 20;   // scene, .tdmod and the install's own copy
const size_t kReportMax = 24u << 10;

struct Job {
    obey::Progress prog;
    obey::Result res;
    volatile int installing;  // after the build, during tdmod::install
    int cached;               // installed from the cache, nothing built
    double seconds;
    char scene[256], layers[128];  // the level built (obey_levels.h)
};

inline double now() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

// A quarter of the phone's memory, within 256 MB .. 1 GB.
inline size_t memBudget() {
    long pages = sysconf(_SC_PHYS_PAGES), ps = sysconf(_SC_PAGESIZE);
    uint64_t phys = pages > 0 && ps > 0 ? (uint64_t)pages * (uint64_t)ps : (2ull << 30);
    uint64_t b = phys / 4;
    if (b < (256ull << 20)) b = 256ull << 20;
    if (b > (1024ull << 20)) b = 1024ull << 20;
    return (size_t)b;
}

inline uint64_t freeBytes(const char* dir) {
    struct statvfs s;
    return statvfs(dir, &s) == 0 ? (uint64_t)s.f_bavail * (uint64_t)s.f_frsize : 0;
}

// A .tdmod has mod.json at the top of the archive (and is never ZIP64); Workshop
// ZIPs have main.xml, often inside one top folder, and no mod.json.
inline bool isTdmod(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    bool found = false;
    uint8_t* tail = nullptr;
    uint8_t* cd = nullptr;
    if (fseeko(f, 0, SEEK_END) == 0) {
        off_t size = ftello(f);
        size_t n = size > 65557 ? 65557 : (size_t)(size > 0 ? size : 0);
        tail = n >= 22 ? (uint8_t*)malloc(n) : nullptr;
        if (tail && fseeko(f, size - (off_t)n, SEEK_SET) == 0 && fread(tail, 1, n, f) == n) {
            for (size_t i = n - 22 + 1; i-- > 0;) {
                if (tdmod::u32(tail + i) != 0x06054b50) continue;
                uint32_t entries = tdmod::u16(tail + i + 10), cdSize = tdmod::u32(tail + i + 12), cdOff = tdmod::u32(tail + i + 16);
                if (entries == 0xffff || cdOff == 0xffffffffu || cdSize > (1u << 20) || (uint64_t)cdOff + cdSize > (uint64_t)size) break;
                cd = (uint8_t*)malloc(cdSize ? cdSize : 1);
                if (!cd || fseeko(f, (off_t)cdOff, SEEK_SET) != 0 || fread(cd, 1, cdSize, f) != cdSize) break;
                for (size_t p = 0, k = 0; k < entries && p + 46 <= cdSize && tdmod::u32(cd + p) == 0x02014b50; ++k) {
                    size_t nl = tdmod::u16(cd + p + 28), xl = tdmod::u16(cd + p + 30), cl = tdmod::u16(cd + p + 32);
                    if (p + 46 + nl > cdSize) break;
                    if (nl == 8 && !memcmp(cd + p + 46, "mod.json", 8)) { found = true; break; }
                    p += 46 + nl + xl + cl;
                }
                break;
            }
        }
    }
    free(cd);
    free(tail);
    fclose(f);
    return found;
}

inline bool copyStream(FILE* in, FILE* out, uint32_t* crc, uint64_t* size) {
    static uint8_t buf[1 << 16];
    uLong c = crc32(0, nullptr, 0);
    uint64_t n = 0;
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, in)) > 0) {
        c = crc32(c, buf, (uInt)k);
        n += k;
        if (out && fwrite(buf, 1, k, out) != k) return false;
    }
    if (ferror(in)) return false;
    if (crc) *crc = (uint32_t)c;
    if (size) *size = n;
    return true;
}

inline void put16(FILE* f, unsigned v) { fputc((int)(v & 255), f); fputc((int)(v >> 8 & 255), f); }
inline void put32(FILE* f, uint32_t v) { for (int i = 0; i < 4; ++i) fputc((int)(v >> (8 * i) & 255), f); }

// The built folder as a stored .tdmod (the scene is already zlib data).
inline bool packFolder(const char* dir, const char* out, tdmod::Err& e) {
    static const char* const names[] = {"mod.json", "map/scene.bin", "preview.jpg"};
    struct Ent { const char* name; uint32_t crc, size, off; } ents[3];
    int n = 0;
    FILE* o = fopen(out, "wb");
    if (!o) return tdmod::fail(e, "cannot write to the game's storage");
    bool ok = true;
    for (const char* name : names) {
        char p[700];
        tdmod::pathf(p, sizeof p, "%s/%s", dir, name);
        FILE* in = fopen(p, "rb");
        if (!in) {
            if (strcmp(name, "preview.jpg")) ok = tdmod::fail(e, "the built map has no %s", name);
            if (!ok) break;
            continue;
        }
        uint32_t crc = 0;
        uint64_t size = 0;
        long off = ftell(o);
        ok = copyStream(in, nullptr, &crc, &size) && size < (1ull << 31) && off >= 0;
        if (ok) {
            Ent& en = ents[n++];
            en = Ent{name, crc, (uint32_t)size, (uint32_t)off};
            size_t nl = strlen(name);
            put32(o, 0x04034b50); put16(o, 20); put16(o, 0); put16(o, 0); put16(o, 0); put16(o, 0x21);
            put32(o, crc); put32(o, en.size); put32(o, en.size); put16(o, (unsigned)nl); put16(o, 0);
            fwrite(name, 1, nl, o);
            rewind(in);
            ok = copyStream(in, o, nullptr, nullptr);
        }
        fclose(in);
        if (!ok) { tdmod::fail(e, "cannot write to the game's storage (full?)"); break; }
    }
    long cdOff = ftell(o);
    for (int i = 0; ok && i < n; ++i) {
        size_t nl = strlen(ents[i].name);
        put32(o, 0x02014b50); put16(o, 20); put16(o, 20); put16(o, 0); put16(o, 0); put16(o, 0); put16(o, 0x21);
        put32(o, ents[i].crc); put32(o, ents[i].size); put32(o, ents[i].size); put16(o, (unsigned)nl);
        put16(o, 0); put16(o, 0); put16(o, 0); put16(o, 0); put32(o, 0); put32(o, ents[i].off);
        fwrite(ents[i].name, 1, nl, o);
    }
    long cdEnd = ftell(o);
    if (ok) {
        put32(o, 0x06054b50); put16(o, 0); put16(o, 0); put16(o, (unsigned)n); put16(o, (unsigned)n);
        put32(o, (uint32_t)(cdEnd - cdOff)); put32(o, (uint32_t)cdOff); put16(o, 0);
    }
    if (fclose(o) != 0 && ok) ok = tdmod::fail(e, "cannot write to the game's storage (full?)");
    if (!ok) remove(out);
    return ok;
}

inline bool copyFile(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    if (!in) return false;
    FILE* out = fopen(to, "wb");
    bool ok = out && copyStream(in, out, nullptr, nullptr);
    if (out && fclose(out) != 0) ok = false;
    fclose(in);
    if (!ok) remove(to);
    return ok;
}

// Keeps the newest `keep` cached builds (by the .tdmod's time), with their reports.
inline void prune(const char* dir, int keep) {
    struct Item { char key[160]; time_t t; } items[64];  // <sha256>-b-v[-l][-d]: up to 106
    int n = 0;
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* de;
    while ((de = readdir(d)) && n < 64) {
        size_t len = strlen(de->d_name);
        if (len < 70 || len >= sizeof items[0].key + 6 || strcmp(de->d_name + len - 6, ".tdmod")) continue;
        char p[700];
        struct stat st;
        tdmod::pathf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (stat(p, &st) != 0) continue;
        memcpy(items[n].key, de->d_name, len - 6);
        items[n].key[len - 6] = 0;
        items[n].t = st.st_mtime;
        ++n;
    }
    closedir(d);
    for (int i = 0; i < n; ++i) {
        int newer = 0;
        for (int k = 0; k < n; ++k)
            newer += items[k].t > items[i].t || (items[k].t == items[i].t && strcmp(items[k].key, items[i].key) > 0);
        if (newer < keep) continue;
        static const char* const ext[] = {".tdmod", ".txt"};
        for (const char* x : ext) {
            char p[700];
            tdmod::pathf(p, sizeof p, "%s/%s%s", dir, items[i].key, x);
            remove(p);
        }
    }
}

inline void touch(const char* path) {
    struct timeval tv[2];
    gettimeofday(&tv[0], nullptr);
    tv[1] = tv[0];
    utimes(path, tv);
}

inline const char* stageName(int stage) {
    switch (stage) {
        case obey::kHashing: return "Checking the file";
        case obey::kReading: return "Reading the map";
        case obey::kWalking: return "Building shapes";
        case obey::kResolving: return "Joining parts";
        case obey::kSnow: return "Adding snow";
        case obey::kAssembling: return "Assembling the scene";
        case obey::kCompressing: return "Compressing";
        case obey::kWriting: return "Saving";
        default: return "Working";
    }
}

// ---- report.json's "issues": {"omitted": [{"message": "...", "count": n}, ...], ...}
struct JsonIn {
    const char* p;
    const char* end;
    int depth = 0;
    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool eat(char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool str(char* out, size_t n) {  // non-ASCII becomes '?'; out may be null
        ws();
        if (p >= end || *p != '"') return false;
        size_t k = 0;
        for (++p; p < end && *p != '"'; ++p) {
            char c = *p;
            if (c == '\\') {
                if (++p >= end) return false;
                c = *p == 'n' || *p == 't' || *p == 'r' ? ' ' : *p;
                if (*p == 'u') {
                    if (end - p < 5) return false;
                    unsigned v = 0;
                    for (int i = 1; i <= 4; ++i) v = v * 16 + (unsigned)(p[i] <= '9' ? p[i] - '0' : (p[i] | 32) - 'a' + 10);
                    c = v >= 32 && v < 127 ? (char)v : '?';
                    p += 4;
                }
            } else if ((unsigned char)c >= 0x80) {
                if (((unsigned char)c & 0xc0) == 0x80) continue;  // UTF-8 continuation
                c = '?';
            }
            if (out && k + 1 < n) out[k++] = c;
        }
        if (p >= end) return false;
        ++p;
        if (out && n) out[k] = 0;
        return true;
    }
    bool num(double* v) {
        ws();
        char* q;
        double d = strtod(p, &q);
        if (q == p || q > end) return false;
        p = q;
        if (v) *v = d;
        return true;
    }
    bool skip() {
        ws();
        if (p >= end || ++depth > 64) return false;
        bool ok = true;
        if (*p == '"') ok = str(nullptr, 0);
        else if (*p == '{' || *p == '[') {
            char close = *p == '{' ? '}' : ']';
            bool obj = *p++ == '{';
            if (!eat(close)) {
                do ok = (!obj || (str(nullptr, 0) && eat(':'))) && skip();
                while (ok && eat(','));
                ok = ok && eat(close);
            }
        } else if (*p == 't' || *p == 'f' || *p == 'n') {
            while (p < end && *p >= 'a' && *p <= 'z') ++p;
        } else ok = num(nullptr);
        --depth;
        return ok;
    }
};

// Appends one line per issue to out (NUL-terminated); returns the bytes written.
inline size_t issuesText(const char* reportJson, char* out, size_t n) {
    if (!n) return 0;
    out[0] = 0;
    char* js = (char*)malloc(4u << 20);
    size_t len = js ? tdmod::readFile(reportJson, js, 4u << 20) : 0;
    size_t used = 0;
    JsonIn j{js, js + len};
    if (len && j.eat('{')) {
        bool ok = true;
        while (ok && !j.eat('}')) {
            char k[32];
            ok = j.str(k, sizeof k) && j.eat(':');
            if (ok && !strcmp(k, "issues") && j.eat('{')) {
                while (ok && !j.eat('}')) {
                    char kind[32];
                    ok = j.str(kind, sizeof kind) && j.eat(':') && j.eat('[');
                    const char* word = !strcmp(kind, "omitted") ? "Left out" : !strcmp(kind, "approximation") ? "Approximated"
                                     : !strcmp(kind, "inherited") ? "Default" : !strcmp(kind, "flattened") ? "Merged" : "Note";
                    while (ok && !j.eat(']')) {
                        char msg[240] = "";
                        double count = 0;
                        ok = j.eat('{');
                        while (ok && !j.eat('}')) {
                            char f[16];
                            ok = j.str(f, sizeof f) && j.eat(':');
                            if (!ok) break;
                            if (!strcmp(f, "message")) ok = j.str(msg, sizeof msg);
                            else if (!strcmp(f, "count")) ok = j.num(&count);
                            else ok = j.skip();
                            j.eat(',');
                        }
                        if (ok && used + 1 < n) {
                            int w = count > 1 ? snprintf(out + used, n - used, "%s: %s (x%.0f)\n", word, msg, count)
                                              : snprintf(out + used, n - used, "%s: %s\n", word, msg);
                            used = w > 0 && used + (size_t)w < n ? used + (size_t)w : n - 1;
                        }
                        j.eat(',');
                    }
                    j.eat(',');
                }
            } else if (ok) {
                ok = j.skip();
            }
            j.eat(',');
        }
    }
    free(js);
    out[used] = 0;
    return used;
}

// The build report shown in the Mods tab: the builder's counts, then one line per
// kind of feature the builder left out or approximated.
inline bool writeReport(const char* buildDir, const Job& job, const char* out) {
    char* text = (char*)malloc(kReportMax);
    if (!text) return false;
    const obey::Result& r = job.res;
    int n = snprintf(text, kReportMax,
                     "Built on the phone from the Workshop ZIP, as its scene XML describes (mod Lua does not run).\n"
                     "Level: %s%s%s%s.\n"
                     "Voxel size %.1f m. %d shapes, %d palettes, %d lights.\n"
                     "%d loose objects, %d vehicles (%d wheels), %d joints, %d ropes, %d water, %d locations.\n"
                     "Build: %.1f s, peak memory %.0f MB, builder %d.\n",
                     job.scene[0] ? job.scene : "main.xml", job.layers[0] ? " with layers \"" : "", job.layers,
                     job.layers[0] ? "\"" : "", kStep / 10.0, r.shapes, r.palettes, r.lights, r.loose, r.vehicles, r.wheels,
                     r.joints, r.ropes, r.waters, r.locations, job.seconds, job.prog.peakBytes / 1048576.0, obey::kBuilderVersion);
    if (n < 0 || (size_t)n >= kReportMax) n = (int)strlen(text);
    char p[700];
    tdmod::pathf(p, sizeof p, "%s/report.json", buildDir);
    n += (int)issuesText(p, text + n, kReportMax - (size_t)n);
    bool ok = tdmod::writeFile(out, text, (size_t)n);
    free(text);
    return ok;
}

// Hash, build (or reuse the cache) and install `zip`. files: the app's files folder.
// budget: the build's memory budget (0: memBudget()). scene, layers: the level to build
// (obey_levels.h; main.xml with no layers by default).
// ---- the player's own PC game data (BUILT-IN/ paths) ------------------------------------
// files/tddata/pack-<sha256, 16 hex>.zip, each a ZIP of PC game data folders (vox, brush,
// prefab, voxscript; obey_zip.h DataPacks), with pack-<...>.txt: "<name>\t<summary>". Only
// on this phone: never part of a build's output, a .tdmod or anything sent.
inline int dataList(const char* files, char (*paths)[512], int max) {
    char dir[512];
    tdmod::pathf(dir, sizeof dir, "%s/tddata", files);
    DIR* d = opendir(dir);
    if (!d) return 0;
    char names[obey::kMaxDataPacks][64];
    int n = 0;
    while (struct dirent* de = readdir(d)) {
        size_t l = strlen(de->d_name);
        if (l < 10 || l >= sizeof names[0] || strncmp(de->d_name, "pack-", 5) || strcmp(de->d_name + l - 4, ".zip") || n >= max || n >= obey::kMaxDataPacks) continue;
        memcpy(names[n++], de->d_name, l + 1);  // l < sizeof names[0]
    }
    closedir(d);
    for (int i = 1; i < n; ++i)  // name order: the same packs give the same order
        for (int k = i; k > 0 && strcmp(names[k - 1], names[k]) > 0; --k) {
            char t[64];
            memcpy(t, names[k], sizeof t);
            memcpy(names[k], names[k - 1], sizeof t);
            memcpy(names[k - 1], t, sizeof t);
        }
    for (int i = 0; i < n; ++i) tdmod::pathf(paths[i], sizeof paths[0], "%s/%s", dir, names[i]);
    return n;
}

// The picked ZIP becomes a data pack when it holds PC game data folders; summary: what it holds.
inline bool addData(const char* picked, const char* files, const char* name, Job* job, char* summary, size_t sn, tdmod::Err& e) {
    char have[obey::kMaxDataPacks][512];
    if (dataList(files, have, obey::kMaxDataPacks) >= obey::kMaxDataPacks)
        return tdmod::fail(e, "%d PC game data files are already added: remove them first", obey::kMaxDataPacks);
    obey::Source s;
    obey::Err oe = obey::Err();
    char root[1024];
    bool ok = obey::sourceOpen(s, picked, oe, false);
    if (!ok) {
        obey::sourceClose(s);
        return tdmod::fail(e, "not a ZIP this game can read (%s)", oe.msg);
    }
    int vox = 0, brush = 0, prefab = 0, script = 0;
    if (obey::dataRoot(s, root, sizeof root)) {
        size_t rl = strlen(root);
        for (size_t i = 0; i < s.entries.n; ++i) {
            const char* k = s.entries[i].key;
            if (strncmp(k, root, rl)) continue;
            k += rl;
            size_t l = strlen(k);
            bool isVox = l > 4 && !strcmp(k + l - 4, ".vox");
            if (!strncmp(k, "vox/", 4) && isVox) ++vox;
            else if (!strncmp(k, "brush/", 6) && isVox) ++brush;
            else if (!strncmp(k, "prefab/", 7) && l > 4 && !strcmp(k + l - 4, ".xml")) ++prefab;
            else if (!strncmp(k, "voxscript/", 10)) ++script;
        }
    }
    obey::sourceClose(s);
    if (!vox && !brush && !prefab && !script)
        return tdmod::fail(e, "no PC game data in it: zip the vox, brush and prefab folders of the PC game's data folder");
    char hex[65], dir[512], path[600], txt[600];
    if (!obey::sha256File(picked, &job->prog, hex))
        return tdmod::fail(e, "%s", __atomic_load_n(&job->prog.cancel, __ATOMIC_RELAXED) ? "cancelled" : "cannot read the file");
    hex[16] = 0;
    tdmod::pathf(dir, sizeof dir, "%s/tddata", files);
    mkdir(dir, 0700);
    tdmod::pathf(path, sizeof path, "%s/pack-%s.zip", dir, hex);
    tdmod::pathf(txt, sizeof txt, "%s/pack-%s.txt", dir, hex);
    snprintf(summary, sn, "%d .vox, %d brushes, %d prefabs", vox, brush, prefab);
    struct stat st;
    if (stat(path, &st) == 0) return tdmod::fail(e, "this PC game data file is already added");
    if (rename(picked, path) != 0) return tdmod::fail(e, "cannot write to the game's storage");
    FILE* f = fopen(txt, "wb");
    if (f) {
        fprintf(f, "%s\t%s\n", name && *name ? name : "data.zip", summary);
        fclose(f);
    }
    return true;
}

// How many data packs, their bytes, and the counts of all their .txt summaries added up.
inline int dataInfo(const char* files, uint64_t* bytes, char* text, size_t n) {
    char paths[obey::kMaxDataPacks][512];
    int np = dataList(files, paths, obey::kMaxDataPacks);
    int vox = 0, brush = 0, prefab = 0;
    *bytes = 0;
    for (int i = 0; i < np; ++i) {
        struct stat st;
        if (stat(paths[i], &st) == 0) *bytes += (uint64_t)st.st_size;
        char txt[520], line[512];
        snprintf(txt, sizeof txt, "%.*s.txt", (int)strlen(paths[i]) - 4, paths[i]);
        FILE* f = fopen(txt, "rb");
        if (!f) continue;
        if (fgets(line, sizeof line, f)) {
            const char* tab = strchr(line, '\t');
            int a = 0, b = 0, c = 0;
            if (tab && sscanf(tab + 1, "%d .vox, %d brushes, %d prefabs", &a, &b, &c) == 3) { vox += a; brush += b; prefab += c; }
        }
        fclose(f);
    }
    snprintf(text, n, "%d .vox, %d brushes, %d prefabs", vox, brush, prefab);
    return np;
}

inline void dataClear(const char* files) {
    char paths[obey::kMaxDataPacks][512];
    int np = dataList(files, paths, obey::kMaxDataPacks);
    for (int i = 0; i < np; ++i) {
        char txt[520];
        snprintf(txt, sizeof txt, "%.*s.txt", (int)strlen(paths[i]) - 4, paths[i]);
        remove(paths[i]);
        remove(txt);
    }
}

// The player's data packs are part of the cache key: adding or removing one builds again.
inline bool importZip(const char* zip, const char* files, Job* job, tdmod::Manifest& m, tdmod::Err& e, size_t budget = 0,
                      const char* scene = "main.xml", const char* layers = "") {
    double t0 = now();
    char dir[512], key[132], cache[660], tmp[680], build[560], report[660], p[700];
    snprintf(job->scene, sizeof job->scene, "%s", scene);
    snprintf(job->layers, sizeof job->layers, "%s", layers);
    tdmod::pathf(dir, sizeof dir, "%s/obey", files);
    mkdir(dir, 0700);
    uint64_t freeB = freeBytes(files);
    if (freeB < kBuildSpare)
        return tdmod::fail(e, "not enough free space to build the map: %llu MB free, about %llu MB needed",
                           (unsigned long long)(freeB >> 20), (unsigned long long)(kBuildSpare >> 20));
    char hex[65];
    if (!obey::sha256File(zip, &job->prog, hex))
        return tdmod::fail(e, "%s", __atomic_load_n(&job->prog.cancel, __ATOMIC_RELAXED) ? "cancelled" : "cannot read the file");
    tdmod::pathf(key, sizeof key, "%s-b%d-v%d", hex, obey::kBuilderVersion, kStep);
    if (strcmp(scene, "main.xml") || *layers) {
        uint64_t h = obey::hashBytes(scene, strlen(scene));
        h = obey::hashBytes("\n", 1, h);
        h = obey::hashBytes(layers, strlen(layers), h);
        size_t k = strlen(key);
        snprintf(key + k, sizeof key - k, "-l%016llx", (unsigned long long)h);
    }
    char dpaths[obey::kMaxDataPacks][512];
    const char* dptr[obey::kMaxDataPacks];
    int nd = dataList(files, dpaths, obey::kMaxDataPacks);
    if (nd) {
        uint64_t h = obey::hashBytes("data", 4);
        for (int i = 0; i < nd; ++i) {
            const char* base = strrchr(dpaths[i], '/');  // pack-<sha256 prefix>.zip
            h = obey::hashBytes(base, strlen(base), h);
            dptr[i] = dpaths[i];
        }
        size_t k = strlen(key);
        snprintf(key + k, sizeof key - k, "-d%016llx", (unsigned long long)h);
    }
    tdmod::pathf(cache, sizeof cache, "%s/%s.tdmod", dir, key);
    tdmod::pathf(report, sizeof report, "%s/%s.txt", dir, key);
    struct stat st;
    if (stat(cache, &st) == 0 && st.st_size > 0) {
        job->cached = 1;
    } else {
        tdmod::pathf(build, sizeof build, "%s/.build", dir);
        tdmod::removeTree(build);
        mkdir(build, 0700);
        obey::Options o;
        o.step = kStep;
        o.memBudget = budget ? budget : memBudget();
        o.xml = scene;
        o.layers = layers;
        o.data = nd ? dptr : nullptr;
        o.ndata = nd;
        bool ok = obey::build(zip, build, o, &job->prog, &job->res);
        job->seconds = now() - t0;
        if (ok) {
            tdmod::pathf(tmp, sizeof tmp, "%s.tmp", cache);
            ok = packFolder(build, tmp, e) && (rename(tmp, cache) == 0 || tdmod::fail(e, "cannot write to the game's storage"));
            if (ok) writeReport(build, *job, report);
        } else {
            const char* why = job->res.err[0] ? job->res.err : "the map could not be built";
            if (strstr(why, " is neither a folder nor a ZIP file")) why = "the file is neither a Workshop map ZIP nor a .tdmod";
            tdmod::fail(e, "%s", why);
        }
        tdmod::removeTree(build);
        if (!ok) return false;
    }
    job->installing = 1;
    if (!tdmod::install(cache, files, m, e)) return false;
    touch(cache);
    tdmod::pathf(p, sizeof p, "%s/mods/%s/build-report.txt", files, m.id);
    if (!copyFile(report, p)) remove(p);
    prune(dir, kKeepCached);
    if (!job->seconds) job->seconds = now() - t0;
    return true;
}

}  // namespace obeyimp
