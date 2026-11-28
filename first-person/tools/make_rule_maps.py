#!/usr/bin/env python3
"""make_rule_maps.py - small Workshop maps, one per rule the map builders had to infer, to load
on PC Teardown and on the phone side by side (generated here: no game or mod files).

Each map is a folder with main.xml, info.txt and WHAT-TO-LOOK-FOR.txt; numbered studs (1 to 6
small red blocks) stand in front of each test so screenshots can be compared test by test.
PC: copy a folder into Documents/Teardown/mods and start it from the mod menu. Phone: Mods ->
Install map or mod with that map's ZIP.

  python3 tools/make_rule_maps.py OUT_DIR    -> OUT_DIR/rule-*.zip and OUT_DIR/rule-maps-all.zip
"""
import os
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_obey_testmap as TM  # noqa: E402

DATE = TM.DATE
GROUND = '<voxbox pos="-30 -1 -30" size="600 10 600" color="0.45 0.45 0.42" material="masonry"/>'
B = "MOD/brush/"


def studs(n, x, z):  # z: between the viewer (spawn at +z) and the test
    """n small red blocks in a row at (x, 0, z): the test number."""
    return "".join('<voxbox pos="%.1f 0 %.1f" size="2 2 2" color="0.9 0.1 0.1" material="plaster"/>' % (x + 0.4 * i, z) for i in range(n))


def scene(rows, spawn="0 1.7 12", rot="0 0 0", ground=True):  # facing -z: x runs left to right
    return "\n".join(['<scene version="1.6.0">', '<environment template="sunny"/>',
                      '<spawnpoint pos="%s" rot="%s"/>' % (spawn, rot)] + ([GROUND] if ground else []) + rows + ["</scene>"])


def window():
    """A 20 x 24 x 3 window: a wooden frame round 16 x 20 of Teardown's hole material (index 255)."""
    pts = [(x, y, z, 255 if 2 <= x < 18 and 2 <= z < 22 else 60) for x in range(20) for y in range(3) for z in range(24)]
    return TM.vox([((20, 3, 24), pts)], {60: (120, 90, 50), 255: (255, 0, 0)})


def holes():
    """Holes (KNOWN-ISSUES v52): index 255 and brush="hole" cut the shapes of their own body made
    BEFORE them in XML order; a hole inside a body cuts only that body."""
    wall = '<voxbox pos="%.1f 0 0" size="30 30 4" color="0.85 0.82 0.75" material="plaster"/>'
    rows = [
        # 1: window after the wall: the wall opens
        studs(1, -12, 3), wall % -12, '<vox pos="-10.5 0.3 0.05" file="MOD/window.vox"/>',
        # 2: window before the wall: by the inferred rule the wall stays shut
        studs(2, -7, 3), '<vox pos="-5.5 0.3 0.05" file="MOD/window.vox"/>', wall % -7,
        # 3: brush="hole" box after the wall: a square opening
        studs(3, -2, 3), wall % -2, '<voxbox pos="-1.0 0.8 -0.2" size="10 14 8" brush="hole"/>',
        # 4: brush="hole" box before the wall: no opening by the inferred rule
        studs(4, 3, 3), '<voxbox pos="4.0 0.8 -0.2" size="10 14 8" brush="hole"/>', wall % 3,
        # 5: a hole inside a dynamic body crossing a static wall: only the body's box is cut
        studs(5, 8, 3.5), wall % 8,
        '<body dynamic="true" pos="8.5 0 0.6"><voxbox pos="0 0 0" size="20 20 16" color="0.2 0.4 0.8" material="wood"/>'
        '<voxbox pos="0.6 0.6 -0.8" size="8 8 30" brush="hole"/></body>',
        # 6: hole and wall in different <group>s (groups are not bodies): the wall opens
        studs(6, 13, 3), '<group name="walls">' + wall % 13 + '</group>',
        '<group name="holes"><voxbox pos="14.0 0.8 -0.2" size="10 14 8" brush="hole"/></group>',
    ]
    look = """Holes: Teardown's hole material (palette index 255, pure red, and brush="hole") is not
documented; the phone builders follow this inferred rule: a hole cuts the shapes of its own body
made BEFORE it in the XML, never shapes made after it, never other bodies.
From left to right, behind the red studs:
1  wall, then a window model whose middle is index 255: the wall should have the window opening.
2  the same window placed BEFORE the wall: by the rule the wall stays shut (only the frame shows).
3  wall, then a brush="hole" box: a square opening.
4  the hole box BEFORE the wall: by the rule no opening.
5  a blue loose box in front of a wall, with a hole box inside it that reaches into the wall:
   the blue box gets a tunnel, the wall stays whole (a hole only cuts its own body).
6  wall and hole box in different <group>s: groups are not bodies, so the wall opens.
Please screenshot each on PC Teardown; any that differ show where the rule is wrong."""
    return {"main.xml": scene(rows).encode(), "window.vox": window()}, look


