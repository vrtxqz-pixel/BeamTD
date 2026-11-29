#!/usr/bin/env python3
"""Tests for tdmod_pack.py / tdmod_scene.py. Run: python3 tools/test_tdmod.py (no pytest)."""
import io
import json
import math
import os
import struct
import sys
import tempfile
import traceback
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tdmod_pack as P  # noqa: E402
import tdmod_scene as S  # noqa: E402
import numpy as np  # noqa: E402

BUILTIN = "/tmp/apk/x/assets/bin"


# ------------------------------------------------------------------ helpers
def tiny_scene(shapes=1, dims=(4, 3, 4)):
    ents = []
    for i in range(shapes):
        dense = np.ones(dims[0] * dims[1] * dims[2], dtype=np.uint8)
        hdr = S.new_shape_header([i * 2.0, 0.0, 0.0], [0, 0, 0, 1], 0)
        ents.append(S.Shape(2 + i, hdr, dims, S.rle_encode(dense), 0, 0.1))
    rd = S._R(S.template_registry())
    reg = [(rd.cstr(), rd.cstr()) for _ in range(rd.u32())]
    sc = S.Scene(S.template_header([(-10, -10), (10, -10), (10, 10), (-10, 10)], "day"),
                 [S.template_palette()], reg, [S.new_body(1, ents)])
    return S.dump(sc)


def manifest(**over):
    m = {"format": 1, "id": "test-map", "name": "Test Map", "version": "1.0.0", "author": "Tester", "type": "map",
         "description": "A tiny test map.", "tags": ["Test"], "requires": {"game": 38},
         "map": {"scene": "map/scene.bin", "category": "other"}}
    for k, v in over.items():
        if v is None:
            m.pop(k, None)
        else:
            m[k] = v
    return m


def jbytes(m):
    return json.dumps(m).encode()


def make_zip(files, infos=None):
    """files: {name: bytes}; infos: {name: ZipInfo overrides applied before writing}."""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
        for n, d in files.items():
            zi = zipfile.ZipInfo(n, (2020, 1, 1, 0, 0, 0))
            zi.external_attr = 0o100644 << 16
            zi.create_system = 3
            zi.compress_type = zipfile.ZIP_DEFLATED
            if infos and n in infos:
                infos[n](zi)
            zf.writestr(zi, d)
    return buf.getvalue()


def good_files(**mover):
    return {"mod.json": jbytes(manifest(**mover)), "map/scene.bin": tiny_scene()}


def check(data):
    p, info = P.validate_archive(data)
    return p.errors, p.warnings, info


def expect_error(data, *needles):
    errs, _, _ = check(data)
    text = "\n".join(errs)
    assert errs, "archive was accepted but should be rejected (%s)" % (needles,)
    for n in needles:
        assert n in text, "missing %r in errors:\n%s" % (n, text)
    for e in errs:
        assert e.startswith("ERROR ") and "\n" not in e


def patch_headers(data, name, central=None, local=None):
    """Rewrite raw header fields of one entry. central/local: callables on a bytearray + offset."""
    b = bytearray(data)
    nb = name.encode()
    pos = 0
    while True:
        pos = b.find(b"PK\x01\x02", pos)
        if pos < 0:
            raise AssertionError("entry not found")
        nlen = struct.unpack_from("<H", b, pos + 28)[0]
        if bytes(b[pos + 46:pos + 46 + nlen]) == nb:
            break
        pos += 4
    lho = struct.unpack_from("<I", b, pos + 42)[0]
    if central:
        central(b, pos)
    if local:
        local(b, lho)
    return bytes(b)


# ------------------------------------------------------------------ tests
def test_good_map_passes():
    errs, warns, info = check(P.build_archive(good_files()))
    assert not errs, errs
    assert info["scene"]["shapes"] == 1 and info["manifest"]["id"] == "test-map"
    files = good_files(preview="preview.jpg", map={"scene": "map/scene.bin", "category": "city",
                                                   "weather": {"snow": 0.4, "snowonground": True}})
    files["preview.jpg"] = b"\xff\xd8\xff\xe0" + b"\0" * 20
    files["README.txt"] = b"Hello\n"
    files["LICENSE.txt"] = b"MIT\n"
    errs, warns, _ = check(P.build_archive(files))
    assert not errs, errs


def test_builtin_map_reads():
    for name in ("minimap.bin", "ghostlab.bin", "breaklab2.bin", "minecraft_village.bin"):
        path = os.path.join(BUILTIN, name)
        if not os.path.exists(path):
            print("  (skip %s: base APK not extracted)" % name)
            continue
        raw = zlib.decompressobj().decompress(open(path, "rb").read())
        sc = S.parse_raw(raw)
        assert sc.pack() == raw, name + " does not round-trip"
    path = os.path.join(BUILTIN, "test.bin")
    if os.path.exists(path):
        # The engine's own test map: water, locations, joints, ropes, cars, a trigger.
        raw = zlib.decompressobj().decompress(open(path, "rb").read())
        sc = S.parse_raw(raw)
        assert sc.pack() == raw, "test.bin does not round-trip"
        st = sc.stats()
        got = tuple(st.get(k, 0) for k in ("joints", "ropes", "vehicles", "wheels", "waters", "locations", "triggers"))
        assert got == (435, 73, 4, 20, 2, 3, 1), st
        try:
            S.parse_raw(raw, S.MOD_TYPES)
            raise AssertionError(".tdmod scenes must not take water or joints yet")
        except S.SceneError as e:
            assert "not allowed" in str(e), e


def rec_fields(typ, rope=False, **over):
    """Field dict for S.Record: zeros, identity rotations, empty lists; then `over`."""
    def zero(kind):
        if isinstance(kind, list):
            return {n: zero(k) for n, k in kind}
        if isinstance(kind, tuple):
            return []
        return {"u8": 0, "u32": 0, "f32": 0.0, "vec2": [0.0, 0.0], "vec3": [0.0, 0.0, 0.0],
                "vec4": [0.0, 0.0, 0.0, 1.0], "str": ""}[kind]
    f = {n: zero(k) for n, k in S.LAYOUTS[typ]}
    if rope:
        f.update({n: zero(k) for n, k in S.ROPE_LAYOUT})
        f["joint_type"] = S.ROPE
    f.update(over)
    return f


def entity_scene(wheel_body=14, joint_type=S.HINGE):
    """World body 1 (shape 2) and one of each decoded entity, laid out as in test.bin:
    vehicle 10 > chassis body 11 (shape 12) > wheel 13 > wheel body 14 (shape 15)."""
    def shp(i):
        return S.Shape(i, S.new_shape_header([0, 0, 0], [0, 0, 0, 1], 0), (2, 2, 2), S.rle_encode(np.ones(8, np.uint8)), 0, 0.1)
    wheel = S.Record(S.WHEEL, 13, rec_fields(
        S.WHEEL, flags=1, vehicle=10, vehicle_body=11, body=wheel_body, shape=15, pos=[-1.0, -0.3, 1.5], drive=1.0,
        travel_min=-0.1, travel_max=0.1, radius=0.1, width=0.2, extra_a=-0.2, extra_b=0.3), [("bl", "")],
        children=[S.new_dynamic_body(14, [0, 0, 0], [0, 0, 0, 1], [shp(15)])])
    chassis = S.new_dynamic_body(11, [0, 1, 0], [0, 0, 0, 1], [shp(12), wheel])
    car = S.Record(S.VEHICLE, 10, rec_fields(
        S.VEHICLE, body=11, wheels=[13], topspeed=20.8, reverse_speed=8.3, sound="pickup", sound_pitch=1.0, refs=[11],
        exhausts=[{"pos": [0.5, 0.4, 2.4], "rot": [0, 0, 0, 1]}],
        vitals=[{"body": 11, "pos": [0, 0.8, -2.5], "radius": 0.5, "voxel_count": 8}], voxel_count=16, bounds=3.0),
        children=[chassis])
    hinge = S.Record(S.JOINT, 20, rec_fields(S.JOINT, joint_type=joint_type, shape_a=2, shape_b=12, connected=1,
                                             axis_a=[0, 1, 0], axis_b=[0, 1, 0], limit_min=-1.5, limit_max=0.5, size=0.1))
    knots = [{"pos": [0, 2 - 0.5 * i, 0], "old_pos": [0, 2 - 0.5 * i, 0]} for i in range(3)]
    rope = S.Record(S.JOINT, 21, rec_fields(S.JOINT, rope=True, shape_a=2, connected=1, size=0.2, color=[0, 0, 0, 1],
                                            rope_strength=1.0, rope_length=1.0, segment_length=0.5, rope_active=1, knots=knots))
    water = S.Record(S.WATER, 22, rec_fields(S.WATER, pos=[0, 0.5, 0], depth=10.0, wave=0.5, ripple=0.5, motion=0.5,
                                             foam=0.5, vertices=[[-5, -5], [5, -5], [5, 5], [-5, 5]]))
    loc = S.Record(S.LOCATION, 23, rec_fields(S.LOCATION, flags=1, pos=[1, 2, 3]), [("spawn", "")])
    rd = S._R(S.template_registry())
    reg = [(rd.cstr(), rd.cstr()) for _ in range(rd.u32())]
    return S.Scene(S.template_header([(-10, -10), (10, -10), (10, 10), (-10, 10)], "day"), [S.template_palette()], reg,
                   [S.new_body(1, [shp(2)]), car, hinge, rope, water, loc])


def test_entity_payloads():
    raw = entity_scene().pack()
    sc = S.parse_raw(raw)
    assert sc.pack() == raw
    st = sc.stats()
    assert (st["joints"], st["ropes"], st["vehicles"], st["wheels"], st["waters"], st["locations"]) == (2, 1, 1, 1, 1, 1), st
    by = {e.id: e for e in sc.entities()}
    assert by[10].f["sound"] == "pickup" and by[10].f["vitals"][0]["voxel_count"] == 8
    assert [k["pos"][1] for k in by[21].f["knots"]] == [2.0, 1.5, 1.0]
    assert by[22].f["vertices"][2] == [5.0, 5.0] and by[23].tags == [("spawn", "")]
    # .tdmod scenes accept them (obey mode) in the tree the game's scenes use
    st = S.validate(S.dump(entity_scene()))
    assert (st["joints"], st["vehicles"], st["wheels"]) == (2, 1, 1), st

    def refused(raw_or_fn, needle):
        try:
            raw_or_fn() if callable(raw_or_fn) else S.parse_raw(raw_or_fn)
        except S.SceneError as e:
            assert needle in str(e), (needle, str(e))
            return
        raise AssertionError("not refused: " + needle)

    def mod_refused(edit, needle):
        sc2 = entity_scene()
        edit(sc2)
        refused(lambda: S.validate(S.dump(sc2)), needle)

    def wheel_to_root(sc2):
        chassis = sc2.roots[1].children[0]
        wheel = chassis.children.pop()
        sc2.roots.append(wheel)
    mod_refused(wheel_to_root, "must be a child of its chassis body")
    mod_refused(lambda sc2: sc2.roots[0].children.append(sc2.roots.pop(2)), "must be a root entity")
    mod_refused(lambda sc2: sc2.roots[2].f.update(limit_min=float("inf")), "finite")
    mod_refused(lambda sc2: sc2.roots[3].f.update(knots=sc2.roots[3].f["knots"] * 400), "knots (limit")
    mod_refused(lambda sc2: sc2.roots.append(S.Record(S.TRIGGER, 30, rec_fields(S.TRIGGER))), "not allowed")

    refused(entity_scene(wheel_body=99).pack(), "body 99 is not a body")
    refused(entity_scene(joint_type=7).pack(), "joint type 7")
    rope = S.pack_payload(S.JOINT, by[21].f)
    refused(lambda: S.read_payload(S._R(rope[:-1]), S.JOINT, 21), "truncated")
    many = rope[:-4 - 24 * 3] + struct.pack("<I", S.MAX_LIST + 1)
    refused(lambda: S.read_payload(S._R(many), S.JOINT, 21), "lists 100001 items")
    nan = bytearray(S.pack_payload(S.WATER, by[22].f))
    struct.pack_into("<f", nan, 29, float("nan"))
    refused(lambda: S.read_payload(S._R(bytes(nan)), S.WATER, 22), "not a finite number")
    for typ, needle in ((12, "scripts are never loaded"), (10, "not supported"), (6, "not supported")):
        sc2 = entity_scene()
        sc2.roots.append(S.Entity(typ, 30, payload=b""))
        refused(sc2.pack(), needle)


