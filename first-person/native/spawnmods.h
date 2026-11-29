// Spawn mods: Workshop mod ZIPs with a spawn.txt (PC Teardown's list of spawnable
// prefabs, "MOD/kvn.xml: Drone / KVN" per line). The ZIP the Android picker copied in
// is kept byte for byte as <files>/spawnmods/<id>/mod.zip ("obey the mod, never
// modify it"); its prefabs are built when spawned (spawn_prefab.h) and its scripts run
// in the script host (script_host.h). Engine independent; tools/test_spawnmods.cpp.
//
// Folder: mod.zip, items.txt (file \t category \t name per spawn.txt line, checked
// against the ZIP), info.txt (name \n author \n description \n zip sha256), state.txt
// ("enabled=0|1").
#pragma once
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "obey_zip.h"

namespace spawnmods {

const int kMaxMods = 64, kMaxItems = 64;
const uint64_t kMaxZip = 512ull << 20;

struct Item { char file[200], category[64], name[96]; };
struct Mod {
    char id[48], name[96], author[64], desc[256], sha[65];
    bool enabled;
    uint64_t bytes;
    Item items[kMaxItems];
    int nitems;
};


// Bounded copy (snprintf "%s" trips -Wformat-truncation on fixed fields).
inline void cp(char* d, size_t n, const char* s) {
    size_t k = 0;
    while (s[k] && k + 1 < n) { d[k] = s[k]; ++k; }
    d[k] = 0;
}
// Paths through va_list: bounded by length, not by -Wformat-truncation (as mods.h pathf).
inline int pathf(char* out, size_t n, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = vsnprintf(out, n, fmt, a);
    va_end(a);
    return r;
}
inline void trim(char* s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    size_t k = 0;
    while (s[k] == ' ' || s[k] == '\t') ++k;
    if (k) memmove(s, s + k, n - k + 1);
}
// Text a list can show: printable ASCII and UTF-8 kept, control characters and tabs dropped.
inline void clean(char* s) {
    char* w = s;
    for (const char* r = s; *r; ++r)
        if ((unsigned char)*r >= 32 && *r != 127) *w++ = *r;
    *w = 0;
}

// info.txt: "key = value" lines (en_name, author, en_description), as PC Teardown reads it.
inline void infoValue(const char* text, size_t n, const char* key, char* out, size_t on) {
    out[0] = 0;
    size_t kl = strlen(key);
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && text[j] != '\n') ++j;
        char line[600];
        size_t l = j - i < sizeof line - 1 ? j - i : sizeof line - 1;
        memcpy(line, text + i, l);
        line[l] = 0;
        trim(line);
        if (!strncmp(line, key, kl)) {
            const char* p = line + kl;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p == '=') {
                cp(out, on, p + 1);
                trim(out);
                clean(out);
                return;
            }
        }
        i = j + 1;
    }
}

// One spawn.txt line: "<file>: <category>/<name>" (spaces around the parts are trimmed;
// a line without a category goes to "Other"). False for blank or comment lines.
inline bool parseLine(const char* line, Item& it) {
    char l[400];
    cp(l, sizeof l, line);
    trim(l);
    if (!l[0] || l[0] == '#') return false;
    char* colon = strstr(l, ".xml:");
    if (!colon) colon = strstr(l, ".XML:");
    if (!colon) return false;
    colon += 4;
    *colon = 0;
    char* rest = colon + 1;
    cp(it.file, sizeof it.file, l);
    trim(it.file);
    char* slash = strchr(rest, '/');
    if (slash) {
        *slash = 0;
        cp(it.category, sizeof it.category, rest);
        cp(it.name, sizeof it.name, slash + 1);
    } else {
        snprintf(it.category, sizeof it.category, "Other");
        cp(it.name, sizeof it.name, rest);
    }
    trim(it.category);
    trim(it.name);
    clean(it.category);
    clean(it.name);
    if (!it.category[0]) snprintf(it.category, sizeof it.category, "Other");
    if (!it.name[0]) {
        const char* b = strrchr(it.file, '/');
        cp(it.name, sizeof it.name, b ? b + 1 : it.file);
    }
    return it.file[0] != 0;
}

// The ZIP entry a spawn.txt file names: "MOD/x.xml" is x.xml at the mod root.
inline const char* entryName(const char* file) {
    if (!strncmp(file, "MOD/", 4) || !strncmp(file, "mod/", 4)) return file + 4;
    return file;
}

// Files a spawn mod may not carry: native code and Android packages (never run).
inline bool refused(const char* name) {
    static const char* const bad[] = {".so", ".dex", ".apk", ".jar", ".elf", ".exe", ".dll", ".dylib", ".sh", ".bat", ".cmd"};
    size_t n = strlen(name);
    for (const char* b : bad) {
        size_t k = strlen(b);
        if (n >= k && !strcasecmp(name + n - k, b)) return true;
    }
    return false;
}

