#!/usr/bin/env python3
"""make_obey_testmap.py - a synthetic Workshop map ZIP for the rules the map builders had to
infer or limit (tools/tdmod_pack.py and native/obey_conv.h must build it byte for byte the same:
make obey-test). Everything in it is generated here; no game or mod files are used.

  main.xml  Teardown's built-in voxscripts walls/floor/roof/foundation (corner, inside, outside,
            thickness, offsets, odd and even roof widths, Framework, extension), brushes by
            named object, a multi-model brush, missing BUILT-IN brushes, a brush with hole
            voxels, a 255-colour palette, more than 254 colours in one script; voxboxes,
            brushed voxboxes, voxagons and voxscript shapes big enough to be built in pieces,
            holes across pieces, a hole box built in pieces, and items over the work budget or
            the voxbox side limit (left out, never fatal).
  caps.xml  more than the old caps: about 20,900 shapes, 680 palettes and 60 vehicles.
  order.xml  MagicaVoxel palette display order (IMAP), heightmap scripts tiled to the last
            pixel, <water> without an outline (a sized box, the whole map).
  terrain-mp.xml  the multiplayer form of the heightmap script (#version 2, DebugPrint, a
            wrapper function, fallback images), one copy that is not the standard script.
  terrain-stack.xml  copies of one terrain stacked by whole voxels, part of a voxel, sideways,
            turned: each copy its own shapes, as PC builds them (nothing merged).
  collide.xml  collide="false" (and "0") on vox, voxbox and voxscript shapes: not physical.
  props.xml    Teardown's group properties (prop0="key=value"): what an element does not set itself.
  builtin.xml  Teardown's own files (BUILT-IN/ vox, brushes, a prefab with relative paths, the
            built-in voxscripts' default brushes), with and without DATA.zip, a synthetic data
            pack (data/vox, data/brush, data/prefab) standing in for the player's own.

  python3 tools/make_obey_testmap.py OUT.zip [DATA.zip]
"""
import os
import struct
import sys
import zipfile

TOP = "obey-testmap/"
DATE = (2026, 11, 21, 0, 0, 0)


def _chunk(tag, data, kids=b""):
    return tag + struct.pack("<II", len(data), len(kids)) + data + kids


def _string(s):
    b = s.encode()
    return struct.pack("<i", len(b)) + b


def _dict(d):
    return struct.pack("<i", len(d)) + b"".join(_string(k) + _string(v) for k, v in d.items())


def palette(colors, entries=256):
    """RGBA chunk data: colors {index: (r, g, b)}; entries 255 writes Teardown's 1,020-byte form."""
    p = bytearray(4 * 256)
    for i, (r, g, b) in colors.items():
        p[4 * (i - 1):4 * i] = bytes((r, g, b, 255))  # RGBA entry k is palette index k + 1
    return bytes(p[:4 * entries])


def vox(models, colors, entries=256, names=None, imap=None, mats=None):
    """A VOX file: models [((sx, sy, sz), [(x, y, z, index), ...])] in MagicaVoxel axes (z up).
    names: one name per model (a scene graph of named objects side by side), or None (no graph).
    imap: MagicaVoxel's palette display order (256 bytes, IMAP), mats: {index: MATL dict}."""
    body = b""
    for size, pts in models:
        body += _chunk(b"SIZE", struct.pack("<3I", *size))
        body += _chunk(b"XYZI", struct.pack("<I", len(pts)) + b"".join(bytes(p) for p in pts))
    if names:
        n = len(models)
        body += _chunk(b"nTRN", struct.pack("<i", 0) + _dict({}) + struct.pack("<iiii", 1, -1, 0, 1) + _dict({}))
        body += _chunk(b"nGRP", struct.pack("<i", 1) + _dict({}) + struct.pack("<i", n) + b"".join(struct.pack("<i", 2 + 2 * k) for k in range(n)))
        for k, name in enumerate(names):
            body += _chunk(b"nTRN", struct.pack("<i", 2 + 2 * k) + _dict({"_name": name}) + struct.pack("<iiii", 3 + 2 * k, -1, 0, 1) + _dict({"_t": "%d 0 0" % (20 * k)}))
            body += _chunk(b"nSHP", struct.pack("<i", 3 + 2 * k) + _dict({}) + struct.pack("<ii", 1, k) + _dict({}))
    body += _chunk(b"RGBA", palette(colors, entries))
    for i, d in sorted((mats or {}).items()):
        body += _chunk(b"MATL", struct.pack("<i", i) + _dict(d))
    if imap is not None:
        body += _chunk(b"IMAP", bytes(imap))
    return b"VOX " + struct.pack("<I", 150) + _chunk(b"MAIN", b"", body)


