// Desktop test of native/mods.h: good and malicious .tdmod archives.
// Build: c++ -std=c++17 -Wall -Wextra -Werror -o test_mods tools/test_mods.cpp -lz
#include "../native/mods.h"
#include "bmap_writer.h"

#include <string>
#include <vector>

static int gFails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++gFails; } } while (0)

struct Item { std::string name; std::string data; int method = 8; uint32_t ext = 0; int host = 0; uint16_t flags = 0; int64_t usizeOverride = -1; };

static void put16(std::string& s, unsigned v) { s += (char)(v & 255); s += (char)(v >> 8 & 255); }
static void put32(std::string& s, uint32_t v) { for (int i = 0; i < 4; ++i) s += (char)(v >> (8 * i) & 255); }

static std::string deflateRaw(const std::string& in) {
    z_stream z = {};
    deflateInit2(&z, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&z, in.size()) + 16, '\0');
    z.next_in = (Bytef*)in.data();
    z.avail_in = (uInt)in.size();
    z.next_out = (Bytef*)&out[0];
    z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

static std::string zip(const std::vector<Item>& items) {
    std::string out, cd;
    for (const Item& it : items) {
        std::string body = it.method == 8 ? deflateRaw(it.data) : it.data;
        uint32_t crc = (uint32_t)crc32(0, (const Bytef*)it.data.data(), (uInt)it.data.size());
        uint32_t usize = it.usizeOverride >= 0 ? (uint32_t)it.usizeOverride : (uint32_t)it.data.size();
        uint32_t off = (uint32_t)out.size();
        put32(out, 0x04034b50); put16(out, 20); put16(out, it.flags); put16(out, it.method); put16(out, 0); put16(out, 0);
        put32(out, crc); put32(out, (uint32_t)body.size()); put32(out, usize); put16(out, (unsigned)it.name.size()); put16(out, 0);
        out += it.name;
        out += body;
        put32(cd, 0x02014b50); put16(cd, (unsigned)(it.host << 8 | 20)); put16(cd, 20); put16(cd, it.flags); put16(cd, it.method);
        put16(cd, 0); put16(cd, 0); put32(cd, crc); put32(cd, (uint32_t)body.size()); put32(cd, usize);
        put16(cd, (unsigned)it.name.size()); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, it.ext); put32(cd, off);
        cd += it.name;
    }
    uint32_t cdOff = (uint32_t)out.size();
    out += cd;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, (unsigned)items.size()); put16(out, (unsigned)items.size());
    put32(out, (uint32_t)cd.size()); put32(out, cdOff); put16(out, 0);
    return out;
}

static std::string scene(size_t n = 4096) {
    std::string raw(n, '\0');
    for (size_t i = 0; i < n; ++i) raw[i] = (char)(i * 7);
    uLongf len = compressBound(n);
    std::string out(len, '\0');
    compress((Bytef*)&out[0], &len, (const Bytef*)raw.data(), n);
    out.resize(len);
    return out;
}

static std::string manifest(const std::string& id = "snow-town", const std::string& extra = "", const std::string& type = "map",
                            const std::string& format = "1") {
    return "{\"format\": " + format + ", \"id\": \"" + id + "\", \"name\": \"Snow Town\", \"version\": \"1.2.0\", \"author\": \"Tester\","
           " \"type\": \"" + type + "\", \"description\": \"A snowy\\ntown.\", \"tags\": [\"Snow\", \"City\"], \"preview\": \"preview.png\","
           " \"requires\": {\"game\": 38}, \"future\": {\"x\": [1, 2, {\"y\": null}]},"
           " \"map\": {\"scene\": \"map/scene.bin\", \"category\": \"city\", \"weather\": {\"snow\": 0.4, \"snowonground\": true}}" + extra + "}";
}

static std::vector<Item> good(const std::string& id = "snow-town") {
    return {{"mod.json", manifest(id)}, {"preview.png", std::string(300, 'p')}, {"map/", ""}, {"map/scene.bin", scene(), 0}, {"README.txt", "hi"}};
}

static std::string gDir;

static bool installBytes(const std::string& bytes, tdmod::Manifest& m, tdmod::Err& e) {
    std::string path = gDir + "/in.tdmod";
    FILE* f = fopen(path.c_str(), "wb");
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    return tdmod::install(path.c_str(), gDir.c_str(), m, e);
}

