// Teardown's math and helper functions for mod scripts (script_host.h), in plain Lua so they
// behave exactly as documented (https://teardowngame.com/modding/api.html): vectors {x, y, z}
// and quaternions {x, y, z, w} as tables indexed 1.., transforms {pos = , rot = }, angles in
// degrees, QuatEuler applying Y, then Z, then X. Runs in each script's own sandboxed state.
#pragma once

namespace sh {

const char* const kPrelude = R"LUA(
local sqrt, sin, cos, acos, asin, atan2, abs, floor, max, min, pi = math.sqrt, math.sin, math.cos, math.acos, math.asin, math.atan2, math.abs, math.floor, math.max, math.min, math.pi
local rad, deg = pi / 180, 180 / pi

function Vec(x, y, z) return {x or 0, y or 0, z or 0} end
function VecCopy(a) return {a[1], a[2], a[3]} end
function VecStr(a) return string.format("%.3f, %.3f, %.3f", a[1], a[2], a[3]) end
function VecLength(a) return sqrt(a[1] * a[1] + a[2] * a[2] + a[3] * a[3]) end
function VecNormalize(a)
	local l = VecLength(a)
	if l < 1e-12 then return {0, 0, 1} end
	return {a[1] / l, a[2] / l, a[3] / l}
end
function VecScale(a, s) return {a[1] * s, a[2] * s, a[3] * s} end
function VecAdd(a, b) return {a[1] + b[1], a[2] + b[2], a[3] + b[3]} end
function VecSub(a, b) return {a[1] - b[1], a[2] - b[2], a[3] - b[3]} end
function VecDot(a, b) return a[1] * b[1] + a[2] * b[2] + a[3] * b[3] end
function VecCross(a, b) return {a[2] * b[3] - a[3] * b[2], a[3] * b[1] - a[1] * b[3], a[1] * b[2] - a[2] * b[1]} end
function VecLerp(a, b, t) return {a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t, a[3] + (b[3] - a[3]) * t} end

function Quat(x, y, z, w)
	if x == nil then return {0, 0, 0, 1} end
	return {x, y, z, w}
end
function QuatCopy(q) return {q[1], q[2], q[3], q[4]} end
function QuatStr(q) return string.format("%.3f, %.3f, %.3f, %.3f", q[1], q[2], q[3], q[4]) end
function QuatAxisAngle(axis, angle)
	local a = VecNormalize(axis)
	local h = (angle or 0) * rad * 0.5
	local s = sin(h)
	return {a[1] * s, a[2] * s, a[3] * s, cos(h)}
end
function QuatRotateQuat(a, b)
	return {
		a[4] * b[1] + a[1] * b[4] + a[2] * b[3] - a[3] * b[2],
		a[4] * b[2] - a[1] * b[3] + a[2] * b[4] + a[3] * b[1],
		a[4] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[4],
		a[4] * b[4] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3]}
end
function QuatEuler(x, y, z)
	local qy = QuatAxisAngle({0, 1, 0}, y or 0)
	local qz = QuatAxisAngle({0, 0, 1}, z or 0)
	local qx = QuatAxisAngle({1, 0, 0}, x or 0)
	return QuatRotateQuat(QuatRotateQuat(qy, qz), qx)
end
function GetQuatEuler(q)
	local x, y, z, w = q[1], q[2], q[3], q[4]
	local s = 2 * (w * z + x * y)
	local bank, heading, attitude
	if s > 0.99999 then
		heading = 2 * atan2(x, w) attitude = pi / 2 bank = 0
	elseif s < -0.99999 then
		heading = -2 * atan2(x, w) attitude = -pi / 2 bank = 0
	else
		heading = atan2(2 * (w * y - x * z), 1 - 2 * (y * y + z * z))
		attitude = asin(s)
		bank = atan2(2 * (w * x - y * z), 1 - 2 * (x * x + z * z))
	end
	return bank * deg, heading * deg, attitude * deg
end
function QuatRotateVec(q, v)
	local x, y, z, w = q[1], q[2], q[3], q[4]
	local tx = 2 * (y * v[3] - z * v[2])
	local ty = 2 * (z * v[1] - x * v[3])
	local tz = 2 * (x * v[2] - y * v[1])
	return {v[1] + w * tx + (y * tz - z * ty), v[2] + w * ty + (z * tx - x * tz), v[3] + w * tz + (x * ty - y * tx)}