inline void slug(const char* name, char* out, size_t on) {
    size_t w = 0;
    bool dash = false;
    for (const char* p = name; *p && w + 1 < on && w < 30; ++p) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) { out[w++] = c; dash = false; }
        else if (w && !dash) { out[w++] = '-'; dash = true; }
    }
    while (w && out[w - 1] == '-') --w;
    out[w] = 0;
}

inline bool isSpawnMod(const char* zip) {
    obey::Source s;
    obey::Err e = {};
    bool ok = obey::sourceOpen(s, zip, e) && obey::sourceFind(s, "spawn.txt") >= 0;
    obey::sourceClose(s);
    return ok;
}

inline void dirOf(const char* files, const char* id, char* out, size_t n) { pathf(out, n, "%s/spawnmods/%s", files, id); }

inline bool copyFile(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    if (!in) return false;
    FILE* out = fopen(to, "wb");
    if (!out) { fclose(in); return false; }
    static char buf[1 << 16];
    bool ok = true;
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, k, out) != k) { ok = false; break; }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

inline void removeDir(const char* dir) {
    DIR* d = opendir(dir);
    if (d) {
        struct dirent* de;
        while ((de = readdir(d)) != nullptr) {
            if (de->d_name[0] == '.') continue;
            char p[700];
            pathf(p, sizeof p, "%s/%s", dir, de->d_name);
            remove(p);
        }
        closedir(d);
    }
    rmdir(dir);
}

// Reads <files>/spawnmods/<id>; false if it is not a complete spawn mod folder.
inline bool load(const char* files, const char* id, Mod& m) {
    memset(&m, 0, sizeof m);
    char dir[500], p[600], buf[8192];
    dirOf(files, id, dir, sizeof dir);
    cp(m.id, sizeof m.id, id);
    struct stat st;
    pathf(p, sizeof p, "%s/mod.zip", dir);
    if (stat(p, &st) != 0) return false;
    m.bytes = (uint64_t)st.st_size;
    pathf(p, sizeof p, "%s/info.txt", dir);
    FILE* f = fopen(p, "rb");
    if (!f) return false;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    char* lines[4] = {buf, nullptr, nullptr, nullptr};
    for (int i = 1; i < 4; ++i) {
        char* nl = lines[i - 1] ? strchr(lines[i - 1], '\n') : nullptr;
        if (nl) { *nl = 0; lines[i] = nl + 1; }
    }
    cp(m.name, sizeof m.name, lines[0]);
    cp(m.author, sizeof m.author, lines[1] ? lines[1] : "");
    cp(m.desc, sizeof m.desc, lines[2] ? lines[2] : "");
    cp(m.sha, sizeof m.sha, lines[3] ? lines[3] : "");
    trim(m.sha);
    pathf(p, sizeof p, "%s/items.txt", dir);
    f = fopen(p, "rb");
    if (!f) return false;
    char line[600];
    while (m.nitems < kMaxItems && fgets(line, sizeof line, f)) {
        trim(line);
        char* t1 = strchr(line, '\t');
        char* t2 = t1 ? strchr(t1 + 1, '\t') : nullptr;
        if (!t2) continue;
        *t1 = *t2 = 0;
        Item& it = m.items[m.nitems++];
        cp(it.file, sizeof it.file, line);
        cp(it.category, sizeof it.category, t1 + 1);
        cp(it.name, sizeof it.name, t2 + 1);
    }
    fclose(f);
    m.enabled = true;
    pathf(p, sizeof p, "%s/state.txt", dir);
    f = fopen(p, "rb");
    if (f) {
        n = fread(buf, 1, sizeof buf - 1, f);
        buf[n] = 0;
        if (strstr(buf, "enabled=0")) m.enabled = false;
        fclose(f);
    }
    return m.name[0] && m.nitems > 0;
}

// The installed spawn mods, sorted by name.
inline int list(const char* files, Mod* out, int max) {
    char dir[500];
    pathf(dir, sizeof dir, "%s/spawnmods", files);
    DIR* d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent* de;
    while (n < max && (de = readdir(d)) != nullptr) {
        if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof out[0].id) continue;
        if (load(files, de->d_name, out[n])) ++n;
    }
    closedir(d);
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && strcasecmp(out[j - 1].name, out[j].name) > 0; --j) {
            static Mod t;
            t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return n;
}

