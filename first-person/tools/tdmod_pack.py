#!/usr/bin/env python3
"""tdmod_pack.py - validate, pack and convert `.tdmod` mods (format 1, see docs/TDMOD-FORMAT.md).

  python3 tools/tdmod_pack.py validate my-mod.tdmod
  python3 tools/tdmod_pack.py pack <folder> -o my-mod.tdmod
  python3 tools/tdmod_pack.py convert-map <workshop folder or .zip> -o <folder> [--voxel 0.2|0.4] [--xml main.xml]

Exit code 0 on success, 1 when a mod is rejected (one ERROR line per problem), 2 on usage errors.
Needs Python 3 plus numpy and pillow (only for convert-map). Never runs mod Lua.
"""
import argparse
import hashlib
import io
import json
import itertools
import math
import os
import re
import struct
import sys
import unicodedata
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tdmod_scene as S  # noqa: E402
import tdmod_obey  # noqa: E402
import bmap_read  # noqa: E402

GAME_VERSION = 40  # 39: map.weather.fog, map.solid, map.vehicles; 40: map.mesh (a BeamNG map, map/level.bmap)
CONVERT_GAME = 39  # convert-map's mods: its newest keys are game 39's (map.mesh comes from tools/beam_level.py)
MIB = 1024 ** 2
MAX_ENTRIES = 32
MAX_FILE = 256 * MIB
MAX_TOTAL = 300 * MIB
MAX_ARCHIVE_INSTALL = 300 * MIB  # maps at 0.1 m voxels; the Android picker copies up to 512 MiB
MAX_NAME_LEN = 96
MAX_DEPTH = 3
BOMB_RATIO = 100
BOMB_MIN = 64 * 1024
FIXED_DATE = (1980, 1, 1, 0, 0, 0)
NAME_RE = re.compile(r"^[A-Za-z0-9._/-]+$")
ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]{2,31}$")
VERSION_RE = re.compile(r"^[0-9]{1,4}(\.[0-9]{1,4}){0,2}$")
PROP_ATTR = re.compile(r"prop[0-9]+")  # Teardown's group properties: prop0="key=value", ...
TAG_RE = re.compile(r"^[A-Za-z0-9 ]{1,16}$")
CATEGORIES = ("village", "city", "test", "lab", "other")
SCENE_PATH = "map/scene.bin"
MESH_PATH = "map/level.bmap"  # tools/beam_level.py --mod; read in the game by native/bmap.h
MAX_MESH = 256 * MIB
FIXED_FILES = {"mod.json": 16 * 1024, "preview.png": MIB, "preview.jpg": MIB,
               "README.txt": 64 * 1024, "LICENSE.txt": 64 * 1024}
BAD_EXT = {
    ".so": "native library", ".dex": "Android bytecode", ".apk": "Android package", ".jar": "Java archive",
    ".elf": "native executable", ".exe": "executable", ".dll": "native library", ".dylib": "native library",
    ".class": "Java bytecode", ".sh": "shell script", ".py": "script", ".js": "script", ".bat": "script",
    ".lua": "Lua script (format 1 runs no mod Lua)",
}


class Problems:
    def __init__(self):
        self.errors, self.warnings = [], []

    def error(self, where, msg):
        self.errors.append("ERROR %s: %s" % (where, msg))

    def warn(self, where, msg):
        self.warnings.append("WARN %s: %s" % (where, msg))


def printable_ascii(s, newlines=False):
    return all(32 <= ord(c) < 127 or (newlines and c in "\r\n") for c in s)


# ====================================================================== archive validation
def _find_eocd(data):
    i = data.rfind(b"PK\x05\x06", max(0, len(data) - 65557))
    while i >= 0:
        if i + 22 <= len(data) and i + 22 + struct.unpack_from("<H", data, i + 20)[0] == len(data):
            return i
        i = data.rfind(b"PK\x05\x06", max(0, len(data) - 65557), i)
    return -1


def check_name(name, p):
    """Returns True when the name is safe enough to inspect further."""
    ok = True
    if "\\" in name:
        p.error(name, "name contains a backslash; use '/' as the folder separator (backslash names are zip-slip tricks)")
        return False
    if name.startswith("/") or re.match(r"^[A-Za-z]:", name):
        p.error(name, "absolute path; names must be relative to the archive root")
        return False
    parts = name.rstrip("/").split("/")
    if any(x in ("..", ".") for x in parts):
        p.error(name, "path contains '.' or '..' parts (zip-slip); remove them")
        return False
    if any(x == "" for x in parts):
        p.error(name, "path has an empty segment ('//'); remove the doubled slash")
        ok = False
    if len(name) > MAX_NAME_LEN:
        p.error(name[:40] + "...", "name is %d characters, limit %d; shorten it" % (len(name), MAX_NAME_LEN))
        ok = False
    if not NAME_RE.match(name):
        bad = sorted({c for c in name if not re.match(r"[A-Za-z0-9._/-]", c)})
        p.error(name.encode("ascii", "backslashreplace").decode(),
                "name has characters outside A-Z a-z 0-9 . _ - / (%s); rename the file" % " ".join(repr(c) for c in bad))
        return False
    if len(parts) - 1 > MAX_DEPTH:
        p.error(name, "path is %d folders deep, limit %d" % (len(parts) - 1, MAX_DEPTH))
        ok = False
    return ok


def validate_manifest(raw, names, p):
    """Checks mod.json. Returns the dict (possibly partial) or None."""
    where = "mod.json"
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        p.error(where, "not valid UTF-8; save it as plain ASCII JSON")
        return None
    try:
        m = json.loads(text)
    except ValueError as e:
        p.error(where, "not valid JSON (%s)" % e)
        return None
    if not isinstance(m, dict):
        p.error(where, "top level must be a JSON object { ... }")
        return None

    def is_int(v):
        return isinstance(v, int) and not isinstance(v, bool)

    def need_text(key, lo, hi, newlines=False):
        v = m.get(key)
        if v is None and key == "description":
            return
        if not isinstance(v, str):
            p.error(where, "\"%s\" is required and must be a string of %d-%d printable ASCII characters" % (key, lo, hi))
        elif not (lo <= len(v) <= hi):
            p.error(where, "\"%s\" is %d characters, must be %d-%d" % (key, len(v), lo, hi))
        elif not printable_ascii(v, newlines):
            bad = sorted({c for c in v if not (32 <= ord(c) < 127 or (newlines and c in "\r\n"))})
            p.error(where, "\"%s\" has non-ASCII or control characters (%s); the game font is ASCII only - rewrite them in plain ASCII"
                    % (key, ", ".join(repr(c) for c in bad[:5])))

    fmt = m.get("format")
    if not is_int(fmt):
        p.error(where, "\"format\" must be the integer 1")
    elif fmt != 1:
        p.error(where, "\"format\" is %d but this tool and game v%d only know format 1 (a newer game would be needed)" % (fmt, GAME_VERSION))
    v = m.get("id")
    if not isinstance(v, str) or not ID_RE.match(v):
        p.error(where, "\"id\" must match ^[a-z0-9][a-z0-9-]{2,31}$ (lowercase letters, digits, '-', 3-32 chars), got %r" % (v,))
    need_text("name", 1, 40)
    v = m.get("version")
    if not isinstance(v, str) or not VERSION_RE.match(v):
        p.error(where, "\"version\" must be a string like \"1\", \"1.2\" or \"1.2.3\" (numbers up to 4 digits), got %r" % (v,))
    need_text("author", 1, 32)
    need_text("description", 0, 300, newlines=True)
    typ = m.get("type")
    if typ != "map":
        if typ in ("vehicle", "tool", "script", "pack"):
            p.error(where, "\"type\" %r is reserved for a later format; format 1 only supports \"map\"" % typ)
        else:
            p.error(where, "\"type\" must be \"map\", got %r" % (typ,))
    tags = m.get("tags", [])
    if not isinstance(tags, list) or len(tags) > 5:
        p.error(where, "\"tags\" must be a list of at most 5 strings")
    else:
        for t in tags:
            if not isinstance(t, str) or not TAG_RE.match(t):
                p.error(where, "tag %r must be 1-16 characters from A-Z a-z 0-9 and space" % (t,))
    prev = m.get("preview")
    if prev is not None:
        if prev not in ("preview.png", "preview.jpg"):
            p.error(where, "\"preview\" must be \"preview.png\" or \"preview.jpg\", got %r" % (prev,))
        elif prev not in names:
            p.error(where, "\"preview\" names %s but that file is not in the archive; add it or remove the key" % prev)
    req = m.get("requires")
    if not isinstance(req, dict) or not is_int(req.get("game")) or req["game"] < 1:
        p.error(where, "\"requires\" must be an object with an integer \"game\" (lowest game build, e.g. %d)" % GAME_VERSION)
    elif req["game"] > GAME_VERSION:
        p.warn(where, "requires.game %d is newer than this tool's game version %d" % (req["game"], GAME_VERSION))
    if typ == "map":
        mp = m.get("map")
        if not isinstance(mp, dict):
            p.error(where, "type \"map\" needs a \"map\" object with \"scene\": \"%s\"" % SCENE_PATH)
        else:
            if mp.get("scene") != SCENE_PATH:
                p.error(where, "\"map.scene\" must be exactly \"%s\", got %r" % (SCENE_PATH, mp.get("scene")))
            elif SCENE_PATH not in names:
                p.error(where, "\"map.scene\" names %s but that file is not in the archive; run convert-map or add the scene" % SCENE_PATH)
            mesh = mp.get("mesh")
            if mesh is not None:
                if mesh != MESH_PATH:
                    p.error(where, "\"map.mesh\" must be exactly \"%s\", got %r" % (MESH_PATH, mesh))
                elif MESH_PATH not in names:
                    p.error(where, "\"map.mesh\" names %s but that file is not in the archive; convert the level with tools/beam_level.py --mod" % MESH_PATH)
                req = m.get("requires")
                if isinstance(req, dict) and isinstance(req.get("game"), int) and req["game"] < 40:
                    p.error(where, "map.mesh needs \"requires\": {\"game\": 40}")
            cat = mp.get("category", "other")
            if cat not in CATEGORIES:
                p.error(where, "\"map.category\" must be one of %s, got %r" % (", ".join(CATEGORIES), cat))
            w = mp.get("weather")
            if w is not None:
                if not isinstance(w, dict):
                    p.error(where, "\"map.weather\" must be an object")
                else:
                    s = w.get("snow", 0)
                    if isinstance(s, bool) or not isinstance(s, (int, float)) or not (0 <= s <= 1) or s != s:
                        p.error(where, "\"map.weather.snow\" must be a number from 0 to 1, got %r" % (s,))
                    if "snowonground" in w and not isinstance(w["snowonground"], bool):
                        p.error(where, "\"map.weather.snowonground\" must be true or false")
                    validate_fog(w.get("fog"), p, where)
            if "solid" in mp and not isinstance(mp["solid"], bool):
                p.error(where, "\"map.solid\" must be true or false")
            vs = mp.get("vehicles")
            if vs is not None:
                if not isinstance(vs, list) or len(vs) > MAX_VEHICLES:
                    p.error(where, "\"map.vehicles\" must be a list of at most %d vehicles" % MAX_VEHICLES)
                else:
                    for v in vs:
                        if (not isinstance(v, list) or not 4 <= len(v) <= 7
                                or not all(isinstance(x, int) and not isinstance(x, bool) and 1 <= x < 65536 for x in v)):
                            p.error(where, "each of \"map.vehicles\" is [chassis body, 3 to 6 wheel bodies] (body numbers 1-65535), got %r" % (v,))
                            break
            if (("solid" in mp or vs is not None or (isinstance(w, dict) and "fog" in w))
                    and isinstance(m.get("requires"), dict) and isinstance(m["requires"].get("game"), int) and m["requires"]["game"] < 39):
                p.error(where, "map.solid, map.vehicles and map.weather.fog need \"requires\": {\"game\": 39}")
    return m


MAX_VEHICLES = 255


def validate_fog(f, p, where):
    if f is None:
        return
    if not isinstance(f, dict):
        p.error(where, "\"map.weather.fog\" must be an object")
        return

    def num(k, lo, hi):
        x = f.get(k)
        if x is not None and (isinstance(x, bool) or not isinstance(x, (int, float)) or not (lo <= x <= hi)):
            p.error(where, "\"map.weather.fog.%s\" must be a number from %g to %g, got %r" % (k, lo, hi, x))
    c = f.get("color")
    if c is not None and (not isinstance(c, list) or len(c) != 3
                          or not all(isinstance(x, (int, float)) and not isinstance(x, bool) and 0 <= x <= 1 for x in c)):
        p.error(where, "\"map.weather.fog.color\" must be [red, green, blue] from 0 to 1, got %r" % (c,))
    num("start", 0, 5000)
    num("end", 0, 5000)
    num("density", 0, 1)
    num("exponent", 0.1, 16)
    s0, e0 = f.get("start", 15), f.get("end", 220)
    if isinstance(s0, (int, float)) and isinstance(e0, (int, float)) and s0 >= e0:
        p.error(where, "\"map.weather.fog\" start must be less than end")