def test_zip_slip_names():
    for bad in ("../x", "/abs", "a/../../b", "a\\b", "C:/x", "a//b", "./a"):
        files = good_files()
        files[bad] = b"x"
        expect_error(make_zip(files), "ERROR")
        errs, _, _ = check(make_zip(files))
        assert any(bad.encode("ascii", "backslashreplace").decode() in e or "name" in e for e in errs), (bad, errs)


def test_symlink_entry():
    files = good_files()
    files["README.txt"] = b"target"
    data = make_zip(files, {"README.txt": lambda zi: setattr(zi, "external_attr", 0o120777 << 16)})
    expect_error(data, "README.txt", "symlink")


def test_oversized_declared_and_actual():
    files = good_files()
    files["README.txt"] = b"a" * 70000
    expect_error(make_zip(files), "README.txt", "limit")
    # forged: declared 100 bytes (central + local) while the stream really inflates to 20000
    files = good_files()
    files["README.txt"] = bytes(range(256)) * 80
    data = make_zip(files)
    forged = patch_headers(data, "README.txt",
                           central=lambda b, o: struct.pack_into("<I", b, o + 24, 100),
                           local=lambda b, o: struct.pack_into("<I", b, o + 22, 100))
    expect_error(forged, "README.txt", "exceeds the declared")
    # honest header, but scene.bin is over its cap
    files = good_files()
    files["map/scene.bin"] = b"\0" * (S.MAX_COMPRESSED + P.MIB)
    expect_error(make_zip(files), "map/scene.bin", "over the")


def test_zip_bomb_ratio():
    files = good_files()
    files["map/scene.bin"] = b"\0" * (3 * P.MIB)
    expect_error(make_zip(files), "map/scene.bin", "zip bomb")


def test_too_many_entries():
    files = good_files()
    for i in range(32):
        files["f%d.txt" % i] = b"x"
    expect_error(make_zip(files), "34 files, limit 32")


def test_duplicate_names_differing_by_case():
    files = good_files()
    files["README.txt"] = b"a"
    files["readme.TXT"] = b"b"
    expect_error(make_zip(files), "duplicate of 'README.txt'")


def test_native_and_script_files():
    for name, word in (("lib/arm64-v8a/libx.so", ".so"), ("classes.dex", ".dex"), ("app.apk", ".apk"),
                       ("script.lua", ".lua"), ("a.jar", ".jar"), ("x.elf", ".elf")):
        files = good_files()
        files[name] = b"\x7fELF"
        expect_error(make_zip(files), name, "never allowed")


def test_bad_manifest_fields():
    cases = [
        (dict(id="Bad_ID"), '"id"'),
        (dict(id="ab"), '"id"'),
        (dict(type="vehicle"), "reserved for a later format"),
        (dict(type="wizard"), '"type" must be "map"'),
        (dict(format=2), "format 1"),
        (dict(format="1"), '"format"'),
        (dict(version="1.2.3.4"), '"version"'),
        (dict(name=""), '"name"'),
        (dict(name="x" * 41), '"name"'),
        (dict(tags=["a"] * 6), "tags"),
        (dict(tags=["bad!"]), "tag"),
        (dict(requires={}), "requires"),
        (dict(map={"scene": "map/other.bin"}), "map.scene"),
        (dict(map={"scene": "map/scene.bin", "category": "moon"}), "category"),
        (dict(map={"scene": "map/scene.bin", "weather": {"snow": 2}}), "weather.snow"),
        (dict(map=None), "needs a \"map\" object"),
        (dict(preview="preview.jpg"), "not in the archive"),
        (dict(preview="evil.png"), '"preview"'),
    ]
    for over, needle in cases:
        files = good_files(**over)
        expect_error(make_zip(files), needle)
    # missing scene file
    files = good_files()
    del files["map/scene.bin"]
    expect_error(make_zip(files), "map/scene.bin")
    # missing manifest / bad json
    expect_error(make_zip({"map/scene.bin": tiny_scene()}), "mod.json is missing")
    expect_error(make_zip({"mod.json": b"{nope", "map/scene.bin": tiny_scene()}), "not valid JSON")
    expect_error(make_zip({"mod.json": b"[1]", "map/scene.bin": tiny_scene()}), "JSON object")
    big = good_files()
    big["mod.json"] = jbytes(manifest(description="x" * 20000))
    expect_error(make_zip(big), "mod.json")


def test_encrypted_entry_flag():
    data = make_zip(good_files())
    flagged = patch_headers(data, "map/scene.bin",
                            central=lambda b, o: struct.pack_into("<H", b, o + 8, struct.unpack_from("<H", b, o + 8)[0] | 1),
                            local=lambda b, o: struct.pack_into("<H", b, o + 6, struct.unpack_from("<H", b, o + 6)[0] | 1))
    expect_error(flagged, "map/scene.bin", "encrypted")


def test_zip_structure_problems():
    expect_error(b"not a zip at all", "not a ZIP")
    data = make_zip(good_files())
    expect_error(data[:-10], "ZIP")
    # compression method other than stored/deflate
    bad = patch_headers(data, "mod.json", central=lambda b, o: struct.pack_into("<H", b, o + 10, 12))
    expect_error(bad, "mod.json", "compression method")
    # corrupted CRC
    bad = patch_headers(data, "mod.json", central=lambda b, o: struct.pack_into("<I", b, o + 16, 0x12345678))
    expect_error(bad, "mod.json", "CRC")


def test_corrupt_and_truncated_scene():
    good = tiny_scene()
    for label, blob, needle in (
        ("truncated zlib", good[:len(good) // 2], "truncated"),
        ("garbage", b"\x00\x01garbage" * 10, "zlib"),
        ("truncated scene data", zlib.compress(zlib.decompress(good)[:-100]), "truncated"),
        ("bad sentinel", zlib.compress(zlib.decompress(good)[:-4] + b"\0\0\0\0"), "sentinel"),
        ("trailing bytes", zlib.compress(zlib.decompress(good) + b"\1\2"), "unparsed"),
        ("empty", b"", "zlib"),
    ):
        files = good_files()
        files["map/scene.bin"] = blob
        errs, _, _ = check(make_zip(files))
        text = "\n".join(errs)
        assert "map/scene.bin" in text and needle in text, (label, errs)
    # undecoded entity types are refused with a message, never a crash; decoded
    # ones that .tdmod scenes may not hold (here a trigger: it drives mod Lua) are refused there too
    raw = bytearray(zlib.decompress(good))
    sc = S.parse_raw(bytes(raw))
    body = sc.roots[0]
    for typ, types, needle in ((10, None, "not supported"), (11, S.MOD_TYPES, "not allowed")):
        body.type = typ
        try:
            S.parse_raw(sc.pack(), types)
            raise AssertionError("type %d accepted" % typ)
        except S.SceneError as e:
            assert needle in str(e), e


def test_non_ascii_text():
    for key, val in (("name", "Caf\u00e9 Map"), ("author", "\u0418\u0433\u043e\u0440\u044c"), ("description", "snow \u2744")):
        files = good_files(**{key: val})
        expect_error(make_zip(files), '"%s"' % key, "ASCII")
    files = good_files()
    files["README.txt"] = "caf\u00e9".encode()
    errs, warns, _ = check(make_zip(files))
    assert not errs and any("non-ASCII" in w for w in warns)


def test_pack_rules():
    with tempfile.TemporaryDirectory() as d:
        folder = os.path.join(d, "mod")
        os.makedirs(os.path.join(folder, "map"))
        with open(os.path.join(folder, "mod.json"), "wb") as f:
            f.write(jbytes(manifest()))
        with open(os.path.join(folder, "map", "scene.bin"), "wb") as f:
            f.write(tiny_scene())
        a, b = os.path.join(d, "a.tdmod"), os.path.join(d, "b.tdmod")
        assert P.cmd_pack(folder, a) == 0
        os.utime(os.path.join(folder, "mod.json"), (1, 1))
        assert P.cmd_pack(folder, b) == 0
        assert open(a, "rb").read() == open(b, "rb").read(), "packing is not deterministic"
        assert P.cmd_validate(a) == 0
        with open(os.path.join(folder, "evil.lua"), "wb") as f:
            f.write(b"os.execute('x')")
        c = os.path.join(d, "c.tdmod")
        assert P.cmd_pack(folder, c) == 1 and not os.path.exists(c)
        os.remove(os.path.join(folder, "evil.lua"))
        os.symlink("/etc/passwd", os.path.join(folder, "README.txt"))
        assert P.cmd_pack(folder, c) == 1 and not os.path.exists(c)
        assert P.cmd_validate(os.path.join(d, "missing.tdmod")) == 1


# ---- converter on a tiny Workshop mod
def vox_bytes(size=(12, 12, 12), color=(200, 200, 200)):
    n = size[0] * size[1] * size[2]
    # palette index 80: masonry in Teardown's rows (index 1 would be glass, which gets no snow)
    xyzi = struct.pack("<I", n) + b"".join(bytes((x, y, z, 80)) for x in range(size[0]) for y in range(size[1]) for z in range(size[2]))
    rgba = bytes(4 * 79) + bytes(color + (255,)) + bytes(4 * 176)

    def chunk(tag, data, kids=b""):
        return tag + struct.pack("<II", len(data), len(kids)) + data + kids
    body = chunk(b"SIZE", struct.pack("<3I", *size)) + chunk(b"XYZI", xyzi) + chunk(b"RGBA", rgba)
    return b"VOX " + struct.pack("<I", 150) + chunk(b"MAIN", b"", body)


WORKSHOP_XML = """<scene version="2.0.3">
  <environment template="winter_night_snow" snowamount="0.5 0.2" snowonground="true"/>
  <spawnpoint pos="0 1 0" rot="0 90 0"/>
  <group name="Map">
    <vox pos="0 0 0" file="MOD/a.vox"/>
    <vox pos="0 2 0" file="MOD/a.vox"/>
    <vox pos="6 0 0" file="MOD/a.vox"/>
    <vox pos="12 0 0" rot="0 0 45" file="MOD/a.vox"/>
    <light pos="0 3 0" color="1 1 1"/>
    <light pos="0 3 1" type="cone"/>
    <script file="MOD/evil.lua"/>
    <vehicle><body><vox pos="0 0 -6" file="MOD/a.vox"/></body></vehicle>
    <water/>
    <instance file="vehicle/missing.xml"/>
  </group>
</scene>"""


def make_workshop(d, xml=WORKSHOP_XML):
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "main.xml"), "w") as f:
        f.write(xml)
    with open(os.path.join(d, "a.vox"), "wb") as f:
        f.write(vox_bytes())
    with open(os.path.join(d, "evil.lua"), "w") as f:
        f.write("os.execute('touch /tmp/tdmod-lua-ran')")
    with open(os.path.join(d, "info.txt"), "w") as f:
        f.write("name = Caf\u00e9 Snow Town\nauthor = Someone\ndescription = Tiny test\ntags = Map, Snow\nversion = 3\n")