def wallscripts():
    """Teardown's built-in voxscripts (KNOWN-ISSUES v53), with mod brushes and Teardown's defaults."""
    b = TM.brushes()
    tests = [
        TM.vs("-36 0 0", "walls", size="40 20 30", type=B + "brick.vox"),
        TM.vs("-28 0 0", "walls", size="41 15 33", type=B + "brick.vox", corner=B + "named.vox:a", outside=B + "plaster.vox",
              inside=B + "named.vox:b", thickness="2 3", outsideOffset="2", insideOffset="0"),
        TM.vs("-20 0 0", "walls", size="30 12 30"),
        TM.vs("-12 0 0", "walls", size="30 12"),
        TM.vs("-4 0 0", "foundation", size="40 6 30", floor=B + "plaster.vox", step="3"),
        TM.vs("4 0 0", "floor", size="50 6 40", floor=B + "plaster.vox", roof=B + "brick.vox", middle=B + "named.vox:b"),
        TM.vs("12 0 0", "roof", size="31 12 40", type=B + "brick.vox"),
        TM.vs("20 0 0", "roof", size="30 12 40", type=B + "brick.vox"),
        TM.vs("28 0 0", "roof", size="30 12 40", type=B + "brick.vox", outside=B + "plaster.vox", inside=B + "named.vox:a",
              roof=B + "brick.vox", Framework="false", extension="2 3 1 0"),
        TM.vs("36 0 0", "roof", size="24 8 26"),
    ]
    rows = []
    for k, row in enumerate(tests):
        rows += [studs(k + 1, -36 + 8 * k, 6), row]
    files = {"main.xml": scene(rows, spawn="0 1.7 30").encode()}
    for name in ("brush/brick.vox", "brush/plaster.vox", "brush/named.vox"):
        files[name] = b[name]
    look = """Built-in voxscripts walls.lua, floor.lua, roof.lua, foundation.lua: the phone draws them from
the scripts' own rules (no Lua runs). Rules it had to infer: Box ends exclusive, an inverted box
draws nothing, a brush's empty voxels draw nothing, brushes repeat from the Vox origin (or from
the box corner for "local" brushes), brush size is the whole model.
One row, left to right (1 to 10 red studs in front of each):
1  walls 40 x 20 x 30, brick brush (3 thick).
2  walls with every option: corner (named object a), outside plaster, inside named object b,
   thickness 2 3, outsideOffset 2, insideOffset 0.
3  walls with no type: PC uses Teardown's own brick brush; the phone draws nothing unless your
   PC game data is added (Mods -> PC game data).
4  walls with size "30 12" (two numbers): the phone keeps the third at the default 100.
5  foundation 40 x 6 x 30, steps of 3, plaster floor.
6  floor 50 x 6 x 40: brick ceiling layers, middle from brush b (only one of its layers is
   filled, so the phone leaves a gap), plaster floor on top.
7  roof 31 wide (odd): the phone's roof only rises (Lua's "for x=sx/2, sx" never hits whole x).
8  roof 30 wide (even): a normal gable.
9  roof 30 wide with outside, inside, roof brush, Framework false, extension 2 3 1 0.
10 roof with Teardown's defaults: the plaster roof is drawn everywhere; the brick gables come
   from Teardown's own brush (PC, or the phone with your data added)."""
    return files, look


def bigvoxbox():
    """Big voxboxes (KNOWN-ISSUES v53): the phone builds them in pieces of 256 voxels a side."""
    rows = [
        studs(1, -4, 8), '<voxbox pos="-100 -0.4 -200" size="3000 4 2200" color="0.3 0.55 0.3" material="masonry"/>',
        studs(2, 2, 8), '<voxbox pos="-100 0 -43" size="3000 400 30" color="0.6 0.6 0.65" material="masonry"/>',
        studs(3, 8, 8), '<voxbox pos="2.2 0 4.6" size="4 30 4" color="0.9 0.9 0.2" material="plaster"/>',
    ]
    look = """Big voxboxes: Teardown maps use voxboxes of any size; the phone used to refuse those over 24 Mi
voxels ("voxbox is too large") and now builds them in pieces of 256 voxels a side, edge to edge.
PC makes one shape. Please check on PC:
1  the green ground, 300 x 220 m (3000 x 4 x 2200 voxels): does PC load it? Seams run every
   25.6 m (x = -74.4, -48.8, -23.2, 2.4, 28 ...; z = -200 + 25.6 k: ... -20.8, 4.8): bomb or cut
   across one and compare the debris with the phone.
2  a wall 300 m long, 40 m high and 3 m thick, 50 m in front of you: same question.
3  a yellow post standing on a seam corner (x 2.4, z 4.8): break the ground under it."""
    return {"main.xml": scene(rows, spawn="0 1.7 10", ground=False).encode()}, look