def validate_archive(data, check_scene=True):
    """Validates .tdmod bytes against format 1. Returns (Problems, info dict)."""
    p = Problems()
    info = {}
    if len(data) > MAX_ARCHIVE_INSTALL:
        p.error("archive", "file is %.1f MiB, limit %d MiB for installing from a file" % (len(data) / MIB, MAX_ARCHIVE_INSTALL // MIB))
    eocd = _find_eocd(data)
    if eocd < 0:
        p.error("archive", "not a ZIP file (no end-of-central-directory record)")
        return p, info
    disk, cd_disk, n_disk, n_total, cd_size, cd_off = struct.unpack_from("<HHHHII", data, eocd + 4)
    if disk or cd_disk or n_disk != n_total:
        p.error("archive", "multi-disk ZIPs are not allowed; write a single-file ZIP")
        return p, info
    if n_total == 0xFFFF or cd_off == 0xFFFFFFFF or cd_size == 0xFFFFFFFF or data[max(0, eocd - 20):eocd].startswith(b"PK\x06\x07"):
        p.error("archive", "ZIP64 archives are not allowed; keep the archive and every file under 4 GiB")
        return p, info
    try:
        zf = zipfile.ZipFile(io.BytesIO(data))
        infos = zf.infolist()
    except (zipfile.BadZipFile, ValueError, OSError, NotImplementedError) as e:
        p.error("archive", "cannot read the ZIP directory (%s)" % e)
        return p, info
    files = [i for i in infos if not i.filename.endswith("/")]
    for i in infos:
        if i.filename.endswith("/"):
            check_name(i.filename, p)
    if len(files) > MAX_ENTRIES:
        p.error("archive", "%d files, limit %d; remove files the format does not use" % (len(files), MAX_ENTRIES))
    seen = {}
    contents = {}
    total = 0
    for zi in files:
        name = zi.filename
        shown = name if NAME_RE.match(name) else name.encode("ascii", "backslashreplace").decode()
        safe = check_name(name, p)
        low = name.lower()
        if low in seen:
            p.error(shown, "duplicate of %r when ignoring case; names must be unique ignoring case" % seen[low])
            continue
        seen[low] = name
        if zi.flag_bits & 0x1 or zi.flag_bits & 0x40:
            p.error(shown, "entry is encrypted; encryption is not allowed - store it unencrypted")
            continue
        if zi.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            p.error(shown, "compression method %d is not allowed; use stored or deflate" % zi.compress_type)
            continue
        mode = (zi.external_attr >> 16) & 0o177777
        ftype = mode & 0o170000
        if ftype == 0o120000:
            p.error(shown, "entry is a symlink; symlinks are not allowed - store the real file")
            continue
        if ftype not in (0, 0o100000):
            p.error(shown, "entry is not a regular file (mode %o)" % mode)
            continue
        if not safe:
            continue
        ext = os.path.splitext(name)[1].lower()
        mp = SCENE_PATH
        allowed = dict(FIXED_FILES)
        allowed[mp] = S.MAX_COMPRESSED
        allowed[MESH_PATH] = MAX_MESH
        if name not in allowed:
            if ext in BAD_EXT:
                p.error(shown, "%s files (%s) are never allowed in a .tdmod; remove it" % (ext, BAD_EXT[ext]))
            else:
                p.error(shown, "file is not part of format 1; allowed files are mod.json, preview.png/jpg, README.txt, LICENSE.txt, %s and %s" % (SCENE_PATH, MESH_PATH))
            continue
        limit = min(allowed[name], MAX_FILE)
        if zi.file_size > limit:
            p.error(shown, "declared size %d bytes is over the %d byte limit for this file" % (zi.file_size, limit))
            continue
        if zi.file_size >= BOMB_MIN and zi.compress_size * BOMB_RATIO < zi.file_size:
            p.error(shown, "compression ratio over %d:1 (%d -> %d bytes) looks like a zip bomb; store real content" % (BOMB_RATIO, zi.compress_size, zi.file_size))
            continue
        total += zi.file_size
        got = _read_entry(data, zi, p, shown)
        if got is not None:
            contents[name] = got
    if total > MAX_TOTAL:
        p.error("archive", "all files together expand to %d bytes, limit %d MiB" % (total, MAX_TOTAL // MIB))
    names = set(contents)
    if "mod.json" not in names:
        if "mod.json" not in seen.values():
            p.error("archive", "mod.json is missing at the archive root")
        manifest = None
    else:
        manifest = validate_manifest(contents["mod.json"], names | set(seen.values()), p)
    info["manifest"] = manifest
    for pv in ("preview.png", "preview.jpg"):
        if pv in contents:
            magic = contents[pv][:8]
            if pv.endswith("png") and magic != b"\x89PNG\r\n\x1a\n":
                p.error(pv, "not a PNG image (bad signature)")
            if pv.endswith("jpg") and magic[:3] != b"\xff\xd8\xff":
                p.error(pv, "not a JPEG image (bad signature)")
    for tx in ("README.txt", "LICENSE.txt"):
        if tx in contents:
            if b"\0" in contents[tx]:
                p.error(tx, "contains NUL bytes; it must be a text file")
            else:
                try:
                    if any(ord(c) > 126 for c in contents[tx].decode("utf-8")):
                        p.warn(tx, "contains non-ASCII characters; the in-game font may not show them")
                except UnicodeDecodeError:
                    p.error(tx, "not valid UTF-8 text")
    if check_scene and manifest and manifest.get("type") == "map" and SCENE_PATH in contents:
        try:
            info["scene"] = S.validate(contents[SCENE_PATH])
        except S.SceneError as e:
            p.error(SCENE_PATH, "%s" % e)
    if MESH_PATH in contents:
        if not (manifest and manifest.get("type") == "map" and isinstance(manifest.get("map"), dict) and manifest["map"].get("mesh") == MESH_PATH):
            p.error(MESH_PATH, "the archive holds %s but mod.json's map.mesh does not name it" % MESH_PATH)
        try:
            info["mesh"] = bmap_read.summary(bmap_read.read(contents[MESH_PATH]))
        except bmap_read.BmapError as e:
            p.error(MESH_PATH, "%s" % e)
    info["files"] = {n: len(c) for n, c in contents.items()}
    return p, info


def _read_entry(data, zi, p, shown):
    off = zi.header_offset
    if off + 30 > len(data) or data[off:off + 4] != b"PK\x03\x04":
        p.error(shown, "local file header is missing or outside the file (corrupt ZIP)")
        return None
    nlen, elen = struct.unpack_from("<HH", data, off + 26)
    start = off + 30 + nlen + elen
    if start + zi.compress_size > len(data):
        p.error(shown, "compressed data runs past the end of the archive (truncated ZIP)")
        return None
    chunk = data[start:start + zi.compress_size]
    if zi.compress_type == zipfile.ZIP_STORED:
        if zi.compress_size != zi.file_size:
            p.error(shown, "stored entry declares %d bytes but holds %d; sizes disagree" % (zi.file_size, zi.compress_size))
            return None
        out = chunk
    else:
        d = zlib.decompressobj(-15)
        try:
            out = d.decompress(chunk, zi.file_size + 1)
        except zlib.error as e:
            p.error(shown, "deflate data is corrupt (%s)" % e)
            return None
        if len(out) > zi.file_size:
            p.error(shown, "actual size exceeds the declared %d bytes (zip bomb or forged header)" % zi.file_size)
            return None
        if not d.eof or len(out) != zi.file_size:
            p.error(shown, "actual size %d does not match the declared %d bytes" % (len(out), zi.file_size))
            return None
    if zlib.crc32(out) & 0xFFFFFFFF != zi.CRC:
        p.error(shown, "CRC-32 mismatch; the file is corrupt")
        return None
    return out


# ====================================================================== pack
def collect_folder(folder, p):
    out = {}
    for root, dirs, files in os.walk(folder, followlinks=False):
        for d in list(dirs):
            if os.path.islink(os.path.join(root, d)):
                p.error(os.path.relpath(os.path.join(root, d), folder), "symlinked folder; remove it")
                dirs.remove(d)
        for f in files:
            full = os.path.join(root, f)
            rel = os.path.relpath(full, folder).replace(os.sep, "/")
            if os.path.islink(full):
                p.error(rel, "symlink; copy the real file instead")
                continue
            with open(full, "rb") as fh:
                out[rel] = fh.read(MAX_FILE + 1)
    return out


def build_archive(files):
    """Deterministic ZIP: fixed timestamp, mod.json first then sorted names."""
    buf = io.BytesIO()
    order = sorted(files, key=lambda n: (n != "mod.json", n))
    with zipfile.ZipFile(buf, "w") as zf:
        for n in order:
            zi = zipfile.ZipInfo(n, FIXED_DATE)
            zi.create_system = 3
            zi.external_attr = 0o100644 << 16
            already = n == SCENE_PATH or n.startswith("preview.")
            zi.compress_type = zipfile.ZIP_STORED if already else zipfile.ZIP_DEFLATED
            zf.writestr(zi, files[n], compress_type=zi.compress_type, compresslevel=None if already else 9)
    return buf.getvalue()


def cmd_pack(folder, out):
    p = Problems()
    if not os.path.isdir(folder):
        print("ERROR %s: not a folder" % folder)
        return 1
    files = collect_folder(folder, p)
    if "mod.json" not in files:
        p.error("mod.json", "missing from %s; create it (see docs/TDMOD-FORMAT.md)" % folder)
    data = build_archive(files) if not p.errors else b""
    if data:
        vp, info = validate_archive(data)
        p.errors += vp.errors
        p.warnings += vp.warnings
    for w in p.warnings:
        print(w)
    if p.errors:
        for e in p.errors:
            print(e)
        print("REJECTED: %d problem(s); nothing written" % len(p.errors))
        return 1
    tmp = out + ".tmp"
    with open(tmp, "wb") as fh:
        fh.write(data)
    os.replace(tmp, out)
    m = info["manifest"]
    print("OK wrote %s (%d bytes, sha256 %s) id=%s version=%s" % (out, len(data), hashlib.sha256(data).hexdigest(), m["id"], m["version"]))
    return 0


def cmd_validate(path):
    try:
        with open(path, "rb") as fh:
            data = fh.read(MAX_ARCHIVE_INSTALL * 2)
    except OSError as e:
        print("ERROR %s: cannot read (%s)" % (path, e))
        return 1
    p, info = validate_archive(data)
    for w in p.warnings:
        print(w)
    if p.errors:
        for e in p.errors:
            print(e)
        print("REJECTED: %d problem(s)" % len(p.errors))
        return 1
    m = info["manifest"]
    sc = info.get("scene")
    extra = ""
    if sc:
        extra = " scene: %d shapes, %d lights, %d palettes, %d voxel cells, %d bytes compressed" % (
            sc["shapes"], sc["lights"], sc["palettes"], sc["voxel_cells"], sc["compressed_bytes"])
    if info.get("mesh"):
        extra += " BeamNG map: %s" % info["mesh"]
    print("OK %s v%s (%s) by %s; %d files, %d bytes.%s" % (m["id"], m["version"], m["type"], m["author"], len(info["files"]), len(data), extra))
    return 0


# ====================================================================== convert-map
# Port of the browser "Map Foundry v0.2" converter (static scenery + known heightmap
# terrain) with snow baking and environment mapping added. Mod Lua is never run.
sys.setrecursionlimit(5000)
LIM_ZIP = 512 * MIB
LIM_ENTRY = 128 * MIB
LIM_TOTAL_READ = 768 * MIB
LIM_RAW = 64 * MIB
LIM_SHAPES = S.MAX_SHAPES
LIM_PALETTES = S.MAX_PALETTES
LIM_DENSE = S.MAX_DENSE
LIM_LIGHTS = S.MAX_LIGHTS
# Teardown's hole material: palette index 255 of a .vox and the built-in brush "hole"
# (Converter.push_vox, carve_holes; obey_conv.h kHoleIndex)
HOLE_INDEX = 255
HOLE_BRUSH = "hole"
HOLE_GRID_M = 8.0  # carve_holes: the cell of its shape lookup (metres)
# Cells and model voxels one build may process (about 2^31, as obey_conv.h kLimWork). The engine
# holds about 2 bytes per cell (Vida Hospital, 1.28 billion cells: 2.5 GB).
LIM_WORK = 2047 * MIB
# A voxbox, voxagon or built-in voxscript shape of more than LIM_DENSE cells is built in pieces
# of at most CHUNK cells a side (chunks()), within the work budget; the game makes it one shape.
CHUNK = 256
LIM_VOXBOX_SIDE = 100000  # voxels; a longer voxbox side is refused as invalid
LIM_VS_SHAPE = 64 * MIB   # cells of one built-in voxscript shape before it is cropped
LIM_VS_OPS = 1000000      # Box calls of one built-in voxscript
SNOW_RGB = (0.88, 0.90, 0.93)

# Teardown's standard heightmap voxscript (the examples' ground.lua). Russian Town and Off The
# Grid Cabin ship it with their own colours. It is recognised by its exact structure; its
# parameters and materials are read as data and its Lua is never run.
_HM_PARAM = re.compile(r'^\s*(\w+)\s*=\s*Get(String|Int)\(\s*"(\w+)"\s*,\s*(?:"([^"]*)"|(-?\d+))\s*(?:,\s*"[^"]*"\s*)?\)\s*$')
_HM_MAT = re.compile(r'^\s*(mat\w+)\s*=\s*CreateMaterial\(\s*"(\w+)"\s*((?:,\s*(?:-?[\d.]+|[A-Za-z_]\w*)\s*){3,8})\)\s*$')
_HM_COLOR = re.compile(r'^\s*(\w+(?:\s*,\s*\w+){0,3})\s*=\s*GetColor\(\s*"(\w+)"\s*((?:,\s*-?[\d.]+\s*){3,4})\)\s*$')
_LUA_TOKEN = re.compile(r'[A-Za-z_]\w*|\d[\w.]*|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|\S')
_LUA_NAME = re.compile(r"[A-Za-z_]")
_LUA_OPEN = ("function", "if", "do")  # the Lua words a block's "end" closes
_HM_VARS = {"file": ("String", "file"), "heightScale": ("Int", "scale"), "tileSize": ("Int", "tilesize"), "hollow": ("Int", "hollow")}
_HM_MATS = ("matRock", "matDirt", "matGrass1", "matGrass2", "matTarmac", "matTarmacTrack", "matTarmacLine")
_HM_BODY = ("function init() LoadImage(file) w,h = GetImageSize() local maxSize = tileSize local y0 = 0 "
            "while y0 < h-1 do local y1 = y0 + maxSize if y1 > h-1 then y1 = h-1 end local x0 = 0 "
            "while x0 < w-1 do local x1 = x0 + maxSize if x1 > w-1 then x1 = w-1 end Vox(x0, 0, y0) "
            "Heightmap(x0, y0, x1, y1, heightScale, hollow==0) x0 = x1 end y0 = y1 end end")
# the same tiles to the last pixel (New York mini MODERN's script/ground.lua): std_heightmap edge 1
_HM_BODIES = (_HM_BODY, _HM_BODY.replace("h-1", "h").replace("w-1", "w"))
# The multiplayer copy (AVF Vehicles MP's voxscript/ground.lua): "#version 2" on the first line,
# DebugPrint calls, the tiles in a function that init() only calls (server.init() calls it too and
# is an unused function here: one terrain), and images LoadImage'd when the first one gives no
# size. _hm_canon reduces it to _HM_BODIES; the fallback images are data, tried in order.
_HM_VERSION = re.compile(r"[ \t]*#version[ \t]+[0-9]+[ \t]*")
_HM_NAME = r"[A-Za-z_][A-Za-z0-9_]*"
_HM_LIT = r'"[^"\\]*"'
_HM_TERM = r"(?:tostring\( ?%s ?\)|%s|%s|[0-9]+(?:\.[0-9]+)?)" % (_HM_NAME, _HM_LIT, _HM_NAME)
_HM_DEBUG = re.compile(r"(?<![A-Za-z0-9_.:])DebugPrint\( ?%s(?: ?\.\. ?%s)* ?\)" % (_HM_TERM, _HM_TERM))
_HM_WRAP = re.compile(r"(?:local )?function (%s)\(\) (.*) end function init\(\) \1\(\) end" % _HM_NAME)
_HM_HEAD = "function init() LoadImage(file) w,h = GetImageSize()"
_HM_FALLBACK = re.compile(r" if w == 0 or h == 0 then LoadImage\((%s)\) w,h = GetImageSize\(\) end" % _HM_LIT)
_HM_GUARD = " if w == 0 or h == 0 then return end"
# Teardown material names -> engine material type (the palette rows of TD_MATERIAL_ROWS)
TD_MATERIAL_NAMES = {"glass": 1, "wood": 2, "masonry": 3, "plaster": 4, "metal": 5, "heavymetal": 6, "rock": 7,
                     "dirt": 8, "foliage": 9, "plastic": 10, "hardmetal": 11, "hardmasonry": 12, "ice": 13}


def _unused_functions(text):
    """(start, end) spans of the top-level `function NAME(...) ... end` blocks of a voxscript
    that nothing else names (a helper left in the script; [TDWF] Widestreet's randBetween), or
    None when a block does not close. Read as text: the Lua never runs."""
    toks = [(m.group(0), m.start(), m.end()) for m in _LUA_TOKEN.finditer(text)]
    blocks, depth, i = [], 0, 0
    while i < len(toks):
        w = toks[i][0]
        if depth == 0 and w == "function" and i + 1 < len(toks) and _LUA_NAME.match(toks[i + 1][0]):
            d, j = 0, i
            while j < len(toks):
                d += toks[j][0] in _LUA_OPEN
                d -= toks[j][0] == "end"
                if d == 0:
                    break
                j += 1
            if j == len(toks):
                return None
            blocks.append((toks[i + 1][0], i, j))
            i = j + 1
            continue
        depth += w in _LUA_OPEN
        depth -= w == "end"
        i += 1
    return [(toks[a][1], toks[b][2]) for name, a, b in blocks
            if name != "init" and not any(toks[k][0] == name for k in range(len(toks)) if not a <= k <= b)]


def _hm_canon(body):
    """(body, fallback images) of a whitespace-normalised heightmap script body: its multiplayer
    form (_HM_VERSION and the rest) as the plain one, the images it tries after `file`."""
    body = " ".join(_HM_DEBUG.sub("", body).split())
    m = _HM_WRAP.fullmatch(body)
    if m and m.group(1) != "init":
        body = "function init() %s end" % m.group(2)
    fallbacks = []
    if body.startswith(_HM_HEAD):
        i = len(_HM_HEAD)
        m = _HM_FALLBACK.match(body, i)
        while m:
            fallbacks.append(m.group(1)[1:-1])
            i = m.end()
            m = _HM_FALLBACK.match(body, i)
        if body.startswith(_HM_GUARD, i):
            i += len(_HM_GUARD)
        body = _HM_HEAD + body[i:]
    return body, fallbacks


def std_heightmap(script):
    """(defaults, materials, colours, edge, fallbacks) if `script` is the standard heightmap voxscript, else None.
    defaults: file, scale, tilesize and hollow when the script reads it (New York mini's copy
    does not: hollow==0 is then false; the terrain is built the same either way);
    materials: name -> (type name, r, g, b), each of
    r, g, b a number or ("color", parameter, component) for a GetColor parameter ([TDWF]
    Widestreet: r1,g1,b1 = GetColor("1_Rock", ...) and CreateMaterial("rock", r1, g1, b1));
    colours: GetColor parameter -> its default values; edge: 1 when its tiles run to the
    image's last pixel (while x0 < w), one column and row more than the usual w-1;
    fallbacks: the images its multiplayer form loads when `file` gives no size, in order."""
    text = re.sub(r"--[^\n]*", "", script.decode("utf-8", "replace").replace("\r", ""))
    for a, b in reversed(_unused_functions(text) or []):
        text = text[:a] + text[b:]
    defaults, mats, colors, cvars, rest = {}, {}, {}, {}, []
    lines = text.split("\n")
    if _HM_VERSION.fullmatch(lines[0]):
        lines = lines[1:]  # Teardown's script version line, not Lua
    for line in lines:
        m = _HM_PARAM.match(line)
        if m and _HM_VARS.get(m.group(1)) == (m.group(2), m.group(3)):
            defaults[m.group(3)] = m.group(4) if m.group(2) == "String" else int(m.group(5))
            continue
        m = _HM_COLOR.match(line)
        if m:
            colors[m.group(2)] = [float(x) for x in m.group(3).split(",")[1:]]
            for k, name in enumerate(x.strip() for x in m.group(1).split(",")):
                cvars[name] = (m.group(2), k)
            continue
        m = _HM_MAT.match(line)
        if m and m.group(1) in _HM_MATS:
            # numbers as before (float() of each), names resolved below
            mats[m.group(1)] = (m.group(2), [x.strip() if _LUA_NAME.match(x.strip()) else float(x) for x in m.group(3).split(",")[1:]])
            continue
        rest.append(line)
    body, fallbacks = _hm_canon(" ".join(" ".join(rest).split()))
    if body not in _HM_BODIES or not {"file", "scale", "tilesize"} <= set(defaults) or len(mats) != len(_HM_MATS):
        return None
    if None in defaults.values():
        return None
    out = {}
    for name, (kind, args) in mats.items():
        v = []
        for k, x in enumerate(args):
            if not isinstance(x, str):
                v.append(x)
            elif x not in cvars or (k < 3 and cvars[x][1] >= len(colors[cvars[x][0]])):
                return None  # a variable the script does not set from a colour parameter
            else:
                v.append(("color",) + cvars[x])
        out[name] = (kind, v[0], v[1], v[2])
    return defaults, out, colors, _HM_BODIES.index(body), fallbacks


I3 = [1, 0, 0, 0, 1, 0, 0, 0, 1]
C3 = [1, 0, 0, 0, 0, 1, 0, -1, 0]
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class ConvertError(Exception):
    pass


class Fatal(ConvertError):
    """Budget / limit failures: never downgraded to an omission."""


def _mul(a, b):
    return [a[(i // 3) * 3] * b[i % 3] + a[(i // 3) * 3 + 1] * b[i % 3 + 3] + a[(i // 3) * 3 + 2] * b[i % 3 + 6] for i in range(9)]


def _mv(a, v):
    return [a[i * 3] * v[0] + a[i * 3 + 1] * v[1] + a[i * 3 + 2] * v[2] for i in range(3)]


def _add(a, b):
    return [x + y for x, y in zip(a, b)]


_NUM_PREFIX = re.compile(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?")


def nums(s, n=3, fallback=0.0):
    """Numbers as the game reads them: each space-separated value by its leading numeric part
    (Off The Grid Cabin has size="6 2 1\\" and "1 10\\ 1"), no number = 0, extra values ignored."""
    if s is None:
        return [fallback] * n
    a = []
    for tok in str(s).split():
        m = _NUM_PREFIX.match(tok)
        a.append(float(m.group(0)) if m else 0.0)
    a = (a + [0.0] * n)[:n]  # Teardown reads missing components as 0
    if not all(math.isfinite(x) for x in a):
        raise ConvertError("invalid numeric attribute %r" % s)
    return a


def chunks(dims):
    """The pieces a volume of dims (x, y, z) cells is built in: ((x0, y0, z0), (dx, dy, dz)),
    the whole volume when it has at most LIM_DENSE cells, else pieces of at most CHUNK cells a
    side in z, y, x order (obey_conv.h chunkAt)."""
    if dims[0] * dims[1] * dims[2] <= LIM_DENSE:
        return [((0, 0, 0), tuple(dims))]
    return [((x0, y0, z0), (min(CHUNK, dims[0] - x0), min(CHUNK, dims[1] - y0), min(CHUNK, dims[2] - z0)))
            for z0 in range(0, dims[2], CHUNK) for y0 in range(0, dims[1], CHUNK) for x0 in range(0, dims[0], CHUNK)]


def euler(s):
    """rot="x y z" in degrees, as Teardown's QuatEuler: about Y first, then Z, then X
    ("NASA standard aeroplane"), so R = Ry * Rz * Rx."""
    return euler_deg(*nums(s))


def euler_deg(x, y, z):
    x, y, z = [v * math.pi / 180 for v in (x, y, z)]
    cx, sx, cy, sy, cz, sz = math.cos(x), math.sin(x), math.cos(y), math.sin(y), math.cos(z), math.sin(z)
    return _mul(_mul([cy, 0, sy, 0, 1, 0, -sy, 0, cy], [cz, -sz, 0, sz, cz, 0, 0, 0, 1]), [1, 0, 0, 0, cx, -sx, 0, sx, cx])


def layer_loaded(spec, active=frozenset()):
    """Teardown layers: an entity with layer="a" loads only when layer a is on, one with
    layer="-a" only when it is off. active: the layers the level starts with (StartLevel's
    third argument; none by default). Same rule as obey_conv.h layerLoaded."""
    plain = loaded = False
    for n in (spec or "").split():
        if n.startswith("-"):
            if n[1:] in active:
                return False
        else:
            plain = True
            loaded = loaded or n in active
    return loaded or not plain


def rot_vox(a):
    a = int(float(a))
    i, j = a & 3, (a >> 2) & 3
    if i == j or i > 2 or j > 2:
        raise ConvertError("invalid VOX rotation byte")
    k = 3 - i - j
    m = [0] * 9
    for r, c in enumerate((i, j, k)):
        m[r * 3 + c] = -1 if (a >> (4 + r)) & 1 else 1
    return m


# ---------------------------------------------------------------- sources
class Source:
    """Read-only view of a Workshop mod (folder or zip) with case-insensitive lookup.
    strip_top: a mod inside one top folder is rooted there (PC game data packs keep it)."""

    def __init__(self, path, strip_top=True):
        self.entries = {}
        self.read_total = 0
        self.zip = None
        self.root = None
        self.data = None       # DataPacks: Teardown's own files for BUILT-IN/ paths
        self.data_used = set()  # BUILT-IN/ names found in them
        if os.path.isdir(path):
            self.root = path
            for r, dirs, files in os.walk(path):
                for f in files:
                    full = os.path.join(r, f)
                    if os.path.islink(full) and not os.path.realpath(full).startswith(os.path.realpath(path)):
                        continue
                    rel = os.path.relpath(full, path).replace(os.sep, "/")
                    self.entries[rel.lower()] = (rel, full)
        elif os.path.isfile(path) and zipfile.is_zipfile(path):
            if os.path.getsize(path) > LIM_ZIP:
                raise ConvertError("ZIP exceeds 512 MiB")
            self.zip = zipfile.ZipFile(path)
            for zi in self.zip.infolist():
                if zi.filename.endswith("/"):
                    continue
                name = self.clean(zi.filename)
                if zi.flag_bits & 1:
                    raise ConvertError("encrypted ZIP entries are not supported: %s" % name)
                if zi.file_size > LIM_ENTRY:
                    raise ConvertError("ZIP entry %s is over 128 MiB" % name)
                if name.lower() in self.entries:
                    raise ConvertError("ambiguous duplicate archive path: %s" % name)
                self.entries[name.lower()] = (name, zi)
        else:
            raise ConvertError("%s is neither a folder nor a ZIP file" % path)
        self.top_folder = self._strip_top_folder() if strip_top else None

    def _strip_top_folder(self):
        """Workshop ZIPs usually hold the mod inside one folder (Russian Town: "Russian Town 5
        PLUS (EARLY ACCESS)/main.xml"). When nothing sits at the top level but that folder,
        it becomes the mod root, so MOD/ paths and main.xml resolve as in the game."""
        tops = {k.split("/", 1)[0] for k in self.entries}
        if len(tops) != 1 or any("/" not in k for k in self.entries):
            return None
        top = next(iter(tops)) + "/"
        n = len(top)
        name = next(iter(self.entries.values()))[0][:n - 1]  # original spelling
        self.entries = {k[n:]: (v[0][n:], v[1]) for k, v in self.entries.items()}
        return name

    @staticmethod
    def clean(s):
        s = s.replace("\\", "/")
        if s.startswith("/") or re.match(r"^[A-Za-z]:", s) or ".." in s.split("/") or "\0" in s:
            raise ConvertError("unsafe path %r" % s)
        return "/".join(x for x in s.split("/") if x and x != ".")

    def has(self, name):
        return name.lower() in self.entries or (self.data is not None and name in self.data.found)

    def size(self, name):
        """Uncompressed size of an entry (no read, no read budget)."""
        e = self.entries.get(name.lower())
        if e is None and self.data is not None and name in self.data.found:
            pack, e = self.data.found[name]
            return e[1].file_size if pack.zip is not None else os.path.getsize(e[1])
        e = self.entries[name.lower()]
        return e[1].file_size if self.zip is not None else os.path.getsize(e[1])

    def read(self, name):
        e = self.entries.get(name.lower())
        src = self
        if not e and self.data is not None and name in self.data.found:
            src, e = self.data.found[name]  # counted against this build's read budget
        if not e:
            raise ConvertError("missing file %s" % name)
        if src.zip is not None:
            data = src.zip.read(e[1])
        else:
            if os.path.getsize(e[1]) > LIM_ENTRY:
                raise ConvertError("%s is over 128 MiB" % name)
            with open(e[1], "rb") as fh:
                data = fh.read()
        self.read_total += len(data)
        if self.read_total > LIM_TOTAL_READ:
            raise Fatal("read budget of 768 MiB exceeded")
        return data

    def builtin(self, rest):
        """BUILT-IN/<rest>: Teardown's own file from the player's data packs, or None."""
        if self.data is None:
            return None
        try:
            rest = self.clean(rest)
        except ConvertError:
            return None
        name = "BUILT-IN/" + rest
        if name not in self.data.found:
            hit = self.data.find(rest)
            if hit is None:
                return None
            self.data.found[name] = hit
        self.data_used.add(name)
        return name

    def resolve(self, ref, context, level_dir, mod_dir):
        if not ref:
            raise ConvertError("missing file reference")
        # Teardown's own files: only the player's imported data has them (obey_conv.h resolveRef)
        if ref[:9].isascii() and ref[:9].upper() == "BUILT-IN/":
            name = self.builtin(ref[9:])
            if name:
                return name
            raise ConvertError("missing asset (probably desktop game data): %s" % ref)
        if ref.startswith("LEVEL/"):
            prefix, ref = level_dir, ref[6:]
        elif ref.startswith("MOD/"):
            prefix, ref = mod_dir, ref[4:]
        else:
            prefix = context[:context.rfind("/") + 1]
            if prefix[:9] == "BUILT-IN/":
                # in a file of Teardown's own data: next to it, then from the data root
                name = self.builtin(prefix[9:] + ref) or self.builtin(ref)
                if name:
                    return name
                raise ConvertError("missing asset (probably desktop game data): %s" % ref)
        for cand in (prefix + ref, mod_dir + ref):
            try:
                c = self.clean(cand)
            except ConvertError:
                continue
            if c.lower() in self.entries:
                return self.entries[c.lower()][0]
        raise ConvertError("missing asset (probably desktop game data): %s" % ref)


# Teardown's data folder holds vox/, brush/, prefab/ and voxscript/ (BUILT-IN/vox/... is
# data/vox/...). A data pack is a ZIP of some of them, the folders at its top or under up to
# two folders (data/, Teardown/data/).
DATA_DIRS = ("vox/", "brush/", "prefab/", "voxscript/")
LIM_DATA_PACKS = 8


def data_root(keys):
    """The folder of a data pack holding its data folders ('' at the top), or None: the
    shallowest, then the first in byte order (obey_zip.h dataRoot)."""
    best = None
    for k in keys:
        parts = k.split("/")
        for depth in range(min(3, len(parts) - 1)):
            if parts[depth] + "/" in DATA_DIRS:
                root = "".join(p + "/" for p in parts[:depth])
                cand = (depth, root.encode("utf-8"))
                if best is None or cand < best:
                    best = cand
                break
    return None if best is None else best[1].decode("utf-8")


class DataPacks:
    """The player's imported PC game data (ZIPs or folders): BUILT-IN/<path> is <root><path>
    in the first pack holding it (obey_zip.h DataPacks)."""

    def __init__(self, paths):
        if len(paths) > LIM_DATA_PACKS:
            raise ConvertError("more than %d PC game data files" % LIM_DATA_PACKS)
        self.packs, self.found = [], {}
        for p in paths:
            s = Source(p, strip_top=False)
            root = data_root(s.entries)
            if root is None:
                raise ConvertError("%s holds no PC game data folder (vox, brush, prefab or voxscript)" % os.path.basename(p))
            self.packs.append((s, root))

    def find(self, rest):
        for s, root in self.packs:
            e = s.entries.get((root + rest).lower())
            if e is not None:
                return s, e
        return None


# ---------------------------------------------------------------- VOX
class Vox:
    pass


def parse_vox(a):
    import numpy as np
    if a[:4] != b"VOX ":
        raise ConvertError("not a MagicaVoxel file")
    v = Vox()
    v.models, v.nodes, v.layers, v.mats, v.rgba, v.warnings = [], {}, {}, {}, None, []
    dims = None
    imap = None
    p = 8
    n_total = len(a)

    def rd(data):
        pos = [0]

        def i():
            if pos[0] + 4 > len(data):
                raise ConvertError("truncated VOX data")
            x = struct.unpack_from("<i", data, pos[0])[0]
            pos[0] += 4
            return x

        def s():
            n = i()
            if n < 0 or n > MIB or pos[0] + n > len(data):
                raise ConvertError("invalid VOX string")
            r = data[pos[0]:pos[0] + n].decode("utf-8", "replace")
            pos[0] += n
            return r

        def d():
            n = i()
            if n < 0 or n > 4096:
                raise ConvertError("invalid VOX dictionary")
            o = {}
            for _ in range(n):
                k = s()
                o[k] = s()
            return o
        return i, s, d

    while p < n_total:
        if p + 12 > n_total:
            raise ConvertError("truncated VOX chunk")
        t = a[p:p + 4].decode("latin-1")
        n, kids = struct.unpack_from("<II", a, p + 4)
        if p + 12 + n + kids > n_total:
            raise ConvertError("VOX chunk outside file")
        data = a[p + 12:p + 12 + n]
        p += 12 + n
        i, s, d = rd(data)
        if t == "SIZE":
            dims = [i(), i(), i()]
            if any(x < 1 or x > 256 for x in dims):
                raise ConvertError("unsupported VOX model dimensions")
        elif t == "XYZI":
            count = i()
            if dims is None or count < 0 or 4 + count * 4 != n:
                raise ConvertError("invalid XYZI chunk")
            pts = np.frombuffer(data, dtype=np.uint8, count=count * 4, offset=4).reshape(-1, 4)
            if count and (np.any(pts[:, 0] >= dims[0]) or np.any(pts[:, 1] >= dims[1]) or np.any(pts[:, 2] >= dims[2]) or np.any(pts[:, 3] == 0)):
                raise ConvertError("invalid voxel coordinate or colour index")
            v.models.append({"dims": list(dims), "points": pts})
        elif t == "RGBA":
            # 1,020 bytes: 255 colours for palette indices 1..255, the unused last entry left
            # out by some exporters ([TDWF] Widestreet); Teardown loads them
            if n not in (1020, 1024):
                raise ConvertError("invalid RGBA chunk")
            v.rgba = np.frombuffer(bytes(data) + bytes(1024 - n), dtype=np.uint8).reshape(256, 4)
        elif t == "MATL":
            mid = i()
            v.mats[mid] = d()
        elif t == "IMAP":
            imap = bytes(data) if n == 256 else None
        elif t == "LAYR":
            lid = i()
            v.layers[lid] = d()
        elif t == "nTRN":
            nid, attr, child = i(), d(), 0
            child = i()
            i()
            layer = i()
            nf = i()
            if nf < 1 or nf > 4096:
                raise ConvertError("invalid VOX frame count")
            frames = [d() for _ in range(nf)]
            v.nodes[nid] = {"type": "trn", "attr": attr, "child": child, "layer": layer, "frames": frames}
            if nf > 1 and "VOX animation frozen at first frame" not in v.warnings:
                v.warnings.append("VOX animation frozen at first frame")
        elif t == "nGRP":
            nid, attr, k = i(), d(), 0
            k = i()
            if k < 0 or k > 100000:
                raise ConvertError("invalid VOX group")
            v.nodes[nid] = {"type": "grp", "attr": attr, "children": [i() for _ in range(k)]}
        elif t == "nSHP":
            nid, attr = i(), d()
            k = i()
            if k < 0 or k > 100000:
                raise ConvertError("invalid VOX shape node")
            models = []
            for _ in range(k):
                mi = i()
                models.append({"id": mi, "attr": d()})
            v.nodes[nid] = {"type": "shp", "attr": attr, "models": models}
    if not v.models or v.rgba is None:
        raise ConvertError("VOX file needs models and an explicit RGBA palette")
    display_order(v, imap)
    return v


def display_order(v, imap):
    """MagicaVoxel's IMAP chunk: palette slot s (1-255, as shown in its palette grid) holds
    colour index imap[s - 1]. Teardown reads a colour's material row (glass 1-8, ...) and the
    hole slot 255 from that slot, not from the stored index (Teardown's own tree3.vox keeps
    its leaves at indices 1-8 and shows them in the foliage rows). Voxels, colours and MATL
    entries are renumbered into slot order. Only a permutation that keeps index 0 last counts
    (every IMAP in the test maps and the PC game's data); anything else keeps the file order."""
    import numpy as np
    if imap is None or imap[255] != 0 or len(set(imap)) != 256 or all(imap[s] == s + 1 for s in range(255)):
        return
    slot = np.zeros(256, dtype=np.uint8)
    for s in range(255):
        slot[imap[s]] = s + 1
    for m in v.models:
        pts = m["points"].copy()
        pts[:, 3] = slot[pts[:, 3]]
        m["points"] = pts
    rgba = v.rgba.copy()
    for s in range(255):
        rgba[s] = v.rgba[imap[s] - 1]
    v.rgba = rgba
    v.mats = {s + 1: v.mats[imap[s]] for s in range(255) if imap[s] in v.mats}


def vox_instances(v, name):
    out = []
    steps = [0]

    def walk(nid, R, t, path, strip=False):
        steps[0] += 1
        if steps[0] > 100000 or nid in path or len(path) > 128:
            raise ConvertError("cyclic or oversized VOX graph")
        n = v.nodes.get(nid)
        if n is None:
            raise ConvertError("missing VOX graph node")
        if n["attr"].get("_hidden") == "1":
            return
        if n["type"] == "trn" and v.layers.get(n["layer"], {}).get("_hidden") == "1":
            return
        path = path | {nid}
        if n["type"] == "trn":
            f = n["frames"][0]
            r = rot_vox(f["_r"]) if f.get("_r") else I3
            tt = [0, 0, 0] if strip else nums(f.get("_t"))
            walk(n["child"], _mul(R, r), _add(t, _mv(R, tt)), path)
        elif n["type"] == "grp":
            for c in n["children"]:
                walk(c, R, t, path)
        else:
            m = n["models"][0] if n["models"] else None
            if not m or m["id"] >= len(v.models):
                raise ConvertError("invalid VOX model reference")
            out.append({"model": m["id"], "R": R, "t": t})

    if name:
        matches = [i for i, n in v.nodes.items() if n["attr"].get("_name") == name]
        if not matches:
            raise ConvertError("named VOX object not found: %s" % name)
        if len(matches) > 1:
            raise ConvertError("ambiguous named VOX object: %s" % name)
        walk(matches[0], I3, [0, 0, 0], frozenset(), True)
    elif v.nodes:
        ref = set()
        for n in v.nodes.values():
            if "child" in n:
                ref.add(n["child"])
            for c in n.get("children", []):
                ref.add(c)
        roots = [i for i in v.nodes if i not in ref]
        if len(roots) != 1:
            raise ConvertError("ambiguous VOX graph root")
        walk(roots[0], I3, [0, 0, 0], frozenset())
    elif len(v.models) == 1:
        out.append({"model": 0, "R": I3, "t": [0, 0, 0]})
    else:
        raise ConvertError("multiple VOX models without a scene graph")
    return out


def oriented(model, ins):
    M = _mul(C3, ins["R"])
    axes = []
    for r in range(3):
        c = [c for c in range(3) if abs(M[r * 3 + c]) == 1]
        if not c:
            raise ConvertError("VOX rotation is not axis aligned")
        axes.append(c[0])
    sign = [M[r * 3 + axes[r]] for r in range(3)]
    dims = [model["dims"][a] for a in axes]
    center = _mv(C3, ins["t"])
    corner = [center[i] - (dims[i] // 2 if sign[i] > 0 else -(-dims[i] // 2)) for i in range(3)]
    return {"axes": axes, "sign": sign, "dims": dims, "corner": corner}


def vox_extent(model, o):
    """The lowest and highest voxel of a model in its oriented frame, as vox_geometry places
    them: ([x, y, z], [x, y, z]), or None for an empty model."""
    import numpy as np
    pts = model["points"]
    if not len(pts):
        return None
    lo, hi = [], []
    for i in range(3):
        col = pts[:, o["axes"][i]].astype(np.int64)
        c = col if o["sign"][i] > 0 else o["dims"][i] - 1 - col
        lo.append(int(c.min()))
        hi.append(int(c.max()))
    return lo, hi


def vox_geometry(model, o, step):
    """Dense (dz,dy,dx) grid for one oriented model; first non-empty source voxel wins per cell."""
    import numpy as np
    pts = model["points"]
    if not len(pts):
        return None
    c = []
    for i in range(3):
        col = pts[:, o["axes"][i]].astype(np.int64)
        c.append(col if o["sign"][i] > 0 else o["dims"][i] - 1 - col)
    mn = [int(x.min()) for x in c]
    mx = [int(x.max()) for x in c]
    dims = [-(-(mx[i] - mn[i] + 1) // step) for i in range(3)]
    if dims[0] * dims[1] * dims[2] > LIM_DENSE:
        raise Fatal("individual voxel grid exceeds 24 MiB")
    dense = np.zeros((dims[2], dims[1], dims[0]), dtype=np.uint8)
    xs, ys, zs = [(c[i] - mn[i]) // step for i in range(3)]
    lin = xs + dims[0] * (ys + dims[1] * zs)
    uniq, first = np.unique(lin, return_index=True)  # first source voxel in a cell wins
    dense.reshape(-1)[uniq] = pts[first, 3]
    return {"dense": dense, "dims": dims, "offset": mn}


# Teardown picks a voxel's physical material from its palette index (rows of 8;
# TTFH/Teardown-Converter src/vox_writer.cpp), with the engine's material numbers
# (src/scene.h: 1 glass, 2 wood, 3 masonry, 4 plaster, 5 metal, 6 heavy metal,
# 7 rock, 8 dirt, 9 foliage, 10 plastic, 11 hard metal, 12 hard masonry, 13 ice,
# 14 unphysical). Reserved rows keep plaster, as format 1 always did.
TD_MATERIAL_ROWS = ((1, 8, 1), (9, 24, 9), (25, 40, 8), (41, 56, 7), (57, 72, 2), (73, 104, 3), (105, 120, 4),
                    (121, 136, 5), (137, 152, 6), (153, 168, 10), (169, 176, 11), (177, 184, 12), (185, 192, 13),
                    (225, 240, 14))


GROUND_CRUST_M = 2.0  # ground thickness under the heightmap surface
# Loose objects (sort_loose): (bounding volume m^3, longest side m). The built-in
# Test map's loose props are mostly under 10 m^3; its biggest loose bodies are
# vehicles of up to ~140 m^3 and 12 m.
LOOSE_PROP = (10.0, 4.5)
LOOSE_VEHICLE = (160.0, 13.0)
LOOSE_OVERLAP_PROP = 0.02     # share of an object's voxels inside other solid voxels
LOOSE_OVERLAP_VEHICLE = 0.06  # wheels and bumpers often sit a little in the road
LOOSE_POINTS = 20000          # voxels sampled per object for the checks
LOOSE_GROUND_Y = -1e9         # no height counts as ground by itself
# Settling (settle_objects): on desktop, an object placed a little above the ground
# falls onto it as the map starts. Here objects start asleep, so the converter
# lowers each one onto what is under it, at most this far (hanging lamps and
# signs are higher than that above anything and stay where they are).
SETTLE_MAX_M = 1.2
SETTLE_STEP_M = 0.02
SEAT_M = 0.15  # seat_loose: how far a loose object may move to rest on the rebuilt world


def td_material(i):
    for lo, hi, mt in TD_MATERIAL_ROWS:
        if lo <= i <= hi:
            return mt
    return 4


def rgba_palette(v):
    """Palette bytes like the v0.2 converter's makePalette."""
    pal = bytearray(S.template_palette())
    for i in range(1, 256):
        m = v.mats.get(i, {})
        mt = m.get("_type")
        alpha = 1.0
        em = 0.0
        try:
            if mt == "_glass":
                alpha = max(0.15, min(0.8, 1 - float(m.get("_alpha", 0.5))))
            if mt == "_emit":
                em = min(8.0, float(m.get("_emit", 1)) * max(1.0, float(m.get("_flux", 1))))
        except ValueError:
            pass
        r, g, b = [float(x) / 255 for x in v.rgba[i - 1][:3]]
        mtype = td_material(i)
        if mtype == 1 and mt != "_glass":
            alpha = 0.5  # Teardown window glass
        pal[i * 34:(i + 1) * 34] = S.make_material((r, g, b), alpha, em, mtype)
    pal[0:34] = bytes(34)
    return pal


class PShape:
    """A shape under construction: dense numpy grid (dz,dy,dx) plus placement."""
    __slots__ = ("pos", "R", "dims", "dense", "pi", "scale", "ground", "floor", "body", "unbreakable", "density", "scope", "collide")

    def __init__(self, pos, R, dense, pi, scale, ground=False, floor=False, body=0, unbreakable=False, density=1.0, collide=True):
        self.pos, self.R, self.dense, self.pi, self.scale = pos, R, dense, pi, scale
        self.collide = collide  # Teardown's collide="false": not physical (shape flags without 0x10)
        self.dims = (dense.shape[2], dense.shape[1], dense.shape[0])
        self.ground, self.floor = ground, floor
        self.body, self.unbreakable = body, unbreakable
        self.density = density
        self.scope = 0  # hole scope (Converter.carve_holes)


def xml_density(e):
    """A shape's density attribute (mass per voxel, 1 by default): the engine multiplies
    the shape header's float at +33 into its body's mass. Not a positive number: 1."""
    d = nums(e.get("density"), 1, 1.0)[0]
    return d if d > 0 else 1.0


def _xml_name_start(c):
    o = ord(c)
    return (c in ":_" or "A" <= c <= "Z" or "a" <= c <= "z" or 0xC0 <= o <= 0xD6 or 0xD8 <= o <= 0xF6 or 0xF8 <= o <= 0x2FF
            or 0x370 <= o <= 0x37D or 0x37F <= o <= 0x1FFF or 0x200C <= o <= 0x200D or 0x2070 <= o <= 0x218F
            or 0x2C00 <= o <= 0x2FEF or 0x3001 <= o <= 0xD7FF or 0xF900 <= o <= 0xFDCF or 0xFDF0 <= o <= 0xFFFD
            or 0x10000 <= o <= 0xEFFFF)


def _xml_name_char(c):
    o = ord(c)
    return _xml_name_start(c) or c in "-." or "0" <= c <= "9" or o == 0xB7 or 0x300 <= o <= 0x36F or 0x203F <= o <= 0x2040


_XML_TAG_NAME = re.compile(r"[^\s/>]*")
_XML_ATTR_NAME = re.compile(r"[^\s=/>]+")
_XML_WS = re.compile(r"[ \t\r\n]*")
# the same number of UTF-8 bytes as the character it stands for, so expat's positions hold
_XML_SWAP = {1: "_", 2: "\u00c0", 3: "\u2070"}


def _swap_attr_starts(text):
    """Teardown reads attribute names that start with a digit, '-' or '.' (its editor writes
    voxscript colour parameters as 2_Dirt="0.48 0.44 0.36"); expat refuses them. Each such
    first character is swapped for a name-start character, and the original names come back
    after parsing (obey_xml.h accepts them directly). Returns (text, {start tag number in
    document order: [(swapped name, name)]})."""
    chars, marks, i, n, tag = None, {}, 0, len(text), 0
    while True:
        j = text.find("<", i)
        if j < 0 or j + 1 >= n:
            break
        end = {"<!--": "-->", "<![CDATA[": "]]>", "<?": "?>"}
        skip = next((v for k, v in end.items() if text.startswith(k, j)), ">" if text[j + 1] in "/!" else None)
        if skip:
            k = text.find(skip, j + 2)
            if k < 0:
                break
            i = k + len(skip)
            continue
        p = _XML_TAG_NAME.match(text, j + 1).end()
        while True:
            p = _XML_WS.match(text, p).end()
            if p >= n or text[p] == ">" or text.startswith("/>", p):
                break
            m = _XML_ATTR_NAME.match(text, p)
            if not m:
                break
            a = m.group(0)
            if not _xml_name_start(a[0]) and _xml_name_char(a[0]):
                s = _XML_SWAP[len(a[0].encode("utf-8"))]
                chars = chars or list(text)
                chars[p] = s
                marks.setdefault(tag, []).append((s + a[1:], a))
            p = _XML_WS.match(text, m.end()).end()
            if p >= n or text[p] != "=":
                break
            p = _XML_WS.match(text, p + 1).end()
            if p >= n or text[p] not in "\"'":
                break
            k = text.find(text[p], p + 1)
            if k < 0:
                break
            p = k + 1
        tag += 1
        i = p
    return ("".join(chars) if chars else text), marks


def parse_xml_bytes(raw, issues=None, name=""):
    import xml.etree.ElementTree as ET
    text = raw.decode("utf-8", "replace")
    if re.search(r"<!DOCTYPE|<!ENTITY", text, re.I):
        raise ConvertError("DTD/entity declarations are not supported in %s" % name)
    replaced = "\ufffd" in text
    text = re.sub(r"^\s*<\?xml[^>]*\?>", "", text)
    text, marks = _swap_attr_starts(text)
    parser = ET.XMLParser(encoding="utf-8")
    try:
        parser.feed(text.encode("utf-8"))
        root = parser.close()
    except ET.ParseError as e:
        raise ConvertError("invalid XML in %s: %s" % (name, e))
    if marks:
        for k, el in enumerate(root.iter()):
            back = dict(marks.get(k, ()))
            if back:
                el.attrib = {back.get(key, key): v for key, v in el.attrib.items()}
    return root, replaced


def obey_heightmap_image(raw, ref):
    """Obey mode: a heightmap image as the phone builder reads it (native/obey_build.h:
    heightmapImage). Only PNGs of up to 8 bits per channel, which its decoder and Pillow
    both read; anything else, and any decoding error, is a ConvertError (the terrain is
    omitted) instead of whatever Pillow would have done. Returns (w, h, RGBA pixels)."""
    import numpy as np
    from PIL import Image
    if raw[:8] != PNG_SIGNATURE:
        raise ConvertError("heightmap %s is not a PNG image" % ref)
    if len(raw) < 33 or raw[12:16] != b"IHDR" or struct.unpack(">I", raw[8:12])[0] != 13:
        raise ConvertError("heightmap %s: unreadable PNG image" % ref)
    w, h = struct.unpack(">II", raw[16:24])
    if raw[24] == 16:
        raise ConvertError("heightmap %s is a 16-bit PNG: only 8-bit and lower PNGs are supported" % ref)
    if w < 2 or h < 2 or w * h > 32 * 1024 ** 2:
        raise Fatal("heightmap dimensions exceed limit")
    try:
        im = Image.open(io.BytesIO(raw))
        if im.format != "PNG" or im.size != (w, h):
            raise ValueError("not the PNG its header describes")
        pix = np.asarray(im.convert("RGBA"))
    except Exception:  # Pillow raises OSError, SyntaxError, ValueError, zlib.error ...
        raise ConvertError("heightmap %s: unreadable PNG image" % ref)
    return w, h, pix


# ---------------------------------------------------------------- built-in voxscripts
# Teardown's own voxscripts walls.lua, floor.lua, roof.lua and foundation.lua (PC Teardown's
# data/voxscript, used as BUILT-IN/voxscript/NAME.lua) ship only with the PC game. Each is
# redrawn here call for call from the version the user supplied (sha256 of its text below); no
# Lua runs. Rules the voxscript API page (teardowngame.com/modding/voxscript.html) leaves open,
# taken from the scripts: Box ends are exclusive and a box whose end is not past its start draws
# nothing; a brush draws its empty voxels as empty; brush voxels repeat from the shape's origin,
# or from each box's corner for a brush made with local = true; TranslateBrush and FlipBrush act
# in the brush's own frame in call order (only then is roof.lua's second gable the first one
# mirrored). Same as obey_conv.h builtinVoxscript.
BUILTIN_VOXSCRIPTS = {
    "walls": "052e52899418ea83914dae39ec4a0354f13acb496082110cd38bfc689ef9bdcc",
    "floor": "ef8175460629de47b3b7c9f778c523f25b81ba3b87ab872c0b49857ddb697f81",
    "roof": "427ec75a926629ffe66e91de3760ddb24b10fddfbd82e652c41e09a86bc199b8",
    "foundation": "1d75a2096ea683dfb23fb8659c90cbbab155d1136d66f40050ec7f390fcd5468",
}


def builtin_voxscript(ref):
    """walls, floor, roof or foundation for BUILT-IN/voxscript/NAME.lua (any case), else None."""
    if not ref or not ref.isascii():
        return None
    low = ref.lower()
    for name in BUILTIN_VOXSCRIPTS:
        if low == "built-in/voxscript/%s.lua" % name:
            return name
    return None


def brush_grid(model, o):
    """A brush's voxels over its whole model size, oriented like a placed .vox: (z, y, x)."""
    import numpy as np
    dims = o["dims"]
    if min(dims) < 1 or dims[0] * dims[1] * dims[2] > LIM_DENSE:
        raise ConvertError("brush size is not supported")
    grid = np.zeros((dims[2], dims[1], dims[0]), dtype=np.uint8)
    pts = model["points"]
    if len(pts):
        c = []
        for i in range(3):
            col = pts[:, o["axes"][i]].astype(np.int64)
            c.append(col if o["sign"][i] > 0 else dims[i] - 1 - col)
            if int(c[i].min()) < 0 or int(c[i].max()) >= dims[i]:
                raise ConvertError("brush voxel outside its model")
        lin = c[0] + dims[0] * (c[1] + dims[1] * c[2])
        uniq, first = np.unique(lin, return_index=True)  # the first voxel at a place wins
        grid.reshape(-1)[uniq] = pts[first, 3]
    return grid


class VoxScript:
    """The voxscript calls the built-in building scripts make, recorded as boxes per shape and
    drawn by finish()."""

    def __init__(self, cv, el, ctx, ld, md):
        self.cv, self.ctx, self.ld, self.md = cv, ctx, ld, md
        par = next((c for c in el if c.tag == "parameters"), None)
        self.par = dict(par.attrib) if par is not None else {}
        self.shapes = []   # [(x, y, z), (rx, ry, rz), boxes]
        self.cur = None    # current material; None draws empty voxels (Material(0))
        self.slots = {}    # material -> palette slot, brush -> slot of each of its colours
        self.entries = []  # palette entries of slots 1, 2, ...
        self.boxes = 0

    def get_int(self, name, *defaults):
        s = self.par.get(name)
        if s is None:
            return list(defaults)
        given, vals = len(str(s).split()), nums(s, len(defaults))
        if any(abs(v) > 1e6 for v in vals):
            raise ConvertError("voxscript parameter %s is out of range" % name)
        return [int(vals[i]) if i < given else d for i, d in enumerate(defaults)]

    def get_string(self, name, default):
        s = self.par.get(name)
        return default if s is None else s

    def get_bool(self, name, default):
        s = self.par.get(name)
        return default if s is None else s in ("true", "1")

    def create_material(self, kind, r, g, b):
        return {"mat": (TD_MATERIAL_NAMES.get(kind, 4),) + tuple(min(1.0, max(0.0, x)) for x in (r, g, b))}

    def create_brush(self, path, local=False):
        """A brush; one whose file cannot be used draws nothing and has size 0 0 0."""
        import numpy as np
        b = {"local": local, "s": [1, 1, 1], "d": [0, 0, 0], "dims": (0, 0, 0), "grid": None}
        file, obj = path, None
        k = path.rfind(":")
        if k >= 0 and "/" not in path[k + 1:]:
            file, obj = path[:k], path[k + 1:] or None
        try:
            name = self.cv.src.resolve(file, self.ctx, self.ld, self.md)
            v = self.cv.vox_source(name)
            ii = vox_instances(v, obj)
            if len(ii) != 1:
                raise ConvertError("multi-model brush is not supported")
            model = v.models[ii[0]["model"]]
            o = oriented(model, ii[0])
            b["grid"] = brush_grid(model, o)
        except Fatal:
            raise
        except ConvertError as err:
            self.cv.issue("omitted", "<voxscript>: brush left out: %s" % err)
            return b
        b["dims"] = tuple(o["dims"])
        b["key"] = (name, obj or "")
        b["pi"] = v.pi
        b["used"] = [int(i) for i in np.unique(b["grid"]) if 0 < i < HOLE_INDEX]
        return b

    def flip_brush(self, b, axes):
        for i, a in enumerate("xyz"):
            if a in axes:
                b["s"][i], b["d"][i] = -b["s"][i], b["d"][i] - b["s"][i]

    def translate_brush(self, b, x, y, z):
        for i, v in enumerate((x, y, z)):
            b["d"][i] += b["s"][i] * v

    def brush_size(self, b):
        return b["dims"]

    def material(self, m):
        self.cur = m

    def vox(self, x, y, z, rx=0, ry=0, rz=0):
        self.shapes.append(((x, y, z), (rx, ry, rz), []))

    def new_slot(self, entry):
        if len(self.entries) >= HOLE_INDEX - 1:
            raise ConvertError("voxscript draws with more than 254 colours")
        self.entries.append(bytes(entry))
        return len(self.entries)

    def box(self, x0, y0, z0, x1, y1, z1):
        import numpy as np
        if not self.shapes:
            raise ConvertError("voxscript Box before Vox")
        self.boxes += 1
        if self.boxes > LIM_VS_OPS:
            raise ConvertError("voxscript draws too many boxes")
        m = self.cur
        if x1 <= x0 or y1 <= y0 or z1 <= z0 or (m is not None and "dims" in m and m["grid"] is None):
            return
        if m is None:
            fill = None
        elif "mat" in m:
            if m["mat"] not in self.slots:
                mt = m["mat"][0]
                self.slots[m["mat"]] = self.new_slot(S.make_material(m["mat"][1:], 0.5 if mt == 1 else 1.0, 0.0, mt))
            fill = self.slots[m["mat"]]
        else:
            if m["key"] not in self.slots:
                lut = np.zeros(256, dtype=np.uint8)
                lut[HOLE_INDEX] = HOLE_INDEX
                pal = self.cv.palettes[m["pi"]]
                for i in m["used"]:
                    lut[i] = self.new_slot(pal[i * 34:(i + 1) * 34])
                self.slots[m["key"]] = lut
            fill = (self.slots[m["key"]], m["grid"], m["dims"], m["local"], tuple(m["s"]), tuple(m["d"]))
        self.shapes[-1][2].append((x0, y0, z0, x1, y1, z1, fill))

    def finish(self, R, t):
        """Draws each shape's boxes, crops it to its voxels and adds it to the scene."""
        import numpy as np
        cv, step, pi = self.cv, self.cv.step, None
        cell = step * 0.1
        for (vx, vy, vz), (rx, ry, rz), boxes in self.shapes:
            if not boxes:
                continue
            lo = [min(b[i] for b in boxes) for i in range(3)]
            dims = [max(b[3 + i] for b in boxes) - lo[i] for i in range(3)]
            vol = dims[0] * dims[1] * dims[2]
            if vol > LIM_VS_SHAPE:
                raise ConvertError("voxscript shape is too large")
            cv.big_work(vol, "voxscript shape")
            dense = np.zeros((dims[2], dims[1], dims[0]), dtype=np.uint8)
            for x0, y0, z0, x1, y1, z1, fill in boxes:
                sl = (slice(z0 - lo[2], z1 - lo[2]), slice(y0 - lo[1], y1 - lo[1]), slice(x0 - lo[0], x1 - lo[0]))
                if fill is None or isinstance(fill, int):
                    dense[sl] = fill or 0
                    continue
                lut, grid, bd, local, s, d = fill
                org = (x0, y0, z0) if local else (0, 0, 0)
                ix = [np.mod(s[i] * (np.arange(a, b, dtype=np.int64) - org[i] - d[i]), bd[i])
                      for i, (a, b) in enumerate(((x0, x1), (y0, y1), (z0, z1)))]
                dense[sl] = lut[grid[ix[2][:, None, None], ix[1][None, :, None], ix[0][None, None, :]]]
            if not dense.any():
                continue
            zs = np.flatnonzero(dense.any(axis=(1, 2)))
            ys = np.flatnonzero(dense.any(axis=(0, 2)))
            xs = np.flatnonzero(dense.any(axis=(0, 1)))
            dense = dense[zs[0]:zs[-1] + 1, ys[0]:ys[-1] + 1, xs[0]:xs[-1] + 1]
            corner = [lo[0] + int(xs[0]), lo[1] + int(ys[0]), lo[2] + int(zs[0])]
            if step > 1:  # the first voxel of a cell, in z, y, x order, wins (as vox_geometry)
                pz, py, px = np.nonzero(dense)
                dd = [-(-dense.shape[2 - i] // step) for i in range(3)]
                lin = px // step + dd[0] * (py // step + dd[1] * (pz // step))
                uniq, first = np.unique(lin, return_index=True)
                out = np.zeros((dd[2], dd[1], dd[0]), dtype=np.uint8)
                out.reshape(-1)[uniq] = dense[pz[first], py[first], px[first]]
                dense = out
            if pi is None:
                pal = bytearray(S.template_palette())
                for k, entry in enumerate(self.entries, 1):
                    pal[k * 34:(k + 1) * 34] = entry
                pi = cv.pal_shared.get(bytes(pal))
                if pi is None:
                    if len(cv.palettes) >= LIM_PALETTES:
                        raise Fatal("palette limit of %d exceeded" % LIM_PALETTES)
                    pi = len(cv.palettes)
                    cv.palettes.append(pal)
                    cv.pal_shared[bytes(pal)] = pi
            Rs = _mul(R, euler_deg(rx, ry, rz))
            origin = _add(t, _mv(R, [vx * 0.1, vy * 0.1, vz * 0.1]))
            pos = _add(origin, _mv(Rs, [corner[0] * 0.1, corner[1] * 0.1, corner[2] * 0.1]))
            for o, d in chunks(dense.shape[::-1]):
                at = pos if o == (0, 0, 0) else _add(pos, _mv(Rs, [o[0] * cell, o[1] * cell, o[2] * cell]))
                part = np.ascontiguousarray(dense[o[2]:o[2] + d[2], o[1]:o[1] + d[1], o[0]:o[0] + d[0]])
                cv.push_vox(part, at, Rs, pi, cell)


def vs_walls(vs):
    sx, sy, sz = vs.get_int("size", 100, 30, 100)
    wall = vs.get_string("type", "BUILT-IN/brush/outerwall/brick.vox")
    corner = vs.get_string("corner", "")
    outside = vs.get_string("outside", "")
    inside = vs.get_string("inside", "")
    outside_offset, = vs.get_int("outsideOffset", 1)
    inside_offset, = vs.get_int("insideOffset", 1)
    ti, to = vs.get_int("thickness", 0, 0)
    wall_mat = vs.create_brush(wall)
    thickness = vs.brush_size(wall_mat)[2]
    corner1 = corner2 = None
    if corner != "":
        corner1 = vs.create_brush(corner, True)
        corner2 = vs.create_brush(corner, True)
        vs.flip_brush(corner2, "x")
    outside_mat = outside_t = None
    if outside != "":
        outside_mat = vs.create_brush(outside, True)
        z = vs.brush_size(outside_mat)[2]
        outside_t = z if ti == 0 else to
    inside_mat = inside_t = None
    if inside != "":
        inside_mat = vs.create_brush(inside, True)
        z = vs.brush_size(inside_mat)[2]
        inside_t = z if to == 0 else ti
    t, ct = thickness, thickness + 1

    def wall_side(length, corners):
        vs.material(wall_mat)
        for i in range(thickness):
            vs.box(i, 0, i, length - i, sy, i + 1)
        if outside_mat is not None:
            vs.material(outside_mat)
            vs.box(0, 0, -outside_t + outside_offset, length, sy, outside_offset)
        if inside_mat is not None:
            vs.material(inside_mat)
            vs.box(thickness, 0, thickness - inside_offset, length - thickness, sy, thickness - inside_offset + inside_t)
        if corner1 is not None and corners:
            vs.material(corner1)
            vs.box(-1, 0, -1, ct - 1, sy, t)
            vs.material(corner2)
            vs.box(length - ct + 1, 0, -1, length + 1, sy, t)

    vs.vox(0, 0, 0)
    wall_side(sx, True)
    vs.vox(sx, 0, 0, 0, -90, 0)
    wall_side(sz, False)
    vs.vox(sx, 0, sz, 0, 180, 0)
    wall_side(sx, True)
    vs.vox(0, 0, sz, 0, 90, 0)
    wall_side(sz, False)


def vs_floor(vs):
    sx, sy, sz = vs.get_int("size", 100, 30, 100)
    floor = vs.get_string("floor", "BUILT-IN/brush/floor/wood_hardwood.vox")
    roof = vs.get_string("roof", "BUILT-IN/brush/innerroof/wood_panel.vox")
    middle = vs.get_string("middle", "")
    middle_mat = vs.create_brush(middle) if middle != "" else vs.create_material("masonry", 0.7, 0.7, 0.7)
    floor_mat = vs.create_brush(floor)
    roof_mat = vs.create_brush(roof)
    vs.vox(0, 0, 0)
    vs.material(roof_mat)
    vs.box(0, 0, 0, sx, 2, sz)
    vs.material(middle_mat)
    vs.box(0, 2, 0, sx, sy - 1, sz)
    vs.material(floor_mat)
    vs.box(0, sy - 1, 0, sx, sy, sz)


def vs_foundation(vs):
    sx, sy, sz = vs.get_int("size", 100, 30, 100)
    floor = vs.get_string("floor", "BUILT-IN/brush/floor/concrete_wet_gray.vox")
    step, = vs.get_int("step", 2)
    rock = vs.create_material("rock", 0.3, 0.3, 0.3)
    concrete = vs.create_material("masonry", 0.4, 0.4, 0.4)
    floor_mat = vs.create_brush(floor)
    vs.vox(0, 0, 0)
    t = 2
    vs.material(concrete)
    vs.box(1, 0, 1, sx - 1, sy, sz - 1)
    vs.material(rock)
    for i in range(sy):
        vs.box(1 + i * step + 2, i, 1 + i * step + 2, sx - 1 - i * step - 2, i + 1, sz - 1 - i * step - 2)
    vs.material(floor_mat)
    vs.box(t, sy - 1, t, sx - t, sy, sz - t)


def vs_roof(vs):
    sx, sy, sz = vs.get_int("size", 100, 30, 100)
    wall = vs.get_string("type", "BUILT-IN/brush/outerwall/brick.vox")
    outside = vs.get_string("outside", "")
    inside = vs.get_string("inside", "")
    roof_brush = vs.get_string("roof", "")
    outside_offset, = vs.get_int("outsideOffset", 1)
    vs.get_int("insideOffset", 1)  # read by the script, not used
    frame = vs.get_bool("Framework", True)
    e0, e1, e2, e3 = vs.get_int("extension", 4, 4, 4, 4)
    if sx < 1:
        raise ConvertError("roof size %d: the script divides by it" % sx)
    wall_mat = vs.create_brush(wall)
    thickness = vs.brush_size(wall_mat)[2]
    outside_mat = outside_t = None
    if outside != "":
        outside_mat = vs.create_brush(outside)
        outside_t = vs.brush_size(outside_mat)[2]
    inside_mat = vs.create_brush(inside) if inside != "" else None
    roof = vs.create_brush(roof_brush) if roof_brush != "" else vs.create_material("plaster", 0.4, 0.4, 0.4)
    wood = vs.create_material("wood", .4, .3, .2)
    lakt = vs.create_material("wood", .4, .3, .2)
    t = thickness
    height = {}
    for x in range(sx + 1):
        height[x] = math.floor(x / (sx * 0.5) * sy)
    # Lua's "for x=sx/2, sx": with an odd sx its keys are never whole, so the rising side stays
    if sx % 2 == 0:
        for x in range(sx // 2, sx + 1):
            height[x] = math.floor((1.0 - (x - (sx * 0.5)) / (sx * 0.5)) * sy)
    vs.vox(0, 0, 0)
    vs.material(wall_mat)
    for x in range(sx + 1):
        vs.box(x, 0, 0, x + 1, height[x], t)
    vs.translate_brush(wall_mat, 0, 0, sz - t)
    vs.flip_brush(wall_mat, "z")
    for x in range(sx + 1):
        vs.box(x, 0, sz - t, x + 1, height[x], sz)
    if outside_mat is not None:
        vs.material(outside_mat)
        for x in range(sx + 1):
            vs.box(x, 0, outside_offset - outside_t, x + 1, height[x], outside_offset)
            vs.box(x, 0, sz - outside_offset, x + 1, height[x], sz + outside_t - outside_offset)
    if inside_mat is not None:
        vs.material(inside_mat)
        for x in range(sx + 1):
            vs.box(x, 0, t - 1, x + 1, height[x], t)
            vs.box(x, 0, sz - t, x + 1, height[x], sz - t + 1)
    vs.material(roof)
    for x in range(sx + 1):
        y = height[x]
        vs.box(x, y, -e0, x + 1, y + 2, sz + e1)
    vs.box(-e2, -1, -e0, 0, 1, sz + e1)
    vs.box(sx, -1, -e0, sx + e3, 1, sz + e1)
    vs.material(lakt)
    for x in range(0, sx + 1, 6):
        y = height[x]
        vs.box(x, y - 1, -e0 + 1, x + 1, y, sz + e1 - 1)
    vs.material(wood)
    if frame:
        for z in range(2, sz - t - 2 + 1, 12):
            for x in range(sx - t + 1):
                y = height[x]
                vs.box(x, y - 3, z, x + 1, y - 1, z + 2)
            vs.box(t, -3, z, sx - t, -1, z + 2)
            for x0 in (math.floor(sx * 0.3), math.floor(sx * 0.7)):
                y = height[x0]
                vs.box(x0, -1, z, x0 + 2, y - 3, z + 2)


BUILTIN_DRAW = {"walls": vs_walls, "floor": vs_floor, "roof": vs_roof, "foundation": vs_foundation}


class Converter:
    def __init__(self, src, step, partial=True, safety=True, spawn=None):
        self.src, self.step, self.partial, self.safety = src, step, partial, safety
        self.cell = step * 0.1
        self.vox = {}
        self.palettes = []
        self.pal_shared = {}  # palette bytes -> index, for .vox palettes
        self.shapes = []
        self.lights = []
        self.issues = {}
        self.counts = {}
        self.bounds = [[math.inf] * 3, [-math.inf] * 3]
        self.work = 0
        self.bytes = 0
        self.nodes = 0
        self.spawn = None
        self.spawn_override = spawn
        # Body 0 is the static world; others are dynamic (props, dynamic bodies, vehicles).
        self.bodies = [None]
        self.cur_body = 0
        self.cur_unbreakable = False
        self.cur_collide = True  # the shape element being built has no collide="false" (obey mode)
        self.props = {}  # obey mode: Teardown's group properties in scope ({key: value}, see inherit_props)
        self.env = None
        self.terrain = []  # one report per heightmap script
        self.hm_pi = {}  # heightmap materials -> palette index
        self.floor_pi = None
        self.obey = False
        self.vb_pi, self.vb_used, self.vb_entries = None, 0, {}  # voxbox colours (voxbox_entry)
        self.floor_info = None
        self.ground_shapes = 0
        self.nums = nums
        # obey mode (tdmod_obey.py): entities recorded by the walk, resolved after it
        self.obey_raw = {"joint": [], "rope": [], "water": [], "location": []}
        self.obey_ents = None
        self.parent_shapes = None  # shapes of the enclosing <vox>/<voxbox>: a joint's first shape
        self.layers = frozenset()  # the layers the level starts with (StartLevel's third argument)
        self.cur_vehicle = 0       # converter body of the enclosing <vehicle>
        # Teardown's hole material (push_vox, carve_holes): (cells, pos, R, scale, scope, shapes made
        # before it) per volume;
        # scope 0 is the world, each <body>, <vehicle>, <wheel> and prop <vox> starts its own
        self.holes = []
        self.hole_scope = self.scopes = 0
        self.hole_info = None

    def issue(self, kind, msg):
        k = (kind, msg)
        self.issues[k] = self.issues.get(k, 0) + 1

    # ---- shapes
    def push(self, dense, pos, R, pi, scale, ground=False, floor=False, density=1.0):
        if len(self.shapes) >= LIM_SHAPES:
            raise Fatal("scene shape limit of %d exceeded: use a coarser --voxel size or a smaller map" % LIM_SHAPES)
        self.bytes += dense.size // 8 + 128
        sh = PShape(list(pos), list(R), dense, pi, scale, ground, floor, self.cur_body, self.cur_unbreakable, density, self.cur_collide)
        sh.scope = self.hole_scope
        self.shapes.append(sh)
        dims = sh.dims
        for k in range(8):
            q = [dims[i] * scale if (k >> i) & 1 else 0.0 for i in range(3)]
            pp = _add(pos, _mv(R, q))
            for i in range(3):
                self.bounds[0][i] = min(self.bounds[0][i], pp[i])
                self.bounds[1][i] = max(self.bounds[1][i], pp[i])

    def push_vox(self, dense, pos, R, pi, scale, density=1.0, hole=False):
        """A shape drawn with a .vox palette. Palette index 255 is Teardown's hole material,
        and brush="hole" (hole=True) makes the whole volume one: those voxels are never solid,
        and carve_holes() cuts what they cover out of the shapes of their body made before
        them, as PC Teardown does when a map loads (door and window models open the walls
        built before them; the frame, window or prop door that follows stays whole)."""
        import numpy as np
        cells = dense > 0 if hole else dense == HOLE_INDEX
        if cells.any():
            if len(self.holes) >= LIM_SHAPES:
                raise Fatal("scene hole limit of %d exceeded" % LIM_SHAPES)
            # a volume that is hole throughout (a brush="hole" box, or a piece of a big one) keeps no cells
            full = hole and bool(cells.all())
            self.holes.append((None if full else cells, cells.shape, list(pos), list(R), scale, self.hole_scope, len(self.shapes)))
            dense = None if hole else np.where(cells, 0, dense).astype(np.uint8)
        if dense is not None and dense.any():
            self.push(dense, pos, R, pi, scale, density=density)

    def carve_holes(self):
        """Every voxel of a shape made before a hole, in its scope, whose centre lies in one of
        the hole's cells is removed. Shapes left empty are dropped (joints keep their own
        shapes). Same rule and arithmetic as obey_conv.h carveHoles."""
        import numpy as np
        if not self.holes:
            return
        grid, cs = {}, HOLE_GRID_M
        for i, sh in enumerate(self.shapes):
            lo, hi = self._box(sh)
            for key in itertools.product(*[range(math.floor(lo[a] / cs), math.floor(hi[a] / cs) + 1) for a in range(3)]):
                grid.setdefault(key, []).append(i)
        removed = 0
        for cells, shp, hp, HR, hs, scope, made in self.holes:
            hd = (shp[2], shp[1], shp[0])
            pts = [_add(hp, _mv(HR, [hd[a] * hs if (k >> a) & 1 else 0.0 for a in range(3)])) for k in range(8)]
            lo = [min(p[a] for p in pts) for a in range(3)]
            hi = [max(p[a] for p in pts) for a in range(3)]
            near = set()
            for key in itertools.product(*[range(math.floor(lo[a] / cs), math.floor(hi[a] / cs) + 1) for a in range(3)]):
                near.update(grid.get(key, ()))
            for i in sorted(near):
                sh = self.shapes[i]
                if i >= made or sh.scope != scope:
                    continue
                slo, shi = self._box(sh)
                if any(shi[a] < lo[a] or slo[a] > hi[a] for a in range(3)):
                    continue
                # the part of the shape's grid that can hold centres in the hole's box (one cell spare)
                R, p, t = sh.R, sh.pos, sh.scale
                loc = [[(R[a] * (q[0] - p[0]) + R[3 + a] * (q[1] - p[1]) + R[6 + a] * (q[2] - p[2])) / t for a in range(3)]
                       for q in itertools.product(*zip(lo, hi))]
                r0 = [max(0, math.floor(min(v[a] for v in loc)) - 1) for a in range(3)]
                r1 = [min(sh.dims[a], math.ceil(max(v[a] for v in loc)) + 1) for a in range(3)]
                if any(r1[a] <= r0[a] for a in range(3)):
                    continue
                zs, ys, xs = np.nonzero(sh.dense[r0[2]:r1[2], r0[1]:r1[1], r0[0]:r1[0]])
                if not len(xs):
                    continue
                zs, ys, xs = zs + r0[2], ys + r0[1], xs + r0[0]
                cx, cy, cz = (xs + 0.5) * t, (ys + 0.5) * t, (zs + 0.5) * t
                dx = p[0] + (R[0] * cx + R[1] * cy + R[2] * cz) - hp[0]
                dy = p[1] + (R[3] * cx + R[4] * cy + R[5] * cz) - hp[1]
                dz = p[2] + (R[6] * cx + R[7] * cy + R[8] * cz) - hp[2]
                fx = np.floor((HR[0] * dx + HR[3] * dy + HR[6] * dz) / hs)
                fy = np.floor((HR[1] * dx + HR[4] * dy + HR[7] * dz) / hs)
                fz = np.floor((HR[2] * dx + HR[5] * dy + HR[8] * dz) / hs)
                ok = (fx >= 0) & (fx < hd[0]) & (fy >= 0) & (fy < hd[1]) & (fz >= 0) & (fz < hd[2])
                if not ok.any():
                    continue
                hit = np.zeros(len(xs), dtype=bool)
                if cells is None:
                    hit = ok
                else:
                    hit[ok] = cells[fz[ok].astype(np.int64), fy[ok].astype(np.int64), fx[ok].astype(np.int64)]
                if hit.any():
                    if not sh.dense.flags.writeable:
                        sh.dense = sh.dense.copy()
                    sh.dense[zs[hit], ys[hit], xs[hit]] = 0
                    removed += int(hit.sum())
        keep = [i for i, sh in enumerate(self.shapes) if sh.dense.any()]
        dropped = len(self.shapes) - len(keep)
        if dropped:
            new = {old: k for k, old in enumerate(keep)}
            before = [0] * (len(self.shapes) + 1)
            for i in range(len(self.shapes)):
                before[i + 1] = before[i] + (i in new)
            for j in self.obey_raw["joint"]:
                if j["parent"]:
                    j["parent"] = (before[j["parent"][0]], before[j["parent"][1]])
            self.lights = [(p, q, c, R, (before[ps[0]], before[ps[1]]) if ps else ps) for p, q, c, R, ps in self.lights]
            self.shapes = [self.shapes[i] for i in keep]
        self.hole_info = {"volumes": len(self.holes), "removed_voxels": removed, "emptied_shapes": dropped}
        self.holes = []

    def vox_source(self, name):
        if name in self.vox:
            return self.vox[name]
        v = parse_vox(self.src.read(name))
        pal = rgba_palette(v)
        # Models with identical palettes share one (maps often reuse one palette across
        # hundreds of .vox files; the Titanic map has 1,188).
        key = bytes(pal)
        pi = self.pal_shared.get(key)
        if pi is None:
            if len(self.palettes) >= LIM_PALETTES:
                raise Fatal("palette limit of %d exceeded" % LIM_PALETTES)
            pi = len(self.palettes)
            self.palettes.append(pal)
            self.pal_shared[key] = pi
        v.pi = pi
        for w in v.warnings:
            self.issue("approximation", w)
        self.vox[name] = v
        return v

    def convert_vox(self, e, R, t, ctx, ld, md):
        ref = self.src.resolve(e.get("file"), ctx, ld, md)
        v = self.vox_source(ref)
        name = e.get("object")
        ins = vox_instances(v, name)
        ori = [oriented(v.models[s["model"]], s) for s in ins]
        pivot = [0, 0, 0]
        if name and ori:
            # A named object stands on the box its voxels fill, not the model's declared size: the
            # Boeing 737's cockpit shell (127 wide, 96 filled) and tail fin then sit on the centre line.
            lo = hi = None
            for s, o in zip(ins, ori):
                ext = vox_extent(v.models[s["model"]], o)
                if ext is None:
                    continue
                a = [o["corner"][i] + ext[0][i] for i in range(3)]
                b = [o["corner"][i] + ext[1][i] + 1 for i in range(3)]
                if lo is None:
                    lo, hi = a, b
                    continue
                lo = [a[i] if a[i] < lo[i] else lo[i] for i in range(3)]
                hi = [b[i] if hi[i] < b[i] else hi[i] for i in range(3)]
            if lo is not None:
                pivot = [-(lo[0] + hi[0]) / 2, -lo[1], -(lo[2] + hi[2]) / 2]
        sc = float(e.get("scale")) if e.get("scale") is not None else 1.0
        if not (0 < sc <= 100):
            raise ConvertError("unsupported VOX scale")
        for s, o in zip(ins, ori):
            model = v.models[s["model"]]
            # over the budget the model is left out (an issue), as big volumes are: the rest still builds
            if self.work + len(model["points"]) > LIM_WORK:
                raise ConvertError("conversion work budget exceeded")
            self.work += len(model["points"])
            g = vox_geometry(model, o, self.step)
            if g is None:
                continue
            local = [(o["corner"][i] + pivot[i] + g["offset"][i]) * 0.1 * sc for i in range(3)]
            self.push_vox(g["dense"], _add(t, _mv(R, local)), R, v.pi, self.step * 0.1 * sc, density=xml_density(e))

    def voxbox_entry(self, e):
        """(palette, index) of an unbrushed voxbox's or voxagon's own colour and material, as the
        game gives them: palettes of 255 entries shared in order of first use. No colour: white;
        no known material: plaster."""
        mtype = TD_MATERIAL_NAMES.get(e.get("material"))
        if mtype is None:
            mtype = 4
            self.issue("approximation", "voxbox without a known material is plaster")
        rgb = tuple(min(1.0, max(0.0, x)) for x in nums(e.get("color"), 3, 1.0))
        key = (mtype,) + rgb
        hit = self.vb_entries.get(key)
        if hit is None:
            if self.vb_pi is None or self.vb_used == 255:
                if len(self.palettes) >= LIM_PALETTES:
                    raise Fatal("palette limit of %d exceeded" % LIM_PALETTES)
                self.vb_pi, self.vb_used = len(self.palettes), 0
                self.palettes.append(bytearray(S.template_palette()))
            self.vb_used += 1
            k = self.vb_used
            self.palettes[self.vb_pi][k * 34:(k + 1) * 34] = S.make_material(rgb, 0.5 if mtype == 1 else 1.0, 0.0, mtype)
            hit = self.vb_entries[key] = (self.vb_pi, k)
        return hit

    def brush(self, e, ctx, ld, md, what):
        """A voxbox's or voxagon's brush: (oriented dense grid, palette)."""
        name = self.src.resolve(e.get("brush"), ctx, ld, md)
        v = self.vox_source(name)
        ii = vox_instances(v, e.get("object"))
        if len(ii) != 1:
            raise ConvertError("multi-model %s brush is not supported" % what)
        model = v.models[ii[0]["model"]]
        g = vox_geometry(model, oriented(model, ii[0]), 1)
        if g is None:
            raise ConvertError("empty %s brush" % what)
        return g, v.pi

    def big_work(self, vol, what):
        """Counts vol cells of work. A volume over LIM_DENSE cells, built in pieces, is left out
        when it would take the build past its work budget."""
        if vol > LIM_DENSE and self.work + vol > LIM_WORK:
            raise ConvertError("%s too large for the build's work budget" % what)
        self.work += vol

    def convert_box(self, e, R, t, ctx, ld, md):
        import numpy as np
        size = nums(e.get("size"))
        if any(x < 0 or x > LIM_VOXBOX_SIDE for x in size):
            raise ConvertError("invalid voxbox dimensions")
        if min(int(x) for x in size) < 1:
            return  # an empty box (size "0 0 0"): the game builds nothing either
        step = self.step
        cell = step * 0.1
        dims = [-(-int(x) // step) for x in size]
        self.big_work(dims[0] * dims[1] * dims[2], "voxbox")
        parts = [(o, d, t if o == (0, 0, 0) else _add(t, _mv(R, [o[0] * cell, o[1] * cell, o[2] * cell])))
                 for o, d in chunks(dims)]
        if e.get("brush") == HOLE_BRUSH:
            for o, d, at in parts:
                self.push_vox(np.ones((d[2], d[1], d[0]), dtype=np.uint8), at, R, 0, cell, hole=True)
            return
        if e.get("brush"):
            g, pi = self.brush(e, ctx, ld, md, "voxbox")
            bx, by, bz = g["dims"]
            self.issue("approximation", "voxbox brushes are tiled; desktop stretch/offset semantics are not reproduced")
            for o, d, at in parts:
                xs = ((o[0] + np.arange(d[0])) * step) % bx
                ys = ((o[1] + np.arange(d[1])) * step) % by
                zs = ((o[2] + np.arange(d[2])) * step) % bz
                dense = g["dense"][zs[:, None, None], ys[None, :, None], xs[None, None, :]]
                self.push_vox(dense, at, R, pi, cell, density=xml_density(e))
            return
        pi, idx = self.voxbox_entry(e)
        for o, d, at in parts:
            self.push(np.full((d[2], d[1], d[0]), idx, dtype=np.uint8), at, R, pi, cell, density=xml_density(e))

    def convert_voxagon(self, e, R, t, ctx, ld, md):
        """<voxagon>: a polygon of <vertex pos="u v"> (metres, the local x-z plane) extruded
        `extrude` voxels along local y (negative: downwards, as Russian Town's roads keep their
        surface at the polygon), filled like a voxbox. Cells whose centre is inside the polygon
        (even-odd) are filled. Russian Town's gables only meet the roof ridge and fill the
        wall's own plane this way."""
        import numpy as np
        if (e.get("axis") or "y") != "y":
            self.issue("omitted", "voxagon extruded along x or z")
            return
        pts = [nums(v.get("pos"), 2) for v in e if v.tag == "vertex"]
        if len(pts) < 3:
            self.issue("omitted", "voxagon with fewer than 3 vertices")
            return
        if any(abs(x) > 1e9 for p in pts for x in p):
            raise ConvertError("invalid voxagon vertex")
        step = self.step
        cell = step * 0.1
        ext = int(nums(e.get("extrude"), 1, 1.0)[0])
        if ext == 0 or abs(ext) > 10000:
            raise ConvertError("invalid voxagon extrude")
        ny = -(-abs(ext) // step)
        y0 = 0.0 if ext > 0 else -ny * cell
        i0 = math.floor(min(p[0] for p in pts) / cell)
        i1 = math.ceil(max(p[0] for p in pts) / cell)
        k0 = math.floor(min(p[1] for p in pts) / cell)
        k1 = math.ceil(max(p[1] for p in pts) / cell)
        nu, nv = i1 - i0, k1 - k0
        if nu < 1 or nv < 1:
            return
        self.big_work(nu * ny * nv, "voxagon")
        fill_by = []  # the brush or own colour, taken where a voxagon of one piece took it
        for o, d in chunks((nu, ny, nv)):
            U = (np.arange(i0 + o[0], i0 + o[0] + d[0], dtype=np.float64) + 0.5) * cell
            V = (np.arange(k0 + o[2], k0 + o[2] + d[2], dtype=np.float64) + 0.5) * cell
            U, V = np.broadcast_to(U[None, :], (d[2], d[0])), np.broadcast_to(V[:, None], (d[2], d[0]))
            inside = np.zeros((d[2], d[0]), dtype=bool)
            with np.errstate(divide="ignore", invalid="ignore"):
                for a in range(len(pts)):
                    (x1, z1), (x2, z2) = pts[a], pts[(a + 1) % len(pts)]
                    cross = (z1 > V) != (z2 > V)
                    inside ^= cross & (U < (x2 - x1) * (V - z1) / (z2 - z1) + x1)
            if not inside.any():
                continue
            at = _add(t, _mv(R, [(i0 + o[0]) * cell, y0 + o[1] * cell if o[1] else y0, (k0 + o[2]) * cell]))
            mask = inside[:, None, :]
            if e.get("brush") == HOLE_BRUSH:
                self.push_vox(np.broadcast_to(mask, (d[2], d[1], d[0])).astype(np.uint8), at, R, 0, cell, hole=True)
                continue
            if e.get("brush"):
                if not fill_by:
                    fill_by.append(self.brush(e, ctx, ld, md, "voxagon"))
                    self.issue("approximation", "voxagon brushes are tiled like voxbox brushes")
                g, pi = fill_by[0]
                bx, by, bz = g["dims"]
                xs = ((o[0] + np.arange(d[0])) * step) % bx
                ys = ((o[1] + np.arange(d[1])) * step) % by
                zs = ((o[2] + np.arange(d[2])) * step) % bz
                fill = g["dense"][zs[:, None, None], ys[None, :, None], xs[None, None, :]]
                self.push_vox(np.where(mask, fill, 0).astype(np.uint8), at, R, pi, cell, density=xml_density(e))
                continue
            if not fill_by:
                fill_by.append(self.voxbox_entry(e))
            pi, idx = fill_by[0]
            fill = np.full((d[2], d[1], d[0]), idx, dtype=np.uint8)
            self.push(np.where(mask, fill, 0).astype(np.uint8), at, R, pi, cell, density=xml_density(e))

    def convert_light(self, e, R, t):
        if e.get("type") and e.get("type") != "sphere":
            self.issue("omitted", "non-sphere light (%s)" % e.get("type"))
            return
        if len(self.lights) >= LIM_LIGHTS:
            self.issue("omitted", "lights beyond the mobile cap of %d" % LIM_LIGHTS)
            return
        # obey: the shapes of the enclosing <vox>/<voxbox>, as for joints (tdmod_obey._light)
        self.lights.append((list(t), S.quat_from_matrix(R), nums(e.get("color"), 3, 1.0), list(R), self.parent_shapes))

    def walk(self, e, R, t, ctx, ld, md, chain=(), depth=0, placed=False):
        saved = (self.cur_body, self.cur_unbreakable, self.parent_shapes, self.cur_vehicle, self.hole_scope, self.cur_collide, self.props)
        try:
            if self.obey:
                self.inherit_props(e)
            self._walk(e, R, t, ctx, ld, md, chain, depth, placed)
        finally:
            self.cur_body, self.cur_unbreakable, self.parent_shapes, self.cur_vehicle, self.hole_scope, self.cur_collide, self.props = saved

    def inherit_props(self, e):
        """Teardown's group properties: prop0="key=value" (prop1, ... in order, the later wins) on a
        group give every element below it that attribute when it does not set it itself, the
        nearest group's value first: a barrel section's object, a block of a building's file, a
        joint group's type and rot (AVF Vehicles MP, New York). A group takes no pos or rot from
        them (they would add up). Same in native/obey_conv.h (walk)."""
        for k, v in self.props.items():
            if k not in e.attrib and not (e.tag == "group" and k in ("pos", "rot")):
                e.set(k, v)
        own = sorted((int(a[4:]), v) for a, v in e.attrib.items() if PROP_ATTR.fullmatch(a))
        if own:
            p = dict(self.props)
            for _, v in own:
                k, eq, val = v.partition("=")
                if eq and k:
                    p[k] = val
            self.props = p

    def new_dynamic_body(self, t, R, kind="prop", src=""):
        self.bodies.append({"t": list(t), "R": list(R), "kind": kind, "src": src})
        self.cur_body = len(self.bodies) - 1

    def owner(self, b):
        """The loose object a body belongs to: a wheel belongs to its car."""
        return self.bodies[b].get("parent", b) if b else 0

    def grouped(self):
        """{loose object: [shape indices]}, a car with its wheels' shapes."""
        g = {}
        for i, sh in enumerate(self.shapes):
            if sh.body:
                g.setdefault(self.owner(sh.body), []).append(i)
        return g

    def shift_body(self, b, dy):
        """Move a loose object's origin (and its wheels') up by dy; its shapes are moved by the caller."""
        for k, bd in enumerate(self.bodies):
            if bd is not None and (k == b or bd.get("parent") == b):
                bd["t"] = [bd["t"][0], bd["t"][1] + dy, bd["t"][2]]

    def _walk(self, e, R, t, ctx, ld, md, chain=(), depth=0, placed=False):
        self.nodes += 1
        if depth > 160 or self.nodes > 150000:
            raise Fatal("XML recursion/node limit exceeded")
        tag = e.tag
        if tag in ("vertex", "boundary", "parameters", "parameter"):
            return
        self.counts[tag] = self.counts.get(tag, 0) + 1
        if e.get("hidden") in ("true", "1"):
            return
        if not layer_loaded(e.get("layer"), self.layers):
            self.issue("omitted", "entity in a layer that is off when the map starts")
            return
        try:
            rr = I3 if placed else euler(e.get("rot"))
            tt = [0.0] * 3 if placed else nums(e.get("pos"))
        except ConvertError as err:
            if not self.partial:
                raise
            self.issue("omitted", "invalid transform on <%s>: %s" % (tag, err))
            return
        t = _add(t, _mv(R, tt))
        R = _mul(R, rr)
        if any(x.split("=")[0] == "unbreakable" for x in (e.get("tags") or "").split()):
            self.cur_unbreakable = True
        if tag in ("vox", "voxbox", "voxagon", "voxscript"):
            # Teardown's collide="false" on a shape element: its shapes are not physical (shape flags
            # without Physical, 0x10); the shim keeps them out of collisions (native/scene_meta.h).
            # Obey builds only: the classic converter (the bundled Russian Town) is unchanged.
            self.cur_collide = not (self.obey and e.get("collide") in ("false", "0"))
        body_before = self.cur_body
        # hole scope: a hole cuts the shapes of its own body (Teardown's world body when it is in
        # none), so the prop door that hangs in a door frame's hole is left whole
        if tag in ("body", "vehicle", "wheel") or (tag == "vox" and e.get("prop") in ("true", "1")):
            self.scopes += 1
            self.hole_scope = self.scopes
        cur = self.bodies[self.cur_body] if self.cur_body else None
        # Loose objects get their own dynamic body, as on desktop: a <vox prop="true">,
        # a <body dynamic="true"> or a <vehicle>, outside any loose object. Parts inside
        # one (car doors, seats, a bin lid) are joined to it on desktop by joints, which
        # are not supported: they become part of the same rigid body. In obey mode every
        # <body dynamic="true"> is its own body and joints hold them together; a vehicle's
        # first <body> is its chassis (the vehicle body itself).
        if self.obey and tag == "body" and cur is not None and cur.get("kind") == "vehicle" and not cur.get("chassis"):
            cur["chassis"] = True
        elif tag == "body" and self.obey and (e.get("dynamic") in ("true", "1") or self.cur_vehicle):
            self.new_dynamic_body(t, R, "body", ctx + ":" + (e.get("name") or ""))
            if self.cur_vehicle:
                self.bodies[self.cur_body]["vehicle"] = self.cur_vehicle
        elif tag == "body" and self.obey:
            self.cur_body = 0  # a fixed body is part of the fixed world, wherever it sits
        elif tag == "body" and e.get("dynamic") in ("true", "1") and self.cur_body == 0:
            self.new_dynamic_body(t, R, "body", ctx + ":" + (e.get("name") or ""))
        elif tag == "vehicle" and self.cur_body == 0:
            self.new_dynamic_body(t, R, "vehicle", ctx + ":" + (e.get("name") or ""))
            self.bodies[self.cur_body]["attrs"] = dict(e.attrib)
            self.cur_vehicle = self.cur_body
        elif tag == "vox" and e.get("prop") in ("true", "1") and (self.cur_body == 0 or self.obey):
            # obey: a prop is its own loose body wherever it sits; car doors, hoods and boot
            # lids are <vox prop="true"> inside the chassis body, hinged to it (Russian Town)
            vehicle = self.cur_vehicle
            self.new_dynamic_body(t, R, "prop", ctx + ":" + (e.get("name") or ""))
            if self.obey and vehicle:
                self.bodies[self.cur_body]["vehicle"] = vehicle
        elif tag == "wheel" and self.cur_body and self.bodies[self.cur_body].get("kind") == "vehicle":
            # its own static body, like the wheels of the built-in maps' cars (car::init)
            parent = self.cur_body
            self.new_dynamic_body(t, R, "wheel", ctx + ":" + (e.get("name") or ""))
            self.bodies[self.cur_body]["parent"] = parent
            self.bodies[self.cur_body]["attrs"] = dict(e.attrib)

        def run(fn):
            try:
                fn()
            except Fatal:
                raise
            except ConvertError as err:
                if not self.partial:
                    raise
                self.issue("omitted", "<%s>: %s" % (tag, err))

        first = len(self.shapes)
        if tag == "vox":
            run(lambda: self.convert_vox(e, R, t, ctx, ld, md))
            self.parent_shapes = (first, len(self.shapes))
        elif tag == "voxbox":
            run(lambda: self.convert_box(e, R, t, ctx, ld, md))
            self.parent_shapes = (first, len(self.shapes))
        elif tag == "voxagon":
            run(lambda: self.convert_voxagon(e, R, t, ctx, ld, md))
            self.parent_shapes = (first, len(self.shapes))
        elif tag == "instance":
            def inst():
                p = self.src.resolve(e.get("file"), ctx, ld, md)
                if p in chain:
                    raise ConvertError("cyclic prefab reference")
                root, replaced = parse_xml_bytes(self.src.read(p), name=p)
                if replaced:
                    self.issue("approximation", "invalid UTF-8 replaced in %s" % p)
                if root.tag == "prefab":
                    # The prefab's top entity keeps the pos/rot it had where the prefab
                    # was saved in the editor; the <instance> transform replaces it.
                    for ch in list(root):
                        self.walk(ch, R, t, p, ld, md, chain + (p,), depth + 2, placed=True)
                else:
                    self.walk(root, R, t, p, ld, md, chain + (p,), depth + 1)
            run(inst)
            return
        elif tag == "spawnpoint" and not self.spawn:
            self.spawn = {"pos": list(t), "R": list(R)}
        elif tag == "spawnpoint":
            self.issue("omitted", "extra <spawnpoint> (the game starts at the first one)")
        elif tag == "light":
            run(lambda: self.convert_light(e, R, t))
        elif tag == "voxscript":
            run(lambda: self.voxscript(e, R, t, ctx, ld, md))
        elif self.obey and tag == "joint":
            self.obey_raw["joint"].append({"t": list(t), "R": list(R), "attrs": dict(e.attrib), "parent": self.parent_shapes})
        elif self.obey and tag == "rope":
            def rope():
                ends = [_add(t, _mv(R, nums(c.get("pos")))) for c in e if c.tag == "location"]
                self.obey_raw["rope"].append({"ends": ends, "attrs": dict(e.attrib)})
            run(rope)
            return  # its <location> children are the rope's two ends
        elif self.obey and tag == "water":
            run(lambda: self.obey_raw["water"].append({"t": list(t), "R": list(R), "attrs": dict(e.attrib),
                                                       "verts": [nums(c.get("pos"), 2) for c in e if c.tag == "vertex"]}))
        elif self.obey and tag == "location":
            self.obey_raw["location"].append({"t": list(t), "R": list(R), "tags": e.get("tags"), "name": e.get("name"),
                                              "vehicle": self.cur_vehicle, "body": self.cur_body})
        elif self.obey and tag == "vehicle" and self.cur_vehicle:
            self.issue("approximation", "<vehicle>: engine vehicle and wheels, driven by the game's car code (its own suspension "
                       "and steering, not the mod's values; up to 32 wheels per car)")
        elif self.obey and tag in ("body", "wheel") and (tag == "body" or (self.cur_body and self.bodies[self.cur_body].get("kind") == "wheel")):
            pass  # obey mode: bodies as the XML says; wheels are reported with their vehicle
        elif tag == "joint" and self.cur_body:
            self.bodies[self.cur_body]["jointed"] = True
            self.issue("omitted", "unsupported <joint> entity")
        elif tag == "rope" and self.cur_body:
            self.bodies[self.cur_body]["hangs"] = True
            self.issue("omitted", "unsupported <rope> entity")
        elif tag in ("joint", "rope", "water", "rig", "screen", "trigger", "sound", "vehicle_sound"):
            self.issue("omitted", "unsupported <%s> entity" % tag)
        elif tag == "script":
            self.issue("omitted", "Lua script not run: %s" % (e.get("file") or "inline script"))
        elif tag == "vehicle":
            self.issue("approximation", "<vehicle> is one loose rigid body (doors, hood and other jointed parts do not move); drivable with 3 to 6 wheels")
        elif tag == "wheel" and self.bodies[self.cur_body] and self.bodies[self.cur_body].get("kind") == "wheel":
            self.issue("approximation", "<wheel> of a vehicle: a ray-cast wheel of a drivable car (suspension and steering by the game, not the mod)")
        elif tag in ("wheel", "compound"):
            self.issue("flattened", "<%s> is part of its body: no joints or spinning" % tag)
        elif tag == "body" and self.cur_body == 0:
            self.issue("flattened", "<body> without dynamic=\"true\" is part of the static world")
        elif tag == "body" and self.cur_body == body_before:
            self.issue("flattened", "<body> inside a loose object is part of that object (no joints)")
        elif tag == "environment":
            self.env = dict(e.attrib)
        elif tag not in ("scene", "group", "prefab", "location", "body"):  # a new loose body is handled above
            self.issue("omitted", "unknown XML entity <%s>" % tag)
        for ch in list(e):
            self.walk(ch, R, t, ctx, ld, md, chain, depth + 1)

    # ---- loose objects
    def _world_points(self, sh, limit, rng):
        """World-space centres of a shape's solid voxels (at most limit, sampled)."""
        import numpy as np
        z, y, x = np.nonzero(sh.dense)
        if len(x) > limit:
            pick = rng.choice(len(x), limit, replace=False)
            z, y, x = z[pick], y[pick], x[pick]
        loc = (np.stack([x, y, z], axis=1).astype(np.float64) + 0.5) * sh.scale
        R = np.array(sh.R, dtype=np.float64).reshape(3, 3)
        return loc @ R.T + np.array(sh.pos)

    def _solid_at(self, sh, pts):
        """Which world points lie in a solid voxel of sh."""
        import numpy as np
        R = np.array(sh.R, dtype=np.float64).reshape(3, 3)
        loc = (pts - np.array(sh.pos)) @ R / sh.scale
        idx = np.floor(loc).astype(np.int64)
        dz, dy, dx = sh.dense.shape
        ok = (idx[:, 0] >= 0) & (idx[:, 0] < dx) & (idx[:, 1] >= 0) & (idx[:, 1] < dy) & (idx[:, 2] >= 0) & (idx[:, 2] < dz)
        hit = np.zeros(len(pts), dtype=bool)
        if ok.any():
            j = idx[ok]
            hit[ok] = sh.dense[j[:, 2], j[:, 1], j[:, 0]] != 0
        return hit

    def _box(self, sh):
        lo, hi = [math.inf] * 3, [-math.inf] * 3
        for k in range(8):
            q = [sh.dims[i] * sh.scale if (k >> i) & 1 else 0.0 for i in range(3)]
            pp = _add(sh.pos, _mv(sh.R, q))
            for i in range(3):
                lo[i], hi[i] = min(lo[i], pp[i]), max(hi[i], pp[i])
        return lo, hi

    def join_jointed(self, members, boxes):
        """A jointed part (a car's radio or switches, outside its <vehicle> element) whose
        centre lies inside another loose object's bounds is held there by its joint on
        desktop; joints are not supported, so it becomes part of that object."""
        def bbox(b):
            idxs = members[b]
            return ([min(boxes[i][0][a] for i in idxs) for a in range(3)], [max(boxes[i][1][a] for i in idxs) for a in range(3)])
        hosts = [b for b in members if self.bodies[b].get("kind") != "prop" or not self.bodies[b].get("jointed")]
        host_box = {b: bbox(b) for b in hosts}
        joined = 0
        for b in [b for b in list(members) if self.bodies[b].get("jointed") and self.bodies[b].get("kind") == "prop"]:
            lo, hi = bbox(b)
            c = [(lo[a] + hi[a]) / 2 for a in range(3)]
            best = None
            for h, (hl, hh) in host_box.items():
                if h != b and all(hl[a] <= c[a] <= hh[a] for a in range(3)):
                    v = (hh[0] - hl[0]) * (hh[1] - hl[1]) * (hh[2] - hl[2])
                    if best is None or v < best[0]:
                        best = (v, h)
            if best:
                h = best[1]
                for i in members[b]:
                    self.shapes[i].body = h
                members[h].extend(members.pop(b))
                joined += 1
        if joined:
            self.issues[("flattened", "jointed part joined to the loose object it sits in (no joints)")] = joined

    def solidify(self):
        """Rebuild the fixed world as solid blocks on one grid, every part connected to the
        ground, and each loose object as one solid shape (tdmod_solid.py)."""
        import numpy as np
        import tdmod_solid as SO
        cell = self.cell
        mats = SO.Materials()
        luts = {}

        def lut(pi):
            if pi not in luts:
                luts[pi] = mats.lut(self.palettes[pi])
            return luts[pi]

        def arr(v):
            return np.array(v, dtype=np.float64)

        keep = [s for s in self.shapes if s.ground]
        fixed = [s for s in self.shapes if s.body == 0 and not s.ground and not s.unbreakable]
        merge = [s for s in fixed if SO.on_grid(arr(s.R).reshape(3, 3), s.scale, s.pos, cell)]
        kept_as_is = [s for s in fixed if not SO.on_grid(arr(s.R).reshape(3, 3), s.scale, s.pos, cell)]
        anchors = [s for s in self.shapes if s.body == 0 and not s.ground and s.unbreakable]
        keep += anchors + kept_as_is
        pool = SO.PalettePool()
        out = []  # (ijk, gid, pool index, R, origin (world), scale, body, unbreakable)
        rep = {"fixed_shapes_in": len(fixed), "fixed_merged": len(merge), "fixed_kept_rotated_or_finer": len(kept_as_is)}
        fixed_vox, gh = None, None
        if fixed:
            ii, mm = [], []
            ghost_mat = []  # per kept shape: its most used material, for bridges from it
            # Shapes kept as they are take part as "ghost" voxels (GHOST | shape number):
            # they connect parts and receive bridges, but are not written into the blocks.
            # Written first, so merged voxels in the same cell win.
            for s in kept_as_is:
                ijk, v = SO.raster(s.dense, s.scale, arr(s.R).reshape(3, 3), arr(s.pos), cell)
                ii.append(ijk)
                g = lut(s.pi)[v]
                ghost_mat.append(int(np.bincount(g).argmax()) if len(g) else 1)
                mm.append(np.full(len(ijk), SO.GHOST | (len(ghost_mat) - 1), dtype=np.int32))
            for s in merge:
                ijk, v = SO.raster(s.dense, s.scale, arr(s.R).reshape(3, 3), arr(s.pos), cell)
                ii.append(ijk)
                mm.append(lut(s.pi)[v])
                s.dense = None  # merged: not needed any more
            for s in anchors:  # unbreakable shapes stay as they are; they hold what touches them
                ijk, _ = SO.raster(s.dense, s.scale, arr(s.R).reshape(3, 3), arr(s.pos), cell)
                ii.append(ijk)
                mm.append(np.full(len(ijk), -1, dtype=np.int32))
            vox = SO.Voxels.from_parts(ii, mm)  # empties ii and mm
            del ii, mm
            gh = SO.ground_heights(self.shapes, cell)
            gtest = SO.ground_test(gh, cell) if gh else None
            if getattr(self, "solid_base", True):
                # map.solid: the game never splits the base (h_splitIslands), so no bridges
                rep["fixed"] = {"bridges": 0, "solid_base": True}
            else:
                anchored = vox.mat < 0
                if gtest:
                    c = vox.coords(vox.keys)
                    # a kept shape only approximates its cells: it holds on the ground only where
                    # the whole cell is under the surface
                    ghost = vox.mat >= SO.GHOST
                    anchored |= gtest(c) & ~ghost
                    anchored[ghost] |= gtest(c[ghost] + np.array([0, 1, 0]))
                    del c
                rep["fixed"] = SO.connect(vox, anchored, cell, gtest, big=int(round(SO.WIDE_M / cell)), hold=int(round(SO.HOLD_M / cell)),
                                          ghost_mat=np.array(ghost_mat + [1], dtype=np.int64))
            ok = (vox.mat > 0) & (vox.mat < SO.GHOST)
            keys, g = vox.keys[ok], vox.mat[ok]
            del ok
            fixed_vox = vox  # kept to seat loose objects on the new surfaces
            # Blocks in (bx, by, bz) order, cells in key order inside each, as np.unique(axis=0)
            # on every cell's block row did, but without all cells' coordinates at once.
            bk = vox.block_keys(keys, SO.BLOCK)
            order = np.argsort(bk, kind="stable")
            cuts = np.nonzero(np.diff(bk[order]))[0] + 1
            del bk
            for part in np.split(order, cuts):
                if len(part):  # all fixed shapes may be kept as they are
                    out.append([vox.coords(keys[part]), g[part], None, I3, None, cell, 0, False])
            del keys, g, order
            rep["blocks"] = len(out)
        members = {}
        for s in self.shapes:
            if s.body:
                members.setdefault(s.body, []).append(s)
        joined = {"objects": 0, "bridges": 0, "parts_unconnected": 0}
        for b, shs in members.items():
            if len(shs) == 1 or self.bodies[b].get("kind") == "wheel":
                keep.extend(shs)  # a wheel stays its own body, drawn by the car code
                continue
            B = arr(self.bodies[b]["R"]).reshape(3, 3)
            t = arr(self.bodies[b]["t"])
            cb = cell if any(s.scale >= cell * 0.999 for s in shs) else max(s.scale for s in shs)
            ii, mm, merged, gm = [], [], 0, []
            for s in sorted(shs, key=lambda s: SO.on_grid(B.T @ arr(s.R).reshape(3, 3), s.scale, B.T @ (arr(s.pos) - t), cb)):
                Rr = B.T @ arr(s.R).reshape(3, 3)
                pr = B.T @ (arr(s.pos) - t)
                ijk, v = SO.raster(s.dense, s.scale, Rr, pr, cb)
                ii.append(ijk)
                if SO.on_grid(Rr, s.scale, pr, cb):
                    mm.append(lut(s.pi)[v])
                    merged += 1
                else:  # rotated or finer: stays its own shape in the same body
                    g = lut(s.pi)[v]
                    gm.append(int(np.bincount(g).argmax()) if len(g) else 1)
                    mm.append(np.full(len(ijk), SO.GHOST | (len(gm) - 1), dtype=np.int32))
                    keep.append(s)
            vox = SO.Voxels(np.concatenate(ii), np.concatenate(mm).astype(np.int32))
            r = SO.connect(vox, None, cb, ghost_mat=np.array(gm + [1], dtype=np.int64))
            joined["objects"] += 1
            joined["bridges"] += r["bridges"]
            joined["parts_unconnected"] += r["parts_unconnected"]
            real = vox.mat < SO.GHOST
            if real.any():
                out.append([vox.coords(vox.keys[real]), vox.mat[real], None, self.bodies[b]["R"], (B, t), cb, b, all(s.unbreakable for s in shs)])
            for s in shs:
                if SO.on_grid(B.T @ arr(s.R).reshape(3, 3), s.scale, B.T @ (arr(s.pos) - t), cb):
                    s.dense = None
        rep["loose"] = joined
        # palettes: shared, at most SO.PAL_MAX colours each
        quantized = 0
        for o in out:
            gids, counts = np.unique(o[1], return_counts=True)
            if len(gids) > SO.PAL_MAX:
                m = SO.quantize(gids, counts, mats.entries, SO.PAL_MAX)
                remap = np.arange(len(mats.entries), dtype=np.int64)
                for a, c in m.items():
                    remap[a] = c
                o[1] = remap[o[1]]
                gids = np.unique(o[1])
                quantized += 1
            o[2] = pool.place(set(int(x) for x in gids))
        base = len(self.palettes)
        idx_of = []
        for gs in pool.sets:
            pal = bytearray(S.template_palette())
            m = np.zeros(len(mats.entries), dtype=np.uint8)
            for k, gid in enumerate(sorted(gs)):
                pal[(k + 1) * 34:(k + 2) * 34] = mats.entries[gid]
                m[gid] = k + 1
            pal[0:34] = bytes(34)
            self.palettes.append(pal)
            idx_of.append(m)
        if len(self.palettes) > LIM_PALETTES:
            raise Fatal("palette limit of %d exceeded after building solid blocks" % LIM_PALETTES)
        new = []
        for ijk, g, pi, R, frame, sc, body, unb in out:
            o = ijk.min(0)
            d = ijk.max(0) - o + 1
            dense = np.zeros((d[2], d[1], d[0]), dtype=np.uint8)
            q = ijk - o
            dense[q[:, 2], q[:, 1], q[:, 0]] = idx_of[pi][g]
            if frame is None:
                pos = list(o * sc)
            else:
                B, t = frame
                pos = list(t + B @ (o * sc))
            new.append(PShape(pos, list(R), dense, base + pi, sc, body=body, unbreakable=unb))
        self.shapes = keep + new
        if fixed_vox is not None:
            rep["seated"] = self.seat_loose(fixed_vox, gh)
        # drop palettes nothing uses any more
        used = sorted(set(s.pi for s in self.shapes))
        remap = {p: i for i, p in enumerate(used)}
        self.palettes = [self.palettes[p] for p in used]
        for s in self.shapes:
            s.pi = remap[s.pi]
        self.hm_pi = {k: remap[v] for k, v in self.hm_pi.items() if v in remap}
        self.pal_shared = {k: remap[v] for k, v in self.pal_shared.items() if v in remap}
        self.floor_pi = remap.get(self.floor_pi) if self.floor_pi is not None else None
        self.vb_pi, self.vb_used, self.vb_entries = None, 0, {}  # the walk is over: no new voxbox colours
        rep.update({"palettes": len(pool.sets), "quantized_shapes": quantized, "shapes_out": len(self.shapes)})
        self.solid = rep
        f = rep.get("fixed", {})
        self.issues[("approximation", "fixed world rebuilt as %d solid blocks on one grid, like the Test map" % rep.get("blocks", 0))] = 1
        if f.get("bridges"):
            self.issues[("approximation", "part of the fixed world bridged to the ground or a neighbour (1 voxel wide, <= %.1f m)" % SO.BRIDGE_M)] = f["bridges"]
        if f.get("parts_unconnected_small"):
            self.issues[("approximation", "small part of the fixed world still not connected (more than %.1f m from anything): falls when hit nearby" % SO.BRIDGE_M)] = f["parts_unconnected_small"]
        if joined["objects"]:
            self.issues[("flattened", "loose object made one solid shape from its parts")] = joined["objects"]

    def seat_loose(self, fixed, gh):
        """Rebuilding the fixed world on one grid moves its surfaces by up to half a voxel,
        and sort_loose lets props overlap the world a little; a loose object that starts
        inside a surface is pushed out when it wakes. Move each one up or down (at most
        SEAT_M) to the lowest height where it overlaps nothing fixed: resting on it."""
        import numpy as np
        cell = self.cell
        rng = np.random.default_rng(4)
        x0 = z0 = H = None
        if gh:
            x0, z0, H = gh

        def solid(p):
            ijk = np.floor(p / cell).astype(np.int64)
            hit = np.zeros(len(p), dtype=bool)
            ok = fixed.inside(ijk)
            hit[ok] = fixed.find(fixed.key(ijk[ok])) >= 0
            if H is not None:
                ix, iz = ijk[:, 0] - x0, ijk[:, 2] - z0
                g = (ix >= 0) & (ix < H.shape[1]) & (iz >= 0) & (iz < H.shape[0])
                hit[g] |= p[g, 1] < H[iz[g], ix[g]]
            return hit

        members = {}
        for s in self.shapes:
            if s.body:
                members.setdefault(self.owner(s.body), []).append(s)
        steps = np.round(np.arange(-SEAT_M, SEAT_M + 1e-9, 0.01), 3)
        moved, up, stuck, based = 0, 0, 0, 0
        for b, shs in members.items():
            pts = np.concatenate([self._world_points(s, LOOSE_POINTS // len(shs) + 1, rng) for s in shs])
            pts = pts[pts[:, 1] <= pts[:, 1].min() + 0.6]  # the part that can touch what it stands on
            pts[:, 1] -= min(s.scale for s in shs) * 0.5 - 0.005  # bottom faces, not voxel centres
            over = np.array([solid(pts + np.array([0.0, d, 0.0])).sum() for d in steps])
            if over[steps == 0][0] == 0 and over[steps == -0.01][0] > 0:
                continue  # already resting
            free = np.nonzero(over == 0)[0]
            if not len(free):
                stuck += 1
                if self.bodies[b].get("kind") != "vehicle":
                    # stuck inside the base: it would be pushed out (or fall through)
                    # when woken, so it becomes part of the solid base, as placed
                    for s in shs:
                        s.body = 0
                    based += 1
                continue
            d = float(steps[free[0]])
            if d == 0 or abs(d) >= SEAT_M - 1e-6 and d < 0:
                continue  # free from the bottom of the range: nothing under it to seat on
            for s in shs:
                s.pos = [s.pos[0], s.pos[1] + d, s.pos[2]]
            self.shift_body(b, d)
            moved += 1
            up += d > 0
        return {"moved": moved, "lifted": int(up), "still_overlapping": stuck, "made_part_of_base": based}

    def settle_objects(self, members, boxes, grid, cellsz):
        """Lower every object (prop, dynamic body, vehicle) straight down onto the
        first solid voxel under it, at most SETTLE_MAX_M, as desktop physics drops it
        when the map starts. Lowest objects first, so stacked ones land on the
        settled ones. Moves shape positions and boxes in place."""
        import numpy as np
        rng = np.random.default_rng(2)
        order = sorted(members, key=lambda b: min(boxes[i][0][1] for i in members[b]))
        steps = np.arange(int(round(SETTLE_MAX_M / SETTLE_STEP_M)) + 1) * SETTLE_STEP_M
        moved, gaps, hung = 0, [], 0
        for b in order:
            idxs = members[b]
            if self.bodies[b].get("hangs"):
                hung += 1
                continue
            pts = np.concatenate([self._world_points(self.shapes[i], LOOSE_POINTS // len(idxs) + 1, rng) for i in idxs])
            scale = min(self.shapes[i].scale for i in idxs)
            # The lowest voxel centre of each column of the object.
            col = np.floor(pts[:, [0, 2]] / scale).astype(np.int64)
            key = col[:, 0] * 1000003 + col[:, 1]
            o = np.lexsort((pts[:, 1], key))
            first = np.ones(len(o), dtype=bool)
            first[1:] = key[o][1:] != key[o][:-1]
            bottom = pts[o][first]
            bottom[:, 1] -= scale * 0.5 + 0.01  # just under the bottom face
            lo = [min(boxes[i][0][a] for i in idxs) for a in range(3)]
            hi = [max(boxes[i][1][a] for i in idxs) for a in range(3)]
            near = set()
            for gx in range(int(math.floor(lo[0] / cellsz)), int(math.floor(hi[0] / cellsz)) + 1):
                for gz in range(int(math.floor(lo[2] / cellsz)), int(math.floor(hi[2] / cellsz)) + 1):
                    near.update(grid.get((gx, gz), ()))
            near -= set(idxs)
            near = [j for j in near if boxes[j][1][1] >= lo[1] - SETTLE_MAX_M - 0.1 and boxes[j][0][1] <= hi[1]
                    and all(boxes[j][0][a] <= hi[a] and boxes[j][1][a] >= lo[a] for a in (0, 2))]
            probe = (bottom[None, :, :] - np.array([0.0, 1.0, 0.0])[None, None, :] * steps[:, None, None]).reshape(-1, 3)
            hit = np.zeros(len(probe), dtype=bool)
            for j in near:
                hit |= self._solid_at(self.shapes[j], probe)
            rows = hit.reshape(len(steps), len(bottom)).any(axis=1)
            if not rows.any():
                continue  # nothing under it within reach: hanging or floating, left as placed
            k = int(np.argmax(rows))
            gaps.append(float(steps[k]))
            self.bodies[b]["drop"] = float(steps[k])
            if k == 0:
                continue
            d = float(steps[k])
            for i in idxs:
                sh = self.shapes[i]
                sh.pos = [sh.pos[0], sh.pos[1] - d, sh.pos[2]]
                boxes[i] = ([boxes[i][0][0], boxes[i][0][1] - d, boxes[i][0][2]], [boxes[i][1][0], boxes[i][1][1] - d, boxes[i][1][2]])
            self.shift_body(b, -d)  # keeps parts on its grid
            moved += 1
        g = np.array(gaps) if gaps else np.zeros(1)
        self.settled = {"moved": moved, "on_support": len(gaps), "hanging_by_rope": hung,
                        "drop_m": {"median": round(float(np.median(g)), 3), "p90": round(float(np.percentile(g, 90)), 3), "max": round(float(g.max()), 3)}}
        if moved:
            self.issues[("approximation", "object lowered onto the surface under it (desktop drops it as the map starts)")] = moved

    def sort_loose(self):
        """Everything belongs to the fixed world unless it should move on its own.

        Like the built-in Test map (522 small loose bodies, the rest fixed), an
        object from a Workshop map stays loose only when it is small (props) or a
        vehicle/dynamic body of moderate size, does not overlap the world or
        another object, and rests on something. Others are fixed in place as
        the map shows them: they still break, and broken-off pieces fall."""
        import numpy as np
        rng = np.random.default_rng(1)
        members = self.grouped()
        if not members:
            return
        boxes = [self._box(sh) for sh in self.shapes]
        cellsz = 8.0
        grid = {}
        for i, (lo, hi) in enumerate(boxes):
            for gx in range(int(math.floor(lo[0] / cellsz)), int(math.floor(hi[0] / cellsz)) + 1):
                for gz in range(int(math.floor(lo[2] / cellsz)), int(math.floor(hi[2] / cellsz)) + 1):
                    grid.setdefault((gx, gz), []).append(i)
        self.join_jointed(members, boxes)
        self.settle_objects(members, boxes, grid, cellsz)
        kept, why = 0, {}
        for b, idxs in members.items():
            kind = self.bodies[b].get("kind", "prop")
            lo = [min(boxes[i][0][a] for i in idxs) for a in range(3)]
            hi = [max(boxes[i][1][a] for i in idxs) for a in range(3)]
            size = [hi[a] - lo[a] for a in range(3)]
            volume = size[0] * size[1] * size[2]
            big = LOOSE_PROP if kind == "prop" else LOOSE_VEHICLE
            reason = None
            if volume > big[0] or max(size) > big[1]:
                reason = "larger than a loose object should be"
            else:
                pts = np.concatenate([self._world_points(self.shapes[i], LOOSE_POINTS // len(idxs) + 1, rng) for i in idxs])
                near = set()
                for gx in range(int(math.floor(lo[0] / cellsz)), int(math.floor(hi[0] / cellsz)) + 1):
                    for gz in range(int(math.floor(lo[2] / cellsz)), int(math.floor(hi[2] / cellsz)) + 1):
                        near.update(grid.get((gx, gz), ()))
                near -= set(idxs)
                m = 0.15
                near = [j for j in near if all(boxes[j][0][a] <= hi[a] + m and boxes[j][1][a] >= lo[a] - m for a in range(3))]
                inside = np.zeros(len(pts), dtype=bool)
                for j in near:
                    inside |= self._solid_at(self.shapes[j], pts)
                scale = min(self.shapes[i].scale for i in idxs)
                ybot = pts[:, 1].min()
                bottom = pts[pts[:, 1] <= ybot + scale * 1.01]
                probe = bottom - np.array([0.0, scale * 1.5, 0.0])
                under = np.zeros(len(probe), dtype=bool)
                for j in near:
                    under |= self._solid_at(self.shapes[j], probe)
                if inside.mean() > (LOOSE_OVERLAP_VEHICLE if kind != "prop" else LOOSE_OVERLAP_PROP):
                    reason = "overlaps the world or another object"
                elif under.sum() < max(1, int(0.08 * len(bottom))) and ybot > LOOSE_GROUND_Y:
                    reason = "not resting on anything (hanging or floating)"
            if reason:
                why[reason] = why.get(reason, 0) + 1
                self.bodies[b]["fixed"] = reason
                for i in idxs:
                    self.shapes[i].body = 0
            else:
                kept += 1
        self.loose = {"kept": kept, "fixed": why}
        for r, n in why.items():
            self.issues[("approximation", "loose object fixed into the world: %s" % r)] = n

    # ---- terrain
    def floor_palette(self):
        """Grey palette of the safety floor (the converter's catch floor, not mod content)."""
        if self.floor_pi is None:
            if len(self.palettes) >= LIM_PALETTES:
                raise Fatal("safety floor palette would exceed %d palettes" % LIM_PALETTES)
            pal = bytearray(S.template_palette())
            colors = {1: (.40, .42, .45), 2: (.78, .82, .85), 3: (.34, .37, .40), 4: (.23, .25, .28)}
            for i in range(1, 256):
                pal[i * 34:(i + 1) * 34] = S.make_material(colors.get(i, colors[1]))
            self.floor_pi = len(self.palettes)
            self.palettes.append(pal)
        return self.floor_pi

    def voxscript(self, e, R, t, ctx, ld, md):
        """Teardown's built-in walls/floor/roof/foundation voxscripts, drawn natively, or the
        standard heightmap script."""
        kind = builtin_voxscript(e.get("file"))
        if kind is None:
            return self.heightmap(e, R, t, ctx, ld, md)
        self.issue("approximation", "BUILT-IN/voxscript/%s.lua drawn natively from the PC game's own script (no Lua runs)" % kind)
        vs = VoxScript(self, e, ctx, ld, md)
        BUILTIN_DRAW[kind](vs)
        vs.finish(R, t)

    def heightmap_palette(self, mats):
        """Palette from the script's own materials: 1 rock, 2 dirt, 3/4 grass, 5 tarmac,
        6 tarmac track, 7 tarmac line. Grass tufts are unphysical on desktop; here they
        colour the (dirt) ground surface instead."""
        key = tuple(sorted(mats.items()))
        if key not in self.hm_pi:
            if len(self.palettes) >= LIM_PALETTES:
                raise Fatal("terrain palette would exceed %d palettes" % LIM_PALETTES)
            pal = bytearray(S.template_palette())
            order = ("matRock",) + _HM_MATS
            for i in range(1, 256):
                name = order[i] if i < len(order) else "matRock"
                kind, r, g, b = mats[name]
                mtype = TD_MATERIAL_NAMES.get(kind, 8 if kind == "unphysical" else 4)
                pal[i * 34:(i + 1) * 34] = S.make_material((r, g, b), 1.0, 0.0, mtype)
            self.hm_pi[key] = len(self.palettes)
            self.palettes.append(pal)
        return self.hm_pi[key]

    def heightmap(self, e, R, t, ctx, ld, md):
        import numpy as np
        from PIL import Image
        ref = self.src.resolve(e.get("file"), ctx, ld, md)
        script = self.src.read(ref)
        digest = hashlib.sha256(script).hexdigest()
        std = std_heightmap(script)
        if std is None:
            raise ConvertError("terrain script %s (sha256 %s) is not the PC game's standard heightmap script; its Lua is never run, so this terrain is omitted" % (ref, digest[:12]))
        params, mat_defs = dict(std[0]), std[1]
        par = next((c for c in e if c.tag == "parameters"), None)
        for k in params:
            if par is not None and par.get(k) is not None:
                params[k] = par.get(k)
        # GetColor parameters: the voxscript's <parameters> value, else the script's default
        colors = {k: nums(par.get(k), 4) if par is not None and par.get(k) is not None else v for k, v in std[2].items()}
        mat_defs = {n: (d[0],) + tuple(colors[x[1]][x[2]] if isinstance(x, tuple) else x for x in d[1:]) for n, d in mat_defs.items()}
        # the script's default image is relative to the script, a <parameters> one to the scene
        img_ctx = ctx if par is not None and par.get("file") is not None else ref
        Image.MAX_IMAGE_PIXELS = 32 * 1024 ** 2

        def load(name, where):
            img_ref = self.src.resolve(name, where, ld, md)
            if self.obey:
                return (img_ref,) + obey_heightmap_image(self.src.read(img_ref), img_ref)
            im = Image.open(io.BytesIO(self.src.read(img_ref)))
            w, h = im.size
            if w < 2 or h < 2 or w * h > 32 * 1024 ** 2:
                raise Fatal("heightmap dimensions exceed limit")
            return img_ref, w, h, np.asarray(im.convert("RGBA"))
        try:
            img_ref, w, h, pix = load(params["file"], img_ctx)
        except Fatal:
            raise
        except ConvertError as first:
            # the multiplayer form's fallback images, in order, relative to the script like its
            # default image; none loads: the first image's error
            for name in std[4]:
                try:
                    img_ref, w, h, pix = load(name, ref)
                    break
                except Fatal:
                    raise
                except ConvertError:
                    pass
            else:
                raise first
        try:
            scale = float(params["scale"])
        except ValueError:
            raise ConvertError("heightmap scale %r is not a number" % params["scale"])
        if not (0 < scale <= 1024):
            raise ConvertError("unsupported terrain height scale")
        step = getattr(self, "ground_step", self.step)
        cell = step * 0.1
        edge = std[3]  # tiles to the last pixel: one more column and row
        nx, nz = -(-(w - 1 + edge) // step), -(-(h - 1 + edge) // step)
        base = 2
        pi = self.heightmap_palette(mat_defs)
        tiles = 0
        lo, hi = math.inf, -math.inf
        for z0 in range(0, nz, 128):
            for x0 in range(0, nx, 128):
                dx, dz = min(128, nx - x0), min(128, nz - z0)
                ix = np.minimum(w - 2 + edge, (x0 + np.arange(dx)) * step + step // 2)
                iz = np.minimum(h - 2 + edge, (z0 + np.arange(dz)) * step + step // 2)
                px = pix[iz[:, None], ix[None, :]]
                height_vox = np.floor(px[..., 0].astype(np.float64) * scale / 255)
                heights = np.maximum(1, np.ceil((base / 0.1 + height_vox) / step)).astype(np.int64)
                # Red = height, green = grass amount, blue = roads (20 track, 10 line, other
                # non-zero tarmac). Grass density is dithered by a fixed per-column hash.
                hsh = ((iz[:, None].astype(np.uint32) * np.uint32(73856093))
                       ^ (ix[None, :].astype(np.uint32) * np.uint32(19349663)))
                green, blue = px[..., 1], px[..., 2]
                mats = np.full(green.shape, 2, np.uint8)
                mats[green > ((hsh >> 8) & 255)] = 3
                mats[(mats == 3) & ((hsh >> 16) & 1 == 1)] = 4
                mats[blue > 0] = 5
                mats[blue == 20] = 6
                mats[blue == 10] = 7
                # A solid crust GROUND_CRUST_M thick under the surface, not columns down to the
                # foundation: at 0.1 m the full columns came to over a billion voxels.
                crust = max(2, int(math.ceil(GROUND_CRUST_M / cell)))
                y0 = max(0, int(heights.min()) - crust)
                dy = int(heights.max()) - y0
                if dx * dy * dz > LIM_DENSE:
                    raise Fatal("terrain tile grid exceeds limit")
                self.work += dx * dy * dz
                ys = np.arange(y0, y0 + dy)[None, :, None]
                top = heights[:, None, :]
                dense = np.where((ys < top) & (ys >= top - crust), np.where(ys == top - 1, mats[:, None, :], np.uint8(1)),
                                 np.uint8(0)).astype(np.uint8)
                lo = min(lo, -base + float(heights.min()) * cell)
                hi = max(hi, -base + float(heights.max()) * cell)
                pos = _add(t, _mv(R, [x0 * cell, -base + y0 * cell, z0 * cell]))
                self.push(dense, pos, R, pi, cell, ground=True)
                self.ground_shapes += 1
                tiles += 1
        self.terrain.append({"generator": ref, "generator_sha256": digest, "heightmap": img_ref, "image_size": [w, h],
                             "height_scale": scale, "footprint_m": [nx * cell, nz * cell], "surface_y_range_m": [lo, hi],
                             "tiles": tiles, "foundation_depth_m": base})
        self.issue("approximation", "standard heightmap script built as solid terrain with the mod's materials (red = height, green = grass colour, blue = roads; grass tufts become grass-coloured ground); its Lua is not run")

    def safety_floor(self):
        import numpy as np
        if not self.safety:
            return
        lo, hi = self.bounds
        cell, margin = max(0.4, self.cell), 8
        x0 = math.floor((lo[0] - margin) / cell) * cell
        z0 = math.floor((lo[2] - margin) / cell) * cell
        nx = math.ceil((hi[0] - lo[0] + margin * 2) / cell)
        nz = math.ceil((hi[2] - lo[2] + margin * 2) / cell)
        top = math.floor((lo[1] - 1) / cell) * cell
        dy = math.ceil(2 / cell)
        pi = self.floor_palette()
        tiles = 0
        for z in range(0, nz, 256):
            for x in range(0, nx, 256):
                dx, dz = min(256, nx - x), min(256, nz - z)
                dense = np.full((dz, dy, dx), 4, dtype=np.uint8)
                self.push(dense, [x0 + x * cell, top - dy * cell, z0 + z * cell], I3, pi, cell, ground=True, floor=True)
                self.ground_shapes += 1
                tiles += 1
        self.floor_info = {"tiles": tiles, "top_y": top, "thickness_m": dy * cell, "bounds_xz": [x0, z0, x0 + nx * cell, z0 + nz * cell]}

    # ---- snow
    def bake_snow(self, depth=1):
        """Recolour the top voxel of every sky-exposed column to a snow material."""
        import numpy as np
        rep = {"voxels": 0, "shapes_touched": 0, "skipped_tilted_shapes": 0, "reused_indices": [], "palettes_extended": 0}
        shapes = [s for s in self.shapes if not s.floor]
        usage = {}
        for s in self.shapes:
            u = usage.setdefault(s.pi, np.zeros(256, dtype=np.int64))
            u += np.bincount(s.dense.ravel(), minlength=256)
        snow_idx = {}
        snow_mat = S.make_material(SNOW_RGB, 1.0, 0.0)
        for pi, u in usage.items():
            free = [i for i in range(1, 256) if u[i] == 0]
            if free:
                idx = free[0]
            else:
                idx = int(min(range(1, 256), key=lambda i: u[i]))
                rep["reused_indices"].append({"palette": pi, "index": idx, "voxels_recoloured": int(u[idx])})
            snow_idx[pi] = idx
            self.palettes[pi] = bytearray(S.set_material(self.palettes[pi], idx, snow_mat))
            rep["palettes_extended"] += 1
        g = self.cell
        lo, hi = self.bounds
        gx0, gz0 = math.floor(lo[0] / g) - 1, math.floor(lo[2] / g) - 1
        ncx, ncz = int(math.ceil((hi[0] - lo[0]) / g)) + 4, int(math.ceil((hi[2] - lo[2]) / g)) + 4
        if ncx * ncz > 96 * 1024 ** 2:  # 0.1 m maps need ~40 M columns
            self.issue("omitted", "snow baking skipped: map footprint is too large for the column grid")
            return rep
        H = np.full((ncz, ncx), -1e9, dtype=np.float32)
        nonsnow = {}
        for pi in usage:
            m = np.zeros(256, dtype=bool)
            pal = self.palettes[pi]
            for i in range(1, 256):
                mt, rgb, alpha, em = S.material(pal, i)
                m[i] = alpha >= 0.999 and em <= 0.0
            nonsnow[pi] = m
        cols = []

        def columns(s):
            dz, dy, dx = s.dense.shape
            nz = s.dense != 0
            has = nz.any(axis=1)
            if s.R[4] > 0:
                top = dy - 1 - np.argmax(nz[:, ::-1, :], axis=1)
                ytop = s.pos[1] + (top + 1) * s.scale * s.R[4]
            else:
                top = np.argmax(nz, axis=1)
                ytop = s.pos[1] + top * s.scale * s.R[4]
            lx = (np.arange(dx) + 0.5) * s.scale
            lz = (np.arange(dz) + 0.5) * s.scale
            wx = s.pos[0] + s.R[0] * lx[None, :] + s.R[2] * lz[:, None]
            wz = s.pos[2] + s.R[6] * lx[None, :] + s.R[8] * lz[:, None]
            ix = np.floor(wx / g).astype(np.int64) - gx0
            iz = np.floor(wz / g).astype(np.int64) - gz0
            return has, top, ytop, ix, iz

        for s in shapes:
            if abs(s.R[4]) < 0.999:
                rep["skipped_tilted_shapes"] += 1
                cols.append(None)
                continue
            c = columns(s)
            cols.append(c)
            has, top, ytop, ix, iz = c
            ok = has & (ix >= 0) & (ix < ncx) & (iz >= 0) & (iz < ncz)
            np.maximum.at(H, (iz[ok], ix[ok]), ytop[ok].astype(np.float32))
        tol = g * 0.5
        for s, c in zip(shapes, cols):
            if c is None:
                continue
            has, top, ytop, ix, iz = c
            ok = has & (ix >= 0) & (ix < ncx) & (iz >= 0) & (iz < ncz)
            hz = np.full(has.shape, 1e9, dtype=np.float32)
            hz[ok] = H[iz[ok], ix[ok]]
            exposed = ok & (ytop >= hz - tol)
            zi, xi = np.nonzero(exposed)
            if not len(zi):
                continue
            ti = top[zi, xi]
            sel = nonsnow[s.pi][s.dense[zi, ti, xi]]
            zi, xi, ti = zi[sel], xi[sel], ti[sel]
            if not len(zi):
                continue
            idx = snow_idx[s.pi]
            s.dense[zi, ti, xi] = idx
            n = len(zi)
            if depth > 1:
                tj = ti - 1 if s.R[4] > 0 else ti + 1
                okj = (tj >= 0) & (tj < s.dense.shape[1])
                zj, xj, tj = zi[okj], xi[okj], tj[okj]
                below = s.dense[zj, tj, xj]
                m2 = (below != 0) & nonsnow[s.pi][below]
                s.dense[zj[m2], tj[m2], xj[m2]] = idx
                n += int(m2.sum())
            rep["voxels"] += n
            rep["shapes_touched"] += 1
        for r in rep["reused_indices"]:
            self.issue("approximation", "snow: palette %d had no free index, index %d reused (%d voxels recoloured)" % (r["palette"], r["index"], r["voxels_recoloured"]))
        if rep["skipped_tilted_shapes"]:
            self.issue("approximation", "snow: %d tilted shapes got no snow" % rep["skipped_tilted_shapes"])
        return rep

    # ---- run
    def run(self, scene_name, env_override=None, snow_depth=1):
        if not self.src.has(scene_name):
            xmls = sorted(v[0] for v in self.src.entries.values() if v[0].lower().endswith(".xml") and "/" not in v[0])
            raise ConvertError("scene XML %r not found in the mod; top-level XML files: %s (pass --xml)" % (scene_name, ", ".join(xmls[:12]) or "none"))
        scene_name = self.src.entries[scene_name.lower()][0]
        root, replaced = parse_xml_bytes(self.src.read(scene_name), name=scene_name)
        if replaced:
            self.issue("approximation", "source XML contains invalid UTF-8; replacement characters kept")
        dir_ = scene_name[:scene_name.rfind("/") + 1]
        parts = scene_name.split("/")
        md = parts[0] + "/" if len(parts) > 1 else ""
        stem = re.sub(r"\.xml$", "", scene_name, flags=re.I) + "/"
        ld = stem if any(k.startswith(stem.lower()) for k in self.src.entries) else dir_
        self.walk(root, I3, [0.0] * 3, scene_name, ld, md, (scene_name,))
        self.carve_holes()
        if not self.shapes:
            raise ConvertError("no supported voxel geometry was found in %s" % scene_name)
        if not self.obey:  # obey the mod: loose/fixed exactly as the XML says, no heuristics
            self.sort_loose()
            if getattr(self, "solid_blocks", True):
                self.solidify()
        self.safety_floor()
        if self.obey:
            tdmod_obey.resolve(self)
        if not self.partial and any(k[0] == "omitted" for k in self.issues):
            raise ConvertError("unsupported source features found; rerun without --strict to omit them")
        return root


# ---------------------------------------------------------------- environment / assembly
ENV_NIGHT_FOG = (0.08, 0.10, 0.16)
# Overcast winter haze: light blue-grey, starting close, thick by ~200 m (fog params:
# start, end, amount, exponent; the day preset is 50/150/1/4).
ENV_SNOW_FOG = (0.70, 0.74, 0.80)
ENV_SNOW_FOG_PARAMS = (15.0, 220.0, 0.9, 2.0)
# --fog heavy: a thick grey-white haze (user request: "foggy sky and foggy environment").
FOG_HEAVY = ((0.76, 0.79, 0.83), (4.0, 130.0, 1.0, 1.4))


def pick_env(env, override="auto"):
    """(preset, mode) from the Workshop <environment> element; mode is "night", "snow" or None."""
    tpl = ((env or {}).get("template") or "").lower()
    sky = ((env or {}).get("skybox") or "").lower()
    key = override if override != "auto" else None
    if key is None:
        text = tpl + " " + sky
        # Snow templates (even winter_night_snow) look like a bright overcast day on
        # desktop (user's reference video of Russian Town Winter): day sky, grey haze.
        if "snow" in text or "winter" in text:
            key = "snow"
        elif "night" in text:
            key = "night"
        elif any(w in text for w in ("sunset", "dusk", "evening")):
            key = "sunset"
        elif any(w in text for w in ("dawn", "sunrise", "morning")):
            key = "dawn"
        else:
            key = "day"
    preset = {"night": "dawn", "snow": "day"}.get(key, key)
    return preset, (key if key in ("night", "snow") else None)


def snow_amount(env):
    if not env:
        return None, None
    attrs = {k.lower(): v for k, v in env.items()}
    on_ground = str(attrs.get("snowonground", "")).lower() in ("true", "1")
    amount = None
    if attrs.get("snowamount"):
        try:
            amount = float(attrs["snowamount"].split()[0])
        except (ValueError, IndexError):
            amount = None
    elif "snow" in (attrs.get("template") or "").lower():
        amount = 0.3
    if amount is not None:
        amount = round(max(0.0, min(1.0, amount)), 3)
    return amount, on_ground


def ascii_text(s, limit, default=""):
    s = unicodedata.normalize("NFKD", s or "")
    s = "".join(c if 32 <= ord(c) < 127 else " " for c in s.encode("ascii", "ignore").decode())
    s = re.sub(r"[ \t]+", " ", s).strip()
    return (s[:limit].rstrip() or default)


def slugify(name):
    s = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
    s = s[:32].strip("-")
    while len(s) < 3:
        s += "x"
    return s


def read_info(src):
    out = {}
    if src.has("info.txt"):
        for line in src.read("info.txt").decode("utf-8", "replace").splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                out[k.strip().lower()] = v.strip()
    return out


def guess_category(text):
    t = text.lower()
    for cat, words in (("lab", ("lab",)), ("village", ("village", "farm", "countryside")),
                       ("city", ("town", "city", "street", "downtown", "urban")), ("test", ("test", "sandbox"))):
        if any(w in t for w in words):
            return cat
    return "other"


def obey_preview(src):
    """Obey mode: the phone builder copies the preview and never re-encodes it. The first of
    preview.jpg, preview.jpeg and preview.png that exists is kept byte for byte when it is a
    JPEG (FF D8 FF) of at most 1 MiB; anything else means no preview."""
    for name in ("preview.jpg", "preview.jpeg", "preview.png"):
        if src.has(name):
            if src.size(name) > MIB:
                return None
            data = src.read(name)
            return data if data[:3] == b"\xff\xd8\xff" else None
    return None


def make_preview(src):
    from PIL import Image
    for name in ("preview.jpg", "preview.jpeg", "preview.png"):
        if src.has(name):
            im = Image.open(io.BytesIO(src.read(name))).convert("RGB")
            im.thumbnail((512, 512))
            for q in (88, 78, 65, 50):
                b = io.BytesIO()
                im.save(b, "JPEG", quality=q, optimize=True)
                if len(b.getvalue()) <= MIB:
                    return b.getvalue()
    return None


def classic_entities(cv, log):
    """Bodies, shapes and lights as converted before obey mode (v40-v45): the fixed world,
    one root body per loose object, drivable cars listed for mod.json map.vehicles."""
    # Cars: a loose vehicle with 3 to 6 wheel bodies is drivable (mod.json map.vehicles);
    # any other vehicle's wheels become part of it.
    has = {}
    for sh in cv.shapes:
        has[sh.body] = True
    wheels_of = {}
    for k, b in enumerate(cv.bodies):
        if b is not None and b.get("kind") == "wheel" and has.get(k):
            wheels_of.setdefault(b["parent"], []).append(k)
    drivable = {v: ws for v, ws in wheels_of.items() if has.get(v) and 3 <= len(ws) <= 6}
    for sh in cv.shapes:
        b = cv.bodies[sh.body]
        if b is not None and b.get("kind") == "wheel" and b["parent"] not in drivable:
            sh.body = b["parent"] if has.get(b["parent"]) else 0
    groups = [[] for _ in cv.bodies]
    nid = len(cv.bodies) + 1
    for sh in cv.shapes:
        pos, R = sh.pos, sh.R
        b = cv.bodies[sh.body]
        if b is not None:  # shape transforms are relative to their body
            bt = [b["R"][0], b["R"][3], b["R"][6], b["R"][1], b["R"][4], b["R"][7], b["R"][2], b["R"][5], b["R"][8]]
            pos = _mv(bt, [pos[i] - b["t"][i] for i in range(3)])
            R = _mul(bt, R)
        hdr = S.new_shape_header(pos, S.quat_from_matrix(R), sh.pi, sh.density, sh.collide)
        e = S.Shape(nid, hdr, sh.dims, S.rle_encode(sh.dense.ravel()), sh.pi, sh.scale,
                    tags=[("unbreakable", "")] if (sh.ground or sh.unbreakable) else [])
        groups[sh.body].append(e)
        nid += 1
        sh.dense = None
    roots = [S.new_body(1, groups[0])]
    dynamic = 0
    index = {0: 0}  # converter body -> the engine's body index (bodies in file order)
    for k in range(1, len(cv.bodies)):
        if groups[k]:
            b = cv.bodies[k]
            e = S.new_dynamic_body(k + 1, b["t"], S.quat_from_matrix(b["R"]), groups[k])
            if b.get("kind") == "wheel":
                pl = bytearray(e.payload)
                pl[53] = 0  # wheels are static bodies, as in the built-in maps
                e.payload = bytes(pl)
            else:
                dynamic += 1
            index[k] = len(roots)
            roots.append(e)
    vehicles = [[index[v]] + [index[w] for w in ws] for v, ws in sorted(drivable.items()) if v in index and all(w in index for w in ws)]
    cv.vehicles = vehicles[:MAX_VEHICLES]
    if vehicles:
        cv.issues[("approximation", "drivable car (chassis and %s wheels): driven by the game's car code" % "3-6")] = len(cv.vehicles)
    log("drivable cars: %d" % len(cv.vehicles))
    log("loose bodies: %d (%s)" % (dynamic, ", ".join("%d fixed: %s" % (n, r) for r, n in getattr(cv, "loose", {}).get("fixed", {}).items()) or "none fixed"))
    for pos, q, col, *_ in cv.lights:
        roots.append(S.new_light(nid, pos, q, col))
        nid += 1
    return roots


def convert_map(src_path, out_dir, voxel=0.4, xml="main.xml", mod_id=None, name=None, category=None, env_override="auto",
                snow=True, snow_depth=1, strict=False, safety=True, spawn=None, log=print, ground_voxel=None, fog="auto", solid=True,
                obey=False, layers="", data=()):
    """obey: build the map as the mod describes it (map loader rewrite): every body loose or
    fixed as its XML says, no sorting, settling or solid blocks, and the base may break.
    data: ZIPs or folders of the player's own PC game data, for BUILT-IN/ paths (DataPacks)."""
    if obey:
        solid = False
    step = int(round(voxel * 10))
    if step not in (1, 2, 4) or abs(step - voxel * 10) > 1e-6:
        raise ConvertError("--voxel must be 0.1, 0.2 or 0.4 (metres per voxel)")
    # The heightmap ground is smooth: 0.2 m looks the same as 0.1 m at an eighth of the voxels.
    # obey: the heightmap voxscript draws in the map's own voxels, so the ground follows --voxel.
    gstep = int(round((ground_voxel or (voxel if obey else max(voxel, 0.2))) * 10))
    if gstep not in (1, 2, 4):
        raise ConvertError("--ground-voxel must be 0.1, 0.2 or 0.4 (metres per voxel)")
    src = Source(src_path)
    if data:
        src.data = DataPacks(list(data))
    cv = Converter(src, step, partial=not strict, safety=safety, spawn=nums(spawn) if spawn else None)
    cv.ground_step = gstep
    cv.solid_base = solid
    cv.obey = obey
    cv.layers = frozenset((layers or "").split())
    log("reading %s ..." % xml)
    cv.run(xml)
    snow_amt, on_ground = snow_amount(cv.env)
    snow_report = None
    if snow and on_ground:
        log("baking snow onto sky-exposed surfaces ...")
        snow_report = cv.bake_snow(snow_depth)
    preset, mode = pick_env(cv.env, env_override)
    night = mode == "night"
    if cv.env:
        cv.issue("approximation", "environment %r mapped to the %s sky%s; other environment settings are not supported" % (
            cv.env.get("template", "(custom)"), S._SKY[preset].split("/")[-1],
            " with night fog colour" if night else " with overcast winter haze" if mode == "snow" else ""))
    else:
        cv.issue("inherited", "no <environment>: using the %s sky" % preset)
    lo, hi = cv.bounds
    margin = 10
    boundary = [(lo[0] - margin, lo[2] - margin), (hi[0] + margin, lo[2] - margin), (hi[0] + margin, hi[2] + margin), (lo[0] - margin, hi[2] + margin)]
    header = S.template_header(boundary, preset)
    if night:
        header.fog_color = ENV_NIGHT_FOG
    elif mode == "snow":
        header.fog_color = ENV_SNOW_FOG
        header.fog_params = ENV_SNOW_FOG_PARAMS
    attrs = {k.lower(): v for k, v in (cv.env or {}).items()}
    try:
        if attrs.get("fogcolor"):
            header.fog_color = nums(attrs["fogcolor"])
        if attrs.get("fogparams"):
            header.fog_params = nums(attrs["fogparams"], 4)
    except ConvertError as e:
        cv.issue("omitted", "environment fog attributes ignored: %s" % e)
    if fog == "heavy":
        header.fog_color, header.fog_params = FOG_HEAVY
    elif fog == "none":
        header.fog_params = (0.0, 5000.0, 0.0, 1.0)
    spawn_pos = cv.spawn_override or (cv.spawn["pos"] if cv.spawn else None)
    if spawn_pos:
        header.spawn_pos = spawn_pos
        header.spawn_quat = S.quat_from_matrix(cv.spawn["R"] if cv.spawn else I3)
    else:
        cv.issue("inherited", "no spawnpoint: inherited template spawn (0,18,45)")
    log("serialising %d shapes ..." % len(cv.shapes))
    obey_counts = None
    if obey:
        roots, obey_counts = tdmod_obey.assemble(cv, log)
        cv.vehicles = []  # obey: engine vehicle and wheel entities instead of mod.json map.vehicles
    else:
        roots = classic_entities(cv, log)
    rd = S._R(S.template_registry())
    registry = [(rd.cstr(), rd.cstr()) for _ in range(rd.u32())]
    scene = S.Scene(header, [bytes(p) for p in cv.palettes], registry, roots)
    # obey: level 6, as fast to build on the phone at 0.1 m (level 9: 58 s for an 88 MB scene, 6: 6.5 s; 7 % bigger)
    blob = S.dump(scene, 6 if obey else 9)
    stats = S.validate(blob)
    log("scene validated: %s" % stats)
    info = read_info(src)
    mname = ascii_text(name or info.get("name"), 40, "Converted Map")
    mid = mod_id or slugify(mname)
    if not ID_RE.match(mid):
        raise ConvertError("generated id %r is invalid; pass --id" % mid)
    desc = ascii_text(info.get("description"), 300)
    ver = info.get("version", "")
    ver = ver if VERSION_RE.match(ver) else "1.0.0"
    tags = []
    for t in re.split(r"[,;]", info.get("tags", "")):
        t = re.sub(r"[^A-Za-z0-9 ]", "", ascii_text(t, 16)).strip()
        if t and t not in tags:
            tags.append(t)
    if snow_amt and "Snow" not in tags:
        tags.append("Snow")
    tags = tags[:5]
    manifest = {
        "format": 1, "id": mid, "name": mname, "version": ver,
        "author": ascii_text(info.get("author"), 32, "Unknown"), "type": "map", "description": desc, "tags": tags,
        "requires": {"game": CONVERT_GAME},
        "map": {"scene": SCENE_PATH, "category": category or guess_category(mname + " " + " ".join(tags))},
    }
    if snow_amt is not None:
        manifest["map"]["weather"] = {"snow": snow_amt, "snowonground": bool(on_ground)}
    # The mod system's own options (game 39): the fog the scene was built with, a
    # solid base and the drivable cars, so the game applies them with its engine.
    fc, fp = header.fog_color, header.fog_params
    manifest["map"].setdefault("weather", {})["fog"] = {
        "color": [round(min(1.0, max(0.0, c)), 3) for c in fc],
        "start": round(max(0.0, fp[0]), 2), "end": round(min(5000.0, max(fp[0] + 1, fp[1])), 2),
        "density": round(min(1.0, max(0.0, fp[2])), 3), "exponent": round(min(16.0, max(0.1, fp[3])), 3)}
    if solid:
        manifest["map"]["solid"] = True
    if getattr(cv, "vehicles", None):
        manifest["map"]["vehicles"] = cv.vehicles
    preview = obey_preview(src) if obey else make_preview(src)
    if preview:
        manifest["preview"] = "preview.jpg"
    files = {"mod.json": (json.dumps(manifest, indent=2) + "\n").encode(), SCENE_PATH: blob}
    if preview:
        files["preview.jpg"] = preview
    vp, _ = validate_archive(build_archive(files))
    if vp.errors:
        raise ConvertError("generated mod is invalid: " + " | ".join(vp.errors))
    os.makedirs(os.path.join(out_dir, "map"), exist_ok=True)
    for n, d in files.items():
        with open(os.path.join(out_dir, n), "wb") as fh:
            fh.write(d)
    omitted = {}
    for (kind, msg), n in cv.issues.items():
        omitted.setdefault(kind, []).append({"message": msg, "count": n})
    report = {
        "tool": "tdmod_pack.py convert-map", "source": os.path.abspath(src_path), "xml": xml, "layers": layers or "", "voxel_m": step / 10,
        "shapes": stats["shapes"], "ground_shapes": cv.ground_shapes, "palettes": stats["palettes"], "lights": stats["lights"],
        "voxel_cells": stats["voxel_cells"], "raw_bytes": stats["expanded_bytes"], "scene_bytes": len(blob),
        "scene_sha256": hashlib.sha256(blob).hexdigest(), "bounds": cv.bounds, "spawn": spawn_pos,
        "terrain": cv.terrain, "safety_floor": cv.floor_info, "solid": getattr(cv, "solid", None), "settled": getattr(cv, "settled", None), "snow": snow_report, "weather": manifest["map"].get("weather"),
        "obey": obey_counts, "holes": cv.hole_info,
        "builtin_data": {"packs": len(src.data.packs), "files_used": len(src.data_used)} if src.data is not None else None,
        "environment": {"source": cv.env, "preset": preset, "night": night, "mode": mode,
                        "sky": header.sky, "fog_color": header.fog_color, "fog_params": header.fog_params},
        "source_entities": cv.counts, "issues": omitted, "manifest": manifest,
    }
    rp = out_dir.rstrip("/\\") + ".conversion-report.json"
    with open(rp, "w") as fh:
        json.dump(report, fh, indent=2, default=list)
    report["report_path"] = rp
    return report


def cmd_convert(a):
    try:
        rep = convert_map(a.source, a.out, a.voxel, a.xml, a.id, a.name, a.category, a.env, not a.no_snow, a.snow_depth,
                          a.strict, not a.no_floor, a.spawn, ground_voxel=a.ground_voxel, fog=a.fog, solid=not a.no_solid, obey=a.obey,
                          layers=a.layers, data=a.data)
    except ConvertError as e:
        print("ERROR convert-map: %s" % e)
        return 1
    except ImportError as e:
        print("ERROR convert-map: missing Python package (%s); run: pip install numpy pillow scipy" % e)
        return 1
    print("OK converted %s -> %s" % (a.source, a.out))
    print("  shapes %d (ground %d), palettes %d, lights %d, voxel cells %d" % (rep["shapes"], rep["ground_shapes"], rep["palettes"], rep["lights"], rep["voxel_cells"]))
    print("  scene.bin %d bytes (raw %d), sha256 %s" % (rep["scene_bytes"], rep["raw_bytes"], rep["scene_sha256"]))
    if rep["snow"]:
        print("  snow voxels %d in %d shapes; weather %s" % (rep["snow"]["voxels"], rep["snow"]["shapes_touched"], rep["weather"]))
    for kind in ("approximation", "inherited", "flattened", "omitted"):
        items = rep["issues"].get(kind, [])
        for it in sorted(items, key=lambda i: -i["count"])[:8]:
            print("  %s: %s (x%d)" % (kind, it["message"], it["count"]))
        if len(items) > 8:
            print("  %s: ... and %d more kinds (see report)" % (kind, len(items) - 8))
    print("  report: %s" % rep["report_path"])
    print("next: python3 tools/tdmod_pack.py pack %s -o <name>.tdmod" % a.out)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(prog="tdmod_pack.py", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("validate", help="check a .tdmod archive")
    v.add_argument("file")
    pk = sub.add_parser("pack", help="folder with mod.json -> deterministic .tdmod")
    pk.add_argument("folder")
    pk.add_argument("-o", "--out", required=True)
    c = sub.add_parser("convert-map", help="Workshop main.xml + .vox -> mod folder (mod.json, map/scene.bin, preview.jpg)")
    c.add_argument("source", help="Workshop mod folder or .zip")
    c.add_argument("-o", "--out", required=True, help="output mod folder")
    c.add_argument("--voxel", type=float, default=0.4, help="metres per voxel: 0.4 (default, lightweight) or 0.2 / 0.1 (full desktop detail)")
    c.add_argument("--ground-voxel", type=float, default=None,
                   help="metres per voxel for the heightmap ground (default: --voxel, but at least 0.2)")
    c.add_argument("--xml", default="main.xml")
    c.add_argument("--data", action="append", default=[], metavar="ZIP",
                   help="a ZIP (or folder) of your own PC game data folders (vox, brush, prefab, voxscript) for BUILT-IN/ paths; repeatable")
    c.add_argument("--layers", default="", help="the layers the level starts with, as StartLevel's third argument (\"day\")")
    c.add_argument("--id")
    c.add_argument("--name")
    c.add_argument("--category", choices=CATEGORIES)
    c.add_argument("--env", choices=("auto", "day", "dawn", "sunset", "night", "snow"), default="auto")
    c.add_argument("--snow-depth", type=int, choices=(1, 2), default=1)
    c.add_argument("--no-snow", action="store_true", help="do not bake snow onto surfaces")
    c.add_argument("--no-floor", action="store_true", help="skip the safety floor under the map")
    c.add_argument("--strict", action="store_true", help="fail instead of omitting unsupported features")
    c.add_argument("--spawn", help="override spawn position, e.g. '0 5 0'")
    c.add_argument("--fog", choices=("auto", "heavy", "none"), default="auto",
                   help="map fog: from the map (auto), a thick haze (heavy) or none; written to mod.json map.weather.fog")
    c.add_argument("--obey", action="store_true",
                   help="build the map exactly as the mod describes it: every object loose or fixed as its XML "
                        "says, no sorting, settling or solid blocks (map loader rewrite)")
    c.add_argument("--no-solid", action="store_true",
                   help="let the base break into falling pieces (default: map.solid, the base stays whole)")
    a = ap.parse_args(argv)
    if a.cmd == "validate":
        return cmd_validate(a.file)
    if a.cmd == "pack":
        return cmd_pack(a.folder, a.out)
    return cmd_convert(a)


if __name__ == "__main__":
    sys.exit(main())