def test_convert_map_snow_and_report():
    with tempfile.TemporaryDirectory() as d:
        # Workshop ZIPs usually wrap the mod in one folder: it is the mod root.
        src = os.path.join(d, "wrapped", "Cafe Snow Town")
        make_workshop(src)
        zpath = os.path.join(d, "wrapped.zip")
        with zipfile.ZipFile(zpath, "w") as z:
            for f in sorted(os.listdir(src)):
                z.write(os.path.join(src, f), "Cafe Snow Town/" + f)
        srcz = P.Source(zpath)
        assert srcz.top_folder == "Cafe Snow Town" and srcz.has("main.xml") and srcz.has("a.vox"), srcz.entries
        assert P.Source(src).top_folder is None
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src)
        rep = P.convert_map(src, out, 0.4, log=lambda *_: None)
        m = json.load(open(os.path.join(out, "mod.json")))
        w = dict(m["map"]["weather"])
        assert w.pop("fog") == {"color": [0.7, 0.74, 0.8], "start": 15.0, "end": 220.0, "density": 0.9, "exponent": 2.0}, m
        assert w == {"snow": 0.5, "snowonground": True}, m
        assert m["map"]["solid"] is True and m["requires"]["game"] == P.CONVERT_GAME == 39, m
        assert m["id"] == "cafe-snow-town" and m["name"] == "Cafe Snow Town", m
        assert not os.path.exists("/tmp/tdmod-lua-ran"), "mod Lua must never run"
        assert os.path.exists(os.path.join(d, "out.conversion-report.json"))
        assert not os.path.exists(os.path.join(out, "conversion-report.json"))
        # 3 flat cubes at 12x12 vox (3x3 cells): lower cube under another one gets none -> 9 + 9 + 0 and
        # the vehicle body cube (static) 9 (map.solid: no bridges); the 45-degree cube keeps its
        # rotation (v44: not re-gridded) and is skipped as tilted
        assert rep["snow"]["voxels"] == 27, rep["snow"]
        assert rep["snow"]["skipped_tilted_shapes"] == 1
        kinds = {k: [i["message"] for i in v] for k, v in rep["issues"].items()}
        assert any("Lua script not run" in x for x in kinds["omitted"])
        assert any("cone" in x for x in kinds["omitted"])
        assert any("<water>" in x for x in kinds["omitted"])
        assert any("missing" in x for x in kinds["omitted"])
        assert any("<vehicle>" in x for x in kinds["approximation"])
        # loose bodies are supported, never reported as unknown (the Titanic map had 1,709)
        assert not any("unknown XML entity <body>" in x for k in kinds for x in kinds[k]), kinds
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        # The vehicle floats in the air here (no ground), so it is fixed into the world.
        bodies = [e for e in sc.roots if e.type == 1]
        assert len(bodies) == 1 and bodies[0].payload[53] == 0, [b.payload.hex() for b in bodies]
        # Obeying the mod, it stays a loose (dynamic) body as its XML says, and the base may
        # break; it is an engine vehicle now, its body the vehicle's chassis (its child).
        out2 = os.path.join(d, "obey")
        rep2 = P.convert_map(src, out2, 0.4, log=lambda *_: None, obey=True)
        sc2 = S.load(open(os.path.join(out2, "map", "scene.bin"), "rb").read())
        dyn = [e for e in sc2.entities() if e.type == 1 and e.payload[53]]
        cars = [e for e in sc2.roots if e.type == S.VEHICLE]
        assert len(dyn) == 1 and len(cars) == 1 and cars[0].children == dyn, (len(dyn), len(cars))
        assert "solid" not in json.load(open(os.path.join(out2, "mod.json")))["map"]
        assert rep2["solid"] is None
        # Snow templates are a bright overcast day (the user's reference video), not night.
        assert sc.header.sky == "data/env/day.dds" and sc.header.spawn_pos == [0.0, 1.0, 0.0]
        assert [round(c, 2) for c in sc.header.fog_color] == list(P.ENV_SNOW_FOG), sc.header.fog_color
        assert sc.stats()["lights"] == 1
        pk = os.path.join(d, "t.tdmod")
        assert P.cmd_pack(out, pk) == 0 and P.cmd_validate(pk) == 0
        # strict mode refuses omissions
        try:
            P.convert_map(src, os.path.join(d, "o2"), 0.4, strict=True, log=lambda *_: None)
            raise AssertionError("strict mode accepted omissions")
        except P.ConvertError as e:
            assert "missing asset" in str(e) or "unsupported" in str(e), str(e)
        # missing xml gives an actionable message
        try:
            P.convert_map(src, os.path.join(d, "o3"), 0.4, xml="nope.xml", log=lambda *_: None)
            raise AssertionError("missing xml accepted")
        except P.ConvertError as e:
            assert "--xml" in str(e)


# A .vox without a scene graph is centred on its position (cube: -0.6..0.6 m).
LOOSE_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <voxbox pos="-10 -1 -10" size="300 10 300"/>
  <vox name="resting" pos="0 0.6 0" prop="true" file="MOD/a.vox"/>
  <vox name="floating" pos="5 3 0" prop="true" file="MOD/a.vox"/>
  <vox name="sunk" pos="10 0 0" prop="true" file="MOD/a.vox"/>
  <vox name="huge" pos="0 3 8" scale="5" prop="true" file="MOD/a.vox"/>
  <vox name="stacked" pos="0 1.8 0" prop="true" file="MOD/a.vox"/>
  <vehicle pos="5 0.6 -6"><body><vox pos="0 0 0" file="MOD/a.vox"/></body></vehicle>
</scene>"""


def test_euler_order():
    """rot="x y z" follows Teardown's QuatEuler: about Y, then Z, then X (the quaternion of
    heading y, attitude z, bank x). The Cabin has 926 pieces turned about both Y and Z."""
    for a in ((0, -180, 90), (7.1, 81.3, 54.7), (10, 20, 30), (-35, 120, -60), (90, 0, 45)):
        h, t, b = a[1] * math.pi / 360, a[2] * math.pi / 360, a[0] * math.pi / 360
        c1, s1, c2, s2, c3, s3 = math.cos(h), math.sin(h), math.cos(t), math.sin(t), math.cos(b), math.sin(b)
        w, x = c1 * c2 * c3 - s1 * s2 * s3, s1 * s2 * c3 + c1 * c2 * s3
        y, z = s1 * c2 * c3 + c1 * s2 * s3, c1 * s2 * c3 - s1 * c2 * s3
        want = [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]
        got = P.euler("%r %r %r" % a)
        assert max(abs(g - v) for g, v in zip(got, want)) < 1e-9, (a, got, want)


def test_sort_loose():
    """Like the Test map: only small, clear, supported objects stay loose."""
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, LOOSE_XML)
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None)
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        bodies = [e for e in sc.roots if e.type == 1]
        loose = [b for b in bodies[1:] if b.payload[53] == 1]
        assert all(b.payload[54] == 0 for b in loose), "loose objects load asleep"
        # resting prop, the prop stacked on it, the vehicle on the ground
        assert len(loose) == 3, [struct.unpack_from("<3f", b.payload, 1) for b in loose]
        msgs = {i["message"]: i["count"] for i in rep["issues"]["approximation"]}
        assert msgs.get("loose object fixed into the world: not resting on anything (hanging or floating)") == 1, msgs
        assert msgs.get("loose object fixed into the world: overlaps the world or another object") == 1, msgs
        assert msgs.get("loose object fixed into the world: larger than a loose object should be") == 1, msgs
        assert sc.header.sky == "data/env/day.dds"


SETTLE_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <voxbox pos="-10 -1 -10" size="300 10 300"/>
  <vox name="hovering" pos="0 1.1 0" prop="true" file="MOD/a.vox"/>
  <instance pos="15 0 0" file="MOD/bin.xml"/>
  <vehicle pos="-6 0.6 -6"><body dynamic="true"><vox pos="0 0 0" file="MOD/a.vox"/>
    <body dynamic="true"><vox pos="0 0.3 0" scale="0.3" file="MOD/a.vox"/></body></body></vehicle>
  <vox name="radio" pos="-6 0.9 -6" scale="0.3" prop="true" file="MOD/a.vox"><joint pos="0 0 0"/></vox>
</scene>"""

# Saved in the editor at (20, 5, 20): the instance's transform replaces that.
BIN_PREFAB = """<prefab version="0.6.0">
  <group name="instance=MOD/bin.xml" pos="20.0 5.0 20.0" rot="0.0 92.0 0.0">
    <vox pos="0 0.6 0" prop="true" file="MOD/a.vox"/>
  </group>
</prefab>"""


def test_settle_prefabs_and_joined_parts():
    """Objects rest on the ground (desktop drops them at start), prefab roots take the
    instance transform, and a car's parts (nested bodies, jointed props) are one body."""
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, SETTLE_XML)
        with open(os.path.join(src, "bin.xml"), "w") as f:
            f.write(BIN_PREFAB)
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None)
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        bodies = [e for e in sc.roots if e.type == 1]
        loose = [b for b in bodies[1:] if b.payload[53] == 1]
        pos = sorted(tuple(round(v, 1) for v in struct.unpack_from("<3f", b.payload, 1)) for b in loose)
        # the hovering prop, the prefab bin at the instance position, the car with its parts
        assert len(loose) == 3, pos
        assert (15.0, 0.6, 0.0) in pos, pos
        car = next(b for b in loose if round(struct.unpack_from("<f", b.payload, 1)[0]) == -6)
        # one body: the on-grid car body merged, the finer nested body and radio kept as they are
        assert len([c for c in car.children if c.type == 2]) == 3, "car body, nested body and radio in one body"
        hover = next(b for b in loose if round(struct.unpack_from("<f", b.payload, 1)[0]) == 0)
        shape = next(c for c in hover.children if c.type == 2)
        assert abs(shape.pos[1] - -0.6) < 0.04, shape.pos  # parts stay on the object grid
        assert abs(struct.unpack_from("<3f", hover.payload, 1)[1] - 0.6) < 0.04  # lowered 0.5 m onto the ground
        msgs = {i["message"]: i["count"] for i in rep["issues"]["approximation"]}
        assert msgs.get("object lowered onto the surface under it (desktop drops it as the map starts)") in (1, 2), msgs  # the car may move a few cm
        assert not any(k.startswith("loose object fixed") for k in msgs), msgs
        flat = {i["message"]: i["count"] for i in rep["issues"]["flattened"]}
        assert flat.get("jointed part joined to the loose object it sits in (no joints)") == 1, flat