def swapped_imap(*pairs):
    """An IMAP that shows each (a, b) pair's colours in each other's slot, the rest in file order."""
    m = [(s + 1) % 256 for s in range(256)]
    for a, b in pairs:
        m[a - 1], m[b - 1] = b, a
    return m


def box_pts(sx, sy, sz, index):
    return [(x, y, z, index(x, y, z) if callable(index) else index) for x in range(sx) for y in range(sy) for z in range(sz)]


def brushes():
    """The brushes main.xml paints with (Teardown dims = MagicaVoxel x, z, y)."""
    out = {}
    # brick: 8 x 6 x 3 (thickness 3), two colours in courses, a 255-colour palette
    out["brush/brick.vox"] = vox([((8, 3, 6), box_pts(8, 3, 6, lambda x, y, z: 74 if (x + 4 * (z // 2)) % 8 < 7 and z % 2 == 0 else 75))],
                                 {74: (150, 60, 40), 75: (200, 190, 170)}, entries=255)
    # plaster: 4 x 4 x 2, one colour
    out["brush/plaster.vox"] = vox([((4, 2, 4), box_pts(4, 2, 4, 110))], {110: (220, 215, 200)})
    # hole: 6 x 6 x 3, plank colours with a 2 x 2 window of Teardown's hole material (index 255)
    out["brush/hole.vox"] = vox([((6, 3, 6), box_pts(6, 3, 6, lambda x, y, z: 255 if 2 <= x < 4 and 2 <= z < 4 else 60 + (x % 2)))],
                                {60: (120, 90, 50), 61: (110, 80, 45), 255: (255, 0, 0)})
    # named objects "a" (4 x 4 x 2) and "b" (6 x 3 x 2, voxels in part of its model only)
    out["brush/named.vox"] = vox([((4, 2, 4), box_pts(4, 2, 4, 90)), ((6, 2, 5), [p for p in box_pts(6, 2, 5, 91) if p[2] < 3])],
                                 {90: (60, 60, 70), 91: (180, 170, 90)}, names=["a", "b"])
    # two models without names: a brush cannot use it
    out["brush/multi.vox"] = vox([((3, 3, 3), box_pts(3, 3, 3, 30)), ((2, 2, 2), box_pts(2, 2, 2, 31))], {30: (90, 90, 90), 31: (10, 10, 10)})
    # 254 colours, one voxel each (indices 1..254)
    out["brush/colours.vox"] = vox([((254, 1, 1), [(i - 1, 0, 0, i) for i in range(1, 255)])],
                                   {i: ((i * 53) % 256, (i * 97) % 256, (i * 29) % 256) for i in range(1, 255)})
    return out


def vs(pos, script, rot=None, **par):
    attrs = " ".join('%s="%s"' % (k, v) for k, v in par.items())
    return '  <voxscript pos="%s"%s file="BUILT-IN/voxscript/%s.lua"><parameters %s/></voxscript>' % (
        pos, ' rot="%s"' % rot if rot else "", script, attrs)


B = "MOD/brush/"
MAIN = [
    '<scene version="1.6.0">',
    '  <spawnpoint pos="0 1 -10"/>',
    '  <voxbox pos="-40 -1 -40" size="900 10 900" color="0.45 0.45 0.42" material="masonry"/>',
    # walls: plain; every option, rotated; the default BUILT-IN brush (not in the mod: draws
    # nothing); a multi-model brush (left out); a brush with hole voxels (opens the walls)
    vs("0 0 0", "walls", size="40 20 30", type=B + "brick.vox"),
    vs("10 0 0", "walls", rot="0 30 0", size="41 15 33", type=B + "brick.vox", corner=B + "named.vox:a", outside=B + "plaster.vox",
       inside=B + "named.vox:b", thickness="2 3", outsideOffset="2", insideOffset="0"),
    vs("20 0 0", "walls", size="30 12 30"),
    vs("25 0 0", "walls", size="30 12 30", type=B + "multi.vox"),
    vs("30 0 0", "walls", size="36 18 24", type=B + "hole.vox", inside=B + "plaster.vox"),
    # floors: three brushes; masonry middle; 254 + 2 colours in one script (left out)
    vs("0 5 10", "floor", size="50 6 40", floor=B + "plaster.vox", roof=B + "brick.vox", middle=B + "named.vox:b"),
    vs("10 5 10", "floor", size="45 4 35", floor=B + "brick.vox", roof=B + "plaster.vox"),
    vs("20 5 10", "floor", size="40 4 40", roof=B + "colours.vox", floor=B + "plaster.vox"),
    # roofs: odd width (the falling side is never set: Lua keys x.5); even width with every option
    vs("0 10 20", "roof", size="31 12 40", type=B + "brick.vox"),
    vs("10 10 20", "roof", size="30 12 40", type=B + "brick.vox", outside=B + "plaster.vox", inside=B + "named.vox:a",
       roof=B + "brick.vox", Framework="false", extension="2 3 1 0"),
    vs("20 10 20", "roof", size="24 8 26", type=B + "hole.vox", roof=B + "plaster.vox"),
    # foundations: steps of 3; the default BUILT-IN floor brush (that part draws nothing)
    vs("0 0 30", "foundation", size="40 6 30", floor=B + "plaster.vox", step="3"),
    vs("10 0 30", "foundation", size="24 4 20"),
    # big volumes, built in pieces of 256 cells a side at 0.1 m
    '  <voxbox pos="-100 -20 -100" size="3000 4 2200" color="0.3 0.6 0.3" material="masonry"/>',
    '  <voxbox pos="0.05 -20.5 -23.25" size="50 10 40" brush="hole"/>',
    '  <voxbox pos="-100 -30 -100" size="3000 4 2200" brush="%sbrick.vox"/>' % B,
    '  <voxagon pos="-100 -40 -100" extrude="4" color="0.6 0.5 0.3" material="wood">'
    '<vertex pos="0 0"/><vertex pos="300 10"/><vertex pos="290 220"/><vertex pos="150 200"/><vertex pos="5 215"/></voxagon>',
    vs("-100 -50 -100", "floor", size="3000 4 2500", floor=B + "plaster.vox", roof=B + "plaster.vox", middle=B + "plaster.vox"),
    # a hole box built in pieces: cuts the earlier box through its middle layers, not the later one
    '  <voxbox pos="40 -70.2 40" size="50 8 50" color="0.8 0.2 0.2" material="wood"/>',
    '  <voxbox pos="-100 -70 -100" size="3000 4 2200" brush="hole"/>',
    '  <voxbox pos="45 -70 45" size="10 4 10" color="0.2 0.2 0.8" material="wood"/>',
    # over the limits: left out with an issue, the map still builds
    '  <voxbox pos="0 -90 0" size="50000 1000 50000" color="1 1 1" material="masonry"/>',
    '  <voxbox pos="0 -95 0" size="100001 1 1" color="1 1 1" material="masonry"/>',
    '  <voxagon pos="0 -99 0" extrude="2" color="1 1 1" material="masonry">'
    '<vertex pos="0 0"/><vertex pos="30000 0"/><vertex pos="30000 30000"/><vertex pos="0 30000"/></voxagon>',
    vs("0 -110 0", "floor", size="10000 4 10000", floor=B + "plaster.vox", roof=B + "plaster.vox"),
    "</scene>",
]


def caps_xml(files):
    """caps.xml and its .vox files: over the old caps of 18,000 shapes, 512 palettes, 48 vehicles."""
    rows = ['<scene version="1.6.0">', '  <spawnpoint pos="0 1 -10"/>',
            '  <voxbox pos="-60 -1 -60" size="1500 10 1500" color="0.4 0.4 0.4" material="masonry"/>']
    for i in range(20000):
        rows.append('  <voxbox pos="%.1f 0 %.1f" size="2 2 2" color="%.3f %.3f %.3f" material="plaster"/>'
                    % ((i % 150) * 0.5 - 40, (i // 150) * 0.5 - 40, (i % 97) / 96, (i % 89) / 88, (i % 83) / 82))
    for i in range(600):
        size = (2, 2, 2)
        files["p/%03d.vox" % i] = vox([(size, box_pts(2, 2, 2, 120))], {120: (i % 256, (i * 7) % 256, (i // 3) % 256), 1: (i % 251, i // 251, 1)})
        rows.append('  <vox pos="%.1f 0.5 %.1f" file="MOD/p/%03d.vox"/>' % ((i % 30) * 0.6 + 40, (i // 30) * 0.6 - 40, i))
    for i in range(60):
        x, z = (i % 10) * 4.0 - 20, (i // 10) * 6.0 + 30
        rows.append('  <vehicle name="car%d" pos="%.1f 0.6 %.1f"><body>'
                    '<voxbox pos="-0.8 0.2 -2" size="16 6 40" color="0.7 0.1 0.1" material="metal"/>' % (i, x, z)
                    + "".join('<wheel pos="%s 0 %s"><voxbox size="2 5 5" color="0.1 0.1 0.1" material="rubber"/></wheel>' % (wx, wz)
                              for wx in ("-0.8", "0.6") for wz in ("-1.4", "1.4"))
                    + '</body></vehicle>')
    rows.append("</scene>")
    return "\n".join(rows)


def lights_files():
    """lights.xml: which shape a <light> belongs to (tdmod_obey._light). Each lamp stands alone
    on the floor so tools/harness/rh_lights.py can break it and see its light go out."""
    rows = ['<scene version="1.6.0">', '  <spawnpoint pos="0 1 -6"/>',
            '  <voxbox pos="-20 -1 -20" size="400 10 400" color="0.4 0.4 0.4" material="masonry"/>',
            # 1. a lamp post with its light inside the head voxels (as the game's own lamps)
            '  <voxbox pos="0 0 0" size="5 40 5" color="0.3 0.3 0.3" material="metal">'
            '<light pos="0.25 3.75 0.25" color="1 0.8 0.6"/></voxbox>',
            # 2. a light 0.3 m over its lamp: outside the voxels, still the lamp's
            '  <voxbox pos="4 0 0" size="5 20 5" color="0.3 0.3 0.3" material="metal">'
            '<light pos="0.25 2.3 0.25" color="0.6 0.8 1"/></voxbox>',
            # 3. a lamp on a loose, turned body: the light moves with it
            '  <body pos="8 0 0" rot="0 40 0" dynamic="true"><voxbox pos="0 0 0" size="6 6 6" color="0.8 0.7 0.2" material="wood">'
            '<light pos="0.3 0.3 0.3" color="1 1 0.5"/></voxbox></body>',
            # 4. a light next to a lamp, not inside its element but inside its voxels
            '  <voxbox pos="12 0 0" size="5 30 5" color="0.3 0.3 0.3" material="metal"/>',
            '  <light pos="12.25 2.75 0.25" color="1 0.5 0.5"/>',
            # 5. a light in the open: belongs to nothing, stays where it is
            '  <light pos="16 3 0" color="0.5 1 0.5"/>',
            "</scene>"]
    return {"lights.xml": "\n".join(rows).encode()}


def files():
    """{path inside the mod: bytes}"""
    out = brushes()
    out["main.xml"] = "\n".join(MAIN).encode()
    out["caps.xml"] = caps_xml(out).encode()
    out["builtin.xml"] = "\n".join(BUILTIN).encode()
    out.update(order_files())
    out.update(terrain_mp_files())
    out.update(terrain_stack_files())
    out.update(collide_files())
    out.update(props_files())
    out.update(lights_files())
    out["info.txt"] = b"name = Obey test map\nauthor = make_obey_testmap.py\ndescription = Synthetic map for the builders' inferred rules and limits\nversion = 1\n"
    return out


def heightmap_lua(edge=False, hollow=True):
    """Teardown's heightmap voxscript as maps copy it; edge: tiles to the image's last pixel and
    no hollow parameter, as New York mini MODERN's script/ground.lua."""
    m = "" if edge else "-1"
    return ('file = GetString("file", "testground.png", "script png")\nheightScale = GetInt("scale", 64)\n'
            'tileSize = GetInt("tilesize", 128)\n' + ('hollow = GetInt("hollow", 0)\n' if hollow else "") + '\nfunction init()\n'
            '\tmatRock = CreateMaterial("rock", 0.41, 0.41, 0.41)\n\tmatDirt = CreateMaterial("dirt", 0.31, 0.44, 0.21, 1, 0, 0.1)\n'
            '\tmatGrass1 = CreateMaterial("unphysical", 0.31, 0.44, 0.21, 1, 0, 0.2)\n'
            '\tmatGrass2 = CreateMaterial("unphysical", 0.34, 0.41, 0.23, 1, 0, 0.2)\n'
            '\tmatTarmac = CreateMaterial("masonry", 0.41, 0.41, 0.41, 1, 0, 0.4)\n'
            '\tmatTarmacTrack = CreateMaterial("masonry", 0.32, 0.33, 0.34, 1, 0, 0.3)\n'
            '\tmatTarmacLine = CreateMaterial("masonry", 0.54, 0.54, 0.54, 1, 0, 0.6)\n\n\tLoadImage(file)\n\n\tw,h = GetImageSize()\n\n'
            '\tlocal maxSize = tileSize\n\n\tlocal y0 = 0\n\twhile y0 < h%s do\n\t\tlocal y1 = y0 + maxSize\n\t\tif y1 > h%s then y1 = h%s end\n\n'
            '\t\tlocal x0 = 0\n\t\twhile x0 < w%s do\n\t\t\tlocal x1 = x0 + maxSize\n\t\t\tif x1 > w%s then x1 = w%s end\n'
            '\t\t\tVox(x0, 0, y0)\n\t\t\tHeightmap(x0, y0, x1, y1, heightScale, hollow==0)\n\t\t\tx0 = x1\n\t\tend\n\t\ty0 = y1\n\tend\nend\n'
            % ((m,) * 6)).encode()


def heightmap_lua_mp(debug='"ground.lua init()"'):
    """The multiplayer copy of the heightmap script, as AVF Vehicles MP's voxscript/ground.lua has
    it: "#version 2", DebugPrint calls, the tiles in a local function that init() and
    server.init() call, two images tried when LoadImage(file) gives no size (one not in the map),
    and a return when none did. debug: init()'s DebugPrint argument."""
    return ('#version 2\nfile = GetString("file", "testground.png", "script png")\nheightScale = GetInt("scale", 64)\n'
            'tileSize = GetInt("tilesize", 128)\nhollow = GetInt("hollow", 0)\n\nlocal function buildGround()\n'
            '\tDebugPrint("ground.lua buildGround()")\n\tmatRock = CreateMaterial("rock", 0.3, 0.3, 0.3)\n'
            '\tmatDirt = CreateMaterial("dirt", 0.26, 0.23, 0.20, 1, 0, 0.1)\n'
            '\tmatGrass1 = CreateMaterial("unphysical", 0.17, 0.21, 0.15, 1, 0, 0.2)\n'
            '\tmatGrass2 = CreateMaterial("unphysical", 0.19, 0.24, 0.17, 1, 0, 0.2)\n'
            '\tmatTarmac = CreateMaterial("masonry", 0.35, 0.35, 0.35, 1, 0, 0.4)\n'
            '\tmatTarmacTrack = CreateMaterial("masonry", 0.2, 0.2, 0.2, 1, 0, 0.3)\n'
            '\tmatTarmacLine = CreateMaterial("dirt", 0.66, 0.57, 0.42, 1, 0, 0.1)\n\n'
            '\tLoadImage(file)\n\tw,h = GetImageSize()\n\tif w == 0 or h == 0 then\n\t\tLoadImage("images/no-such.png")\n'
            '\t\tw,h = GetImageSize()\n\tend\n\tif w == 0 or h == 0 then\n\t\tLoadImage("MOD/hm.png")\n\t\tw,h = GetImageSize()\n'
            '\tend\n\tif w == 0 or h == 0 then\n\t\tDebugPrint("ground.lua: failed to load heightmap image: "..tostring(file))\n'
            '\t\treturn\n\tend\n\n\tlocal maxSize = tileSize\n\n\tlocal y0 = 0\n\twhile y0 < h-1 do\n\t\tlocal y1 = y0 + maxSize\n'
            '\t\tif y1 > h-1 then y1 = h-1 end\n\n\t\tlocal x0 = 0\n\t\twhile x0 < w-1 do\n\t\t\tlocal x1 = x0 + maxSize\n'
            '\t\t\tif x1 > w-1 then x1 = w-1 end\n\t\t\tVox(x0, 0, y0)\n\t\t\tHeightmap(x0, y0, x1, y1, heightScale, hollow==0)\n'
            '\t\t\tx0 = x1\n\t\tend\n\t\ty0 = y1\n\tend\nend\n\nfunction init()\n\tDebugPrint(%s)\n\tbuildGround()\nend\n\n'
            'function server.init()\n\tDebugPrint("ground.lua server.init()")\n\tbuildGround()\nend\n' % debug).encode()


def terrain_mp_files():
    """terrain-mp.xml: the multiplayer form of the heightmap script (as the plain one), with its own
    image, with a missing image (the second fallback, MOD/hm.png, is built), and with a call in a
    DebugPrint (not the standard script: omitted)."""
    out = {"script/ground_mp.lua": heightmap_lua_mp(), "script/ground_mp_call.lua": heightmap_lua_mp('GetString("file")')}
    rows = [
        '<scene version="1.6.0">',
        '  <spawnpoint pos="0 1 -10"/>',
        '  <voxscript pos="-20 0 5" file="MOD/script/ground_mp.lua"><parameters file="MOD/hm.png" scale="40"/></voxscript>',
        '  <voxscript pos="-20 0 8" file="MOD/script/ground_mp.lua"><parameters file="MOD/no-such.png" scale="30"/></voxscript>',
        '  <voxscript pos="-20 0 11" file="MOD/script/ground_mp_call.lua"><parameters file="MOD/hm.png" scale="40"/></voxscript>',
        "</scene>",
    ]
    out["terrain-mp.xml"] = "\n".join(rows).encode()
    return out


def terrain_stack_files():
    """terrain-stack.xml: copies of one terrain stacked by whole voxels, highest first as New York
    mini MODERN has them, or lowest first, apart, part of a voxel higher, sideways and turned. PC
    builds every copy as its own shapes, overlapping; so do both builders (v56 merged the stacked
    ones, which changed the mod). Uses order_files' script/ground_std.lua and hm.png."""
    def ground(pos, rot=None):
        r = ' rot="%s"' % rot if rot else ""
        return ('  <voxscript pos="%s"%s file="MOD/script/ground_std.lua"><parameters file="MOD/hm.png" scale="40"/></voxscript>'
                % (pos, r))
    rows = ['<scene version="1.6.0">', '  <spawnpoint pos="0 1 -10"/>',
            ground("0 0.2 0"), ground("0 0.1 0"), ground("0 0.0 0"),  # New York's three copies
            ground("0 10 0"),  # apart
            ground("0 0.25 0"), ground("0.05 0.2 0"), ground("0 0.2 0", "0 90 0"),  # half a voxel, sideways, turned
            ground("10 0 0"), ground("10 0.1 0"),  # lowest first
            "</scene>"]
    return {"terrain-stack.xml": "\n".join(rows).encode()}


def collide_files():
    """collide.xml: Teardown's collide="false" on vox, voxbox and voxscript shapes, in the world body and
    a loose body (a tank's tracks carry it in AVF Vehicles MP): those shapes are built
    with the Physical flag (0x10 of the shape header's byte +31) cleared; "0" counts as false,
    "true", other values and no attribute leave it set, and a child shape does not inherit it.
    The loose body falls 1 m onto the ground: on its box when its collide="false" strip (0.3 m
    lower) passes through, as on PC (make maps-test), on the strip when it collides.
    Uses order_files' imap/leaves.vox, script/ground_std.lua and hm.png."""
    rows = ['<scene version="1.6.0">', '  <spawnpoint pos="0 1 -10"/>',
            '  <voxbox pos="-10 -1 -10" size="200 10 200" color="0.45 0.45 0.42" material="masonry"/>',
            '  <vox pos="0 0 0" file="MOD/imap/leaves.vox" collide="false">',
            '    <vox pos="0 1 0" file="MOD/imap/leaves.vox"/>',  # its own collide: none
            '  </vox>',
            '  <voxbox pos="2 0 0" size="4 4 4" color="0.8 0.2 0.2" collide="0"/>',
            '  <voxbox pos="4 0 0" size="4 4 4" color="0.2 0.8 0.2" collide="true"/>',
            '  <voxbox pos="6 0 0" size="4 4 4" color="0.2 0.2 0.8" collide="no"/>',
            '  <body pos="0 1 6" dynamic="true"><voxbox size="10 4 10" color="0.3 0.3 0.3"/>'
            '<voxbox pos="0 -0.5 0" size="10 2 2" color="0.1 0.1 0.1" collide="false"/></body>',
            '  <voxscript pos="-30 0 20" file="MOD/script/ground_std.lua" collide="false"><parameters file="MOD/hm.png" scale="40"/></voxscript>',
            "</scene>"]
    return {"collide.xml": "\n".join(rows).encode()}


def props_files():
    """props.xml: Teardown's group properties (prop0="key=value", prop1, ...): an element that does
    not set an attribute takes it from the nearest group's property (AVF Vehicles MP's barrel
    sections take their object, New York's blocks their file, joint groups their type and rot);
    its own attribute wins; a group takes no pos or rot from them. Uses brush/named.vox (a, b)."""
    rows = ['<scene version="1.6.0">', '  <spawnpoint pos="0 1 -10"/>',
            '  <voxbox pos="-10 -1 -10" size="200 10 200" color="0.45 0.45 0.42" material="masonry"/>',
            '  <group pos="0 0 0" prop1="object=a" prop0="file=MOD/brush/named.vox">',
            '    <vox pos="0 0 0"/>',  # named.vox a
            '    <vox pos="1 0 0" object="b"/>',  # its own object
            '    <group pos="0 0 2" prop0="object=b">',
            '      <vox pos="0 0 0"/>',  # the nearer group's: b
            '      <vox pos="1 0 0" object="a"/>',
            '    </group>',
            '  </group>',
            '  <group pos="0 0 4" prop0="rot=0 90 0" prop1="file=MOD/imap/leaves.vox">',
            '    <group pos="2 0 0">',  # takes no rot
            '      <vox pos="0 0 0"/>',  # takes rot and file
            '    </group>',
            '  </group>',
            '  <body pos="0 0 8" dynamic="true"><voxbox size="4 4 4" color="0.3 0.3 0.3"/>',
            '    <group pos="0 0 0" prop0="type=hinge" prop1="rot=0 90 0" prop2="tags=from_group"><joint pos="0.2 0.2 0.2"/></group>',
            '  </body>',
            "</scene>"]
    return {"props.xml": "\n".join(rows).encode()}


def png_rgb(w, h, pixel):
    """An 8-bit RGB PNG; pixel(x, y) -> (r, g, b)."""
    import zlib
    raw = b"".join(b"\x00" + b"".join(bytes(pixel(x, y)) for x in range(w)) for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def order_files():
    """order.xml: MagicaVoxel's palette display order (IMAP: material rows and the hole slot follow
    the slot a colour is shown in), Teardown's heightmap script with its tiles to the last pixel
    (and without hollow), and <water> without an outline (a box: its size, or the whole map)."""
    out = {}
    cube = lambda i: [((4, 4, 4), box_pts(4, 4, 4, i))]  # noqa: E731
    # colour 1 (leaves) shown in slot 9: foliage, not glass; colour 20 (_glass) shown in slot 4: glass
    out["imap/leaves.vox"] = vox(cube(1), {1: (60, 140, 30), 9: (200, 200, 200)}, imap=swapped_imap((1, 9)))
    out["imap/window.vox"] = vox(cube(20), {20: (150, 200, 230), 4: (90, 60, 40)}, imap=swapped_imap((20, 4)),
                                 mats={20: {"_type": "_glass", "_alpha": "0.6"}, 4: {"_type": "_metal", "_rough": "0.5"}})
    # colour 7 shown in slot 255: Teardown's hole material, cutting the wall made before it
    out["imap/hole.vox"] = vox([((6, 2, 6), box_pts(6, 2, 6, lambda x, y, z: 7 if 1 <= x < 5 and 1 <= z < 5 else 60))],
                               {7: (255, 0, 0), 60: (120, 90, 50)}, imap=swapped_imap((7, 255)))
    # not a permutation (two slots show colour 1): file order, so colour 3 stays in the glass row
    bad = swapped_imap()
    bad[5] = 1
    out["imap/broken.vox"] = vox(cube(3), {3: (180, 180, 60)}, imap=bad)
    # an IMAP that moves index 0 out of the last slot: file order
    moved = swapped_imap((2, 200))
    moved[254], moved[255] = 0, 255
    out["imap/moved.vox"] = vox(cube(2), {2: (40, 40, 160)}, imap=moved)
    out["script/ground_std.lua"] = heightmap_lua()
    out["script/ground_edge.lua"] = heightmap_lua(edge=True, hollow=False)
    out["hm.png"] = png_rgb(21, 13, lambda x, y: (x * 9 + y * 3, 255 if x < 10 else 0, 20 if y == 6 else 0))
    rows = [
        '<scene version="1.6.0">',
        '  <spawnpoint pos="0 1 -10"/>',
        '  <voxbox pos="-30 -1 -30" size="600 10 600" color="0.45 0.45 0.42" material="masonry"/>',
        '  <vox pos="0 0 0" file="MOD/imap/leaves.vox"/>',
        '  <vox pos="1 0 0" file="MOD/imap/window.vox"/>',
        '  <voxbox pos="2 0 0" size="6 6 2" color="0.8 0.8 0.75" material="plaster"/>',
        '  <vox pos="2 0 0" file="MOD/imap/hole.vox"/>',
        '  <vox pos="3 0 0" file="MOD/imap/broken.vox"/>',
        '  <vox pos="4 0 0" file="MOD/imap/moved.vox"/>',
        '  <voxscript pos="-20 0 5" file="MOD/script/ground_std.lua"><parameters file="MOD/hm.png" scale="40"/></voxscript>',
        '  <voxscript pos="-20 0 8" file="MOD/script/ground_edge.lua"><parameters file="MOD/hm.png" scale="40"/></voxscript>',
        '  <water pos="0 0.3 0"/>',
        '  <water pos="10 0.5 10" rot="0 30 0" size="4 6" depth="2"/>',
        '  <water pos="0 0.5 0" type="polygon"/>',
        '  <water pos="0 0.5 0" size="0 3"/>',
        '  <water pos="0 0.5 0" size="1e999 2"/>',
        "</scene>",
    ]
    out["order.xml"] = "\n".join(rows).encode()
    return out


# builtin.xml: Teardown's own files (BUILT-IN/...), built from the player's data packs when
# given (make obey-test: with and without the synthetic data_files()), left out otherwise.
BUILTIN = [
    '<scene version="1.6.0">',
    '  <spawnpoint pos="0 1 -10"/>',
    '  <voxbox pos="-20 -1 -20" size="400 10 400" color="0.45 0.45 0.42" material="masonry"/>',
    '  <vox pos="0 0 0" file="BUILT-IN/vox/prop/crate.vox"/>',
    '  <vox pos="2 0 0" file="built-in/VOX/Prop/CRATE.vox"/>',
    '  <vox pos="4 0 0" file="BUILT-IN/vox/prop/named.vox" object="b"/>',
    '  <vox pos="6 0 0" file="BUILT-IN/vox/prop/missing.vox"/>',
    '  <voxbox pos="0 0 3" size="20 10 6" brush="BUILT-IN/brush/outerwall/brick.vox"/>',
    vs("0 0 6", "walls", size="30 12 20"),
    vs("5 0 6", "foundation", size="24 4 20"),
    '  <instance pos="10 0 10" file="BUILT-IN/prefab/test/door.xml"/>',
    "</scene>",
]


def data_files():
    """A synthetic PC game data pack (no game files): {path: bytes}, under a top "data/" folder."""
    b = brushes()
    out = {
        "data/brush/outerwall/brick.vox": b["brush/brick.vox"],
        "data/brush/floor/concrete_wet_gray.vox": b["brush/plaster.vox"],
        "data/vox/prop/crate.vox": vox([((6, 6, 6), box_pts(6, 6, 6, lambda x, y, z: 70 + (x + y + z) % 2))], {70: (140, 100, 60), 71: (120, 85, 50)}),
        "data/vox/prop/named.vox": b["brush/named.vox"],
        "data/prefab/test/door.vox": vox([((8, 2, 20), box_pts(8, 2, 20, 50))], {50: (90, 60, 40)}),
        "data/prefab/test/door.xml": (
            '<prefab version="1.6.0"><group name="door">'
            '<vox pos="0 0 0" file="door.vox"/>'               # next to the prefab
            '<vox pos="1 0 0" file="vox/prop/crate.vox"/>'     # from the data root
            '<vox pos="2 0 0" file="BUILT-IN/vox/prop/crate.vox"/>'
            '<vox pos="3 0 0" file="nowhere.vox"/>'            # in neither: left out
            '</group></prefab>').encode(),
        "data/readme.txt": b"synthetic PC game data for make obey-test\n",
    }
    return out


def write(path, items=None, top=TOP):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in sorted((items if items is not None else files()).items()):
            z.writestr(zipfile.ZipInfo(top + name, DATE), data, zipfile.ZIP_DEFLATED)
    os.replace(tmp, path)


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    write(sys.argv[1])
    print(sys.argv[1])
    if len(sys.argv) == 3:
        write(sys.argv[2], data_files(), top="")
        print(sys.argv[2])