def brushes():
    """Voxbox brushes: the phone tiles the brush from the box's own corner, ignoring offset."""
    b = TM.brushes()
    rows = [
        studs(1, -9, 2), '<voxbox pos="-9 0 0" size="16 12 3" brush="%sbrick.vox"/>' % B,
        studs(2, -5, 2), '<voxbox pos="-5 0 0" size="21 13 3" brush="%sbrick.vox"/>' % B,
        studs(3, -1, 2), '<voxbox pos="-1 0 0" size="16 12 3" brush="%sbrick.vox" offset="3 2 0"/>' % B,
        studs(4, 3, 2), '<voxbox pos="3 0 0" size="16 12 3" rot="0 90 0" brush="%sbrick.vox"/>' % B,
        studs(5, 7, 2), '<voxbox pos="7 0 0" size="20 20 6" brush="%shole.vox"/>' % B,
    ]
    files = {"main.xml": scene(rows).encode(), "brush/brick.vox": b["brush/brick.vox"], "brush/hole.vox": b["brush/hole.vox"]}
    look = """Voxbox brushes: the phone repeats the brush from the box's corner and does not apply offset or
any stretching (an approximation it reports). Compare the brick courses:
1  a box exactly 2 x 2 brushes (16 x 12 x 3).
2  a box that is not a whole number of brushes (21 x 13 x 3): where do the courses break?
3  like 1 with offset="3 2 0": PC shifts the pattern; the phone does not (known difference).
4  like 1 turned 90 degrees.
5  a box painted with a brush that has index-255 (hole) voxels in it: the phone makes those
   voxels empty windows; what does PC do?"""
    return files, look


def named():
    """Named VOX objects (KNOWN-ISSUES v51): placed by the box their voxels fill."""
    objs = [((10, 10, 10), [(x, y, z, 80) for x in range(6, 10) for y in range(10) for z in range(2, 10)]),
            ((4, 4, 4), [(x, y, z, 81) for x in range(4) for y in range(4) for z in range(4)])]
    rows = [studs(1, -3, 2), '<vox pos="-3 0 0" file="MOD/named.vox" object="margins"/>',
            studs(2, 2, 2), '<vox pos="2 0 0" file="MOD/named.vox" object="full"/>',
            '<voxbox pos="-3.05 0 -0.05" size="1 1 1" color="0.1 0.1 0.9" material="plaster"/>',
            '<voxbox pos="1.95 0 -0.05" size="1 1 1" color="0.1 0.1 0.9" material="plaster"/>']
    files = {"main.xml": scene(rows).encode(),
             "named.vox": TM.vox(objs, {80: (200, 200, 200), 81: (200, 120, 60)}, names=["margins", "full"])}
    look = """Named VOX objects: <vox file="..." object="name"> is placed by the phone so the object's filled
voxels are centred on its position (x, z) and stand on it (y), not its declared model size.
A small blue marker voxel sits at each object's position.
1  "margins": a 10 x 10 x 10 model with voxels only in part of it (x 6-9, z 2-9).
2  "full": a 4 x 4 x 4 model filled completely.
Compare where each object stands relative to its blue marker."""
    return files, look