SOLID_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <voxbox pos="-5 -1 -5" size="100 10 100"/>
  <vox name="post" pos="0 0.9 0" file="MOD/a.vox"/>
  <vox name="post top" pos="0 2.1 0" file="MOD/a.vox"/>
  <vox name="sign" pos="2.05 0.65 2.05" file="MOD/a.vox"/>
</scene>"""


def test_solid_fixed_world():
    """--no-solid (v43): the fixed world is one connected solid on one grid: a post
    standing 0.3 m above the floor is bridged to it, a part half a voxel off the grid has
    no holes, and everything is in a few blocks instead of one shape per part."""
    import numpy as np
    import tdmod_solid as SO
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, SOLID_XML)
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, solid=False)  # bridges: only without map.solid
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        world = [e for e in sc.roots if e.type == 1][0]
        shapes = [c for c in world.children if c.type == 2 and not any(t[0] == "unbreakable" for t in c.tags)]
        ijk = []
        for s in shapes:
            v = s.voxels()
            z, y, x = np.nonzero(v)
            ijk.append(np.stack([x, y, z], 1) + np.round(np.array(s.pos) / 0.1).astype(np.int64))
        vox = SO.Voxels(np.concatenate(ijk), np.ones(sum(len(a) for a in ijk), dtype=np.int32))
        n, _ = vox.components()
        assert n == 1, "fixed world in %d pieces" % n
        # floor 10x1x10 m + three 1.2 m cubes (centred on their pos; no holes) + bridges (a few voxels)
        cubes = 3 * 12 ** 3
        assert 100 * 10 * 100 + cubes <= len(vox.keys) <= 100 * 10 * 100 + cubes + 10, len(vox.keys)
        assert len(shapes) <= 10, len(shapes)  # blocks + the off-grid sign kept as it is
        solid = rep["solid"]["fixed"]
        assert solid["bridges"] >= 1 and solid["parts_unconnected"] == 0, solid


CAR_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <voxbox pos="-10 -1 -10" size="300 10 300"/>
  <vehicle name="car" pos="0 0.9 0">
    <body dynamic="true">
      <vox pos="0 0 0" scale="2" file="MOD/a.vox"/>
      <wheel name="FL" pos="-1.4 -0.3 -1.4"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="FR" pos="1.4 -0.3 -1.4"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="RL" pos="-1.4 -0.3 1.4"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="RR" pos="1.4 -0.3 1.4"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
    </body>
  </vehicle>
  <vehicle name="cart" pos="12 0.9 0"><body dynamic="true"><vox pos="0 0 0" scale="2" file="MOD/a.vox"/>
      <wheel pos="0 -0.3 -1"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel></body></vehicle>
</scene>"""


def test_drivable_cars_fog_and_solid():
    """game 39: a vehicle with 3-6 wheels is listed in map.vehicles as [chassis, wheels]
    (engine body indices: a loose chassis, static wheel bodies); --fog heavy goes into
    the scene and map.weather.fog; the validator checks the new keys."""
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, CAR_XML)
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, fog="heavy")
        m = json.load(open(os.path.join(out, "mod.json")))
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        bodies = [e for e in sc.roots if e.type == 1]
        vs = m["map"]["vehicles"]
        assert len(vs) == 1 and len(vs[0]) == 5, vs  # the one-wheel cart is not drivable
        chassis, wheels = bodies[vs[0][0]], [bodies[i] for i in vs[0][1:]]
        assert chassis.payload[53] == 1 and all(w.payload[53] == 0 for w in wheels)
        wz = sorted(round(struct.unpack_from("<3f", w.payload, 1)[2], 1) for w in wheels)
        assert wz == [-1.4, -1.4, 1.4, 1.4], wz  # wheels where the XML puts them
        assert sum(b.payload[53] == 0 for b in bodies[1:]) == 4  # the car's wheels only: the cart's is merged
        assert m["map"]["weather"]["fog"]["end"] == P.FOG_HEAVY[1][1]
        assert [round(c, 2) for c in sc.header.fog_color] == list(P.FOG_HEAVY[0])
        assert m["map"]["solid"] is True and m["requires"]["game"] == 39
        pk = os.path.join(d, "car.tdmod")
        assert P.cmd_pack(out, pk) == 0 and P.cmd_validate(pk) == 0
        # the validator refuses bad values of the new keys
        bad = [({"vehicles": [[1, 2, 3]]}, "map.vehicles"), ({"solid": "yes"}, "map.solid"),
               ({"weather": {"fog": {"density": 2}}}, "fog.density"), ({"weather": {"fog": {"start": 50, "end": 10}}}, "start must be less")]
        for patch, needle in bad:
            mm = json.loads(json.dumps(m))
            for k, v in patch.items():
                mm["map"][k] = v
            p = P.Problems()
            P.validate_manifest(json.dumps(mm).encode(), ["mod.json", "map/scene.bin"], p)
            assert any(needle in x for x in p.errors), (patch, p.errors)
        old = json.loads(json.dumps(m))
        old["requires"]["game"] = 38
        p = P.Problems()
        P.validate_manifest(json.dumps(old).encode(), ["mod.json", "map/scene.bin"], p)
        assert any("game\": 39" in x for x in p.errors), p.errors


def test_materials_and_short_vectors():
    # Teardown's palette rows: glass 1-8, foliage 9-24, ..., metal 121-136, unphysical 225-240.
    assert [P.td_material(i) for i in (1, 8, 9, 30, 50, 60, 80, 110, 125, 140, 160, 170, 180, 190, 230, 250)] == \
        [1, 1, 9, 8, 7, 2, 3, 4, 5, 6, 10, 11, 12, 13, 14, 4]
    # Teardown reads missing vector components as 0.
    assert P.nums("-0.1 -2.2") == [-0.1, -2.2, 0.0] and P.nums("5") == [5.0, 0.0, 0.0]
    # ...and each value by its leading number, like the game (Off The Grid Cabin's voxboxes
    # have size="6 2 1\" and "1 10\ 1"); extra values are ignored.
    assert P.nums("6 2 1\\") == [6.0, 2.0, 1.0] and P.nums("1 10\\ 1") == [1.0, 10.0, 1.0]
    assert P.nums("\\") == [0.0, 0.0, 0.0] and P.nums("1 2 3 4") == [1.0, 2.0, 3.0]
    try:
        P.nums("1e999 0 0")
        raise AssertionError("an infinite number accepted")
    except P.ConvertError:
        pass


# Teardown's standard heightmap voxscript (the examples' ground.lua), with test colours.
STD_GROUND_LUA = """file = GetString("file", "testground.png", "script png")
heightScale = GetInt("scale", 64)
tileSize = GetInt("tilesize", 128)
hollow = GetInt("hollow", 0)

function init()
\tmatRock = CreateMaterial("rock", 0.3, 0.3, 0.3)
\tmatDirt = CreateMaterial("dirt", 0.4, 0.3, 0.2, 1, 0, 0.1)
\tmatGrass1 = CreateMaterial("unphysical", 0.1, 0.6, 0.1, 1, 0, 0.2)
\tmatGrass2 = CreateMaterial("unphysical", 0.2, 0.7, 0.2, 1, 0, 0.2)
\tmatTarmac = CreateMaterial("masonry", 0.35, 0.35, 0.35, 1, 0, 0.4)
\tmatTarmacTrack = CreateMaterial("masonry", 0.2, 0.2, 0.2, 1, 0, 0.3)
\tmatTarmacLine = CreateMaterial("masonry", 0.6, 0.6, 0.6, 1, 0, 0.6)

\tLoadImage(file)

\tw,h = GetImageSize()

\tlocal maxSize = tileSize

\tlocal y0 = 0
\twhile y0 < h-1 do
\t\tlocal y1 = y0 + maxSize
\t\tif y1 > h-1 then y1 = h-1 end

\t\tlocal x0 = 0
\t\twhile x0 < w-1 do
\t\t\tlocal x1 = x0 + maxSize
\t\t\tif x1 > w-1 then x1 = w-1 end
\t\t\tVox(x0, 0, y0)
\t\t\tHeightmap(x0, y0, x1, y1, heightScale, hollow==0)
\t\t\tx0 = x1
\t\tend
\t\ty0 = y1
\tend
end
"""


def test_standard_heightmap_terrain():
    std = P.std_heightmap(STD_GROUND_LUA.encode())
    assert std and std[0] == {"file": "testground.png", "scale": 64, "tilesize": 128, "hollow": 0}, std
    assert std[1]["matGrass1"] == ("unphysical", 0.1, 0.6, 0.1)
    # one extra call and it is not the standard script any more: never treated as one
    assert P.std_heightmap(STD_GROUND_LUA.replace("Vox(x0, 0, y0)", "Vox(x0, 0, y0) os.exit()").encode()) is None
    from PIL import Image
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        os.makedirs(src)
        # red ramps along x, grass on the left half, a road (blue 80) along row 7
        px = np.zeros((16, 16, 3), np.uint8)
        px[..., 0] = np.arange(16)[None, :] * 17
        px[:, :8, 1] = 255
        px[7, :, 2] = 80
        Image.fromarray(px, "RGB").save(os.path.join(src, "hm.png"))
        with open(os.path.join(src, "ground.lua"), "w") as f:
            f.write(STD_GROUND_LUA)
        with open(os.path.join(src, "edited.lua"), "w") as f:
            f.write(STD_GROUND_LUA.replace("hollow==0)", "hollow==0) Vox(0, 0, 0)"))
        with open(os.path.join(src, "main.xml"), "w") as f:
            f.write('<scene version="2.0.3"><spawnpoint pos="1 9 1"/>'
                    '<voxscript pos="0 0 0" file="MOD/ground.lua"><parameters file="MOD/hm.png"/></voxscript>'
                    '<voxscript pos="0 0 40" file="MOD/edited.lua"><parameters file="MOD/hm.png"/></voxscript></scene>')
        rep = P.convert_map(src, out, 0.2, snow=False, log=lambda *_: None)
        assert len(rep["terrain"]) == 1, rep["terrain"]
        ter = rep["terrain"][0]
        # no scale in the scene: the script's own default 64 (max sampled red 221 -> top 5.6 m; 256 would be 22 m)
        assert ter["height_scale"] == 64 and 4 < ter["surface_y_range_m"][1] < 8, ter
        kinds = {k: [i["message"] for i in v] for k, v in rep["issues"].items()}
        assert any("not the PC game's standard heightmap script" in x for x in kinds["omitted"]), kinds
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        grass = [i for i, pal in enumerate(sc.palettes) if abs(S.material(pal, 3)[1][1] - 0.6) < 1e-6]
        assert len(grass) == 1, "the mod's grass colour is in one terrain palette"
        counts = np.zeros(256, np.int64)
        for s in sc.shapes():
            if s.palette == grass[0]:
                counts += np.bincount(s.voxels().ravel(), minlength=256)
        assert counts[1] and counts[2] and counts[3] + counts[4] and counts[5], counts[:8]
        assert S.material(sc.palettes[grass[0]], 1)[0] == 7  # rock
        assert S.material(sc.palettes[grass[0]], 5)[0] == 3  # masonry tarmac


