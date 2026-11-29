// Desktop test of native/obey_import.h: a Workshop map ZIP built and installed
// the way the phone does it (hash, build, pack, install, cache, report, cancel).
// Build: c++ -std=c++17 -O1 -ffp-contract=off -Wall -Wextra -Werror -o test_obey_import tools/test_obey_import.cpp -lz -lpthread
#include "../native/obey_import.h"

#include <string>
#include <vector>

static int gFails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++gFails; } } while (0)

static void put16(std::string& s, unsigned v) { s += (char)(v & 255); s += (char)(v >> 8 & 255); }
static void put32(std::string& s, uint32_t v) { for (int i = 0; i < 4; ++i) s += (char)(v >> (8 * i) & 255); }

// Stored ZIP of (name, data) pairs.
static std::string zip(const std::vector<std::pair<std::string, std::string>>& items) {
    std::string out, cd;
    for (const auto& it : items) {
        uint32_t crc = (uint32_t)crc32(0, (const Bytef*)it.second.data(), (uInt)it.second.size());
        uint32_t off = (uint32_t)out.size();
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0x21);
        put32(out, crc); put32(out, (uint32_t)it.second.size()); put32(out, (uint32_t)it.second.size());
        put16(out, (unsigned)it.first.size()); put16(out, 0);
        out += it.first + it.second;
        put32(cd, 0x02014b50); put16(cd, 20); put16(cd, 20); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0x21);
        put32(cd, crc); put32(cd, (uint32_t)it.second.size()); put32(cd, (uint32_t)it.second.size());
        put16(cd, (unsigned)it.first.size()); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, 0); put32(cd, off);
        cd += it.first;
    }
    uint32_t cdOff = (uint32_t)out.size();
    out += cd;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, (unsigned)items.size()); put16(out, (unsigned)items.size());
    put32(out, (uint32_t)cd.size()); put32(out, cdOff); put16(out, 0);
    return out;
}

static std::string chunk(const char* id, const std::string& body) {
    std::string s(id, 4);
    put32(s, (uint32_t)body.size());
    put32(s, 0);
    return s + body;
}

// A 4x4x3 MagicaVoxel model with its palette.
static std::string vox() {
    std::string size, xyzi, rgba;
    put32(size, 4); put32(size, 4); put32(size, 3);
    std::string pts;
    int n = 0;
    for (int z = 0; z < 3; ++z)
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) { pts += (char)x; pts += (char)y; pts += (char)z; pts += (char)(73 + z); ++n; }
    put32(xyzi, (uint32_t)n);
    xyzi += pts;
    for (int i = 0; i < 256; ++i) { rgba += (char)(i * 3); rgba += (char)(255 - i); rgba += (char)(i / 2); rgba += (char)255; }
    std::string kids = chunk("SIZE", size) + chunk("XYZI", xyzi) + chunk("RGBA", rgba);
    std::string out = "VOX ";
    put32(out, 150);
    out += "MAIN";
    put32(out, 0);
    put32(out, (uint32_t)kids.size());
    return out + kids;
}

static std::string workshopZip() {
    const std::string top = "Tiny Map/";
    return zip({{top + "info.txt", "name = Tiny Test Map\nauthor = Tester\nversion = 1.2\ntags = Test\n"},
                {top + "main.xml",
                 "<?xml version=\"1.0\"?>\n<scene version=\"6\">\n"
                 "  <environment template=\"sunny\"/>\n  <spawnpoint pos=\"0 2 0\"/>\n"
                 "  <voxbox pos=\"-5 0 -5\" size=\"100 2 100\"/>\n"
                 "  <body dynamic=\"true\" pos=\"0 0.2 0\"><vox file=\"MOD/box.vox\"/></body>\n"
                 "  <script file=\"MOD/main.lua\"/>\n</scene>\n"},
                {top + "box.vox", vox()},
                {top + "main.lua", "-- never runs\n"}});
}

static std::string gDir;

static std::string writeTemp(const std::string& name, const std::string& bytes) {
    std::string p = gDir + "/" + name;
    FILE* f = fopen(p.c_str(), "wb");
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    return p;
}

static bool exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }

static std::string slurp(const std::string& p) {
    std::string s;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return s;
    char b[4096];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) s.append(b, k);
    fclose(f);
    return s;
}

