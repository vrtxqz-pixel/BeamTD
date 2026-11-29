-- Desktop preview of the game's Lua menu UI: emulates the Teardown Ui* API and records draw ops.
--   lua5.1 tools/ui_preview.lua <scenario.lua> <out.json> && python3 tools/ui_render.py <out.json> <out.png> [--scale 0.5]
-- Scenario gets helper P:  P.screen(w,h)  P.reg[key]=v (registry)  P.env (script globals; set stubs here)
--   P.load("assets/ui/menu.lua") (paths relative to first-person/, #include inlined)  P.call(fn,...)
--   P.background("menu/bg0.jpg" | {r,g,b})  P.press("Label")  P.frame(function() P.env.draw() end)
-- Only the LAST frame is written. Output: {width,height,ops:[rect,image,text(one per line, x=left, y=baseline),blur]}.
local ROOT = "/tmp/hoplite/workspace/first-person/"
local ENGINE = "/tmp/apk/x/assets/ui/"
local CACHE = "/tmp/uiprev/cache/"
local HERE = (arg[0]:match("^(.*)/[^/]*$") or ".") .. "/"
os.execute("mkdir -p " .. CACHE)

local function exists(p) local f = io.open(p) if f then f:close() return true end end
local function resolve(p)
	if p:sub(1, 1) == "/" then return p end
	for _, d in ipairs{ROOT .. "assets/ui/", ENGINE} do if exists(d .. p) then return d .. p end end
	return ENGINE .. p
end
local function q(s) return "'" .. s:gsub("'", "'\\''") .. "'" end

local fonts = {}
local function fontMetrics(path)
	if not fonts[path] then
		local m = CACHE .. path:gsub("[^%w]", "_") .. ".lua"
		if not exists(m) then os.execute("python3 " .. q(HERE .. "ui_render.py") .. " --metrics " .. q(path) .. " " .. q(m)) end
		fonts[path] = dofile(m)
	end
	return fonts[path]
end

local sizes = {}
local function imageSize(path)
	if not sizes[path] then
		local h = io.popen("python3 " .. q(HERE .. "ui_render.py") .. " --size " .. q(path) .. " 2>/dev/null")
		local w, hh = h:read("*a"):match("(%d+) (%d+)")
		h:close()
		sizes[path] = {tonumber(w) or 0, tonumber(hh) or 0}
	end
	return sizes[path][1], sizes[path][2]
end

local function json(v)
	local t = type(v)
	if t == "table" then
		if #v > 0 or next(v) == nil then
			local o = {} for i, x in ipairs(v) do o[i] = json(x) end return "[" .. table.concat(o, ",") .. "]"
		end
		local o = {} for k, x in pairs(v) do o[#o + 1] = string.format("%q:%s", k, json(x)) end
		return "{" .. table.concat(o, ",") .. "}"
	elseif t == "string" then
		return '"' .. v:gsub('[%c"\\]', function(c) return string.format("\\u%04x", c:byte()) end) .. '"'
	elseif t == "number" then return string.format("%.4f", v)
	else return tostring(v) end
end

local P = {reg = {}, W = 1920, H = 1080}
local ops, st, stack, pending, bg = {}, nil, {}, nil, nil
local fontDefault = resolve("font/regular.ttf")

local function newState()
	return {tx = 0, ty = 0, sx = 1, sy = 1, ah = "left", av = nil, c = {1, 1, 1, 1}, f = {1, 1, 1, 1},
		font = fontDefault, size = 24, w = P.W, h = P.H, wrap = 0, box = nil, disabled = false}
end
local function rgba() return {st.c[1] * st.f[1], st.c[2] * st.f[2], st.c[3] * st.f[3], st.c[4] * st.f[4]} end
local function place(w, h) -- top-left screen position of a w x h (screen px) element at the cursor
	local x, y = st.tx, st.ty
	if st.ah == "center" then x = x - w / 2 elseif st.ah == "right" then x = x - w end
	if st.av == "middle" then y = y - h / 2 elseif st.av == "bottom" then y = y - h end
	return x, y
end

local function lineWidth(s, font, size)
	local w = 0
	for i = 1, #s do
		local b = s:byte(i)
		if b < 128 then w = w + (font.adv[b] or font.adv[110]) elseif b >= 192 then w = w + font.adv[110] end
	end
	return w * size / 100
end
local function lines(s, wrap)
	local out, font, size = {}, fontMetrics(st.font), st.size
	for para in (s .. "\n"):gmatch("(.-)\n") do
		if wrap > 0 then
			local cur = ""
			for word in para:gmatch("%S+") do
				local try = cur == "" and word or cur .. " " .. word
				if cur ~= "" and lineWidth(try, font, size) > wrap then out[#out + 1] = cur cur = word else cur = try end
			end
			out[#out + 1] = cur
		else out[#out + 1] = para end
	end
	return out
end
local function textSize(s) -- local units
	local font, size = fontMetrics(st.font), st.size
	local ls, w = lines(s, st.wrap), 0
	for _, l in ipairs(ls) do w = math.max(w, lineWidth(l, font, size)) end
	return w, #ls * (font.asc + font.desc) * size / 100
end
local function drawText(s)
	local font, size = fontMetrics(st.font), st.size
	local ls = lines(s, st.wrap)
	local w, h = textSize(s)
	local lh = (font.asc + font.desc) * size / 100
	local sw, sh = w * st.sx, h * st.sy
	local x, y = st.tx, st.ty
	if st.ah == "center" then x = x - sw / 2 elseif st.ah == "right" then x = x - sw end
	local asc = font.asc * size / 100 * st.sy
	local base = y -- no vertical word: cursor is the baseline
	if st.av == "top" then base = y + asc
	elseif st.av == "middle" then base = y - sh / 2 + asc
	elseif st.av == "bottom" then base = y - sh + asc end
	for i, l in ipairs(ls) do
		local lw = lineWidth(l, font, size) * st.sx
		local lx = x
		if st.ah == "center" then lx = x + (sw - lw) / 2 elseif st.ah == "right" then lx = x + (sw - lw) end
		if l ~= "" then
			ops[#ops + 1] = {op = "text", x = lx, y = base + (i - 1) * lh * st.sy, text = l, font = st.font,
				size = size * st.sy, rgba = rgba()}
		end
	end
	return w, h
end

local function drawImage(path, w, h, bw, bh) -- w,h in local units
	local p = resolve(path)
	local x, y = place(w * st.sx, h * st.sy)
	local o = {op = "image", path = p, x = x, y = y, w = w * st.sx, h = h * st.sy, rgba = rgba()}
	if bw and (bw ~= 0 or bh ~= 0) then
		local ow, oh = math.abs(bw), math.abs(bh)
		if bw < 0 then -- negative border: the slice extends outside the w x h box
			o.x, o.y, o.w, o.h = x - ow * st.sx, y - oh * st.sy, o.w + 2 * ow * st.sx, o.h + 2 * oh * st.sy
		end
		o.nine, o.nine_src = {ow * st.sx, oh * st.sy}, {ow, oh}
	end
	ops[#ops + 1] = o
end

local function pressed(label)
	if pending == label and not st.disabled then pending = nil return true end
	return false
end

local E = {}
local function push() stack[#stack + 1] = st local n = {} for k, v in pairs(st) do n[k] = v end st = n end
E.UiPush = push
E.UiPop = function() if #stack > 0 then st = table.remove(stack) end end
E.UiTranslate = function(x, y) st.tx = st.tx + x * st.sx st.ty = st.ty + y * st.sy end
E.UiScale = function(x, y) st.sx = st.sx * x st.sy = st.sy * (y or x) end
E.UiWindow = function(w, h) -- origin honours alignment
	st.tx, st.ty = place(w * st.sx, h * st.sy)
	st.w, st.h = w, h
end
E.UiWidth = function() return st.w end
E.UiHeight = function() return st.h end
E.UiCenter = function() return st.w / 2 end
E.UiMiddle = function() return st.h / 2 end
E.UiSafeMargins = function() return 0, 0, P.W, P.H end
E.UiAlign = function(s)
	for w in s:gmatch("%a+") do
		if w == "left" or w == "center" or w == "right" then st.ah = w else st.av = w end
	end
end
E.UiColor = function(r, g, b, a) st.c = {r, g, b, a or 1} end
E.UiColorFilter = function(r, g, b, a) st.f = {r, g, b, a or 1} end
E.UiFont = function(p, s) st.font, st.size = resolve(p), s end
E.UiFontHeight = function() local f = fontMetrics(st.font) return (f.asc + f.desc) * st.size / 100 end
E.UiWordWrap = function(w) st.wrap = w end
E.UiText = function(s, move) local w, h = drawText(tostring(s)) if move then E.UiTranslate(0, h) end return w, h end
E.UiTextShadow = E.UiText
E.UiTextOutline = function() end
E.UiGetTextSize = function(s) return textSize(tostring(s)) end
E.UiRect = function(w, h)
	local x, y = place(w * st.sx, h * st.sy)
	ops[#ops + 1] = {op = "rect", x = x, y = y, w = w * st.sx, h = h * st.sy, rgba = rgba()}
end
E.UiImage = function(p) local w, h = imageSize(resolve(p)) drawImage(p, w, h) return w, h end
E.UiGetImageSize = function(p) return imageSize(resolve(p)) end
E.UiImageBox = function(p, w, h, bw, bh) drawImage(p, w, h, bw, bh) end
E.UiButtonImageBox = function(p, bw, bh, r, g, b, a) st.box = {p, bw, bh, {r or 1, g or 1, b or 1, a or 1}} end
E.UiTextButton = function(label, w, h)
	if not w or w <= 0 then w, h = textSize(label) end
	if st.box then
		push() st.c = st.box[4] -- box colour replaces the draw colour (still multiplied by the filter)
		drawImage(st.box[1], w, h, st.box[2], st.box[3])
		E.UiPop()
	end
	push()
	local x, y = place(w * st.sx, h * st.sy)
	st.tx, st.ty, st.ah, st.av = x + w * st.sx / 2, y + h * st.sy / 2, "center", "middle"
	drawText(label)
	E.UiPop()
	return pressed(label), w, h
end
E.UiImageButton = function(p) local w, h = imageSize(resolve(p)) drawImage(p, w, h) return pressed(p) end
E.UiBlankButton = function() return pressed("") end
E.UiSlider = function(p, axis, cur)
	local w, h = imageSize(resolve(p))
	drawImage(p, w, h)
	return cur, false
end
E.UiBlur = function(a) ops[#ops + 1] = {op = "blur", amount = a} end
E.UiDisableInput = function() st.disabled = true end
E.UiEnableInput = function() st.disabled = false end
E.UiIsMouseInRect = function() return false end
E.UiIsMousePressed, E.UiIsMouseReleased, E.UiIsMouseDown = E.UiIsMouseInRect, E.UiIsMouseInRect, E.UiIsMouseInRect
E.UiGetMousePos = function() return -1, -1 end
E.UiGetMouseWheel = function() return 0 end
E.UiGetRelativePos = function() return st.tx, st.ty end

local reg = P.reg
local function noop() end
local PREFIXES = {"Ui", "Get", "Set", "Fp", "Has", "List", "Command", "Play", "Load"}
local env = setmetatable({}, {__index = function(_, k)
	if E[k] then return E[k] end
	if type(k) == "string" then
		for _, p in ipairs(PREFIXES) do
			if k:sub(1, #p) == p and not _G[k] then return noop end
		end
	end
	return _G[k]
end})
env.GetInt = function(k) return math.floor(tonumber(reg[k]) or 0) end
env.GetFloat = function(k) return tonumber(reg[k]) or 0 end
env.GetBool = function(k) return reg[k] == true or reg[k] == 1 end
env.GetString = function(k) return tostring(reg[k] or "") end
env.SetInt = function(k, v) reg[k] = v end
env.SetFloat, env.SetBool, env.SetString = env.SetInt, env.SetInt, env.SetInt
env.HasKey = function(k) return reg[k] ~= nil end
env.ListKeys = function(prefix)
	local out, seen = {}, {}
	prefix = (prefix or "") .. "."
	for k in pairs(reg) do
		if k:sub(1, #prefix) == prefix then
			local c = k:sub(#prefix + 1):match("^[^.]+")
			if not seen[c] then seen[c] = true out[#out + 1] = c end
		end
	end
	table.sort(out) return out
end
env.GetTimeStep = function() return 1 / 60 end
env.GetTime = function() return 0 end
env.SetValue = function(name, v) env[name] = v end
env.Command = noop
P.env = env

local function readSrc(path, seen)
	local f = assert(io.open(path), "cannot open " .. path)
	local src = f:read("*a") f:close()
	local dir = path:match("^(.*/)") or ""
	return (src:gsub('#include%s+"([^"]*)"', function(inc)
		for _, d in ipairs{dir, ENGINE} do
			if exists(d .. inc) and not seen[d .. inc] then seen[d .. inc] = true return readSrc(d .. inc, seen) .. "\n" end
		end
		return ""
	end))
end
function P.load(path)
	local full = path:sub(1, 1) == "/" and path or ROOT .. path
	local chunk = assert(loadstring(readSrc(full, {}), "@" .. path))
	setfenv(chunk, env) chunk()
end
function P.screen(w, h) P.W, P.H = w, h end
function P.call(fn, ...) return env[fn](...) end
function P.background(b) bg = b end
function P.press(label) pending = label end
function P.frame(fn)
	ops, stack, st = {}, {}, newState()
	if type(bg) == "string" then
		local w, h = imageSize(resolve(bg))
		local s = math.max(P.W / w, P.H / h)
		ops[1] = {op = "image", path = resolve(bg), x = (P.W - w * s) / 2, y = (P.H - h * s) / 2, w = w * s, h = h * s, rgba = {1, 1, 1, 1}}
	else
		local c = type(bg) == "table" and bg or {.4, .4, .4}
		ops[1] = {op = "rect", x = 0, y = 0, w = P.W, h = P.H, rgba = {c[1], c[2], c[3], 1}}
	end
	fn()
end
st = newState()

local scenario, out = arg[1], arg[2]
assert(scenario and out, "usage: lua5.1 ui_preview.lua <scenario.lua> <out.json>")
assert(loadfile(scenario))(P)
local f = assert(io.open(out, "w"))
f:write(json({width = P.W, height = P.H, ops = ops}))
f:close()