def test_palette_order_terrain_edge_water():
    """tools/make_obey_testmap.py order.xml. MagicaVoxel's IMAP: a colour's material row and the
    hole slot follow the slot it is shown in (leaves stored at index 1 but shown in slot 9 are
    foliage, a _glass colour shown in slot 4 is glass, a colour shown in slot 255 cuts holes); an
    IMAP that is not a permutation keeping index 0 last is ignored. A heightmap script tiled to
    the last pixel (and without hollow) is built with one more column and row. <water> without
    an outline is a box: its size centred on its position, or the whole map without a size."""
    import make_obey_testmap as TM
    files = TM.files()
    v = P.parse_vox(files["imap/leaves.vox"])
    assert set(v.models[0]["points"][:, 3].tolist()) == {9} and tuple(v.rgba[8][:3]) == (60, 140, 30)
    v = P.parse_vox(files["imap/window.vox"])
    assert v.mats[4]["_type"] == "_glass" and v.mats[20]["_type"] == "_metal" and set(v.models[0]["points"][:, 3].tolist()) == {4}
    assert set(P.parse_vox(files["imap/broken.vox"]).models[0]["points"][:, 3].tolist()) == {3}
    assert set(P.parse_vox(files["imap/moved.vox"]).models[0]["points"][:, 3].tolist()) == {2}
    std, edge = P.std_heightmap(files["script/ground_std.lua"]), P.std_heightmap(files["script/ground_edge.lua"])
    assert std[3] == 0 and edge[3] == 1 and "hollow" in std[0] and "hollow" not in edge[0]
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        for name, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
            with open(os.path.join(src, name), "wb") as f:
                f.write(data)
        rep = P.convert_map(src, os.path.join(d, "o"), 0.1, xml="order.xml", log=lambda *_: None, obey=True)
        sc = S.load(open(os.path.join(d, "o", "map", "scene.bin"), "rb").read())
        mats = {}
        for s in sc.shapes():
            for i in np.unique(s.voxels()):
                if i:
                    mt, rgb, alpha, em = S.material(sc.palettes[s.palette], int(i))
                    mats[tuple(round(c * 255) for c in rgb)] = (mt, round(alpha, 2))
        assert mats[(60, 140, 30)] == (9, 1.0), "leaves shown in slot 9: foliage"
        assert mats[(150, 200, 230)][0] == 1 and mats[(150, 200, 230)][1] < 1, "_glass colour shown in slot 4: glass"
        assert mats[(180, 180, 60)][0] == 1 and mats[(40, 40, 160)][0] == 1, "ignored IMAPs: the stored index's row"
        assert (255, 0, 0) not in mats and rep["holes"]["removed_voxels"] > 0, "colour 7 shown in slot 255 is a hole"
        ter = sorted(rep["terrain"], key=lambda t: t["generator"])
        foot = [[round(x, 6) for x in t["footprint_m"]] for t in ter]
        assert foot == [[2.1, 1.3], [2.0, 1.2]], ter  # edge, then std: 21 x 13 pixels
        waters = [e.f for e in sc.roots if e.type == S.WATER]
        assert len(waters) == 2, waters
        lo, hi = rep["bounds"]
        r = max(math.hypot(x, z - 0.0) for x in (lo[0], hi[0]) for z in (lo[2], hi[2]))
        assert waters[0]["vertices"][2] == [math.ceil(r) + 100.0] * 2 and max(abs(a - b) for a, b in zip(waters[0]["pos"], [0, 0.3, 0])) < 1e-6
        assert waters[1]["vertices"] == [[-2, -3], [2, -3], [2, 3], [-2, 3]] and waters[1]["depth"] == 2
        issues = [i["message"] for v in rep["issues"].values() for i in v]
        for want in ("water without an outline or size covers the whole map", "water box: its size centred",
                     "polygon water with fewer than 3 <vertex>", "water box without a positive size", "<water> with an unreadable attribute"):
            assert any(want in m for m in issues), (want, issues)


def test_heightmap_multiplayer_form():
    """tools/make_obey_testmap.py terrain-mp.xml. The multiplayer copy of the heightmap script (AVF
    Vehicles MP's voxscript/ground.lua: #version 2, DebugPrint, the tiles in a function init()
    calls, fallback images) is the standard script with its own colours; with its image missing
    the fallbacks are tried in order. A call inside DebugPrint, or #version anywhere but the first
    line, is not the standard script."""
    import make_obey_testmap as TM
    files = TM.files()
    std = P.std_heightmap(files["script/ground_mp.lua"])
    assert std and std[3] == 0 and std[4] == ["images/no-such.png", "MOD/hm.png"], std
    assert std[0] == {"file": "testground.png", "scale": 64, "tilesize": 128, "hollow": 0}, std
    assert std[1]["matTarmacLine"] == ("dirt", 0.66, 0.57, 0.42), std[1]
    assert P.std_heightmap(files["script/ground_mp_call.lua"]) is None
    assert P.std_heightmap(b"\n" + files["script/ground_mp.lua"]) is None
    assert P.std_heightmap(files["script/ground_std.lua"])[4] == []
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        for name, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
            with open(os.path.join(src, name), "wb") as f:
                f.write(data)
        rep = P.convert_map(src, os.path.join(d, "o"), 0.1, xml="terrain-mp.xml", log=lambda *_: None, obey=True)
        ter = [(t["generator"], t["heightmap"], t["image_size"]) for t in rep["terrain"]]
        assert ter == [("script/ground_mp.lua", "hm.png", [21, 13])] * 2, ter
        issues = [i["message"] for v in rep["issues"].values() for i in v]
        assert any("ground_mp_call.lua" in m and "not the PC game's standard heightmap script" in m for m in issues), issues


def test_stacked_terrain_copies():
    """tools/make_obey_testmap.py terrain-stack.xml. Copies of one terrain stacked by whole voxels
    (New York mini MODERN stacks three 0.1 m apart) are built as PC builds them: every copy its own
    overlapping shapes, nothing merged. v56 merged them into one shape per tile to save phone
    memory, which changed the mod (the user's rule 1); the engine copes instead
    (native/voxel_budget.h keeps a level's voxels compressed when it is too big to unpack)."""
    import make_obey_testmap as TM
    files = TM.files()
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        for name, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
            with open(os.path.join(src, name), "wb") as f:
                f.write(data)
        rep = P.convert_map(src, os.path.join(d, "o"), 0.1, xml="terrain-stack.xml", log=lambda *_: None, obey=True)
        assert [t["tiles"] for t in rep["terrain"]] == [1] * 9, rep["terrain"]
        assert all("merged_tiles" not in t for t in rep["terrain"]), rep["terrain"]
        issues = [i["message"] for v in rep["issues"].values() for i in v]
        assert not [m for m in issues if "stacked" in m], issues
        sc = S.load(open(os.path.join(d, "o", "map", "scene.bin"), "rb").read())
        tiles = [s for s in sc.shapes() if s.dims[0] == 20 and s.dims[2] == 12]
        assert len(tiles) == 9 and len({s.dims for s in tiles}) == 1, [s.dims for s in tiles]
        v0 = tiles[0].voxels()
        assert all((s.voxels() == v0).all() for s in tiles), "every copy holds the same voxels"
        # New York's order: the copies at y 0.2, 0.1 and 0.0 are three shapes 0.1 m apart.
        at0 = sorted(round(s.pos[1] - min(t.pos[1] for t in tiles), 3) for s in tiles if abs(s.pos[0] - tiles[0].pos[0]) < 1e-4
                     and abs(s.pos[2] - tiles[0].pos[2]) < 1e-4 and s.quat == tiles[0].quat)
        assert at0[:3] == [0.0, 0.1, 0.2], at0


def test_collide_false():
    """tools/make_obey_testmap.py collide.xml. Teardown's collide="false" (AVF Vehicles MP's tank
    tracks, 208 shapes there; Russian Town 54) is written as the shape flags without Physical (0x10
    of the header's byte +31, as test.bin's background mountains); "0" is false too, "true" and other
    values are not, a child shape does not inherit it, and what the builder adds (the safety floor)
    collides. The shim keeps those shapes out of collisions (native/scene_meta.h)."""
    import make_obey_testmap as TM
    files = TM.files()
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        for name, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
            with open(os.path.join(src, name), "wb") as f:
                f.write(data)
        P.convert_map(src, os.path.join(d, "o"), 0.1, xml="collide.xml", log=lambda *_: None, obey=True)
        sc = S.load(open(os.path.join(d, "o", "map", "scene.bin"), "rb").read())
        off = sorted((s.dims, tuple(round(x, 2) for x in s.pos)) for s in sc.shapes() if not s.hdr[31] & S.SHAPE_PHYSICAL)
        assert off == [((4, 4, 4), (-0.2, -0.2, -0.2)), ((4, 4, 4), (2.0, 0.0, 0.0)), ((10, 2, 2), (0.0, -0.5, 0.0)),
                       ((20, 52, 12), (-30.0, -2.0, 20.0))], off
        assert all(s.hdr[31] == 0x35 for s in sc.shapes() if s.hdr[31] & S.SHAPE_PHYSICAL), "the other shapes keep the template flags"
        # The classic converter (the bundled Russian Town) is unchanged: every shape collides.
        P.convert_map(src, os.path.join(d, "c"), 0.1, xml="collide.xml", log=lambda *_: None)
        sc = S.load(open(os.path.join(d, "c", "map", "scene.bin"), "rb").read())
        assert all(s.hdr[31] & S.SHAPE_PHYSICAL for s in sc.shapes())