static void expectReject(const char* what, const std::vector<Item>& items, const char* needle) {
    tdmod::Manifest m;
    tdmod::Err e;
    bool ok = installBytes(zip(items), m, e);
    if (ok || !strstr(e.msg, needle)) {
        printf("FAIL reject %s: ok=%d msg='%s' (wanted '%s')\n", what, ok, e.msg, needle);
        ++gFails;
    }
}

// Every path under dir (relative), to check that nothing landed anywhere else.
static void walk(const std::string& dir, const std::string& rel, std::vector<std::string>& out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* de = readdir(d)) {
        std::string n = de->d_name;
        if (n == "." || n == "..") continue;
        std::string p = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
        struct stat st;
        lstat(p.c_str(), &st);
        out.push_back(r);
        if (S_ISDIR(st.st_mode)) walk(p, r, out);
    }
    closedir(d);
}

int main(int argc, char** argv) {
    char tmpl[] = "/tmp/test_mods_XXXXXX";
    gDir = mkdtemp(tmpl);
    // test_mods <file.tdmod>...: install real archives the way the phone does.
    if (argc > 1) {
        int bad = 0;
        for (int i = 1; i < argc; ++i) {
            tdmod::Manifest m;
            tdmod::Err e;
            bool ok = tdmod::install(argv[i], gDir.c_str(), m, e);
            printf("%s: %s %s snow=%.2f category=%s\n", argv[i], ok ? "installed" : "REFUSED", ok ? m.id : e.msg, m.snow, m.category);
            bad += !ok;
        }
        tdmod::Installed l[8];
        printf("listed: %d\n", tdmod::list(gDir.c_str(), l, 8));
        tdmod::removeTree(gDir.c_str());
        return bad ? 1 : 0;
    }

    // Names.
    CHECK(tdmod::nameOk("map/scene.bin", 13));
    CHECK(!tdmod::nameOk("../x", 4));
    CHECK(!tdmod::nameOk("/etc/x", 6));
    CHECK(!tdmod::nameOk("a/../../b", 9));
    CHECK(!tdmod::nameOk("a//b", 4));
    CHECK(!tdmod::nameOk("a/./b", 5));
    CHECK(!tdmod::nameOk("a/b/c/d/e", 9));
    CHECK(!tdmod::nameOk("C:x", 3));
    CHECK(tdmod::versionOk("1") && tdmod::versionOk("1.2.30") && !tdmod::versionOk("1.2.3.4") && !tdmod::versionOk("1..2") && !tdmod::versionOk("v1"));

    // A good mod installs, lists, updates in place, switches off and is deleted.
    tdmod::Manifest m;
    tdmod::Err e;
    CHECK(installBytes(zip(good()), m, e));
    if (e.msg[0]) printf("  (%s)\n", e.msg);
    CHECK(!strcmp(m.id, "snow-town") && m.snow > 0.39f && m.snowOnGround && !strcmp(m.category, "city") && m.ntags == 2);
    CHECK(!strcmp(m.desc, "A snowy\ntown."));
    tdmod::Installed list[8];
    CHECK(tdmod::list(gDir.c_str(), list, 8) == 1);
    CHECK(list[0].slot == 1000 && list[0].enabled && list[0].sceneBytes == (long)scene().size());
    CHECK(installBytes(zip(good("second-map")), m, e));
    CHECK(tdmod::list(gDir.c_str(), list, 8) == 2);
    CHECK(tdmod::setEnabled(gDir.c_str(), "snow-town", false));
    CHECK(installBytes(zip(good()), m, e));  // update: same slot, still listed once
    int n = tdmod::list(gDir.c_str(), list, 8);
    CHECK(n == 2);
    for (int i = 0; i < n; ++i)
        if (!strcmp(list[i].m.id, "snow-town")) CHECK(list[i].slot == 1000 && list[i].enabled);
        else CHECK(list[i].slot == 1001);
    {
        std::vector<std::string> paths;
        walk(gDir, "", paths);
        for (const std::string& p : paths) {
            bool ok = p == "in.tdmod" || p == "mods" || p == "user_maps" || p == "user_maps/map_1000.bin" || p == "user_maps/map_1001.bin" ||
                      p.rfind("mods/snow-town", 0) == 0 || p.rfind("mods/second-map", 0) == 0;
            if (!ok) { printf("FAIL unexpected file %s\n", p.c_str()); ++gFails; }
        }
    }
    CHECK(tdmod::removeMod(gDir.c_str(), "second-map"));
    CHECK(tdmod::list(gDir.c_str(), list, 8) == 1);
    CHECK(!tdmod::removeMod(gDir.c_str(), "../mods"));
    CHECK(!tdmod::setEnabled(gDir.c_str(), "../x", true));

    // Malicious and broken archives: refused, nothing written.
    std::vector<std::string> before;
    walk(gDir, "", before);
    auto with = [](std::vector<Item> v, Item it) { v.push_back(it); return v; };
    expectReject("zip-slip", with(good(), {"../evil.txt", "x"}), "unsafe");
    expectReject("zip-slip nested", with(good(), {"map/../../evil", "x"}), "unsafe");
    expectReject("absolute", with(good(), {"/data/evil", "x"}), "unsafe");
    expectReject("backslash", with(good(), {"..\\evil", "x"}), "backslash");
    expectReject("symlink", with(good(), {"README.txt.lnk", "/etc", 0, 0120777u << 16, 3}), "links");
    expectReject("encrypted", {{"mod.json", manifest(), 8, 0, 0, 1}, {"map/scene.bin", scene(), 0}}, "encrypted");
    expectReject(".so", with(good(), {"lib/libevil.so", "x"}), "native code");
    expectReject(".dex", with(good(), {"classes.dex", "x"}), "native code");
    expectReject(".apk", with(good(), {"evil.apk", "x"}), "native code");
    expectReject(".lua", with(good(), {"main.lua", "SetString('x')"}), "scripts");
    expectReject("unknown file", with(good(), {"notes.md", "x"}), "format 1 mod");
    expectReject("duplicate", with(good(), {"README.txt", "again"}), "twice");
    expectReject("duplicate case", with(good(), {"Mod.json", manifest()}), "format 1 mod");
    expectReject("oversized", with(good(), {"LICENSE.txt", std::string(70000, 'a')}), "too big");
    expectReject("declared bomb", {{"mod.json", manifest()}, {"map/scene.bin", scene(), 8, 0, 0, 0, (int64_t)tdmod::kMaxScene + (1 << 20)}}, "too big");
    {
        std::vector<Item> many = good();
        for (int i = 0; i < 70; ++i) many.push_back({"map/x" + std::to_string(i) + "/", ""});
        expectReject("too many entries", many, "too many");
    }
    expectReject("no manifest", {{"map/scene.bin", scene(), 0}}, "mod.json is missing");
    expectReject("no scene", {{"mod.json", manifest()}, {"preview.png", "p"}}, "scene.bin is missing");
    expectReject("missing preview", {{"mod.json", manifest()}, {"map/scene.bin", scene(), 0}}, "preview.png");
    expectReject("bad id", {{"mod.json", manifest("../x")}, {"map/scene.bin", scene(), 0}}, "id must be");
    expectReject("upper id", {{"mod.json", manifest("Snow")}, {"map/scene.bin", scene(), 0}}, "id must be");
    expectReject("format 2", {{"mod.json", manifest("abc", "", "map", "2")}, {"map/scene.bin", scene(), 0}}, "newer game");
    expectReject("vehicle", {{"mod.json", manifest("abc", "", "vehicle")}, {"map/scene.bin", scene(), 0}}, "newer game");
    expectReject("bad type", {{"mod.json", manifest("abc", "", "virus")}, {"map/scene.bin", scene(), 0}}, "unknown type");
    expectReject("non-ascii", {{"mod.json", "{\"format\":1,\"id\":\"abc\",\"name\":\"Sn\xc3\xb6\"}"}, {"map/scene.bin", scene(), 0}}, "ASCII");
    expectReject("bad json", {{"mod.json", manifest() + ","}, {"map/scene.bin", scene(), 0}}, "extra text");
    expectReject("not a scene", {{"mod.json", manifest()}, {"preview.png", "p"}, {"map/scene.bin", std::string(4096, 'x'), 0}}, "not a map scene");
    {
        std::string s = scene(1 << 16);
        s.resize(s.size() / 2);
        s[s.size() / 3] ^= 0x55;
        expectReject("damaged scene", {{"mod.json", manifest()}, {"preview.png", "p"}, {"map/scene.bin", s, 0}}, "damaged");
    }
    {
        std::string z = zip(good());
        z[z.size() / 3] ^= 0x5a;  // inside the stored scene: the CRC fails
        tdmod::Manifest mm;
        tdmod::Err ee;
        CHECK(!installBytes(z, mm, ee));
        std::string t = zip(good());
        t.resize(t.size() - 30);
        CHECK(!installBytes(t, mm, ee) && strstr(ee.msg, "ZIP"));
        CHECK(!installBytes("PK\x05\x06", mm, ee));
    }
    std::vector<std::string> after;
    walk(gDir, "", after);
    CHECK(before == after);

    // Manifest-only checks.
    const char* bad[] = {
        "{\"format\":1}", "[]", "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"requires\":{\"game\":99},\"map\":{\"scene\":\"map/scene.bin\"}}",
        "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"requires\":{\"game\":38},\"map\":{\"scene\":\"../scene.bin\"}}",
        "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"requires\":{\"game\":38},\"map\":{\"scene\":\"map/scene.bin\",\"weather\":{\"snow\":5}}}",
        "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"tags\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\"],\"requires\":{\"game\":38},\"map\":{\"scene\":\"map/scene.bin\"}}",
        "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"tags\":[\"<b>\"],\"requires\":{\"game\":38},\"map\":{\"scene\":\"map/scene.bin\"}}",
        "{\"a\":[[[[[[[[[[1]]]]]]]]]]}",
    };
    for (const char* js : bad) {
        tdmod::Manifest mm;
        tdmod::Err ee;
        if (tdmod::parseManifest(js, strlen(js), mm, ee)) { printf("FAIL accepted manifest %s\n", js); ++gFails; }
    }
    const char* ok = "{\"format\":1,\"id\":\"abc\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"requires\":{\"game\":38},\"map\":{\"scene\":\"map/scene.bin\"}}";
    CHECK(tdmod::parseManifest(ok, strlen(ok), m, e) && !strcmp(m.category, "other") && m.snow == 0);
    CHECK(!m.fog && !m.solid && m.nVehicles == 0);

    // Game 39: fog, solid base, drivable cars.
    const std::string head = "{\"format\":1,\"id\":\"fog-town\",\"name\":\"x\",\"version\":\"1\",\"author\":\"a\",\"type\":\"map\",\"requires\":{\"game\":39},"
                             "\"map\":{\"scene\":\"map/scene.bin\",";
    std::string full = head + "\"solid\":true,\"vehicles\":[[5,6,7,8,9],[10,11,12,13]],"
                       "\"weather\":{\"snow\":0.4,\"fog\":{\"color\":[0.5,0.6,0.7],\"start\":4,\"end\":130,\"density\":1,\"exponent\":1.5}}}}";
    {
        tdmod::Manifest f;
        tdmod::Err fe;
        CHECK(tdmod::parseManifest(full.c_str(), full.size(), f, fe));
        CHECK(f.solid && f.fog && f.fogColor[1] == 0.6f && f.fogStart == 4 && f.fogEnd == 130 && f.fogDensity == 1 && f.fogExponent == 1.5f);
        CHECK(f.nVehicles == 2 && f.vehicle[0][0] == 5 && f.vehicleWheels[0] == 4 && f.vehicle[1][3] == 13 && f.vehicleWheels[1] == 3);
    }
    const std::string badNew[] = {
        head + "\"vehicles\":[[5,6,7]]}}",                    // two wheels
        head + "\"vehicles\":[[5,6,7,8,9,10,11,12]]}}",       // seven wheels
        head + "\"vehicles\":[[5,6.5,7,8]]}}",                // not a whole number
        head + "\"vehicles\":[[0,6,7,8]]}}",                  // body 0 is the base
        head + "\"solid\":1}}",
        head + "\"weather\":{\"fog\":{\"density\":2}}}}",
        head + "\"weather\":{\"fog\":{\"start\":50,\"end\":10}}}}",
        head + "\"weather\":{\"fog\":{\"color\":[1,2,3]}}}}",
    };
    for (const std::string& js : badNew) {
        tdmod::Manifest mm;
        tdmod::Err ee;
        if (tdmod::parseManifest(js.c_str(), js.size(), mm, ee)) { printf("FAIL accepted manifest %s\n", js.c_str()); ++gFails; }
    }
    {
        // The fog lands in the installed scene's header; nothing else changes.
        std::string sc = scene(8192);
        tdmod::Manifest f;
        tdmod::Err fe;
        bool okFog = installBytes(zip({{"mod.json", full}, {"map/", ""}, {"map/scene.bin", sc, 0}}), f, fe);
        if (!okFog) printf("fog install: %s\n", fe.msg);
        CHECK(okFog);
        char path[600];
        tdmod::Installed list[4];
        int n = tdmod::list(gDir.c_str(), list, 4), slot = 0;
        for (int i = 0; i < n; ++i) if (!strcmp(list[i].m.id, "fog-town")) slot = list[i].slot;
        tdmod::scenePath(gDir.c_str(), slot, path, sizeof path);
        FILE* sf = fopen(path, "rb");
        std::string got;
        if (sf) { char b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, sf)) > 0) got.append(b, k); fclose(sf); }
        std::string raw(8192, '\0');
        uLongf rl = raw.size();
        CHECK(!got.empty() && uncompress((Bytef*)&raw[0], &rl, (const Bytef*)got.data(), got.size()) == Z_OK && rl == 8192);
        size_t mid = 104;
        while (raw[mid]) ++mid;
        ++mid;
        float col[3], par[4];
        memcpy(col, &raw[mid + 81], 12);
        memcpy(par, &raw[mid + 97], 16);
        CHECK(col[0] == 0.5f && col[2] == 0.7f && par[0] == 4 && par[1] == 130 && par[2] == 1 && par[3] == 1.5f);
        size_t diff = 0;
        for (size_t i = 0; i < 8192; ++i) diff += raw[i] != (char)(i * 7);
        CHECK(diff > 0 && diff <= 28);  // only the 28 fog bytes
        tdmod::removeMod(gDir.c_str(), "fog-town");
    }
    {
        // Several MiB: the streamed patch crosses its 64 KiB head and 1 MiB pieces. With the
        // fog it already holds (obey builds), the scene is installed byte for byte as it came.
        const size_t big = (5u << 20) + 12345;
        std::string raw(big, '\0');
        for (size_t i = 0; i < big; ++i) raw[i] = (char)(i * 7 + (i >> 16));
        auto pack = [](const std::string& r) {
            uLongf cl = compressBound(r.size());
            std::string c(cl, '\0');
            compress((Bytef*)&c[0], &cl, (const Bytef*)r.data(), r.size());
            c.resize(cl);
            return c;
        };
        auto installed = [&](const std::string& sc) {
            tdmod::Manifest f;
            tdmod::Err fe;
            bool ok = installBytes(zip({{"mod.json", full}, {"map/", ""}, {"map/scene.bin", sc, 0}}), f, fe);
            if (!ok) printf("big fog install: %s\n", fe.msg);
            CHECK(ok);
            tdmod::Installed list[4];
            int n = tdmod::list(gDir.c_str(), list, 4), slot = 0;
            for (int i = 0; i < n; ++i) if (!strcmp(list[i].m.id, "fog-town")) slot = list[i].slot;
            char path[600];
            tdmod::scenePath(gDir.c_str(), slot, path, sizeof path);
            std::string got;
            FILE* sf = fopen(path, "rb");
            if (sf) { char b[65536]; size_t k; while ((k = fread(b, 1, sizeof b, sf)) > 0) got.append(b, k); fclose(sf); }
            tdmod::removeMod(gDir.c_str(), "fog-town");
            return got;
        };
        std::string got = installed(pack(raw));
        std::string out(big + 16, '\0');
        uLongf ol = out.size();
        CHECK(!got.empty() && uncompress((Bytef*)&out[0], &ol, (const Bytef*)got.data(), got.size()) == Z_OK && ol == big);
        size_t mid = 104;
        while (raw[mid]) ++mid;
        ++mid;
        const float col[3] = {0.5f, 0.6f, 0.7f}, par[4] = {4, 130, 1, 1.5f};
        CHECK(!memcmp(&out[mid + 81], col, 12) && !memcmp(&out[mid + 97], par, 16));
        size_t diff = 0;
        for (size_t i = 0; i < big; ++i) diff += out[i] != raw[i];
        CHECK(diff > 0 && diff <= 28);
        memcpy(&raw[mid + 81], col, 12);
        memcpy(&raw[mid + 97], par, 16);
        std::string same = pack(raw);
        CHECK(installed(same) == same);
    }

    {
        // Game 40: map.mesh, a BeamNG map (native/bmap.h) beside the scene. Installed into the mod's
        // folder and read back whole first; a damaged one, a misnamed one, a missing one, or one in
        // a mod that asks for an older game is refused.
        BmapSpec sp;
        sp.n = 9;
        sp.h.assign(81, 0.5f);
        const float wall[9] = {0, 0, 0, 0, 2, 0, 2, 0, 0};
        sp.tris.assign(wall, wall + 9);
        std::vector<uint8_t> bm = writeBmap(sp);
        const std::string mesh(bm.begin(), bm.end());
        const std::string head40 = "{\"format\":1,\"id\":\"beamng-gridmap\",\"name\":\"BeamNG Grid Map\",\"version\":\"1.0.0\",\"author\":\"a\",\"type\":\"map\",";
        const std::string ok40 = head40 + "\"requires\":{\"game\":40},\"map\":{\"scene\":\"map/scene.bin\",\"mesh\":\"map/level.bmap\",\"category\":\"test\"}}";
        tdmod::Manifest mm;
        tdmod::Err ee;
        bool okMesh = installBytes(zip({{"mod.json", ok40}, {"map/scene.bin", scene(), 0}, {"map/level.bmap", mesh}}), mm, ee);
        if (!okMesh) printf("mesh install: %s\n", ee.msg);
        CHECK(okMesh && !strcmp(mm.mesh, "map/level.bmap"));
        std::string path = gDir + "/mods/beamng-gridmap/map/level.bmap", got;
        FILE* mf = fopen(path.c_str(), "rb");
        if (mf) { char b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, mf)) > 0) got.append(b, k); fclose(mf); }
        CHECK(got == mesh);
        {
            void* al = aligned_alloc(16, (got.size() + 15) & ~(size_t)15);
            memcpy(al, got.data(), got.size());
            bmap::Map back;
            char why[160] = "";
            CHECK(bmap::read((const uint8_t*)al, got.size(), back, why, sizeof why) && back.ter.n == 9 && back.col.nTri == 1);
            bmap::release(back);
            free(al);
        }
        tdmod::Installed list[8];
        int n = tdmod::list(gDir.c_str(), list, 8);
        bool listed = false;
        for (int i = 0; i < n; ++i) listed = listed || (!strcmp(list[i].m.id, "beamng-gridmap") && !strcmp(list[i].m.mesh, "map/level.bmap"));
        CHECK(listed);
        CHECK(tdmod::removeMod(gDir.c_str(), "beamng-gridmap"));
        std::string damaged = mesh.substr(0, mesh.size() - 40);
        expectReject("damaged mesh", {{"mod.json", ok40}, {"map/scene.bin", scene(), 0}, {"map/level.bmap", damaged}}, "is damaged");
        std::string wrongBytes = mesh;
        wrongBytes[0] = 'X';
        expectReject("not a mesh", {{"mod.json", ok40}, {"map/scene.bin", scene(), 0}, {"map/level.bmap", wrongBytes}}, "is damaged");
        expectReject("mesh missing", {{"mod.json", ok40}, {"map/scene.bin", scene(), 0}}, "not in the archive");
        const std::string old = head40 + "\"requires\":{\"game\":39},\"map\":{\"scene\":\"map/scene.bin\",\"mesh\":\"map/level.bmap\"}}";
        expectReject("mesh with game 39", {{"mod.json", old}, {"map/scene.bin", scene(), 0}, {"map/level.bmap", mesh}}, "needs");
        const std::string other = head40 + "\"requires\":{\"game\":40},\"map\":{\"scene\":\"map/scene.bin\",\"mesh\":\"map/other.bmap\"}}";
        expectReject("mesh misnamed", {{"mod.json", other}, {"map/scene.bin", scene(), 0}, {"map/other.bmap", mesh}}, "not a file");
        const std::string newer = head40 + "\"requires\":{\"game\":41},\"map\":{\"scene\":\"map/scene.bin\",\"mesh\":\"map/level.bmap\"}}";
        expectReject("game 41", {{"mod.json", newer}, {"map/scene.bin", scene(), 0}, {"map/level.bmap", mesh}}, "newer");
        CHECK(tdmod::kGameBuild == 40);
    }

    tdmod::removeTree(gDir.c_str());
    printf(gFails ? "test_mods: %d FAILED\n" : "test_mods: all passed\n", gFails);
    return gFails ? 1 : 0;
}
