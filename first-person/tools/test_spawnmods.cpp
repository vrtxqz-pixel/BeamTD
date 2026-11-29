// Desktop check of native/spawnmods.h: spawn mod ZIPs are kept byte for byte, their
// spawn.txt indexed, bad ones refused. Builds its own stored ZIPs; an optional real mod
// ZIP (argv[2]) is installed too.
// Run: build/test/test_spawnmods <scratch dir> [real spawn mod zip]
#include <zlib.h>

#include "../native/spawnmods.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); ++fails; } } while (0)

struct Ent { const char* name; const char* data; };
static void put16(FILE* f, unsigned v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); }
static void put32(FILE* f, uint32_t v) { for (int i = 0; i < 4; ++i) fputc((int)(v >> (8 * i) & 255), f); }
static void writeZip(const char* path, const Ent* es, int n) {
    FILE* f = fopen(path, "wb");
    uint32_t off[32], crc[32];
    for (int i = 0; i < n; ++i) {
        size_t len = strlen(es[i].data), nl = strlen(es[i].name);
        crc[i] = (uint32_t)crc32(0, (const Bytef*)es[i].data, (uInt)len);
        off[i] = (uint32_t)ftell(f);
        put32(f, 0x04034b50); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc[i]); put32(f, (uint32_t)len); put32(f, (uint32_t)len); put16(f, (unsigned)nl); put16(f, 0);
        fwrite(es[i].name, 1, nl, f);
        fwrite(es[i].data, 1, len, f);
    }
    uint32_t cd = (uint32_t)ftell(f);
    for (int i = 0; i < n; ++i) {
        size_t len = strlen(es[i].data), nl = strlen(es[i].name);
        put32(f, 0x02014b50); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc[i]); put32(f, (uint32_t)len); put32(f, (uint32_t)len); put16(f, (unsigned)nl); put16(f, 0); put16(f, 0);
        put16(f, 0); put16(f, 0); put32(f, 0); put32(f, off[i]);
        fwrite(es[i].name, 1, nl, f);
    }
    uint32_t cdEnd = (uint32_t)ftell(f);
    put32(f, 0x06054b50); put16(f, 0); put16(f, 0); put16(f, (unsigned)n); put16(f, (unsigned)n);
    put32(f, cdEnd - cd); put32(f, cd); put16(f, 0);
    fclose(f);
}
static bool sameFile(const char* a, const char* b) {
    FILE* fa = fopen(a, "rb");
    FILE* fb = fopen(b, "rb");
    bool same = fa && fb;
    while (same) {
        int ca = fgetc(fa), cb = fgetc(fb);
        if (ca != cb) same = false;
        if (ca == EOF || cb == EOF) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: test_spawnmods <scratch dir> [mod zip]\n"); return 2; }
    char files[400], zip[500], p[600];
    snprintf(files, sizeof files, "%s/files", argv[1]);
    mkdir(argv[1], 0700);
    spawnmods::removeDir(files);
    mkdir(files, 0700);

    // spawn.txt parsing
    spawnmods::Item it;
    CHECK(spawnmods::parseLine("MOD/kvn.xml: Drone / KVN", it) && !strcmp(it.file, "MOD/kvn.xml") && !strcmp(it.category, "Drone") && !strcmp(it.name, "KVN"), "spawn.txt line");
    CHECK(spawnmods::parseLine("  MOD/props/crate.xml:Props/Wooden crate\r", it) && !strcmp(it.category, "Props") && !strcmp(it.name, "Wooden crate"), "no spaces, CR");
    CHECK(spawnmods::parseLine("MOD/a.xml: Lonely", it) && !strcmp(it.category, "Other") && !strcmp(it.name, "Lonely"), "no category");
    CHECK(!spawnmods::parseLine("# comment", it) && !spawnmods::parseLine("   ", it), "blank and comment lines");

    // a good mod, inside one top folder like Workshop ZIPs
    Ent good[] = {
        {"My Drone/info.txt", "en_name = [Me] Test Drone\n\nauthor = Me\n\nen_description = A drone.\n"},
        {"My Drone/spawn.txt", "MOD/drone.xml: Drone / Test drone\nMOD/props/box.xml: Props/Box\n"},
        {"My Drone/drone.xml", "<prefab version=\"2.2.0\"><body/></prefab>"},
        {"My Drone/props/box.xml", "<prefab version=\"2.2.0\"><body/></prefab>"},
        {"My Drone/drone.lua", "function tick(dt) end"},
    };
    snprintf(zip, sizeof zip, "%s/good.zip", argv[1]);
    writeZip(zip, good, 5);
    CHECK(spawnmods::isSpawnMod(zip), "a spawn mod is recognised");
    spawnmods::Mod m;
    obey::Err e = {};
    bool ok = spawnmods::install(zip, files, m, e);
    CHECK(ok, e.msg);
    CHECK(!strcmp(m.id, "me-test-drone") && !strcmp(m.name, "[Me] Test Drone") && !strcmp(m.author, "Me") && m.nitems == 2, "manifest from info.txt");
    snprintf(p, sizeof p, "%s/spawnmods/me-test-drone/mod.zip", files);
    CHECK(sameFile(zip, p), "the ZIP is kept byte for byte");
    static spawnmods::Mod list[spawnmods::kMaxMods];
    int n = spawnmods::list(files, list, spawnmods::kMaxMods);
    CHECK(n == 1 && list[0].nitems == 2 && !strcmp(list[0].items[1].name, "Box") && !strcmp(list[0].items[1].file, "MOD/props/box.xml") && list[0].enabled, "listed with its items");
    CHECK(spawnmods::setEnabled(files, "me-test-drone", false) && spawnmods::list(files, list, spawnmods::kMaxMods) == 1 && !list[0].enabled, "switched off");
    // reinstall = update in place
    CHECK(spawnmods::install(zip, files, m, e) && spawnmods::list(files, list, spawnmods::kMaxMods) == 1, "update keeps one copy");

    // refused: native code, a missing prefab, no items, not a spawn mod
    Ent native[] = {{"spawn.txt", "MOD/a.xml: X/Y\n"}, {"a.xml", "<prefab/>"}, {"libevil.so", "ELF"}};
    snprintf(zip, sizeof zip, "%s/native.zip", argv[1]);
    writeZip(zip, native, 3);
    e = {};
    CHECK(!spawnmods::install(zip, files, m, e) && strstr(e.msg, "native code"), "native code refused");
    Ent missing[] = {{"spawn.txt", "MOD/gone.xml: X/Y\n"}, {"a.xml", "<prefab/>"}};
    snprintf(zip, sizeof zip, "%s/missing.zip", argv[1]);
    writeZip(zip, missing, 2);
    e = {};
    CHECK(!spawnmods::install(zip, files, m, e) && strstr(e.msg, "not in the mod"), "missing prefab refused");
    Ent empty[] = {{"spawn.txt", "# nothing\n"}, {"a.xml", "<prefab/>"}};
    snprintf(zip, sizeof zip, "%s/empty.zip", argv[1]);
    writeZip(zip, empty, 2);
    e = {};
    CHECK(!spawnmods::install(zip, files, m, e) && strstr(e.msg, "nothing to spawn"), "empty spawn.txt refused");
    Ent map[] = {{"main.xml", "<scene/>"}, {"info.txt", "en_name = A map\n"}};
    snprintf(zip, sizeof zip, "%s/map.zip", argv[1]);
    writeZip(zip, map, 2);
    CHECK(!spawnmods::isSpawnMod(zip), "a map ZIP is not a spawn mod");
    Ent slip[] = {{"spawn.txt", "MOD/a.xml: X/Y\n"}, {"../../evil.xml", "<prefab/>"}};
    snprintf(zip, sizeof zip, "%s/slip.zip", argv[1]);
    writeZip(zip, slip, 2);
    e = {};
    CHECK(!spawnmods::install(zip, files, m, e), "path traversal refused");
    CHECK(spawnmods::list(files, list, spawnmods::kMaxMods) == 1, "refused mods leave nothing behind");

    if (argc > 2) {
        e = {};
        ok = spawnmods::install(argv[2], files, m, e);
        printf("real mod: %s -> %s (%d items%s%s)\n", argv[2], ok ? m.id : "refused", m.nitems, ok ? "" : ": ", ok ? "" : e.msg);
        CHECK(ok, "the real spawn mod installs");
        for (int i = 0; ok && i < m.nitems; ++i) printf("  %s: %s / %s\n", m.items[i].file, m.items[i].category, m.items[i].name);
    }
    CHECK(spawnmods::removeMod(files, "me-test-drone") && spawnmods::list(files, list, spawnmods::kMaxMods) == (argc > 2 ? 1 : 0), "removed");
    if (fails) { printf("%d spawn mod checks failed\n", fails); return 1; }
    printf("spawn mod checks passed\n");
    return 0;
}