def voxagon():
    """Voxagons (CHANGELOG v49): cells whose centre is inside the polygon (even-odd) are filled."""
    rows = [
        studs(1, -8, 4), '<voxagon pos="-8 0 0" extrude="4" color="0.6 0.5 0.3" material="wood">'
                          '<vertex pos="0 0"/><vertex pos="3 0"/><vertex pos="3 3"/><vertex pos="1.5 1.2"/><vertex pos="0 3"/></voxagon>',
        studs(2, -3, 4), '<voxagon pos="-3 0 0" extrude="4" color="0.3 0.5 0.6" material="wood">'
                          '<vertex pos="0 0"/><vertex pos="2.05 0"/><vertex pos="2.05 2.05"/><vertex pos="0 2.05"/></voxagon>',
        studs(3, 2, 4), '<voxagon pos="2 1 0" extrude="-3" color="0.5 0.3 0.6" material="wood">'
                         '<vertex pos="0 0"/><vertex pos="3 0"/><vertex pos="0 3"/></voxagon>',
        studs(4, 7, 4), '<voxagon pos="7 0 0" rot="-90 0 0" extrude="5" color="0.3 0.6 0.3" material="wood">'
                         '<vertex pos="0 0"/><vertex pos="2 0"/><vertex pos="1 1.5"/></voxagon>',
    ]
    look = """Voxagons: a polygon of <vertex pos="u v"> (metres) in the local x-z plane, extruded along local
y by extrude voxels (negative: downwards); the phone fills the voxels whose centre is inside.
1  a concave "M" shape, extrude 4.
2  a 2.05 m square: where does the last row of voxels go (edge through the cell middle)?
3  a triangle 1 m up, extrude -3: it should hang from y = 1 down to 0.7.
4  a triangle turned -90 about x (a gable standing up), extrude 5."""
    return {"main.xml": scene(rows).encode()}, look


def builtin():
    """BUILT-IN/ paths (post-v53): Teardown's own files, from the player's data on the phone. Only
    file names of the PC game's data/vox and data/brush are written here, never their contents."""
    rows = [
        studs(1, -8, 3), '<vox pos="-8 0 0" file="BUILT-IN/vox/exterior/ac_medium.vox"/>',
        studs(2, -4, 3), '<vox pos="-4 0 0" file="built-in/vox/exterior/ac_medium.vox"/>',
        studs(3, 0, 3), '<vox pos="0 0 0" file="BUILT-IN/VOX/Exterior/AC_Medium.vox"/>',
        studs(4, 4, 3), '<voxbox pos="3 0 -1" size="20 10 20" brush="BUILT-IN/brush/floor/wood_hardwood.vox"/>',
        studs(5, 8, 3), '<vox pos="8 0 0" file="BUILT-IN/vox/exterior/no_such_model.vox"/>',
    ]
    look = """BUILT-IN/ paths: Teardown's own models (data/vox, data/brush on PC). The phone has them only
after you add your PC game data (Mods -> PC game data -> Add data ZIP); without it the phone
leaves out 1 to 4. Rules the phone had to guess: the BUILT-IN/ prefix and the rest of the path
match in any upper/lower case.
1  BUILT-IN/vox/exterior/ac_medium.vox: an air conditioner (the normal spelling).
2  the same with the prefix written built-in/ (lower case): does PC still load it?
3  the same as BUILT-IN/VOX/Exterior/AC_Medium.vox (mixed case): does PC still load it?
4  a 2 x 1 x 2 m box painted with BUILT-IN/brush/floor/wood_hardwood.vox.
5  a model that does not exist: what does PC show? The phone leaves it out."""
    return {"main.xml": scene(rows).encode()}, look


RULES = {"holes": holes, "wallscripts": wallscripts, "bigvoxbox": bigvoxbox, "brushes": brushes, "named-objects": named, "voxagon": voxagon,
         "builtin-paths": builtin}


def pits(*boxes):
    """Ground 1 m thick with rectangular pits dug by hole boxes: (x, z, sx, sz) in metres."""
    rows = ['<voxbox pos="-40 -1 -40" size="800 10 800" color="0.45 0.45 0.42" material="masonry"/>']
    for x, z, sx, sz in boxes:
        rows.append('<voxbox pos="%.1f -1 %.1f" size="%d 10 %d" brush="hole"/>' % (x, z, sx * 10, sz * 10))
    return rows


def water_default():
    """<water> with no outline and no size (New York mini, Boeing 737, Russian Town)."""
    rows = pits((-2, -2, 4, 4), (20, -20, 4, 4), (-30, 25, 4, 4)) + [
        '<water pos="0 -0.3 0" depth="2"/>',
        studs(1, -1, 3), studs(2, 21, -15), studs(3, -29, 30)]
    look = """Water with no outline and no size: <water pos="0 -0.3 0" depth="2"/>. The phone fills the whole
map with it (New York mini's sea and Boeing 737's ocean have such water); the engine on the
phone needs an outline, so it gets a square around everything in the map.
Three 4 x 4 m pits 1 m deep, the ground's top at 0:
1  the pit right at the water's position.
2  a pit 28 m away.
3  a pit 40 m away the other way.
On PC: which pits have water in them? If only pit 1 does, Teardown's default box is smaller
(then please also tell how big the water looks)."""
    return {"main.xml": scene(rows, spawn="0 1.7 8", ground=False).encode()}, look


