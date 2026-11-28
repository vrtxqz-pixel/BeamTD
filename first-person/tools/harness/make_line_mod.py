"""Writes rh_lines.py's spawn mod: a Workshop-style ZIP ("Line Test") whose script draws bands of
DrawLine above the ground and below it, a band of DebugLine below it, an image of its own ZIP in
draw(), and a second script that calls a Teardown function the game does not have.
  make_line_mod.py <out.zip>"""
import struct
import sys
import zipfile
import zlib

LUA = r'''-- Bands of 21 lines 1 cm apart around the block this prefab places in front of the rendering
-- camera: red in front of it, green and blue behind it.
local function band(o, f, r, u, dist, up, half, rgb, debug)
	local m = VecAdd(VecAdd(o, VecScale(f, dist)), VecScale(u, up))
	for k = -10, 10 do
		local p = VecAdd(m, VecScale(u, k * 0.01))
		local a, b = VecAdd(p, VecScale(r, -half)), VecAdd(p, VecScale(r, half))
		if debug then DebugLine(a, b, rgb[1], rgb[2], rgb[3], 1) else DrawLine(a, b, rgb[1], rgb[2], rgb[3], 1) end
	end
end

function tick()
	-- the tag is on the shape: a static body's own tags are not kept yet (KNOWN-ISSUES)
	local shape = FindShape("linetest")
	if shape == 0 then return end
	local lo, hi = GetShapeBounds(shape)
	local centre = VecScale(VecAdd(lo, hi), 0.5)
	local c = GetCameraTransform()
	local to = VecSub(centre, c.pos)
	local dist = VecLength(to)
	local f = VecScale(to, 1 / dist)
	local r = VecNormalize(VecCross(f, Vec(0, 1, 0)))
	local u = VecCross(r, f)
	band(c.pos, f, r, u, dist - 2.0, 0.3, 0.7, {1, 0, 0}, false)  -- red, in front of the block: shown
	band(c.pos, f, r, u, dist + 2.0, 0.25, 0.4, {0, 1, 0}, false) -- green, behind it: hidden
	band(c.pos, f, r, u, dist + 2.0, -0.25, 0.4, {0, 0, 1}, true) -- blue, behind it, DebugLine: shown
end
'''

DRAW = r'''
function draw()
	UiPush()
	UiTranslate(60, 300)
	UiImage("MOD/swatch.png")
	UiPop()
end
'''
LUA += DRAW

MISSING = 'function tick()\n\tSetShapeEmissiveScale(0, 1)\nend\n'

XML = '''<prefab version="2.2.0">
\t<group name="instance=MOD/lines.xml" pos="0.0 0.0 0.0" rot="0.0 0.0 0.0">
\t\t<script file="MOD/lines.lua">
\t\t\t<body dynamic="false">
\t\t\t\t<voxbox tags="linetest" size="20 20 20" color="0.2 0.2 0.2"/>
\t\t\t</body>
\t\t</script>
\t\t<script file="MOD/missing.lua"/>
\t</group>
</prefab>
'''


def png(w, h, rgb):
    row = b'\x00' + bytes(rgb) * w
    raw = row * h

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)

    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')


with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    root = 'Line Test/'
    z.writestr(root + 'info.txt', 'en_name = Line Test\nauthor = Breakdown tests\nen_description = DrawLine, DebugLine, a mod image, a missing function\n')
    z.writestr(root + 'spawn.txt', 'MOD/lines.xml: Test / Lines\n')
    z.writestr(root + 'lines.xml', XML)
    z.writestr(root + 'lines.lua', LUA)
    z.writestr(root + 'missing.lua', MISSING)
    z.writestr(root + 'swatch.png', png(96, 96, (255, 0, 255)))
print(sys.argv[1])