// Installs (or updates: same name) the spawn mod ZIP at zip. m: what was installed.
inline bool install(const char* zip, const char* files, Mod& m, obey::Err& e) {
    memset(&m, 0, sizeof m);
    obey::memReset(256u << 20, nullptr);
    struct stat st;
    if (stat(zip, &st) != 0) return obey::fail(e, "cannot read the file");
    if ((uint64_t)st.st_size > kMaxZip) return obey::fail(e, "the mod is bigger than 512 MB");
    obey::Source s;
    if (!obey::sourceOpen(s, zip, e)) { obey::sourceClose(s); return false; }
    bool ok = true;
    for (size_t i = 0; i < s.entries.n && ok; ++i)
        if (refused(s.entries[i].name)) ok = obey::fail(e, "%s: native code or packages are never allowed in a mod", s.entries[i].name);
    obey::Bytes spawn, info;
    if (ok) ok = obey::sourceReadName(s, "spawn.txt", spawn, e);
    if (ok && obey::sourceFind(s, "info.txt") >= 0) ok = obey::sourceReadName(s, "info.txt", info, e);
    if (ok) {
        infoValue((const char*)info.p, info.n, "en_name", m.name, sizeof m.name);
        if (!m.name[0]) infoValue((const char*)info.p, info.n, "name", m.name, sizeof m.name);
        if (!m.name[0]) cp(m.name, sizeof m.name, s.topFolder[0] ? s.topFolder : "Spawn mod");
        infoValue((const char*)info.p, info.n, "author", m.author, sizeof m.author);
        infoValue((const char*)info.p, info.n, "en_description", m.desc, sizeof m.desc);
        if (!m.desc[0]) infoValue((const char*)info.p, info.n, "description", m.desc, sizeof m.desc);
        const char* t = (const char*)spawn.p;
        for (size_t i = 0; i < spawn.n && m.nitems < kMaxItems;) {
            size_t j = i;
            while (j < spawn.n && t[j] != '\n') ++j;
            char line[400];
            size_t l = j - i < sizeof line - 1 ? j - i : sizeof line - 1;
            memcpy(line, t + i, l);
            line[l] = 0;
            Item it;
            memset(&it, 0, sizeof it);
            if (parseLine(line, it)) {
                if (obey::sourceFind(s, entryName(it.file)) < 0) {
                    snprintf(e.msg, sizeof e.msg, "spawn.txt names %s, which is not in the mod", it.file);
                    ok = false;
                    break;
                }
                m.items[m.nitems++] = it;
            }
            i = j + 1;
        }
        if (ok && !m.nitems) ok = obey::fail(e, "spawn.txt lists nothing to spawn");
    }
    spawn.release();
    info.release();
    obey::sourceClose(s);
    if (!ok) return false;
    char sl[40];
    slug(m.name, sl, sizeof sl);
    if (!sl[0]) snprintf(sl, sizeof sl, "spawn");
    cp(m.id, sizeof m.id, sl);
    char sha[65];
    if (!obey::sha256File(zip, nullptr, sha)) return obey::fail(e, "cannot read the file");
    cp(m.sha, sizeof m.sha, sha);
    m.bytes = (uint64_t)st.st_size;
    m.enabled = true;

    char root[500], dir[500], tmp[520], p[600];
    pathf(root, sizeof root, "%s/spawnmods", files);
    mkdir(root, 0700);
    dirOf(files, m.id, dir, sizeof dir);
    pathf(tmp, sizeof tmp, "%s.new", dir);
    removeDir(tmp);
    if (mkdir(tmp, 0700) != 0) return obey::fail(e, "cannot write to the game's storage");
    pathf(p, sizeof p, "%s/mod.zip", tmp);
    ok = copyFile(zip, p);
    if (ok) {
        pathf(p, sizeof p, "%s/info.txt", tmp);
        FILE* f = fopen(p, "wb");
        ok = f && fprintf(f, "%s\n%s\n%s\n%s\n", m.name, m.author, m.desc, m.sha) > 0;
        if (f && fclose(f) != 0) ok = false;
    }
    if (ok) {
        pathf(p, sizeof p, "%s/items.txt", tmp);
        FILE* f = fopen(p, "wb");
        ok = f != nullptr;
        for (int i = 0; ok && i < m.nitems; ++i)
            ok = fprintf(f, "%s\t%s\t%s\n", m.items[i].file, m.items[i].category, m.items[i].name) > 0;
        if (f && fclose(f) != 0) ok = false;
    }
    if (ok) {
        pathf(p, sizeof p, "%s/state.txt", tmp);
        FILE* f = fopen(p, "wb");
        ok = f && fputs("enabled=1\n", f) >= 0;
        if (f && fclose(f) != 0) ok = false;
    }
    if (!ok) { removeDir(tmp); return obey::fail(e, "the phone's storage is full"); }
    removeDir(dir);
    if (rename(tmp, dir) != 0) { removeDir(tmp); return obey::fail(e, "cannot write to the game's storage"); }
    return true;
}

inline bool setEnabled(const char* files, const char* id, bool on) {
    Mod m;
    if (!load(files, id, m)) return false;
    char p[600];
    pathf(p, sizeof p, "%s/spawnmods/%s/state.txt", files, id);
    FILE* f = fopen(p, "wb");
    if (!f) return false;
    bool ok = fputs(on ? "enabled=1\n" : "enabled=0\n", f) >= 0;
    return fclose(f) == 0 && ok;
}

inline bool removeMod(const char* files, const char* id) {
    Mod m;
    if (!load(files, id, m)) return false;
    char dir[500];
    dirOf(files, id, dir, sizeof dir);
    removeDir(dir);
    struct stat st;
    return stat(dir, &st) != 0;
}

}  // namespace spawnmods