def test_group_props():
    """tools/make_obey_testmap.py props.xml. Teardown's group properties (prop0="key=value", ...):
    an element without the attribute takes the nearest group's (AVF Vehicles MP's barrel sections
    their object: without it each section loaded the whole tank's .vox, a 56 m gun; New York's
    blocks their file), its own attribute wins, and a group takes no pos or rot from them."""
    import make_obey_testmap as TM
    files = TM.files()
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        for name, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
            with open(os.path.join(src, name), "wb") as f:
                f.write(data)
        P.convert_map(src, os.path.join(d, "o"), 0.1, xml="props.xml", log=lambda *_: None, obey=True)
        sc = S.load(open(os.path.join(d, "o", "map", "scene.bin"), "rb").read())
        got = [(s.dims, tuple(round(x, 2) for x in s.pos), tuple(round(x, 3) for x in s.quat)) for s in sc.shapes() if s.dims in ((4, 4, 2), (6, 3, 2), (4, 4, 4))]
        r0, r90 = (0.0, 0.0, 0.0, 1.0), (0.0, 0.707, 0.0, 0.707)
        assert got == [((4, 4, 2), (-0.2, 0.0, -0.1), r0),  # named.vox a: the group's file and object
                       ((6, 3, 2), (0.7, 0.0, -0.1), r0),  # its own object b
                       ((6, 3, 2), (-0.3, 0.0, 1.9), r0),  # the nearer group's object b
                       ((4, 4, 2), (0.8, 0.0, 1.9), r0),  # its own object a
                       ((4, 4, 4), (1.8, -0.2, 4.2), r90),  # rot and file; the group between took no rot
                       ((4, 4, 4), (0.0, 0.0, 0.0), r0)], got  # the body's box
        joints = [e.f for e in sc.entities() if e.type == 7]
        assert len(joints) == 1 and joints[0]["joint_type"] == 2, joints  # hinge from the group
        assert [round(x, 3) for x in joints[0]["axis_a"]] == [1.0, 0.0, 0.0], joints[0]["axis_a"]  # turned by its rot


def test_rle_roundtrip():
    rng = np.random.default_rng(1)
    for arr in (np.zeros(1000, np.uint8), rng.integers(0, 3, 5000).astype(np.uint8), np.ones(257, np.uint8), np.array([5], np.uint8)):
        assert (S.rle_decode(S.rle_encode(arr), arr.size) == arr).all()


OBEY_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <spawnpoint pos="0 1 8"/>
  <voxbox pos="-15 -1 -15" size="300 10 300"/>
  <vox name="post" pos="0 1.5 0" file="MOD/post.vox"/>
  <body name="door" dynamic="true" pos="0.7 1.3 0">
    <vox pos="0 0 0" file="MOD/door.vox"><joint pos="-0.5 1.0 0" rot="-90 0 0" type="hinge" limits="-90 0" rotspring="0"/></vox>
  </body>
  <vox name="beam" pos="6 4 0" file="MOD/a.vox"/>
  <rope slack="0.5" color="1 0 0"><location pos="6 3.5 0"/><location pos="6 2 0"/></rope>
  <body name="lamp" dynamic="true" pos="6 1.95 0"><vox pos="0 0 0" scale="0.25" file="MOD/a.vox"/></body>
  <water pos="4 0.5 -10" depth="3" type="polygon"><vertex pos="0 0"/><vertex pos="6 0"/><vertex pos="6 6"/><vertex pos="0 6"/></water>
  <water pos="20 0 20"/>
  <joint pos="0 50 0"/>
  <location tags="target fire=2" name="spot" pos="3 1 3"/>
  <vehicle name="car" pos="0 0.9 -8" sound="pickup 0.9" topspeed="72" spring="0.8">
    <body dynamic="true">
      <vox pos="0 0 0" scale="2" file="MOD/a.vox"/>
      <wheel name="FL" pos="-1.4 -0.3 -1.4" steer="1" drive="1" travel="-0.2 0.1"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="FR" pos="1.4 -0.3 -1.4" steer="1" drive="1"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="RL" pos="-1.4 -0.3 1.4" drive="1"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <wheel name="RR" pos="1.4 -0.3 1.4" drive="1"><vox pos="0 0 0" scale="0.5" file="MOD/a.vox"/></wheel>
      <location tags="player" pos="0 1 0"/>
      <location tags="exhaust" pos="0.5 0.2 2"/>
      <location tags="seat" pos="0 0.5 0"/>
    </body>
  </vehicle>
</scene>"""


RULES_XML = """<scene version="2.0.3">
  <environment template="sunny"/>
  <spawnpoint pos="0 1 8"/>
  <voxbox pos="-15 -1 -15" size="300 10 300" color="0.2 0.4 0.6" material="metal"/>
  <group layer="old"><voxbox pos="5 0 5" size="10 10 10"/></group>
  <group layer="sunny old2"><voxbox pos="5 0 5" size="10 10 10"/></group>
  <group layer="-old"><voxbox pos="3 0 0" size="10 10 10" color="1 0 0" density="0.25"/></group>
  <voxagon pos="0 2 0" brush="MOD/a.vox" extrude="-3"><vertex pos="0 0"/><vertex pos="1 0"/><vertex pos="0 1"/></voxagon>
  <voxagon pos="0 4 0" rot="-90 0 0" extrude="5" color="0 1 0" material="wood"><vertex pos="0 0"/><vertex pos="2 0"/><vertex pos="1 1"/></voxagon>
  <voxagon pos="0 6 0" axis="x" extrude="2"><vertex pos="0 0"/><vertex pos="1 0"/><vertex pos="0 1"/></voxagon>
