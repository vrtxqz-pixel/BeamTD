// Obey-the-mod phone builder (map loader rewrite step 3): a Workshop map ZIP to a map
// mod folder - mod.json, map/scene.bin, preview.jpg and report.json - with mod.json
// and map/scene.bin byte for byte as
//   python3 tools/tdmod_pack.py convert-map <zip> -o <dir> --voxel 0.<step> --obey
// writes them (desktop zlib 1.3). A port of tdmod_pack.convert_map (obey mode),
// tdmod_obey.py and the writing half of tdmod_scene.py: obey_conv.h (the walk, terrain,
// floor, snow), obey_resolve.h (joints, ropes, water, vehicles, the scene bytes),
// obey_vox.h, obey_scene.h, obey_py.h (CPython's number and text rules). Mod Lua never
// runs. Desktop check: make obey-test (tools/obey_cli.cpp, tools/obey_compare.py).
#pragma once
#include "obey_mem.h"
#include "obey_zip.h"
#include "obey_xml.h"
#include "obey_png.h"
#include "obey_resolve.h"

namespace obey {

// ---- convert_map's helpers -----------------------------------------------------------------
// pick_env: preset "day" / "dawn" / "sunset", mode "night" / "snow" / nullptr
inline void pickEnv(const Attrs* env, const char** preset, const char** mode) {
    char* tpl = lowerAscii(S(aget(env, "template")));
    char* sky = lowerAscii(S(aget(env, "skybox")));
    const char* key = "day";
    if (tpl && sky) {
        Bytes text;
        text.add(tpl);
        text.add(" ");
        text.add(sky);
        const char* t = text.c_str();
        if (contains(t, "snow") || contains(t, "winter")) key = "snow";
        else if (contains(t, "night")) key = "night";
        else if (contains(t, "sunset") || contains(t, "dusk") || contains(t, "evening")) key = "sunset";
        else if (contains(t, "dawn") || contains(t, "sunrise") || contains(t, "morning")) key = "dawn";
        text.release();
    }
    xfree(tpl);
    xfree(sky);
    *preset = !strcmp(key, "night") ? "dawn" : !strcmp(key, "snow") ? "day" : key;
    *mode = !strcmp(key, "night") || !strcmp(key, "snow") ? key : nullptr;
}
// snow_amount: *has = amount is not None
inline void snowAmount(const Attrs* env, bool* has, double* amount, bool* onGround) {
    *has = false;
    *onGround = false;
    if (!env || !env->n) return;
    const char* og = agetLower(env, "snowonground");
    *onGround = og && (lowerEq(og, "true") || !strcmp(og, "1"));
    const char* sa = agetLower(env, "snowamount");
    if (truthy(sa)) {
        Str first = {nullptr, 0};
        pySplit(S(sa), [&](Str tok) { first = tok; return false; });
        if (first.p && pyFloat(first, amount)) *has = true;
    } else {
        char* t = lowerAscii(S(agetLower(env, "template")));
        if (t && contains(t, "snow")) { *has = true; *amount = 0.3; }
        xfree(t);
    }
    if (*has) *amount = pyRound(pyMax(0.0, pyMin(1.0, *amount)), 3);
}

struct Info {  // read_info: the keys convert_map uses
    char* v[5];  // name description version tags author
};
inline void infoFree(Info& in) {
    for (int i = 0; i < 5; ++i) xfree(in.v[i]);
}
inline bool readInfo(Conv& c, Info& in, Err& e) {
    memset((void*)&in, 0, sizeof in);
    if (sourceFind(*c.src, "info.txt") < 0) return true;
    Bytes raw;
    if (!readEntry(c, "info.txt", raw, e)) return false;
    size_t n;
    char* text = decodeReplace(raw.p, raw.n, &n);
    raw.release();
    if (!text) return oom(e);
    static const char* const keys[5] = {"name", "description", "version", "tags", "author"};
    // str.splitlines()
    const uint8_t *p = (const uint8_t*)text, *end = p + n;
    while (p < end) {
        const uint8_t* ls = p;
        const uint8_t* le = p;
        while (p < end) {
            const uint8_t* q = p;
            uint32_t ch = u8next(q, end);
            if (ch == '\n' || ch == '\r' || ch == 0x0b || ch == 0x0c || ch == 0x1c || ch == 0x1d || ch == 0x1e || ch == 0x85 ||
                ch == 0x2028 || ch == 0x2029) {
                le = p;
                p = q;
                if (ch == '\r' && p < end && *p == '\n') ++p;
                break;
            }
            p = q;
            le = p;
        }
        const char* eq = (const char*)memchr(ls, '=', (size_t)(le - ls));
        if (!eq) continue;
        Str k = pyStrip(Str{(const char*)ls, (size_t)(eq - (const char*)ls)});
        Str v = pyStrip(Str{eq + 1, (size_t)((const char*)le - eq - 1)});
        for (int i = 0; i < 5; ++i) {
            size_t kl = strlen(keys[i]);
            if (k.n != kl) continue;
            bool same = true;
            for (size_t j = 0; j < kl && same; ++j) {
                char ch = k.p[j];
                if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
                same = ch == keys[i][j];
            }
            if (!same) continue;
            xfree(in.v[i]);
            in.v[i] = xstrndup(v.p, v.n);
            if (!in.v[i]) { xfree(text); return oom(e); }
        }
    }
    xfree(text);
    return true;
}

inline void slugify(const char* name, char* out) {  // name: ASCII
    char t[256];
    size_t k = 0;
    bool dash = false;
    for (const char* p = name; *p && k < sizeof t - 2; ++p) {
        char ch = *p;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) { t[k++] = ch; dash = false; }
        else if (!dash) { t[k++] = '-'; dash = true; }
    }
    t[k] = 0;
    size_t a = 0, b = k;
    while (a < b && t[a] == '-') ++a;
    while (b > a && t[b - 1] == '-') --b;
    size_t n = b - a < 32 ? b - a : 32;
    while (n && t[a + n - 1] == '-') --n;
    memcpy(out, t + a, n);
    while (n < 3) out[n++] = 'x';
    out[n] = 0;
}
inline bool versionOk(const char* v) {  // ^[0-9]{1,4}(\.[0-9]{1,4}){0,2}$
    int groups = 0;
    const char* p = v;
    for (;;) {
        int d = 0;
        while (*p >= '0' && *p <= '9') { ++p; ++d; }
        if (d < 1 || d > 4) return false;
        ++groups;
        if (!*p) return groups <= 3;
        if (*p != '.' || groups == 3) return false;
        ++p;
    }
}
inline bool idOk(const char* s) {  // ^[a-z0-9][a-z0-9-]{2,31}$
    size_t n = strlen(s);
    if (n < 3 || n > 32 || !((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return false;
    for (size_t i = 1; i < n; ++i)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return false;
    return true;
}

struct Manifest {
    char id[64], name[64], version[64], author[64], desc[512], category[16];
    char tags[5][24];
    int ntags;
    bool hasSnow, onGround;
    double snow;
    double fogColor[3], fogStart, fogEnd, fogDensity, fogExponent;
    bool preview;
};
inline void writeManifest(Json& j, const Manifest& m) {
    j.obj();
    j.key("format"); j.i(1);
    j.key("id"); j.s(m.id);
    j.key("name"); j.s(m.name);
    j.key("version"); j.s(m.version);
    j.key("author"); j.s(m.author);
    j.key("type"); j.s("map");
    j.key("description"); j.s(m.desc);
    j.key("tags"); j.arr();
    for (int i = 0; i < m.ntags; ++i) j.s(m.tags[i]);
    j.endArr();
    j.key("requires"); j.obj(); j.key("game"); j.i(kGameVersion); j.endObj();
    j.key("map"); j.obj();
    j.key("scene"); j.s("map/scene.bin");
    j.key("category"); j.s(m.category);
    j.key("weather"); j.obj();
    if (m.hasSnow) {
        j.key("snow"); j.f(m.snow);
        j.key("snowonground"); j.bl(m.onGround);
    }
    j.key("fog"); j.obj();
    j.key("color"); j.arr();
    for (int i = 0; i < 3; ++i) j.f(m.fogColor[i]);
    j.endArr();
    j.key("start"); j.f(m.fogStart);
    j.key("end"); j.f(m.fogEnd);
    j.key("density"); j.f(m.fogDensity);
    j.key("exponent"); j.f(m.fogExponent);
    j.endObj();
    j.endObj();
    j.endObj();
    if (m.preview) { j.key("preview"); j.s("preview.jpg"); }
    j.endObj();
}

// Raw deflate size of data at level 9 (zipfile's compressor for mod.json)
inline bool deflatedSize(const uint8_t* d, size_t n, size_t* out) {
    z_stream z;
    memset(&z, 0, sizeof z);
    z.zalloc = zAlloc;
    z.zfree = zFree;
    if (deflateInit2(&z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
    uLong bound = deflateBound(&z, (uLong)n);
    uint8_t* buf = (uint8_t*)xmalloc(bound + 16);
    if (!buf) { deflateEnd(&z); return false; }
    z.next_in = (Bytef*)d;
    z.avail_in = (uInt)n;
    z.next_out = buf;
    z.avail_out = (uInt)(bound + 16);
    int r = deflate(&z, Z_FINISH);
    *out = z.total_out;
    deflateEnd(&z);
    xfree(buf);
    return r == Z_STREAM_END;
}

inline bool writeFile(const char* path, const void* d, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    const uint8_t* p = (const uint8_t*)d;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { close(fd); return false; }
        p += w;
        n -= (size_t)w;
    }
    return close(fd) == 0;
}

inline void convFree(Conv& c) {
    for (size_t i = 0; i < c.vox.n; ++i) { xfree(c.vox[i].name); voxFree(c.vox[i].v); }
    c.vox.release();
    c.voxIdx.release();
    for (size_t i = 0; i < c.palettes.n; ++i) xfree(c.palettes[i]);
    c.palettes.release();
    c.palIdx.release();
    c.palIdxPi.release();
    for (size_t i = 0; i < c.shapes.n; ++i) { xfree(c.shapes[i].rle); xfree(c.shapes[i].occ); }
    c.shapes.release();
    c.lights.release();
    for (size_t i = 0; i < c.issues.n; ++i) { xfree(c.issues[i].kind); xfree(c.issues[i].msg); }
    c.issues.release();
    c.issueIdx.release();
    for (size_t i = 0; i < c.counts.n; ++i) xfree(c.counts[i].tag);
    c.counts.release();
    c.countIdx.release();
    for (size_t i = 0; i < c.bodies.n; ++i) attrsFree(c.bodies[i].attrs);
    c.bodies.release();
    attrsFree(c.env);
    c.env = nullptr;
    for (size_t i = 0; i < c.terrain.n; ++i) { xfree(c.terrain[i].gen); xfree(c.terrain[i].img); }
    c.terrain.release();
    for (size_t i = 0; i < c.hmPi.n; ++i)
        for (int k = 0; k < 7; ++k) xfree(c.hmPi[i].kind[k]);
    c.hmPi.release();
    c.vbEntries.release();
    for (size_t i = 0; i < c.rawJoints.n; ++i) attrsFree(c.rawJoints[i].attrs);
    c.rawJoints.release();
    for (size_t i = 0; i < c.rawRopes.n; ++i) attrsFree(c.rawRopes[i].attrs);
    c.rawRopes.release();
    for (size_t i = 0; i < c.rawWaters.n; ++i) { attrsFree(c.rawWaters[i].attrs); xfree(c.rawWaters[i].verts); }
    c.rawWaters.release();
    for (size_t i = 0; i < c.rawLocs.n; ++i) { xfree(c.rawLocs[i].tags); xfree(c.rawLocs[i].name); }
    c.rawLocs.release();
    c.joints.release();
    c.ropes.release();
    for (size_t i = 0; i < c.waters.n; ++i) xfree(c.waters[i].verts);
    c.waters.release();
    for (size_t i = 0; i < c.locs.n; ++i) xfree(c.locs[i].tags);
    c.locs.release();
    for (size_t i = 0; i < c.vpoints.n; ++i) { c.vpoints[i].exhaust.release(); c.vpoints[i].vital.release(); }
    c.vpoints.release();
    c.snowReused.release();
    for (size_t i = 0; i < c.holes.n; ++i) xfree(c.holes[i].cells);
    c.holes.release();
    for (size_t i = 0; i < c.dataUsed.n; ++i) xfree(c.dataUsed[i]);
    c.dataUsed.release();
    c.dataUsedIdx.release();
}

// Converter.run(scene_name): the walk, the safety floor, resolve
inline bool runScene(Conv& c, const char* xml) {
    Err& e = *c.err;
    int si = sourceFind(*c.src, xml);
    if (si < 0) {
        // top-level XML files, sorted, at most 12
        Vec<const char*> xs;
        for (size_t i = 0; i < c.src->entries.n; ++i) {
            const char* n = c.src->entries[i].name;
            size_t l = strlen(n);
            if (!strchr(n, '/') && l >= 4 && lowerEq(n + l - 4, ".xml") && !xs.push(n)) { xs.release(); return oom(e); }
        }
        if (!sortStable(xs.p, xs.n, [](const char* a, const char* b) { return strcmp(a, b) < 0; })) { xs.release(); return oom(e); }
        Bytes list;
        for (size_t i = 0; i < xs.n && i < 12; ++i) {
            if (i) list.add(", ");
            list.add(xs[i]);
        }
        char rep[300];
        pyRepr(xml, rep, sizeof rep);
        fail(e, "scene XML %s not found in the mod; top-level XML files: %s (pass --xml)", rep, list.n ? list.c_str() : "none");
        list.release();
        xs.release();
        return false;
    }
    const char* scene = c.src->entries[(size_t)si].name;
    Bytes raw;
    if (!readEntry(c, scene, raw, e)) return false;
    XDoc doc;
    bool ok = xmlParse(raw.p, raw.n, scene, doc, e);
    raw.release();
    if (!ok) return false;
    if (doc.replaced && !issue(c, "approximation", "source XML contains invalid UTF-8; replacement characters kept")) { xmlFree(doc); return oom(e); }
    size_t sl = strlen(scene);
    char* dir = xstrdup(scene);
    char* md = (char*)xmalloc(sl + 2);
    char* stem = (char*)xmalloc(sl + 2);
    char* ld = nullptr;
    if (!dir || !md || !stem) ok = oom(e);
    if (ok) {
        const char* slash = strrchr(scene, '/');
        dir[slash ? (size_t)(slash - scene) + 1 : 0] = 0;
        const char* s1 = strchr(scene, '/');
        if (s1) { memcpy(md, scene, (size_t)(s1 - scene) + 1); md[s1 - scene + 1] = 0; }
        else md[0] = 0;
        // re.sub(r"\.xml$", "", scene_name, flags=re.I) + "/"
        size_t k = sl;
        if (sl >= 4 && lowerEq(scene + sl - 4, ".xml")) k = sl - 4;
        memcpy(stem, scene, k);
        stem[k] = '/';
        stem[k + 1] = 0;
        char* low = xstrdup(stem);
        if (!low) ok = oom(e);
        bool found = false;
        if (ok) {
            lowerUtf8(low);
            size_t ll = strlen(low);
            for (size_t i = 0; i < c.src->entries.n && !found; ++i) found = !strncmp(c.src->entries[i].key, low, ll);
        }
        xfree(low);
        ld = found ? stem : dir;
    }
    if (ok) {
        setStage(c.prog, kWalking, 0);
        Chain ch{scene, nullptr};
        double z[3] = {0.0, 0.0, 0.0};
        ok = walk(c, doc.root, kI3d, z, scene, ld, md, &ch, 0, false);
        setDone(c.prog, c.nodes);
    }
    xmlFree(doc);
    xfree(dir);
    xfree(md);
    xfree(stem);
    if (!ok) return false;
    if (!carveHoles(c)) return false;
    if (!c.shapes.n) return fail(e, "no supported voxel geometry was found in %s", scene);
    if (!c.prefab && !safetyFloor(c)) return false;
    return resolveAll(c);
}

inline void reportIssues(Json& j, const Conv& c) {
    j.obj();
    // {kind: [{"message", "count"}]} in first-seen order of the kinds
    for (size_t i = 0; i < c.issues.n; ++i) {
        bool seen = false;
        for (size_t k = 0; k < i && !seen; ++k) seen = !strcmp(c.issues[k].kind, c.issues[i].kind);
        if (seen) continue;
        j.key(c.issues[i].kind);
        j.arr();
        for (size_t k = i; k < c.issues.n; ++k) {
            if (strcmp(c.issues[k].kind, c.issues[i].kind)) continue;
            j.obj();
            j.key("message"); j.s(c.issues[k].msg);
            j.key("count"); j.i(c.issues[k].count);
            j.endObj();
        }
        j.endArr();
    }
    j.endObj();
}
inline void jvec(Json& j, const double* v, int n) {
    j.arr();
    for (int i = 0; i < n; ++i) j.f(v[i]);
    j.endArr();
}
inline void jattrs(Json& j, const Attrs* a) {
    if (!a) { j.null(); return; }
    j.obj();
    for (int i = 0; i < a->n; ++i) {
        // dict(e.attrib): a repeated key keeps its first position and last value
        bool dup = false;
        for (int k = 0; k < i && !dup; ++k) dup = !strcmp(a->k[k], a->k[i]);
        if (dup) continue;
        j.key(a->k[i]);
        j.s(aget(a, a->k[i]));
    }
    j.endObj();
}

// convert_map(zip, outDir, voxel=step/10, xml, obey=True)
inline bool build(const char* zipPath, const char* outDir, const Options& o, Progress* p, Result* r) {
    memReset(o.memBudget, p);
    memset(r, 0, sizeof *r);
    Err e = Err();
    auto finish = [&](bool ok) {
        if (!ok) {
            if (mem().over && !e.cancelled) snprintf(e.msg, sizeof e.msg, "the map needs more than %zu MB to build", o.memBudget >> 20);
            if (cancelled(p) || e.cancelled) snprintf(e.msg, sizeof e.msg, "cancelled");
            snprintf(r->err, sizeof r->err, "%.255s", e.msg[0] ? e.msg : "build failed");
        }
        return ok;
    };
    if (o.step != 1 && o.step != 2 && o.step != 4) {
        fail(e, "--voxel must be 0.1, 0.2 or 0.4 (metres per voxel)");
        return finish(false);
    }
    setStage(p, kReading, 0);
    Source src;
    src.prog = p;
    if (!sourceOpen(src, zipPath, e)) { sourceClose(src); return finish(false); }
    Conv* cp = (Conv*)xcalloc(sizeof(Conv));
    if (!cp) { sourceClose(src); oom(e); return finish(false); }
    Conv& c = *cp;
    c.src = &src;
    DataPacks* dp = nullptr;
    if (o.ndata > 0) {
        dp = (DataPacks*)xcalloc(sizeof(DataPacks));
        if (!dp) { xfree(cp); sourceClose(src); oom(e); return finish(false); }
        if (!dataOpen(*dp, o.data, o.ndata, p, e)) { dataClose(*dp); xfree(dp); xfree(cp); sourceClose(src); return finish(false); }
        c.data = dp;
    }
    c.prog = p;
    c.step = o.step;
    c.layers = o.layers ? o.layers : "";
    c.gstep = o.step;  // the heightmap voxscript draws in the map's own voxels (tdmod_pack obey)
    c.cell = o.step * 0.1;
    c.err = &e;
    c.floorPi = c.vbPi = -1;
    c.vbUsed = 0;
    for (int i = 0; i < 3; ++i) { c.bounds[0][i] = INFINITY; c.bounds[1][i] = -INFINITY; }
    if (!c.bodies.push(BodyRec())) { oom(e); }  // body 0: the static world (None)
    Tree t;
    memset((void*)&t, 0, sizeof t);
    Bytes scene, modJson, preview, report;
    bool ok = !mem().over && runScene(c, o.xml);
    // snow
    bool snowHas = false, onGround = false;
    double snowAmt = 0;
    if (ok) {
        snowAmount(c.env, &snowHas, &snowAmt, &onGround);
        if (onGround) ok = bakeSnow(c);
    }
    // environment, header
    const char *preset = "day", *mode = nullptr;
    Hdr h;
    memset((void*)&h, 0, sizeof h);
    double spawnQ[4] = {0, 0, 0, 1};
    if (ok) {
        pickEnv(c.env, &preset, &mode);
        bool night = mode && !strcmp(mode, "night");
        const char* skyFile = !strcmp(preset, "day") ? "day.dds" : !strcmp(preset, "dawn") ? "daw.dds" : "sunset.dds";
        if (c.env && c.env->n) {
            const char* tplName = aget(c.env, "template");
            char rep[300];
            pyRepr(tplName ? tplName : "(custom)", rep, sizeof rep);
            ok = issuef(c, "approximation", "environment %s mapped to the %s sky%s; other environment settings are not supported", rep, skyFile,
                        night ? " with night fog colour" : (mode && !strcmp(mode, "snow")) ? " with overcast winter haze" : "");
        } else {
            ok = issuef(c, "inherited", "no <environment>: using the %s sky", preset);
        }
        if (!ok) oom(e);
        double* lo = c.bounds[0];
        double* hi = c.bounds[1];
        const double margin = 10;
        double poly[4][2] = {{lo[0] - margin, lo[2] - margin}, {hi[0] + margin, lo[2] - margin}, {hi[0] + margin, hi[2] + margin},
                             {lo[0] - margin, hi[2] + margin}};
        memcpy(h.poly, poly, sizeof poly);
        memcpy(h.pre, tpl::kHeadPre, 104);
        h.sky = !strcmp(preset, "day") ? tpl::kSky_day : !strcmp(preset, "dawn") ? tpl::kSky_dawn : tpl::kSky_sunset;
        memcpy(h.mid, !strcmp(preset, "day") ? tpl::kMid_day : !strcmp(preset, "dawn") ? tpl::kMid_dawn : tpl::kMid_sunset, 130);
        static const double nightFog[3] = {0.08, 0.10, 0.16}, snowFog[3] = {0.70, 0.74, 0.80}, snowParams[4] = {15.0, 220.0, 0.9, 2.0};
        if (ok && night) ok = packF32s(nightFog, 3, h.mid + tpl::kMidFogColor, e);
        else if (ok && mode && !strcmp(mode, "snow"))
            ok = packF32s(snowFog, 3, h.mid + tpl::kMidFogColor, e) && packF32s(snowParams, 4, h.mid + tpl::kMidFogParams, e);
        if (ok) {
            Err fe = Err();
            const char* fc = agetLower(c.env, "fogcolor");
            const char* fp = agetLower(c.env, "fogparams");
            double v[4];
            bool good = true;
            if (truthy(fc)) {
                good = nums(fc, 3, 0.0, v, fe);
                if (good) ok = packF32s(v, 3, h.mid + tpl::kMidFogColor, e);
            }
            if (ok && good && truthy(fp)) {
                good = nums(fp, 4, 0.0, v, fe);
                if (good) ok = packF32s(v, 4, h.mid + tpl::kMidFogParams, e);
            }
            if (ok && !good) ok = issuef(c, "omitted", "environment fog attributes ignored: %s", fe.msg) || oom(e);
        }
        if (ok && c.hasSpawn) {
            quatFromMatrix(c.spawnR, spawnQ);
            ok = packF32s(c.spawnPos, 3, h.pre + tpl::kSpawnPos, e) && packF32s(spawnQ, 4, h.pre + tpl::kSpawnQuat, e);
        } else if (ok) {
            ok = issue(c, "inherited", "no spawnpoint: inherited template spawn (0,18,45)") || oom(e);
        }
    }
    // the entity tree
    if (ok) ok = assemble(c, t);
    // dump + validate
    uint8_t sceneSha[32];
    char shaHex[65] = "";
    int64_t rawSize = 0, voxelCells = 0, sceneShapes = 0;
    if (ok) {
        setStage(p, kCompressing, 0);
        Out* out = (Out*)xcalloc(sizeof(Out));
        if (!out) ok = oom(e);
        SceneW w;
        memset((void*)&w, 0, sizeof w);
        if (ok) {
            out->sizing = true;
            out->ok = true;
            out->prog = p;
            w.o = out;
            writeScene(w, c, t, h);
            rawSize = (int64_t)out->size;
            if (w.packBad) { e = w.packErr; e.fatal = true; ok = false; }
            else if (rawSize > kMaxRaw) ok = fatal(e, "scene expands to %lld bytes, over the %lld MiB limit", (long long)rawSize, (long long)(kMaxRaw >> 20));
        }
        if (ok) {
            setStage(p, kCompressing, rawSize);
            z_stream z;
            memset(&z, 0, sizeof z);
            z.zalloc = zAlloc;
            z.zfree = zFree;
            if (deflateInit(&z, 6) != Z_OK) ok = oom(e);  // tdmod_pack obey: S.dump(scene, 6)
            if (ok) {
                SceneW w2;
                memset((void*)&w2, 0, sizeof w2);
                memset((void*)out, 0, sizeof *out);
                out->sizing = false;
                out->ok = true;
                out->z = &z;
                out->dst = &scene;
                out->prog = p;
                w2.o = out;
                writeScene(w2, c, t, h);
                if (out->ok && !out->cancel) out->flush(Z_FINISH);
                deflateEnd(&z);
                if (out->cancel) ok = cancelErr(e);
                else if (!out->ok) ok = oom(e);
            }
            if (ok && (int64_t)scene.n > kMaxCompressed)
                ok = fatal(e, "compressed scene is %zu bytes, over the %lld MiB limit", scene.n, (long long)(kMaxCompressed >> 20));
            if (ok && w.valBad) { e = w.valErr; e.fatal = true; ok = false; }
        }
        xfree(out);
    }
    // validate(): mod_entity_problems and the caps
    if (ok) {
        Bytes bad;
        int nbad = 0;
        // in file order (entities by new id), then the caps
        Vec<int32_t> byId;
        if (!byId.resize((size_t)t.count + 1)) ok = oom(e);
        for (size_t i = 0; ok && i < t.ents.n; ++i) byId[(size_t)t.ents[i].newId] = (int32_t)i;
        for (size_t id = 1; ok && id < byId.n; ++id) {
            const Ent& x = t.ents[(size_t)byId[id]];
            if (x.kind == kEVehicle && t.vehicles[(size_t)x.ref].wheels.n > (size_t)kMaxWheels && !nbad++)
                bad.addf("vehicle %lld has %zu wheels (limit %d)", (long long)x.newId, t.vehicles[(size_t)x.ref].wheels.n, kMaxWheels);
        }
        byId.release();
        struct Cap { int64_t n; const char* name; int cap; } caps[4] = {
            {(int64_t)(c.joints.n + c.ropes.n), "joints", kMaxJoints}, {(int64_t)t.vehicles.n, "vehicles", kMaxVehicles},
            {(int64_t)c.waters.n, "waters", kMaxWaters}, {(int64_t)c.locs.n, "locations", kMaxLocations}};
        for (auto& cp2 : caps)
            if (ok && cp2.n > cp2.cap && !nbad++) bad.addf("scene has %lld %s (limit %d)", (long long)cp2.n, cp2.name, cp2.cap);
        if (nbad) {
            if (nbad > 1) bad.addf(" (and %d more)", nbad - 1);
            snprintf(e.msg, sizeof e.msg, "%s", bad.c_str());
            e.fatal = true;
            ok = false;
        }
        bad.release();
    }
    // validate()'s stats: the shapes in the scene (a wheel of a vehicle without chassis is not)
    for (size_t i = 0; i < t.ents.n; ++i)
        if (t.ents[i].kind == kEShape) {
            sceneShapes++;
            voxelCells += (int64_t)shapeVolume(c.shapes[(size_t)t.ents[i].ref]);
        }
    if (ok) {
        sha256(scene.p, scene.n, sceneSha);
        hexOf(sceneSha, 32, shaHex);
    }
    // manifest
    Manifest m;
    memset((void*)&m, 0, sizeof m);
    Info info;
    memset((void*)&info, 0, sizeof info);
    if (ok) ok = readInfo(c, info, e);
    if (ok) {
        asciiText(S(info.v[0]), 40, "Converted Map", m.name, sizeof m.name);
        slugify(m.name, m.id);
        if (!idOk(m.id)) {
            char rep[100];
            pyRepr(m.id, rep, sizeof rep);
            ok = fail(e, "generated id %s is invalid; pass --id", rep);
        }
        asciiText(S(info.v[1]), 300, "", m.desc, sizeof m.desc);
        snprintf(m.version, sizeof m.version, "%s", info.v[2] && versionOk(info.v[2]) ? info.v[2] : "1.0.0");
        asciiText(S(info.v[4]), 32, "Unknown", m.author, sizeof m.author);
        // tags: re.split(r"[,;]", ...), each cleaned, unique; "Snow"; at most 5 (kept as the first 5)
        const char* tg = info.v[3] ? info.v[3] : "";
        char all[64][24];
        int nall = 0;
        for (const char* q = tg;;) {
            const char* sep = q;
            while (*sep && *sep != ',' && *sep != ';') ++sep;
            char at[64], cl[24];
            asciiText(Str{q, (size_t)(sep - q)}, 16, "", at, sizeof at);
            size_t k = 0;
            for (const char* z = at; *z; ++z)
                if ((*z >= 'A' && *z <= 'Z') || (*z >= 'a' && *z <= 'z') || (*z >= '0' && *z <= '9') || *z == ' ') cl[k++] = *z;
            cl[k] = 0;
            size_t a0 = 0;
            while (cl[a0] == ' ') ++a0;
            while (k > a0 && cl[k - 1] == ' ') cl[--k] = 0;
            const char* tt = cl + a0;
            bool dup = false;
            for (int i = 0; i < nall && !dup; ++i) dup = !strcmp(all[i], tt);
            if (*tt && !dup && nall < 64) snprintf(all[nall++], sizeof all[0], "%s", tt);
            if (!*sep) break;
            q = sep + 1;
        }
        if (snowHas && snowAmt != 0.0) {
            bool dup = false;
            for (int i = 0; i < nall && !dup; ++i) dup = !strcmp(all[i], "Snow");
            if (!dup && nall < 64) snprintf(all[nall++], sizeof all[0], "Snow");
        }
        m.ntags = nall < 5 ? nall : 5;
        for (int i = 0; i < m.ntags; ++i) snprintf(m.tags[i], sizeof m.tags[i], "%s", all[i]);
        // guess_category(mname + " " + " ".join(tags))
        Bytes g;
        g.add(m.name);
        g.add(" ");
        for (int i = 0; i < m.ntags; ++i) { if (i) g.add(" "); g.add(m.tags[i]); }
        char* gl = lowerAscii(S(g.c_str()));
        g.release();
        const char* cat = "other";
        if (gl) {
            if (contains(gl, "lab")) cat = "lab";
            else if (contains(gl, "village") || contains(gl, "farm") || contains(gl, "countryside")) cat = "village";
            else if (contains(gl, "town") || contains(gl, "city") || contains(gl, "street") || contains(gl, "downtown") || contains(gl, "urban")) cat = "city";
            else if (contains(gl, "test") || contains(gl, "sandbox")) cat = "test";
        }
        xfree(gl);
        snprintf(m.category, sizeof m.category, "%s", cat);
        m.hasSnow = snowHas;
        m.snow = snowAmt;
        m.onGround = onGround;
        double fc[3], fp[4];
        for (int i = 0; i < 3; ++i) fc[i] = f32At(h.mid + tpl::kMidFogColor + 4 * i);
        for (int i = 0; i < 4; ++i) fp[i] = f32At(h.mid + tpl::kMidFogParams + 4 * i);
        for (int i = 0; i < 3; ++i) m.fogColor[i] = pyRound(pyMin(1.0, pyMax(0.0, fc[i])), 3);
        m.fogStart = pyRound(pyMax(0.0, fp[0]), 2);
        m.fogEnd = pyRound(pyMin(5000.0, pyMax(fp[0] + 1, fp[1])), 2);
        m.fogDensity = pyRound(pyMin(1.0, pyMax(0.0, fp[2])), 3);
        m.fogExponent = pyRound(pyMin(16.0, pyMax(0.1, fp[3])), 3);
    }
    // preview (obey): the first of preview.jpg / .jpeg / .png, copied when it is a JPEG of at most 1 MiB
    if (ok) {
        static const char* const names[3] = {"preview.jpg", "preview.jpeg", "preview.png"};
        for (int i = 0; i < 3 && ok; ++i) {
            int k = sourceFind(src, names[i]);
            if (k < 0) continue;
            if (src.entries[(size_t)k].usize <= (uint64_t)kMib) {
                ok = readEntry(c, names[i], preview, e);
                if (ok && !(preview.n >= 3 && preview.p[0] == 0xFF && preview.p[1] == 0xD8 && preview.p[2] == 0xFF)) preview.release();
            }
            break;
        }
        m.preview = preview.n > 0;
    }
    // mod.json and validate_archive's checks that a generated mod can fail
    if (ok) {
        Json j{&modJson};
        writeManifest(j, m);
        ok = (j.ok && modJson.add("\n")) || oom(e);
    }
    if (ok) {
        size_t mj = 0;
        if (!deflatedSize(modJson.p, modJson.n, &mj)) ok = oom(e);
        // local headers + data + central directory + end record (zipfile, no extras)
        size_t arc = (30 + 8 + mj) + (30 + 13 + scene.n) + (46 + 8) + (46 + 13) + 22;
        if (preview.n) arc += (30 + 11 + preview.n) + (46 + 11);
        Bytes errs;
        int nerr = 0;
        auto err = [&](const char* fmt, ...) {
            char buf[300];
            va_list a;
            va_start(a, fmt);
            vsnprintf(buf, sizeof buf, fmt, a);
            va_end(a);
            if (nerr++) errs.add(" | ");
            errs.add(buf);
        };
        // tdmod_pack.MAX_ARCHIVE_INSTALL (native/mods.h kMaxArchive)
        if (ok && arc > (size_t)(300 * kMib)) err("ERROR archive: file is %.1f MiB, limit %d MiB for installing from a file", arc / (double)kMib, 300);
        char rs[40];
        if (m.fogStart > 5000) { floatRepr(m.fogStart, rs, sizeof rs); err("ERROR mod.json: \"map.weather.fog.start\" must be a number from 0 to 5000, got %s", rs); }
        if (m.fogEnd < 0 || m.fogEnd > 5000) { floatRepr(m.fogEnd, rs, sizeof rs); err("ERROR mod.json: \"map.weather.fog.end\" must be a number from 0 to 5000, got %s", rs); }
        if (m.fogStart >= m.fogEnd) err("ERROR mod.json: \"map.weather.fog\" start must be less than end");
        if (ok && nerr) {
            ok = fail(e, "generated mod is invalid: %s", errs.c_str());
            e.fatal = true;
        }
        errs.release();
    }
    // write
    if (ok) {
        setStage(p, kWriting, 0);
        char path[1024];
        mkdir(outDir, 0755);
        snprintf(path, sizeof path, "%s/map", outDir);
        mkdir(path, 0755);
        snprintf(path, sizeof path, "%s/mod.json", outDir);
        ok = writeFile(path, modJson.p, modJson.n);
        snprintf(path, sizeof path, "%s/map/scene.bin", outDir);
        ok = ok && writeFile(path, scene.p, scene.n);
        snprintf(path, sizeof path, "%s/preview.jpg", outDir);
        if (ok && preview.n) ok = writeFile(path, preview.p, preview.n);
        if (!ok) fail(e, "cannot write %s", path);
    }
    // report.json: the Python report without host paths
    if (ok) {
        Json j{&report};
        j.obj();
        j.key("tool"); j.s("tdmod_pack.py convert-map");
        j.key("xml"); j.s(o.xml);
        j.key("layers"); j.s(o.layers ? o.layers : "");
        j.key("voxel_m"); j.f(o.step / 10.0);
        j.key("shapes"); j.i(sceneShapes);
        j.key("ground_shapes"); j.i(c.groundShapes);
        j.key("palettes"); j.i((int64_t)c.palettes.n);
        j.key("lights"); j.i((int64_t)c.lights.n);
        j.key("voxel_cells"); j.i(voxelCells);
        j.key("raw_bytes"); j.i(rawSize);
        j.key("scene_bytes"); j.i((int64_t)scene.n);
        j.key("scene_sha256"); j.s(shaHex);
        j.key("bounds"); j.arr(); jvec(j, c.bounds[0], 3); jvec(j, c.bounds[1], 3); j.endArr();
        j.key("spawn");
        if (c.hasSpawn) jvec(j, c.spawnPos, 3); else j.null();
        j.key("terrain"); j.arr();
        for (size_t i = 0; i < c.terrain.n; ++i) {
            const Terrain& tr = c.terrain[i];
            j.obj();
            j.key("generator"); j.s(tr.gen);
            j.key("generator_sha256"); j.s(tr.sha);
            j.key("heightmap"); j.s(tr.img);
            j.key("image_size"); j.arr(); j.i(tr.w); j.i(tr.h); j.endArr();
            j.key("height_scale"); j.f(tr.hscale);
            j.key("footprint_m"); j.arr(); j.f(tr.fx); j.f(tr.fz); j.endArr();
            j.key("surface_y_range_m"); j.arr(); j.f(tr.lo); j.f(tr.hi); j.endArr();
            j.key("tiles"); j.i(tr.tiles);
            j.key("foundation_depth_m"); j.i(2);
            j.endObj();
        }
        j.endArr();
        j.key("safety_floor");
        if (c.hasFloor) {
            j.obj();
            j.key("tiles"); j.i(c.floorTiles);
            j.key("top_y"); j.f(c.floorTop);
            j.key("thickness_m"); j.f(c.floorThick);
            j.key("bounds_xz"); jvec(j, c.floorBounds, 4);
            j.endObj();
        } else {
            j.null();
        }
        j.key("solid"); j.null();
        j.key("settled"); j.null();
        j.key("snow");
        if (c.snowRan) {
            j.obj();
            j.key("voxels"); j.i(c.snowVoxels);
            j.key("shapes_touched"); j.i(c.snowTouched);
            j.key("skipped_tilted_shapes"); j.i(c.snowTilted);
            j.key("reused_indices"); j.arr();
            for (size_t i = 0; i < c.snowReused.n; ++i) {
                j.obj();
                j.key("palette"); j.i(c.snowReused[i].pi);
                j.key("index"); j.i(c.snowReused[i].idx);
                j.key("voxels_recoloured"); j.i(c.snowReused[i].n);
                j.endObj();
            }
            j.endArr();
            j.key("palettes_extended"); j.i(c.snowExtended);
            j.endObj();
        } else {
            j.null();
        }
        j.key("weather"); j.obj();
        if (m.hasSnow) { j.key("snow"); j.f(m.snow); j.key("snowonground"); j.bl(m.onGround); }
        j.key("fog"); j.obj();
        j.key("color"); jvec(j, m.fogColor, 3);
        j.key("start"); j.f(m.fogStart);
        j.key("end"); j.f(m.fogEnd);
        j.key("density"); j.f(m.fogDensity);
        j.key("exponent"); j.f(m.fogExponent);
        j.endObj();
        j.endObj();
        static const char* const ok7[7] = {"vehicles", "wheels", "joints", "ropes", "waters", "locations", "loose"};
        j.key("obey"); j.obj();
        for (int k = 0; k < 7; ++k) { j.key(ok7[k]); j.i(c.obeyCounts[k]); }
        j.endObj();
        j.key("holes");
        if (c.holeDone) {
            j.obj();
            j.key("volumes"); j.i(c.holeVolumes);
            j.key("removed_voxels"); j.i(c.holeRemoved);
            j.key("emptied_shapes"); j.i(c.holeEmptied);
            j.endObj();
        } else {
            j.null();
        }
        j.key("builtin_data");
        if (c.data) {
            j.obj();
            j.key("packs"); j.i(c.data->n);
            j.key("files_used"); j.i((int64_t)c.dataUsed.n);
            j.endObj();
        } else {
            j.null();
        }
        j.key("environment"); j.obj();
        j.key("source"); jattrs(j, c.env);
        j.key("preset"); j.s(preset);
        j.key("night"); j.bl(mode && !strcmp(mode, "night"));
        j.key("mode"); if (mode) j.s(mode); else j.null();
        j.key("sky"); j.s(h.sky);
        double fc[3], fp[4];
        for (int i = 0; i < 3; ++i) fc[i] = f32At(h.mid + tpl::kMidFogColor + 4 * i);
        for (int i = 0; i < 4; ++i) fp[i] = f32At(h.mid + tpl::kMidFogParams + 4 * i);
        j.key("fog_color"); jvec(j, fc, 3);
        j.key("fog_params"); jvec(j, fp, 4);
        j.endObj();
        j.key("source_entities"); j.obj();
        for (size_t i = 0; i < c.counts.n; ++i) { j.key(c.counts[i].tag); j.i(c.counts[i].count); }
        j.endObj();
        j.key("issues"); reportIssues(j, c);
        j.key("manifest"); writeManifest(j, m);
        j.key("builder"); j.i(kBuilderVersion);
        j.endObj();
        char path[1024];
        snprintf(path, sizeof path, "%s/report.json", outDir);
        ok = (j.ok && report.add("\n") && writeFile(path, report.p, report.n)) || fail(e, "cannot write %s", path);
    }
    if (ok) {
        snprintf(r->modId, sizeof r->modId, "%.39s", m.id);
        snprintf(r->name, sizeof r->name, "%.47s", m.name);
        snprintf(r->sceneSha256, sizeof r->sceneSha256, "%.64s", shaHex);
        r->sceneBytes = (int64_t)scene.n;
        r->rawBytes = rawSize;
        r->shapes = (int)sceneShapes;
        r->palettes = (int)c.palettes.n;
        r->lights = (int)c.lights.n;
        r->vehicles = (int)c.obeyCounts[0];
        r->wheels = (int)c.obeyCounts[1];
        r->joints = (int)c.obeyCounts[2];
        r->ropes = (int)c.obeyCounts[3];
        r->waters = (int)c.obeyCounts[4];
        r->locations = (int)c.obeyCounts[5];
        r->loose = (int)c.obeyCounts[6];
        setStage(p, kDone, 0);
    }
    infoFree(info);
    scene.release();
    modJson.release();
    preview.release();
    report.release();
    t.release();
    convFree(c);
    xfree(cp);
    if (dp) { dataClose(*dp); xfree(dp); }
    sourceClose(src);
    return finish(ok);
}

}  // namespace obey