end
function QuatSlerp(a, b, t)
	local d = a[1] * b[1] + a[2] * b[2] + a[3] * b[3] + a[4] * b[4]
	local bb = b
	if d < 0 then d = -d bb = {-b[1], -b[2], -b[3], -b[4]} end
	local k0, k1
	if d > 0.9995 then k0, k1 = 1 - t, t
	else
		local th = acos(d)
		local s = sin(th)
		k0, k1 = sin((1 - t) * th) / s, sin(t * th) / s
	end
	local q = {a[1] * k0 + bb[1] * k1, a[2] * k0 + bb[2] * k1, a[3] * k0 + bb[3] * k1, a[4] * k0 + bb[4] * k1}
	local l = sqrt(q[1] * q[1] + q[2] * q[2] + q[3] * q[3] + q[4] * q[4])
	return {q[1] / l, q[2] / l, q[3] / l, q[4] / l}
end
local function conj(q) return {-q[1], -q[2], -q[3], q[4]} end
-- -z of the result looks from eye at target, +y as close to world up as it can
function QuatLookAt(eye, target)
	local f = VecNormalize(VecSub(target, eye))
	local z = {-f[1], -f[2], -f[3]}
	local up = abs(z[2]) > 0.999 and {0, 0, 1} or {0, 1, 0}
	local x = VecNormalize(VecCross(up, z))
	local y = VecCross(z, x)
	local m00, m01, m02 = x[1], y[1], z[1]
	local m10, m11, m12 = x[2], y[2], z[2]
	local m20, m21, m22 = x[3], y[3], z[3]
	local tr = m00 + m11 + m22
	if tr > 0 then
		local s = sqrt(tr + 1) * 2
		return {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25 * s}
	elseif m00 > m11 and m00 > m22 then
		local s = sqrt(1 + m00 - m11 - m22) * 2
		return {0.25 * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s}
	elseif m11 > m22 then
		local s = sqrt(1 + m11 - m00 - m22) * 2
		return {(m01 + m10) / s, 0.25 * s, (m12 + m21) / s, (m02 - m20) / s}
	else
		local s = sqrt(1 + m22 - m00 - m11) * 2
		return {(m02 + m20) / s, (m12 + m21) / s, 0.25 * s, (m10 - m01) / s}
	end
end

function Transform(pos, rot) return {pos = pos and VecCopy(pos) or {0, 0, 0}, rot = rot and QuatCopy(rot) or {0, 0, 0, 1}} end
function TransformCopy(t) return {pos = VecCopy(t.pos), rot = QuatCopy(t.rot)} end
function TransformStr(t) return VecStr(t.pos) .. " / " .. QuatStr(t.rot) end
function TransformToParentPoint(t, p) return VecAdd(t.pos, QuatRotateVec(t.rot, p)) end
function TransformToParentVec(t, v) return QuatRotateVec(t.rot, v) end
function TransformToLocalPoint(t, p) return QuatRotateVec(conj(t.rot), VecSub(p, t.pos)) end
function TransformToLocalVec(t, v) return QuatRotateVec(conj(t.rot), v) end
function TransformToParentTransform(parent, child)
	return {pos = TransformToParentPoint(parent, child.pos), rot = QuatRotateQuat(parent.rot, child.rot)}
end
function TransformToLocalTransform(parent, child)
	local ci = conj(parent.rot)
	return {pos = QuatRotateVec(ci, VecSub(child.pos, parent.pos)), rot = QuatRotateQuat(ci, child.rot)}
end

function GetRandomFloat(a, b) return a + (b - a) * math.random() end
function GetRandomInt(a, b) return math.random(a, b) end
function GetRandomDirection(len)
	local z = math.random() * 2 - 1
	local t = math.random() * 2 * pi
	local r = sqrt(max(0, 1 - z * z))
	local l = len or 1
	return {r * cos(t) * l, r * sin(t) * l, z * l}
end
function clamp(v, a, b) if v < a then return a elseif v > b then return b end return v end
)LUA";

}  // namespace sh