def water_box():
    """<water size="4 6"> without an outline: the box is centred on its position (inferred)."""
    rows = pits((-6, -6, 12, 12)) + [
        '<water pos="0 -0.3 0" size="4 6" depth="2"/>',
        '<voxbox pos="-0.05 0 -0.05" size="1 4 1" color="0.9 0.1 0.1" material="plaster"/>',
        '<voxbox pos="-4.05 0 -6.05" size="1 4 1" color="0.1 0.1 0.9" material="plaster"/>',
        studs(1, -1, 7)]
    look = """Water with a size and no outline: <water pos="0 -0.3 0" size="4 6"/> in a 12 x 12 m pit. The
phone makes it a 4 m (x) by 6 m (z) box CENTRED on its position, the red post at the pit's
middle. A blue post stands at the pit's corner side.
On PC: is the water centred on the red post, or does it start at the red post (one corner
there, reaching +4 m in x and +6 m in z)? A screenshot from above answers it."""
    return {"main.xml": scene(rows, spawn="0 3 9", rot="-20 0 0", ground=False).encode()}, look


def palette_order():
    """MagicaVoxel's palette display order (IMAP): material rows follow the slot a colour is shown in."""
    cube = lambda i: [((10, 10, 10), TM.box_pts(10, 10, 10, i))]  # noqa: E731
    files = {
        # stored at index 1 (the glass row), shown in slot 41 (rock): opaque rock on PC
        "rock.vox": TM.vox(cube(1), {1: (110, 105, 95), 41: (200, 200, 200)}, imap=TM.swapped_imap((1, 41))),
        # stored at index 60 (wood row), shown in slot 3 (glass) with MATL _glass: a window on PC
        "window.vox": TM.vox(cube(60), {60: (150, 200, 230), 3: (90, 60, 40)}, imap=TM.swapped_imap((60, 3)),
                             mats={60: {"_type": "_glass", "_alpha": "0.6"}}),
        # the same colours without IMAP: index 1 is glass, index 60 is wood (only MATL makes it see-through)
        "rock-plain.vox": TM.vox(cube(1), {1: (110, 105, 95)}),
    }
    rows = [GROUND, studs(1, -4, 3), '<vox pos="-4 0 0" file="MOD/rock.vox"/>',
            studs(2, 0, 3), '<vox pos="0 0 0" file="MOD/window.vox"/>',
            studs(3, 4, 3), '<vox pos="4 0 0" file="MOD/rock-plain.vox"/>']
    look = """Palette display order: MagicaVoxel can show palette colours in another order than the file
stores them (its IMAP chunk). The phone (since v55) takes a colour's material from the slot it
is SHOWN in, as Teardown's own trees and roof brushes need. Three 1 m cubes:
1  a grey colour stored in the glass row but shown in the rock row: solid rock (not glass).
2  a light blue colour stored in the wood row, shown in the glass row, glass material: a window.
3  the grey colour of 1 stored in the glass row with no display order: glass on both.
On PC: is 1 solid and 2 see-through? Shoot each: rock chips, glass shatters."""
    return dict(files, **{"main.xml": scene(rows).encode()}), look


RULES.update({"water-default": water_default, "water-box": water_box, "palette-order": palette_order})


def info(name):
    return ("name = Rule test: %s\nauthor = Teardown mobile port (generated)\ndescription = Compare PC Teardown with the phone for the %s rule\n"
            "tags = Map\nversion = 1\n" % (name, name)).encode()


def write(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    allp = os.path.join(out_dir, "rule-maps-all.zip")
    with zipfile.ZipFile(allp + ".tmp", "w", zipfile.ZIP_DEFLATED) as za:
        for name, fn in RULES.items():
            files, look = fn()
            files["info.txt"] = info(name)
            files["WHAT-TO-LOOK-FOR.txt"] = (look + "\n").encode()
            top = "rule-%s/" % name
            path = os.path.join(out_dir, "rule-%s.zip" % name)
            with zipfile.ZipFile(path + ".tmp", "w", zipfile.ZIP_DEFLATED) as z:
                for k, v in sorted(files.items()):
                    z.writestr(zipfile.ZipInfo(top + k, DATE), v, zipfile.ZIP_DEFLATED)
                    za.writestr(zipfile.ZipInfo(top + k, DATE), v, zipfile.ZIP_DEFLATED)
            os.replace(path + ".tmp", path)
            print(path)
    os.replace(allp + ".tmp", allp)
    print(allp)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    write(sys.argv[1])