int main() {
    char tmpl[] = "/tmp/test_obey_import_XXXXXX";
    gDir = mkdtemp(tmpl);
    std::string files = gDir + "/files";
    mkdir(files.c_str(), 0700);

    // rot="x y z" follows Teardown's QuatEuler: about Y, then Z, then X. Reference: the
    // quaternion of that order (heading y, attitude z, bank x) as a matrix.
    {
        const double cases[][3] = {{0, -180, 90}, {7.1, 81.3, 54.7}, {10, 20, 30}, {-35, 120, -60}, {90, 0, 45}};
        for (const auto& a : cases) {
            double h = a[1] * M_PI / 360, t = a[2] * M_PI / 360, b = a[0] * M_PI / 360;
            double c1 = cos(h), s1 = sin(h), c2 = cos(t), s2 = sin(t), c3 = cos(b), s3 = sin(b);
            double w = c1 * c2 * c3 - s1 * s2 * s3, x = s1 * s2 * c3 + c1 * c2 * s3, y = s1 * c2 * c3 + c1 * s2 * s3, z = c1 * s2 * c3 - s1 * c2 * s3;
            double want[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                              2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                              2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)};
            double got[9];
            obey::eulerR(a, got);
            double err = 0;
            for (int i = 0; i < 9; ++i) err = fmax(err, fabs(got[i] - want[i]));
            CHECK(err < 1e-9);
        }
    }

    // Type sniffing: a Workshop ZIP is not a .tdmod; garbage is neither.
    std::string ws = writeTemp("map_picker_input.bin", workshopZip());
    CHECK(!obeyimp::isTdmod(ws.c_str()));
    CHECK(!obeyimp::isTdmod(writeTemp("junk.bin", std::string(100, 'x')).c_str()));
    CHECK(obeyimp::isTdmod(writeTemp("t.tdmod", zip({{"mod.json", "{}"}, {"map/scene.bin", "x"}})).c_str()));

    // Build and install.
    obeyimp::Job job = obeyimp::Job();
    tdmod::Manifest m;
    tdmod::Err e;
    bool ok = obeyimp::importZip(ws.c_str(), files.c_str(), &job, m, e);
    if (!ok) printf("import failed: %s\n", e.msg);
    CHECK(ok && !job.cached && job.installing);
    CHECK(!strcmp(m.id, "tiny-test-map") && !strcmp(m.name, "Tiny Test Map"));
    CHECK(job.res.shapes >= 2 && job.res.loose == 1 && job.prog.peakBytes > 0);
    tdmod::Installed list[4];
    int n = tdmod::list(files.c_str(), list, 4);
    CHECK(n == 1 && list[0].slot == 1000 && list[0].sceneBytes > 0);
    CHECK(exists(files + "/user_maps/map_1000.bin"));
    std::string report = slurp(files + "/mods/tiny-test-map/build-report.txt");
    CHECK(report.find("Built on the phone") != std::string::npos);
    CHECK(report.find("1 loose objects") != std::string::npos);
    CHECK(report.find("Left out: Lua script not run: MOD/main.lua") != std::string::npos);
    char hex[65];
    obey::Progress hp = obey::Progress();
    CHECK(obey::sha256File(ws.c_str(), &hp, hex));
    std::string key = std::string(hex) + "-b" + std::to_string(obey::kBuilderVersion) + "-v" + std::to_string(obeyimp::kStep);
    CHECK(exists(files + "/obey/" + key + ".tdmod") && exists(files + "/obey/" + key + ".txt"));
    CHECK(!exists(files + "/obey/.build"));

    // The same ZIP again: installed from the cache, same slot.
    job = obeyimp::Job();
    ok = obeyimp::importZip(ws.c_str(), files.c_str(), &job, m, e);
    CHECK(ok && job.cached);
    n = tdmod::list(files.c_str(), list, 4);
    CHECK(n == 1 && list[0].slot == 1000);
    CHECK(exists(files + "/mods/tiny-test-map/build-report.txt"));

    // Cancel (set before the start: the hash stops at once) and a memory budget too small.
    remove((files + "/obey/" + key + ".tdmod").c_str());
    job = obeyimp::Job();
    job.prog.cancel = 1;
    ok = obeyimp::importZip(ws.c_str(), files.c_str(), &job, m, e);
    CHECK(!ok && strstr(e.msg, "cancel"));
    job = obeyimp::Job();
    e = tdmod::Err();
    ok = obeyimp::importZip(ws.c_str(), files.c_str(), &job, m, e, 4096);
    CHECK(!ok && strstr(e.msg, "MB"));
    printf("budget message: %s\n", e.msg);
    CHECK(!exists(files + "/obey/" + key + ".tdmod") && !exists(files + "/obey/.build"));

    // Not a map at all.
    job = obeyimp::Job();
    e = tdmod::Err();
    ok = obeyimp::importZip(writeTemp("junk2.bin", std::string(5000, 'z')).c_str(), files.c_str(), &job, m, e);
    CHECK(!ok && !strcmp(e.msg, "the file is neither a Workshop map ZIP nor a .tdmod"));
    printf("junk message: %s\n", e.msg);

    // A menu map ([TDWF] Widestreet's kind): main.xml only runs a script, whose StartLevel
    // names the level and builds its layers in code; the level's layers the script names
    // are offered, then the other top-level scene XMLs. A chosen level has its own cache entry.
    {
        const std::string top = "Menu Map/";
        std::string mz = writeTemp("menu.zip", zip({
            {top + "main.xml", "<scene version=\"6\"><script file=\"MOD/ui/menu.lua\"/></scene>"},
            {top + "ui/menu.lua", "-- StartLevel(\"\", \"MOD/old.xml\") in a comment\nlocal t = GetString(\"savegame.mod.w\")\n"
                                  "if GetBool(\"night\") then t = t .. \" night\" end\nif GetBool(\"day\") then t = t .. ' day' end\n"
                                  "StartLevel(\"\", \"MOD/level.xml\", t)\n"},
            {top + "ui/pause.lua", "StartLevel(\"main\", \"MOD/main.xml\")\nStartLevel(\"x\", 'MOD/level.xml', \"rain day\")\n"},
            {top + "level.xml", "<scene version=\"6\"><group layer=\"day\"><environment/></group><group layer=\"night camera\"/>"
                                "<voxbox pos=\"-5 0 -5\" size=\"100 2 100\"/><voxbox layer=\"-day\" pos=\"0 1 0\" size=\"10 10 10\"/></scene>"},
            {top + "extra.xml", "<scene version=\"6\"><voxbox size=\"10 2 10\"/></scene>"},
            {top + "prefab.xml", "<prefab version=\"6\"><voxbox size=\"10 2 10\"/></prefab>"}}));
        obey::Levels lv;
        obey::Err le = obey::Err();
        CHECK(obey::levelsOf(mz.c_str(), lv, le) && lv.n == 4);
        static const char* const want[4][2] = {{"level.xml", "night"}, {"level.xml", "day"}, {"level.xml", "rain day"}, {"extra.xml", ""}};
        for (int i = 0; i < lv.n && i < 4; ++i) {
            printf("level %d: %s [%s]\n", i, lv.l[i].scene, lv.l[i].layers);
            CHECK(!strcmp(lv.l[i].scene, want[i][0]) && !strcmp(lv.l[i].layers, want[i][1]));
        }
        std::string files2 = gDir + "/files2";  // its own cache: the pruning check below counts entries
        mkdir(files2.c_str(), 0700);
        obeyimp::Job lj = obeyimp::Job();
        tdmod::Manifest lm;
        tdmod::Err lerr;
        CHECK(obeyimp::importZip(mz.c_str(), files2.c_str(), &lj, lm, lerr, 0, "level.xml", "day") && !lj.cached);
        std::string rep = slurp(files2 + "/mods/" + lm.id + "/build-report.txt");
        CHECK(rep.find("Level: level.xml with layers \"day\".") != std::string::npos);
        lj = obeyimp::Job();
        CHECK(obeyimp::importZip(mz.c_str(), files2.c_str(), &lj, lm, lerr, 0, "level.xml", "night") && !lj.cached);
        lj = obeyimp::Job();
        CHECK(obeyimp::importZip(mz.c_str(), files2.c_str(), &lj, lm, lerr, 0, "level.xml", "day") && lj.cached);
        // the Tiny Map has only main.xml: nothing to choose
        CHECK(obey::levelsOf(ws.c_str(), lv, le) && lv.n == 1 && !strcmp(lv.l[0].scene, "main.xml") && !lv.l[0].layers[0]);
    }

    // Pruning keeps the newest three builds and their reports.
    std::string od = files + "/obey";
    for (int i = 0; i < 5; ++i) {
        std::string k = std::string(64, (char)('a' + i)) + "-b1-v2";
        writeTemp("files/obey/" + k + ".tdmod", "x");
        writeTemp("files/obey/" + k + ".txt", "r");
        struct timeval tv[2] = {{1000000 + i * 10, 0}, {1000000 + i * 10, 0}};
        utimes((od + "/" + k + ".tdmod").c_str(), tv);
    }
    obeyimp::prune(od.c_str(), 3);
    CHECK(!exists(od + "/" + std::string(64, 'a') + "-b1-v2.tdmod") && !exists(od + "/" + std::string(64, 'b') + "-b1-v2.txt"));
    CHECK(exists(od + "/" + std::string(64, 'c') + "-b1-v2.tdmod") && exists(od + "/" + std::string(64, 'e') + "-b1-v2.txt"));

    // Report issues from a report.json written by the builder.
    writeTemp("r.json", "{\"tool\": \"x\", \"issues\": {\"omitted\": [{\"message\": \"unsupported <trigger> entity\", \"count\": 4}],"
                        " \"approximation\": [{\"message\": \"caf\\u00e9 \\\"x\\\"\", \"count\": 1}]}, \"after\": [1, {\"a\": null}]}");
    char text[512];
    size_t len = obeyimp::issuesText((gDir + "/r.json").c_str(), text, sizeof text);
    CHECK(len == strlen(text));
    CHECK(!strcmp(text, "Left out: unsupported <trigger> entity (x4)\nApproximated: caf? \"x\"\n"));
    printf("%s", text);

    // The player's PC game data (BUILT-IN/ paths): addData keeps a ZIP of data folders under
    // files/tddata and refuses one without them or the same one twice; a build after it is a
    // new cache entry that reads BUILT-IN/vox/... from it; without data the first build is cached.
    {
        const std::string bi = writeTemp("bi.zip", zip({{"Built In/main.xml",
            "<scene version=\"6\"><spawnpoint pos=\"0 2 0\"/><voxbox pos=\"-5 0 -5\" size=\"100 2 100\"/>"
            "<vox pos=\"0 0.2 0\" file=\"BUILT-IN/vox/prop/box.vox\"/></scene>"}}));
        obeyimp::Job j1 = obeyimp::Job(), jd = obeyimp::Job(), j2 = obeyimp::Job(), j3 = obeyimp::Job();
        tdmod::Manifest m1, m2, m3;
        tdmod::Err e1, ed, e2, e3;
        CHECK(obeyimp::importZip(bi.c_str(), files.c_str(), &j1, m1, e1) && !j1.cached);
        const int without = j1.res.shapes;
        char sum[96] = "", dtext[96] = "";
        uint64_t bytes = 0;
        const std::string notData = writeTemp("pick1.bin", zip({{"photos/a.jpg", "x"}}));
        CHECK(!obeyimp::addData(notData.c_str(), files.c_str(), "photos.zip", &jd, sum, sizeof sum, ed) && strstr(ed.msg, "no PC game data"));
        const std::string dataZip = zip({{"data/vox/prop/box.vox", vox()}, {"data/brush/wall.vox", vox()}, {"data/readme.txt", "x"}});
        const std::string pick = writeTemp("pick2.bin", dataZip);
        CHECK(obeyimp::addData(pick.c_str(), files.c_str(), "td.zip", &jd, sum, sizeof sum, ed));
        CHECK(!strcmp(sum, "1 .vox, 1 brushes, 0 prefabs") && !exists(pick));
        CHECK(obeyimp::dataInfo(files.c_str(), &bytes, dtext, sizeof dtext) == 1 && bytes == dataZip.size() && !strcmp(dtext, sum));
        tdmod::Err ea;
        CHECK(!obeyimp::addData(writeTemp("pick3.bin", dataZip).c_str(), files.c_str(), "td.zip", &jd, sum, sizeof sum, ea) && strstr(ea.msg, "already"));
        CHECK(obeyimp::importZip(bi.c_str(), files.c_str(), &j2, m2, e2) && !j2.cached && j2.res.shapes == without + 1);
        obeyimp::dataClear(files.c_str());
        CHECK(obeyimp::dataInfo(files.c_str(), &bytes, dtext, sizeof dtext) == 0 && bytes == 0);
        CHECK(obeyimp::importZip(bi.c_str(), files.c_str(), &j3, m3, e3) && j3.cached);
    }

    std::string cmd = "rm -rf " + gDir;
    if (system(cmd.c_str()) != 0) printf("cleanup failed\n");
    if (gFails) { printf("%d check(s) failed\n", gFails); return 1; }
    printf("obey_import checks passed\n");
    return 0;
}