</scene>"""


def test_obey_loader_rules():
    """Teardown's own loading rules, for any map: layers (a map starts with none on, so
    layer="a" is left out and layer="-a" kept: the Boeing's main.xml held a second plane in
    layer "old"), voxagons (a polygon extruded along local y, negative downwards), an
    unbrushed voxbox's own colour and material, and density (shape header +33, the engine's
    mass per voxel)."""
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, RULES_XML)
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, obey=True)
        issues = {(k, i["message"]): i["count"] for k, v in rep["issues"].items() for i in v}
        assert issues.get(("omitted", "entity in a layer that is off when the map starts")) == 2, issues
        assert issues.get(("omitted", "voxagon extruded along x or z")) == 1, issues
        assert ("approximation", "voxagon brushes are tiled like voxbox brushes") in issues
        assert issues.get(("approximation", "voxbox without a known material is plaster")) == 1, issues
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        shapes = sc.shapes()

        def at(x, y, z):
            return [s for s in shapes if all(abs(a - b) < 1e-4 for a, b in zip(s.pos, (x, y, z)))]
        assert not at(5, 0, 5), "layered voxboxes are left out"
        red = at(3, 0, 0)[0]
        assert abs(struct.unpack_from("<f", red.hdr, 33)[0] - 0.25) < 1e-7 and red.dims == (10, 10, 10)
        mt, rgb, alpha, _ = S.material(sc.palettes[red.palette], int(red.voxels().max()))
        assert (mt, tuple(round(c, 4) for c in rgb), alpha) == (4, (1, 0, 0), 1.0)
        ground = at(-15, -1, -15)[0]
        assert struct.unpack_from("<f", ground.hdr, 33)[0] == 1.0
        mt, rgb, _, _ = S.material(sc.palettes[ground.palette], int(ground.voxels().max()))
        assert (mt, tuple(round(c, 4) for c in rgb)) == (5, (0.2, 0.4, 0.6))
        road = at(0, 1.7, 0)[0]  # extrude -3: from the polygon down 0.3 m
        assert road.dims == (10, 3, 10)
        v = road.voxels()
        assert int((v[:, 0, :] > 0).sum()) == 45 and (v > 0).sum() == 3 * 45  # cell centres inside the triangle
        assert v[0, 0, 0] and v[0, 0, 8] and v[8, 0, 0] and not v[9, 0, 9] and not v[5, 0, 5]
        gable = at(0, 4, 0)[0]  # rot -90 about x: local z is up, the extrusion runs along -z
        assert gable.dims == (20, 5, 10)
        mt, rgb, _, _ = S.material(sc.palettes[gable.palette], int(gable.voxels().max()))
        assert (mt, tuple(round(c, 4) for c in rgb)) == (2, (0, 1, 0))
        assert not at(0, 6, 0)


def named_vox_bytes(objects):
    """A VOX scene of named objects: [(name, size, (x0, x1, y0, y1, z0, z1) filled, inclusive)],
    each a model under root trn -> grp -> named trn -> shp (MagicaVoxel axes, z up)."""
    def chunk(tag, data, kids=b""):
        return tag + struct.pack("<II", len(data), len(kids)) + data + kids

    def string(s):
        b = s.encode()
        return struct.pack("<i", len(b)) + b

    def dct(d):
        return struct.pack("<i", len(d)) + b"".join(string(k) + string(v) for k, v in d.items())
    body = b""
    for _, size, f in objects:
        pts = [(x, y, z) for x in range(f[0], f[1] + 1) for y in range(f[2], f[3] + 1) for z in range(f[4], f[5] + 1)]
        body += chunk(b"SIZE", struct.pack("<3I", *size)) + chunk(b"XYZI", struct.pack("<I", len(pts)) + b"".join(bytes((x, y, z, 80)) for x, y, z in pts))
    n = len(objects)
    body += chunk(b"nTRN", struct.pack("<i", 0) + dct({}) + struct.pack("<iiii", 1, -1, 0, 1) + dct({}))
    body += chunk(b"nGRP", struct.pack("<i", 1) + dct({}) + struct.pack("<i", n) + b"".join(struct.pack("<i", 2 + 2 * k) for k in range(n)))
    for k, (name, _, _) in enumerate(objects):
        body += chunk(b"nTRN", struct.pack("<i", 2 + 2 * k) + dct({"_name": name}) + struct.pack("<iiii", 3 + 2 * k, -1, 0, 1) + dct({"_t": "%d 0 0" % (40 * k)}))
        body += chunk(b"nSHP", struct.pack("<i", 3 + 2 * k) + dct({}) + struct.pack("<ii", 1, k) + dct({}))
    body += chunk(b"RGBA", bytes(4 * 79) + bytes((200, 200, 200, 255)) + bytes(4 * 176))
    return b"VOX " + struct.pack("<I", 150) + chunk(b"MAIN", b"", body)


def test_named_object_by_its_voxels():
    """A named object stands on the box its voxels fill, not on the model's declared size
    (Boeing 737: the cockpit shell, 127 voxels wide with 96 filled, sat 1.55 m off the
    fuselage, and the tail fin 1.35 m off the centre line). As the phone builds (obey mode)."""
    xml = """<scene version="2.0.3"><spawnpoint pos="0 1 8"/>
      <vox pos="0 0 0" file="MOD/n.vox" object="margins"/>
      <vox pos="5 0 0" file="MOD/n.vox" object="full"/>
    </scene>"""
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        make_workshop(src, xml)
        # "margins": 10x10x10 model, voxels at x 6..9 and z 2..9 only (empty space beside and below)
        with open(os.path.join(src, "n.vox"), "wb") as f:
            f.write(named_vox_bytes([("margins", (10, 10, 10), (6, 9, 0, 9, 2, 9)), ("full", (4, 4, 4), (0, 3, 0, 3, 0, 3))]))
        out = os.path.join(d, "out")
        P.convert_map(src, out, 0.1, log=lambda *_: None, obey=True)
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        boxes = sorted((tuple(round(p, 4) for p in s.pos), s.dims) for s in sc.shapes() if s.dims in ((4, 8, 10), (4, 4, 4)))
        # voxels 0.4 m wide centred on x = 0, standing on y = 0, 1 m deep centred on z = 0
        assert boxes == [((-0.2, 0.0, -0.5), (4, 8, 10)), ((4.8, 0.0, -0.2), (4, 4, 4))], boxes


def test_layer_rule():
    assert P.layer_loaded(None) and P.layer_loaded("") and P.layer_loaded("-old") and P.layer_loaded("- -a")
    assert not P.layer_loaded("old") and not P.layer_loaded("-a b") and not P.layer_loaded("fps\t-ground")
    assert P.layer_loaded("fps", {"fps"}) and not P.layer_loaded("-fps", {"fps"}) and P.layer_loaded("a b", {"b"})


def test_obey_entities():
    """convert-map --obey (map loader rewrite step 2): joints, ropes, water, vehicles with
    wheels and locations become the engine's own entities, laid out and numbered as the
    game's scenes are; the rules are tdmod_obey.py's (taken from test.bin)."""
    def close(a, b, eps=1e-4):
        a, b = (list(a), list(b)) if isinstance(a, (list, tuple)) else ([a], [b])
        return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))
    with tempfile.TemporaryDirectory() as d:
        src, out = os.path.join(d, "ws"), os.path.join(d, "out")
        make_workshop(src, OBEY_XML)
        for name, size in (("post.vox", (4, 4, 30)), ("door.vox", (10, 2, 24))):
            with open(os.path.join(src, name), "wb") as f:
                f.write(vox_bytes(size))
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, obey=True)
        assert rep["obey"] == {"vehicles": 1, "wheels": 4, "joints": 1, "ropes": 1, "waters": 2, "locations": 1, "loose": 2}, rep["obey"]
        msgs = [i["message"] for k in rep["issues"].values() for i in k]
        for needle in ("water without an outline or size covers the whole map", "joint with no shape within its size", "vehicle location for scripts only (seat)"):
            assert any(needle in m for m in msgs), (needle, msgs)
        m = json.load(open(os.path.join(out, "mod.json")))
        assert "vehicles" not in m["map"] and "solid" not in m["map"]
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        ids = [e.id for e in sc.entities()]
        assert ids == list(range(1, len(ids) + 1))  # file order: the engine's shape table needs it
        world = sc.roots[0]
        loose = {tuple(round(v, 2) for v in struct.unpack_from("<3f", b.payload, 1)): b for b in sc.roots if b.type == 1 and b.payload[53]}
        door, lamp = loose[(0.7, 1.3, 0.0)], loose[(6.0, 1.95, 0.0)]
        post = [s for s in world.children if s.dims == (4, 30, 4)][0]
        beam = [s for s in world.children if s.dims == (12, 12, 12)][0]
        j = [e for e in sc.roots if e.type == S.JOINT and e.f["joint_type"] == S.HINGE][0].f
        assert (j["shape_a"], j["shape_b"]) == (door.children[0].id, post.id)
        assert close(j["pos_a"], [-0.5, 1.0, 0]) and close(j["pos_b"], [0.2, 2.3, 0])  # in each body's frame
        assert close(j["axis_a"], [0, 1, 0]) and close(j["axis_b"], [0, 1, 0])  # the joint's local Z
        assert close([j["limit_min"], j["limit_max"]], [-math.pi / 2, 0])
        assert close([j["rot_strength"], j["rot_spring"], j["size"]], [0.5, 0.0, 0.1]) and j["collide"] == 0
        assert close(j["hinge_rot"], [0, 0, 0, 1]) and j["connected"] == 1
        r = [e for e in sc.roots if e.type == S.JOINT and e.f["joint_type"] == S.ROPE][0].f
        assert (r["shape_a"], r["shape_b"]) == (beam.id, lamp.children[0].id)
        assert close(r["rope_length"], 2.0) and len(r["knots"]) == 10 and close(r["segment_length"], 2.0 / 9)
        assert close(r["knots"][0]["pos"], [6, 3.5, 0]) and close(r["knots"][-1]["pos"], [6, 2, 0])
        assert close(r["pos_b"], [0, 0.05, 0]) and close(r["color"], [1, 0, 0, 1])
        w = [e for e in sc.roots if e.type == S.WATER][0].f
        assert close(w["pos"], [4, 0.5, -10]) and w["vertices"][2] == [6.0, 6.0] and close([w["depth"], w["wave"]], [3, 0.5])
        loc = [e for e in sc.roots if e.type == S.LOCATION][0]
        assert loc.tags == [("target", ""), ("fire", "2")] and loc.name == "spot"
        car = [e for e in sc.roots if e.type == S.VEHICLE][0]
        v = car.f
        chassis = car.children[0]
        assert v["body"] == chassis.id and v["refs"] == [chassis.id] and len(v["wheels"]) == 4
        assert close([v["topspeed"], v["reverse_speed"], v["spring"], v["sound_pitch"]], [20, 30 / 3.6, 0.8, 0.9]) and v["sound"] == "pickup"
        assert close(v["player"], [0, 1, 0]) and close(v["exhausts"][0]["pos"], [0.5, 0.2, 2]) and v["voxel_count"] == 12 ** 3
        wheels = [c for c in chassis.children if c.type == S.WHEEL]
        assert [c.id for c in wheels] == v["wheels"]
        fl = wheels[0]
        f = fl.f
        assert (f["vehicle"], f["vehicle_body"], f["body"], f["shape"]) == (car.id, chassis.id, fl.children[0].id, fl.children[0].children[0].id)
        assert close([f["steer"], f["drive"], f["travel_min"], f["travel_max"]], [1, 1, -0.2, 0.1])
        assert close([f["radius"], f["width"], f["extra_a"], f["extra_b"]], [0.3, 0.6, -0.6, 0.3]) and close(f["pos"], [-1.4, -0.3, -1.4])
        assert fl.children[0].payload[53] == 0  # wheel bodies are static, as in the game's cars
        pk = os.path.join(d, "obey.tdmod")
        assert P.cmd_pack(out, pk) == 0 and P.cmd_validate(pk) == 0


def test_obey_preview_copied_not_reencoded():
    """--obey keeps the mod's preview byte for byte (the phone builder cannot re-encode):
    the first of preview.jpg/.jpeg/.png counts, and only a JPEG of at most 1 MiB is kept."""
    from PIL import Image
    buf = io.BytesIO()
    Image.new("RGB", (64, 32), (200, 40, 40)).save(buf, "JPEG", quality=95)
    jpg = buf.getvalue()
    buf = io.BytesIO()
    Image.new("RGB", (64, 32), (40, 200, 40)).save(buf, "PNG")
    png = buf.getvalue()
    xml = '<scene><spawnpoint pos="0 1 0"/><vox file="MOD/a.vox"/></scene>'
    cases = [({"preview.jpg": jpg}, jpg), ({"preview.png": png}, None), ({"PREVIEW.JPEG": jpg, "preview.png": png}, jpg),
             ({"preview.jpg": png, "preview.jpeg": jpg}, None), ({"preview.jpg": jpg + bytes(P.MIB)}, None), ({}, None)]
    with tempfile.TemporaryDirectory() as d:
        for k, (files, want) in enumerate(cases):
            src, out = os.path.join(d, "ws%d" % k), os.path.join(d, "out%d" % k)
            make_workshop(src, xml)
            for name, data in files.items():
                with open(os.path.join(src, name), "wb") as f:
                    f.write(data)
            P.convert_map(src, out, 0.4, log=lambda *_: None, obey=True)
            m = json.load(open(os.path.join(out, "mod.json")))
            pv = os.path.join(out, "preview.jpg")
            got = open(pv, "rb").read() if os.path.exists(pv) else None
            assert got == want and (m.get("preview") == "preview.jpg") == (want is not None), (k, files.keys(), m.get("preview"))
        # classic mode still re-encodes a PNG preview to JPEG
        P.convert_map(os.path.join(d, "ws1"), os.path.join(d, "classic"), 0.4, log=lambda *_: None)
        assert open(os.path.join(d, "classic", "preview.jpg"), "rb").read()[:3] == b"\xff\xd8\xff"


def test_obey_heightmap_png_only():
    """--obey reads heightmaps the phone's PNG decoder reads (8 bits per channel or less):
    a 16-bit PNG, another image format or a broken PNG omits the terrain, never crashes."""
    from PIL import Image
    px = np.zeros((16, 16, 3), np.uint8)
    px[..., 0] = np.arange(16)[None, :] * 17
    good = io.BytesIO()
    Image.fromarray(px, "RGB").save(good, "PNG")
    good = good.getvalue()
    gray16 = io.BytesIO()
    Image.fromarray(np.arange(256, dtype=np.uint16).reshape(16, 16) * 200).save(gray16, "PNG")
    jpg = io.BytesIO()
    Image.fromarray(px, "RGB").save(jpg, "JPEG")
    pal = io.BytesIO()
    Image.fromarray(px, "RGB").convert("P").save(pal, "PNG")
    cases = [(good, None), (pal.getvalue(), None), (gray16.getvalue(), "16-bit PNG"), (jpg.getvalue(), "is not a PNG image"),
             (good[:60], "unreadable PNG image"), (good[:40] + b"\0" * 8 + good[48:], "unreadable PNG image")]
    xml = ('<scene><spawnpoint pos="1 9 1"/><vox file="MOD/a.vox"/>'
           '<voxscript pos="0 0 0" file="MOD/ground.lua"><parameters file="MOD/hm.png"/></voxscript></scene>')
    with tempfile.TemporaryDirectory() as d:
        for k, (data, problem) in enumerate(cases):
            src, out = os.path.join(d, "ws%d" % k), os.path.join(d, "out%d" % k)
            make_workshop(src, xml)
            with open(os.path.join(src, "ground.lua"), "w") as f:
                f.write(STD_GROUND_LUA)
            with open(os.path.join(src, "hm.png"), "wb") as f:
                f.write(data)
            rep = P.convert_map(src, out, 0.2, log=lambda *_: None, obey=True)
            omitted = [i["message"] for i in rep["issues"].get("omitted", [])]
            if problem is None:
                assert len(rep["terrain"]) == 1 and not any("heightmap" in m for m in omitted), (k, omitted)
            else:
                assert not rep["terrain"] and any(problem in m for m in omitted), (k, omitted)


def _testmap_workshop(d, rows):
    """A Workshop folder with tools/make_obey_testmap.py's brushes and a scene of these XML rows."""
    import make_obey_testmap as TM
    src = os.path.join(d, "ws")
    make_workshop(src, "\n".join(['<scene version="1.6.0">', '<spawnpoint pos="0 1 -10"/>'] + rows + ["</scene>"]))
    for name, data in TM.brushes().items():
        os.makedirs(os.path.dirname(os.path.join(src, name)), exist_ok=True)
        with open(os.path.join(src, name), "wb") as f:
            f.write(data)
    return src


def _shape_at(shapes, x, y, z):
    hit = [s for s in shapes if all(abs(a - b) < 1e-3 for a, b in zip(s.pos, (x, y, z)))]
    assert len(hit) == 1, ((x, y, z), len(hit))
    return hit[0]


def test_builtin_voxscripts():
    """Teardown's built-in walls/floor/roof/foundation voxscripts, drawn natively from the scripts'
    own rules (no Lua runs, no game files): Box ends exclusive, one shape per Vox, a brush's
    empty voxels draw empty and repeat from the Vox origin, an odd roof width only rises (Lua's
    "for x=sx/2, sx" keys are never whole), inverted boxes draw nothing, palette slots in order of
    first use; a brush the mod does not hold is left out, more than 254 colours leave the script out."""
    import make_obey_testmap as TM
    B = TM.B
    rows = [TM.vs("0 0 0", "walls", size="40 20 30", type=B + "brick.vox"),
            TM.vs("20 0 0", "walls", size="30 12 30"),
            TM.vs("0 5 10", "floor", size="50 6 40", floor=B + "plaster.vox", roof=B + "brick.vox", middle=B + "named.vox:b"),
            TM.vs("20 5 10", "floor", size="40 4 40", roof=B + "colours.vox", floor=B + "plaster.vox"),
            TM.vs("0 10 20", "roof", size="31 12 40", type=B + "brick.vox", Framework="false"),
            TM.vs("10 10 20", "roof", size="30 12 40", type=B + "brick.vox", Framework="false"),
            TM.vs("0 0 30", "foundation", size="40 6 30", floor=B + "plaster.vox", step="3")]
    with tempfile.TemporaryDirectory() as d:
        src, out = _testmap_workshop(d, rows), os.path.join(d, "out")
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, obey=True)
        omitted = {i["message"]: i["count"] for i in rep["issues"].get("omitted", [])}
        assert omitted.get("<voxscript>: brush left out: missing asset (probably desktop game data): BUILT-IN/brush/outerwall/brick.vox") == 1, omitted
        assert omitted.get("<voxscript>: voxscript draws with more than 254 colours") == 1, omitted
        sc = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read())
        shapes = sc.shapes()
        # walls 40 x 20 x 30, brick 3 thick: per side Box(i, 0, i, l - i, sy, i + 1), i < 3
        for pos, dims in (((0, 0, 0), (40, 20, 3)), ((4, 0, 0), (30, 20, 3)), ((4, 0, 3), (40, 20, 3)), ((0, 0, 3), (30, 20, 3))):
            s = _shape_at(shapes, *pos)
            assert s.dims == dims and int((s.voxels() > 0).sum()) == 20 * (3 * dims[0] - 6), (pos, s.dims)
        assert not [s for s in shapes if 19.9 < s.pos[0] < 23.1 and abs(s.pos[1]) < 0.01 and s.pos[2] < 3.1], \
            "walls with Teardown's default brick brush (not in the mod) draw nothing"
        # floor: brick roof y 0-1, brush "b" (filled in y 0-2 of 5) in y 2-4 repeats from the Vox
        # origin so only y 2 is drawn, plaster floor y 5
        v = _shape_at(shapes, 0, 5, 10).voxels()
        assert v.shape == (40, 6, 50) and (v[:, :3, :] > 0).all() and not v[:, 3:5, :].any() and (v[:, 5, :] > 0).all()
        # roofs (no frame): odd width rises to x = 31 (height 24); even width peaks at x = 15 (12)
        odd, even = _shape_at(shapes, -0.4, 9.9, 19.6), _shape_at(shapes, 9.6, 9.9, 19.6)
        assert odd.dims == (39, 27, 48) and even.dims == (38, 15, 48), (odd.dims, even.dims)
        ov, ev = odd.voxels(), even.voxels()  # (z, y, x); local x = script x + 4, y = script y + 1, z = script z + 4
        # gable column under the roof slab (2 high) and over the eaves (script y -1..0)
        assert ov[5, :, 35].all(), "odd: the column at x = 31 rises to 24 (+ slab), the full height"
        assert ev[5, 1:15, 19].all() and not ev[5, 0, 19] and not ev[5, 15:, 19].any(), "even: the column at x = 15 is 12 high (+ slab)"
        assert ev[5, 0:3, 34].all() and not ev[5, 3:, 34].any(), "even: the column at x = 30 has height 0 (eaves and slab only)"
        # foundation: concrete (slot 1) around rock (slot 2) steps of 3 (the last box inverted:
        # nothing), plaster floor (slot 3) on top
        f = _shape_at(shapes, 0.1, 0, 30.1)
        fv = f.voxels()
        assert f.dims == (38, 6, 28) and int((fv > 0).sum()) == 38 * 6 * 28
        assert fv[0, 0, 0] == 1 and fv[2, 0, 2] == 2 and fv[0, 5, 0] == 1 and fv[1, 5, 1] == 3
        assert S.material(sc.palettes[f.palette], 1)[0] == 3 and S.material(sc.palettes[f.palette], 2)[0] == 7


def test_big_volumes_in_pieces():
    """Voxboxes over 24 Mi cells are built in pieces of 256 cells a side (the game makes one
    shape; phone: "voxbox is too large" before v53), holes cut across pieces, a hole box in
    pieces keeps no per-cell data, and a box over the work budget or the side limit is left
    out with an issue while the rest builds."""
    rows = ['<voxbox pos="-100 -20 -100" size="3000 4 2200" color="0.3 0.6 0.3" material="masonry"/>',
            '<voxbox pos="0.02 -20.5 -23.27" size="50 10 40" brush="hole"/>',
            '<voxbox pos="40 -70.2 40" size="50 8 50" color="0.8 0.2 0.2" material="wood"/>',
            '<voxbox pos="-100 -70 -100" size="3000 4 2200" brush="hole"/>',
            '<voxbox pos="45 -70 45" size="10 4 10" color="0.2 0.2 0.8" material="wood"/>',
            '<voxbox pos="0 -90 0" size="50000 1000 50000" color="1 1 1" material="masonry"/>',
            '<voxbox pos="0 -95 0" size="100001 1 1" color="1 1 1" material="masonry"/>']
    with tempfile.TemporaryDirectory() as d:
        src, out = _testmap_workshop(d, rows), os.path.join(d, "out")
        rep = P.convert_map(src, out, 0.1, log=lambda *_: None, obey=True)
        omitted = {i["message"]: i["count"] for i in rep["issues"].get("omitted", [])}
        assert omitted.get("<voxbox>: voxbox too large for the build's work budget") == 1, omitted
        assert omitted.get("<voxbox>: invalid voxbox dimensions") == 1, omitted
        assert rep["holes"] == {"volumes": 109, "removed_voxels": 18000, "emptied_shapes": 0}, rep["holes"]
        shapes = S.load(open(os.path.join(out, "map", "scene.bin"), "rb").read()).shapes()
        green = [s for s in shapes if abs(s.pos[1] + 20) < 1e-3]
        assert len(green) == 12 * 9 and {s.dims for s in green} == {(256, 4, 256), (184, 4, 256), (256, 4, 152), (184, 4, 152)}
        assert sorted((round(s.pos[0], 2), round(s.pos[2], 2)) for s in green) == \
            sorted((round(-100 + 25.6 * i, 2), round(-100 + 25.6 * k, 2)) for i in range(12) for k in range(9))
        assert sum(int((s.voxels() > 0).sum()) for s in green) == 3000 * 4 * 2200 - 50 * 4 * 40
        cut = [s for s in green if (s.voxels() == 0).any()]
        assert len(cut) == 4, "the hole crosses the pieces' corner at x 2.4, z -23.2"
        red, blue = _shape_at(shapes, 40, -70.2, 40).voxels(), _shape_at(shapes, 45, -70, 45).voxels()
        assert not red[:, 2:6, :].any() and red[:, :2, :].all() and red[:, 6:, :].all() and blue.all()
        P.convert_map(src, out + "2", 0.2, log=lambda *_: None, obey=True)
        shapes = S.load(open(os.path.join(out + "2", "map", "scene.bin"), "rb").read()).shapes()
        assert [s.dims for s in shapes if abs(s.pos[1] + 20) < 1e-3] == [(1500, 2, 1100)], "at 0.2 m it fits one shape"


def test_builtin_data_packs():
    """The player's own PC game data (ZIPs or folders of data/vox, data/brush, data/prefab, ...)
    gives BUILT-IN/ paths their files: the data folders' root is found at the top or under one
    or two folders; BUILT-IN/ is matched in any case, a file inside the data resolves next to it
    and then from the data root; what the data does not hold is still left out. Without data,
    every BUILT-IN/ file is left out as before (tools/make_obey_testmap.py builtin.xml)."""
    import make_obey_testmap as TM
    assert P.data_root(["vox/a.vox", "readme.txt"]) == ""
    assert P.data_root(["data/vox/a.vox", "data/level/x.xml"]) == "data/"
    assert P.data_root(["teardown/data/brush/x.vox"]) == "teardown/data/"
    assert P.data_root(["data/vox/a.vox", "vox/b.vox"]) == "", "the shallowest wins"
    assert P.data_root(["b/vox/a.vox", "a/prefab/x.xml"]) == "a/", "then byte order"
    assert P.data_root(["photos/a.jpg"]) is None and P.data_root(["a/b/c/vox/x.vox"]) is None
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "ws")
        make_workshop(src, "\n".join(TM.BUILTIN))
        data = os.path.join(d, "teardown-data")
        for name, blob in TM.data_files().items():
            os.makedirs(os.path.dirname(os.path.join(data, name)), exist_ok=True)
            with open(os.path.join(data, name), "wb") as f:
                f.write(blob)

        def builtin_omitted(rep):
            return sorted(i["message"] for i in rep["issues"].get("omitted", []) if "missing asset" in i["message"])
        rep = P.convert_map(src, os.path.join(d, "o1"), 0.1, log=lambda *_: None, obey=True)
        assert rep["builtin_data"] is None and len(builtin_omitted(rep)) == 8, builtin_omitted(rep)
        rep2 = P.convert_map(src, os.path.join(d, "o2"), 0.1, log=lambda *_: None, obey=True, data=[data])
        assert rep2["builtin_data"] == {"packs": 1, "files_used": 7}, rep2["builtin_data"]
        assert builtin_omitted(rep2) == ["<vox>: missing asset (probably desktop game data): BUILT-IN/vox/prop/missing.vox",
                                         "<vox>: missing asset (probably desktop game data): nowhere.vox"], builtin_omitted(rep2)
        assert rep2["shapes"] == rep["shapes"] + 11, (rep["shapes"], rep2["shapes"])
        os.makedirs(os.path.join(d, "photos"))
        with open(os.path.join(d, "photos", "a.jpg"), "wb") as f:
            f.write(b"x")
        try:
            P.convert_map(src, os.path.join(d, "o3"), 0.1, log=lambda *_: None, obey=True, data=[os.path.join(d, "photos")])
            raise AssertionError("a folder without PC game data is refused")
        except P.ConvertError as e:
            assert "holds no PC game data folder" in str(e), e


TESTS = [v for k, v in sorted(globals().items()) if k.startswith("test_") and callable(v)]

if __name__ == "__main__":
    failed = 0
    for t in TESTS:
        try:
            t()
            print("ok   %s" % t.__name__)
        except Exception:
            failed += 1
            print("FAIL %s" % t.__name__)
            traceback.print_exc()
    print("%d tests, %d failed" % (len(TESTS), failed))
    sys.exit(1 if failed else 0)
