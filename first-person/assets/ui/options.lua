-- V3: actual shader saturation, packed through the existing live gamma uniform.
-- 0% grayscale, 100% neutral, 120% vivid default, 200% strong color.
function villageColorSync()
    -- Ours (v61): undo the machine check's 20 s timeout profile saved by older builds
    -- (ray tracing off, Low, 25%, memory VeryLow, physics off, processor Low). No preset
    -- or single option gives that combination; native/start_guard.h stops it being saved.
    if GetInt("options.fp.checkrepair") ~= 1 then
        SetInt("options.fp.checkrepair", 1)
        if GetInt("options.gfx.raytracing") == 0 and GetInt("options.gfx.quality") == 1
            and GetInt("options.gfx.renderscale") == 25 and GetInt("options.perf.memory") == 0
            and GetInt("options.extra.physics") == 0 and GetInt("options.perf.processor") == 1 then
            SetInt("options.gfx.raytracing", 1)
            SetInt("options.gfx.renderscale", 50)
            SetInt("options.perf.memory", 3)
            SetInt("options.perf.processor", 2)
            SetInt("options.extra.physics", 1)
        end
    end
    if GetInt("options.gfx.colorversion") ~= 3 then
        local old = GetInt("options.gfx.gamma")
        if old > 200 then old = math.floor(old / 256) end
        if old < 50 or old > 150 then old = 100 end
        SetInt("options.gfx.usergamma", old)
        SetInt("options.gfx.saturation", 120)
        SetInt("options.gfx.colorversion", 3)
    end
    local gamma = math.max(50, math.min(150, GetInt("options.gfx.usergamma")))
    local sat = math.max(0, math.min(200, GetInt("options.gfx.saturation")))
    SetInt("options.gfx.gamma", gamma * 256 + sat)
    if FpSetUpscale ~= nil then FpSetUpscale(GetInt("options.gfx.upscale") == 1) end
    -- Ours (v64): moving shadows (native/shadow_motion.h), On by default - set once, as the
    -- engine's Lua has no HasKey.
    if GetInt("options.fp.shadowsversion") ~= 1 then
        SetInt("options.gfx.movingshadows", 1)
        SetInt("options.fp.shadowsversion", 1)
    end
    if FpSetMovingShadows ~= nil then FpSetMovingShadows(GetInt("options.gfx.movingshadows")) end
    -- Ours (v85): shadow maps (native/shadowmap_gl.h), experimental, Off unless chosen.
    if FpSetShadowMaps ~= nil then FpSetShadowMaps(GetInt("options.fp.shadowmaps")) end
end

function optionsSlider(setting, def, mi, ma)
	UiColor(1,1,0.6)
	UiPush()
		UiTranslate(0, -8)
		local val = GetInt(setting)
		val = (val-mi) / (ma-mi)
		local w = 100
		UiRect(w, 3)
		UiAlign("center middle")
		val = UiSlider("common/dot.png", "x", val*w, 0, w) / w
		val = math.floor(val*(ma-mi)+mi)
		SetInt(setting, val)
	UiPop()
	return val
end

function optionsInputDesc(op, key, x1)
	UiPush()
		UiText(op)
		UiTranslate(x1,0)
		UiAlign("left")
		UiColor(0.7,0.7,0.7)
		UiText(key)
	UiPop()
	UiTranslate(0, UiFontHeight())
end


-- Ours: a turning gear, built out of the two shapes the UI already has.
-- Eight teeth on a ring plus a solid hub; UiRotate does the turning.
function optionsGear(radius, angle)
	UiPush()
		UiRotate(angle)
		UiAlign("center middle")
		-- Teeth, then a hub that reaches them, then the bore. Drawn in that
		-- order so the hub covers the inner ends of the teeth and the whole
		-- thing reads as one solid wheel rather than eight loose blocks.
		for i = 0, 7 do
			UiPush()
				UiRotate(i * 45)
				UiTranslate(0, -radius * 0.86)
				UiRect(radius * 0.40, radius * 0.62)
			UiPop()
		end
		for i = 0, 1 do
			UiPush()
				UiRotate(i * 45)
				UiRect(radius * 1.15, radius * 1.15)
			UiPop()
		end
		UiColor(0.10, 0.10, 0.11)
		UiRect(radius * 0.46, radius * 0.46)
	UiPop()
end

-- Ours: the one-off machine check. It runs the first time this tab is opened,
-- never at startup - see AutoDetect.h. Returns true while it owns the screen,
-- so the tab below it is neither drawn nor clickable.
function optionsAutoDetect(winW, winH)
	if GetInt("game.perf.detecting") ~= 1 then
		return false
	end

	gPerfGearAngle = (gPerfGearAngle or 0) + 2.2
	local pct = GetInt("game.perf.detectprogress")

	UiPush()
		UiColor(0.04, 0.04, 0.05, 0.94)
		UiImageBox("common/box-solid-10.png", winW, winH or 700, 10, 10)

		UiTranslate(winW / 2, 250)
		UiColor(1, 1, 0.7)
		optionsGear(46, gPerfGearAngle)

		UiTranslate(0, 110)
		UiAlign("center middle")
		UiColor(1, 1, 1)
		UiFont("font/regular.ttf", 28)
		UiText("Working out the best settings")
		UiTranslate(0, 34)
		UiText("for this device")

		UiTranslate(0, 50)
		UiColor(0.75, 0.75, 0.75)
		UiFont("font/regular.ttf", 22)
		UiText(GetString("game.perf.detecttext"))

		-- Progress bar.
		UiTranslate(0, 40)
		UiPush()
			UiAlign("center middle")
			UiColor(0.25, 0.25, 0.25)
			UiRect(320, 6)
			UiAlign("left middle")
			UiTranslate(-160, 0)
			UiColor(1, 1, 0.7)
			UiRect(320 * pct / 100, 6)
		UiPop()

		UiTranslate(0, 110)
		UiAlign("center middle")
		UiColor(1, 1, 1)
		UiFont("font/regular.ttf", 26)
		UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
		if UiTextButton("Skip", 160, 40) then
			Command("game.autodetect", "skip")
		end
		UiTranslate(0, 46)
		UiColor(0.6, 0.6, 0.6)
		UiFont("font/regular.ttf", 20)
		UiText("Skipping keeps the current settings")
	UiPop()
	return true
end

-- Ours: the tabs of the options window, in sidebar order: {id, label}.
function optionsTabs(hasDisplayTab)
	local t = {}
	if hasDisplayTab then t[#t + 1] = {"display", "Display"} end
	t[#t + 1] = {"gfx", "Performance"}
	t[#t + 1] = {"color", "Color"}
	t[#t + 1] = {"hud", "HUD"}
	t[#t + 1] = {"audio", "Audio"}
	t[#t + 1] = {"input", "Input"}
	t[#t + 1] = {"extra", "Extra"}
	return t
end

-- ---- Ours: the settings tabs as rows (v33) ----
-- Every setting is a row: its name on the left, its control on the right. The
-- bar at the bottom of each tab explains the last row touched, in place of the
-- old block of help text. Controls take taps through optButton(id), so the
-- tests can press them by id.
local OA = {1, 0.78, 0.32}  -- accent
local ROW_H, ROW_GAP = 50, 6
gOptFocus = nil  -- {name, text} of the last row touched
gOptDrag = nil   -- the slider being dragged: {key, mouse x, value}

function optButton(id, w, h) return UiBlankButton(w, h) end

local function optFocus(label, info) if info then gOptFocus = {label, info} end end
local function pct(v) return v .. "%" end

local function optRowBegin(w, label, info)
	UiPush()
	UiAlign("top left")
	UiColor(1, 1, 1, 0.05)
	UiImageBox("common/box-solid-6.png", w, ROW_H, 6, 6)
	if UiIsMouseDown() and UiIsMouseInRect(w, ROW_H) then optFocus(label, info) end
	UiPush()
		UiTranslate(18, ROW_H / 2)
		UiAlign("left middle")
		UiFont("font/regular.ttf", 23)
		UiColor(1, 1, 1, 0.92)
		UiText(label)
	UiPop()
	-- The control is drawn leftwards from here.
	UiTranslate(w - 12, ROW_H / 2)
end

local function optRowEnd()
	UiPop()
	UiTranslate(0, ROW_H + ROW_GAP)
end

function optSection(text)
	UiPush()
		UiAlign("left middle")
		UiTranslate(4, 13)
		UiFont("font/bold.ttf", 19)
		UiColor(OA[1], OA[2], OA[3], 0.9)
		UiText(string.upper(text))
	UiPop()
	UiTranslate(0, 30)
end

function optHeader(title, sub)
	UiPush()
		UiAlign("top left")
		UiFont("font/bold.ttf", 32)
		UiColor(1, 1, 1)
		UiText(title)
		UiTranslate(0, 40)
		UiFont("font/regular.ttf", 20)
		UiColor(0.68, 0.68, 0.68)
		UiText(sub)
	UiPop()
	UiTranslate(0, 76)
end

-- A filled button; "active" draws it in the accent colour.
function optPill(id, label, w, h, active)
	local hit = false
	UiPush()
		UiAlign("top left")
		hit = optButton(id, w, h)
		if active then UiColor(OA[1], OA[2], OA[3], 0.95) else UiColor(1, 1, 1, 0.08) end
		UiImageBox("common/box-solid-6.png", w, h, 6, 6)
		UiTranslate(w / 2, h / 2)
		UiAlign("center middle")
		UiFont(active and "font/bold.ttf" or "font/regular.ttf", 21)
		if active then UiColor(0.12, 0.09, 0.04) else UiColor(1, 1, 1, 0.9) end
		UiText(label)
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

-- An on/off switch. inverted: the key stores "off" as 1 (a hide-this key).
function optToggle(key, w, label, info, inverted)
	optRowBegin(w, label, info)
	local on = (GetInt(key) == 1) ~= (inverted == true)
	UiTranslate(-70, -16)
	if optButton(key, 70, 32) then
		on = not on
		SetInt(key, (on ~= (inverted == true)) and 1 or 0)
		UiSound("common/click.ogg")
		optFocus(label, info)
	end
	if on then UiColor(OA[1], OA[2], OA[3]) else UiColor(0.3, 0.3, 0.32) end
	UiImageBox("common/box-solid-10.png", 70, 32, 10, 10)
	UiPush()
		UiTranslate(on and 40 or 3, 3)
		local k = on and 1 or 0.7
		UiColor(k, k, k)
		UiImageBox("common/box-solid-10.png", 27, 26, 10, 10)
	UiPop()
	UiTranslate(-14, 16)
	UiAlign("right middle")
	UiFont("font/regular.ttf", 20)
	UiColor(1, 1, 1, on and 0.85 or 0.45)
	UiText(on and "On" or "Off")
	optRowEnd()
end

-- One of a list: < value > with a dot per step. Arrows and the value step it,
-- wrapping like the old buttons; a value with no step jumps to the first.
-- clamp: show an out-of-range value as the nearest end (the old rows did).
function optStep(key, values, names, w, label, info, clamp)
	optRowBegin(w, label, info)
	local cur = GetInt(key)
	local at = 0
	for i = 1, #values do if values[i] == cur then at = i end end
	if at == 0 and clamp then at = cur < values[1] and 1 or #values end
	local sw, sh = 250, 38
	UiTranslate(-sw, -sh / 2)
	UiColor(1, 1, 1, 0.07)
	UiImageBox("common/box-solid-6.png", sw, sh, 6, 6)
	local d = 0
	if optButton(key .. "<", 44, sh) then d = -1 end
	UiPush() UiTranslate(44, 0) if optButton(key, sw - 88, sh) then d = 1 end UiPop()
	UiPush() UiTranslate(sw - 44, 0) if optButton(key .. ">", 44, sh) then d = 1 end UiPop()
	if d ~= 0 then
		at = at == 0 and 1 or ((at - 1 + d) % #values) + 1
		SetInt(key, values[at])
		UiSound("common/click.ogg")
		optFocus(label, info)
	end
	local dots = #values <= 6
	UiAlign("center middle")
	UiFont("font/bold.ttf", 22)
	UiColor(1, 1, 1, 0.5)
	UiPush() UiTranslate(22, sh / 2) UiText("<") UiPop()
	UiPush() UiTranslate(sw - 22, sh / 2) UiText(">") UiPop()
	UiFont("font/regular.ttf", 22)
	UiColor(OA[1], OA[2], OA[3])
	UiPush() UiTranslate(sw / 2, sh / 2 - (dots and 3 or 0)) UiText(names[at] or tostring(cur)) UiPop()
	if dots then
		UiAlign("top left")
		UiTranslate(sw / 2 - #values * 6 + 2, sh - 7)
		for i = 1, #values do
			if i == at then UiColor(OA[1], OA[2], OA[3]) else UiColor(1, 1, 1, 0.22) end
			UiRect(8, 3)
			UiTranslate(12, 0)
		end
	end
	optRowEnd()
end

-- A value from mi to ma. Drag anywhere along the track (a wide target for a
-- thumb); the value follows the finger's movement, so a tap alone changes nothing.
-- def: shown and used for a key that is unset or out of range.
function optSlider(key, mi, ma, w, label, info, fmt, def)
	optRowBegin(w, label, info)
	-- The value sits at the right edge, the track to its left.
	local tw, vw = w < 600 and 150 or 280, 64
	local val = GetInt(key)
	if val < mi or val > ma then val = def or math.max(mi, math.min(ma, val)) end
	UiPush()
		UiAlign("right middle")
		UiFont("font/regular.ttf", 22)
		UiColor(OA[1], OA[2], OA[3])
		UiText(fmt and fmt(val) or tostring(val))
	UiPop()
	UiTranslate(-vw - tw - 14, 0)
	UiPush()
		UiTranslate(-14, -ROW_H / 2)
		UiAlign("top left")
		local mx = UiGetMousePos()
		if UiIsMousePressed() and UiIsMouseInRect(tw + 28, ROW_H) then gOptDrag = {key, mx, val} end
		if gOptDrag ~= nil and gOptDrag[1] == key then
			if UiIsMouseDown() then
				local nv = math.floor(gOptDrag[3] + (mx - gOptDrag[2]) / tw * (ma - mi) + 0.5)
				nv = math.max(mi, math.min(ma, nv))
				if nv ~= val then val = nv SetInt(key, nv) end
				optFocus(label, info)
			else
				gOptDrag = nil
			end
		end
	UiPop()
	local f = (val - mi) / (ma - mi)
	UiPush()
		UiAlign("top left")
		UiTranslate(0, -3)
		UiColor(1, 1, 1, 0.15)
		UiRect(tw, 6)
		UiColor(OA[1], OA[2], OA[3])
		UiRect(tw * f, 6)
		UiTranslate(tw * f, 3)
		UiAlign("center middle")
		UiColor(1, 1, 1)
		UiImageBox("common/box-solid-10.png", 22, 22, 10, 10)
	UiPop()
	optRowEnd()
end

-- The help bar at the bottom of a tab: the last row touched, or a tip.
local function optInfoBar(w, y, tip)
	local f = gOptFocus
	UiPush()
		UiAlign("top left")
		UiTranslate(0, y)
		UiColor(1, 1, 1, 0.06)
		UiImageBox("common/box-solid-6.png", w, 64, 6, 6)
		UiColor(OA[1], OA[2], OA[3])
		UiTranslate(0, 12)
		UiRect(4, 40)
		UiTranslate(18, -3)
		UiFont("font/bold.ttf", 19)
		UiText(f and f[1] or "Tip")
		UiTranslate(0, 25)
		UiFont("font/regular.ttf", 19)
		UiColor(0.82, 0.82, 0.82)
		UiText(f and f[2] or tip)
	UiPop()
end

-- An action and its key or button, as a key cap.
local function optKey(action, key, w)
	UiPush()
		UiAlign("left middle")
		UiFont("font/regular.ttf", 20)
		UiColor(0.8, 0.8, 0.8)
		UiPush() UiTranslate(4, 15) UiText(action) UiPop()
		UiFont("font/regular.ttf", 19)
		local tw = UiGetTextSize(key)
		UiTranslate(w - tw - 20, 1)
		UiAlign("top left")
		UiColor(1, 1, 1, 0.1)
		UiImageBox("common/box-solid-6.png", tw + 20, 28, 6, 6)
		UiTranslate(10, 14)
		UiAlign("left middle")
		UiColor(1, 1, 1, 0.9)
		UiText(key)
	UiPop()
	UiTranslate(0, 34)
end

-- ---- crosshair (HUD tab; hud.lua draws it in play) ----
gCrossColors = { {1, 1, 1}, {0.55, 1, 0.3}, {1, 0.88, 0.3}, {1, 0.35, 0.3}, {0.35, 0.9, 1}, {1, 0.45, 0.9} }
gCrossColorNames = { "White", "Green", "Yellow", "Red", "Cyan", "Pink" }

-- Drawn centred on the cursor.
function fpCrosshair()
	local style = GetInt("options.hud.crosshair")
	if style == 3 then return end
	local c = gCrossColors[GetInt("options.hud.crosshaircolor") + 1] or gCrossColors[1]
	local s = GetInt("options.hud.crosshairsize")
	if s < 50 or s > 200 then s = 100 end
	s = s / 100
	UiPush()
		UiAlign("center middle")
		if style == 1 then
			-- Four arms round a gap, outlined so they read on bright walls.
			local gap, len, th = 5 * s, 9 * s, math.max(2, 2 * s)
			for pass = 1, 2 do
				local o = pass == 1 and 2 or 0
				if pass == 1 then UiColor(0, 0, 0, 0.55) else UiColor(c[1], c[2], c[3], 0.95) end
				local d = gap + len / 2
				UiPush() UiTranslate(0, -d) UiRect(th + o, len + o) UiPop()
				UiPush() UiTranslate(0, d) UiRect(th + o, len + o) UiPop()
				UiPush() UiTranslate(-d, 0) UiRect(len + o, th + o) UiPop()
				UiPush() UiTranslate(d, 0) UiRect(len + o, th + o) UiPop()
			end
		elseif style == 2 then
			-- A ring of small squares and a dot.
			local r, dot = 10 * s, math.max(2, 2.5 * s)
			for pass = 1, 2 do
				local o = pass == 1 and 2 or 0
				if pass == 1 then UiColor(0, 0, 0, 0.5) else UiColor(c[1], c[2], c[3], 0.95) end
				for i = 0, 23 do
					local a = i * math.pi / 12
					UiPush() UiTranslate(math.cos(a) * r, math.sin(a) * r) UiRect(dot + o, dot + o) UiPop()
				end
				UiRect(dot + o, dot + o)
			end
		else
			UiColor(0, 0, 0, 0.6)
			UiRect(6 * s, 6 * s)
			UiColor(c[1], c[2], c[3], 0.9)
			UiRect(3 * s, 3 * s)
		end
	UiPop()
end

-- ---- the tabs ----
-- Performance presets: what each one sets. Rows left out (Physics, Streaming,
-- Barrel distortion) are a matter of taste or of a device that cannot cope.
gOptPresets = {
	{"Battery saver", "Lowest load: smallest render scale, no ray tracing or blur. Cooler and longer battery.",
	 {["options.perf.processor"]=1, ["options.gfx.quality"]=0, ["options.perf.memory"]=1, ["options.gfx.renderscale"]=50,
	  ["options.gfx.raytracing"]=0, ["options.gfx.dof"]=0, ["options.gfx.motionblur"]=0}},
	{"Balanced", "Medium steps at 75% render scale with ray tracing. A good start for most phones.",
	 {["options.perf.processor"]=2, ["options.gfx.quality"]=1, ["options.perf.memory"]=2, ["options.gfx.renderscale"]=75,
	  ["options.gfx.raytracing"]=1, ["options.gfx.dof"]=0, ["options.gfx.motionblur"]=0}},
	{"Quality", "Everything up, full render scale. For fast devices; expect heat on long sessions.",
	 {["options.perf.processor"]=3, ["options.gfx.quality"]=3, ["options.perf.memory"]=3, ["options.gfx.renderscale"]=100,
	  ["options.gfx.raytracing"]=1, ["options.gfx.dof"]=1, ["options.gfx.motionblur"]=1}},
}
function optPresetIs(p) for k, v in pairs(p) do if GetInt(k) ~= v then return false end end return true end

local function optTabGfx(cw, ch, c)
	optInfoBar(cw, ch - 64, "Tap a setting to see what it does. Presets set several at once.")
	optHeader("Performance", "Frame rate against detail. Rows marked * apply on the next level load.")
	local pw = (cw - 30) / 4
	local any = false
	UiPush()
		for i = 1, #gOptPresets do
			local p = gOptPresets[i]
			local on = optPresetIs(p[3])
			any = any or on
			if optPill(p[1], p[1], pw, 44, on) then
				for k, v in pairs(p[3]) do SetInt(k, v) end
				optFocus(p[1], p[2])
			end
			UiTranslate(pw + 10, 0)
		end
		if optPill("Custom", "Custom", pw, 44, not any) then
			optFocus("Custom", "Your own mix. Change any row below; a preset lights up when the rows match it.")
		end
	UiPop()
	UiTranslate(0, 58)
	local col = (cw - 20) / 2
	UiPush()
		optSection("Quality")
		optStep("options.perf.processor", {1, 2, 3}, {"Low", "Medium", "High"}, col, "Processor",
			"Threads, debris and particles. Lower it if collapses stutter.", true)
		optStep("options.gfx.quality", {0, 1, 2, 3}, {"VeryLow", "Low", "Medium", "High"}, col, "Graphics *",
			"Rays, effects, detail. VeryLow: a mesh, not ray-marched, heavy on big maps. Needs a restart.", true)
		optStep("options.perf.memory", {0, 1, 2, 3}, {"VeryLow", "Low", "Medium", "High"}, col, "Memory *",
			"How much of the level is held at once. No step changes how the world looks.", true)
		optToggle("options.perf.streaming", col, "Streaming *",
			"Holds only what a frame draws: a big level fits a small device, but you see less far.")
		optToggle("options.extra.physics", col, "Physics",
			"Off freezes debris and objects - the biggest saving on a slow device.")
		local steps = c.mobile and {100, 75, 50, 40, 25} or {100, 75, 50}
		local names = {}
		for i = 1, #steps do names[i] = steps[i] .. "%" end
		optStep("options.gfx.renderscale", steps, names, col, "Render scale",
			"Draws the 3D view at this share of the screen's resolution. The biggest single saving.")
		-- Ours: native/upscale.h (Snapdragon GSR) instead of the engine's bilinear stretch.
		optToggle("options.gfx.upscale", col, "Sharp upscaling",
			"Sharper below 100% scale (Snapdragon GSR). New - if edges flicker or look wrong, turn it off.")
	UiPop()
	UiPush()
		UiTranslate(col + 20, 0)
		optSection("Picture")
		optSlider("options.gfx.usergamma", 50, 150, col, "Gamma", "Brightness of the picture. 100% is the original.", pct, 100)
		optSlider("options.gfx.fov", 60, 120, col, "Field of view", "How wide you see, in degrees. Wider shows more and draws more.", nil, 90)
		optToggle("options.gfx.raytracing", col, "Ray tracing",
			"Traced occlusion, volumetric light and reflections. Works on both renderers.")
		optToggle("options.gfx.dof", col, "Depth of field", "Blurs what is far from the point you look at.")
		optToggle("options.gfx.barrel", col, "Barrel distortion", "Bends the picture's edges like a camera lens.")
		optToggle("options.gfx.motionblur", col, "Motion blur", "Smears fast movement.")
		optStep("options.gfx.movingshadows", {0, 1, 2}, {"Off", "On", "Smooth"}, col, "Moving shadows",
			"Shadows follow things that move. Smooth redoes them every frame: costs FPS while things move.")
		optStep("options.fp.shadowmaps", {0, 1, 2}, {"Off", "On", "High"}, col, "Shadow maps (experimental)",
			"Sun shadows from BeamNG maps and soft-body cars, out to 400 m (High: 800 m and sharper, costs more FPS), within the map's draw distance. Best with Ray tracing off.")
		if GetInt("game.display.hasvsync") == 1 then
			optStep("options.gfx.vsync", {0, 1, 2}, {"Off", "Every frame", "Every other"}, col, "Vertical sync",
				"Waits for the screen: no tearing, but the frame rate snaps to its steps.")
		end
	UiPop()
end

-- The colour preview's swatches.
local optPreviewColors = {
	{0.22, 0.46, 0.52}, {0.20, 0.36, 0.68}, {0.42, 0.28, 0.66}, {0.66, 0.26, 0.52},
	{0.74, 0.24, 0.24}, {0.82, 0.44, 0.16}, {0.80, 0.64, 0.14}, {0.38, 0.60, 0.22},
	{0.16, 0.56, 0.40}, {0.42, 0.42, 0.44}, {0.16, 0.16, 0.18}, {0.56, 0.40, 0.28},
}

local function optTabColor(cw, ch)
	optInfoBar(cw, ch - 64, "Color changes apply while you adjust them, on every map.")
	optHeader("Color", "Tune the look of every map.")
	optSlider("options.gfx.saturation", 0, 200, cw, "Saturation", "0% grayscale, 100% neutral, 120% the vivid dusk default, 200% strong.", pct, 120)
	optSlider("options.gfx.usergamma", 50, 150, cw, "Gamma", "Brightness of the picture. 100% is the original.", pct, 100)
	UiTranslate(0, 6)
	optSection("Looks")
	local looks = { {"Grayscale", 0}, {"Neutral", 100}, {"Vivid", 120}, {"Strong", 200} }
	local pw = (cw - 30) / 4
	UiPush()
		for i = 1, #looks do
			if optPill(looks[i][1], looks[i][1], pw, 44, GetInt("options.gfx.saturation") == looks[i][2]) then
				SetInt("options.gfx.saturation", looks[i][2])
				optFocus(looks[i][1], "Saturation " .. looks[i][2] .. "%.")
			end
			UiTranslate(pw + 10, 0)
		end
	UiPop()
	UiTranslate(0, 64)
	optSection("Preview")
	-- Roughly what the two sliders do to a row of colours.
	local s = GetInt("options.gfx.saturation") / 100
	local g = math.max(50, math.min(150, GetInt("options.gfx.usergamma"))) / 100
	local sw = (cw - 11 * 6) / 12
	UiPush()
		for i = 1, #optPreviewColors do
			local col = optPreviewColors[i]
			local l = 0.3 * col[1] + 0.59 * col[2] + 0.11 * col[3]
			local out = {}
			for k = 1, 3 do out[k] = math.max(0, math.min(1, l + (col[k] - l) * s)) ^ (1 / g) end
			UiColor(out[1], out[2], out[3])
			UiImageBox("common/box-solid-6.png", sw, 70, 6, 6)
			UiTranslate(sw + 6, 0)
		end
	UiPop()
	UiTranslate(0, 90)
	if optPill("Reset color", "Reset color", 220, 44) then
		SetInt("options.gfx.saturation", 120)
		SetInt("options.gfx.usergamma", 100)
		optFocus("Reset color", "Back to saturation 120% and gamma 100%.")
	end
end

local function optTabHud(cw, ch)
	optInfoBar(cw, ch - 64, "The crosshair is where every weapon fires.")
	optHeader("HUD", "What is drawn over the game.")
	local col = (cw - 20) / 2
	UiPush()
		optSection("Crosshair")
		optStep("options.hud.crosshair", {0, 1, 2, 3}, {"Dot", "Cross", "Circle", "None"}, col, "Style",
			"Dot is the original. None hides it - weapons still fire through the centre.")
		optStep("options.hud.crosshaircolor", {0, 1, 2, 3, 4, 5}, gCrossColorNames, col, "Color", "Pick one that stands out on the maps you play.")
		optSlider("options.hud.crosshairsize", 50, 200, col, "Size", "100% is the original size.", pct, 100)
		UiTranslate(0, 6)
		optSection("Multiplayer")
		optToggle("options.hud.hidenametags", col, "Name tags", "Display names above other players.", true)
	UiPop()
	UiPush()
		UiTranslate(col + 20, 0)
		optSection("Preview")
		UiColor(0.42, 0.5, 0.56)
		UiImageBox("common/box-solid-10.png", col, 230, 10, 10)
		UiColor(0.62, 0.55, 0.45)
		UiPush() UiTranslate(0, 150) UiImageBox("common/box-solid-10.png", col, 80, 10, 10) UiPop()
		UiTranslate(col / 2, 115)
		fpCrosshair()
	UiPop()
end

local function optTabAudio(cw, ch)
	optInfoBar(cw, ch - 64, "Drag along a slider's track to change it.")
	optHeader("Audio", "How loud each kind of sound is.")
	optSlider("options.audio.musicvolume", 0, 100, cw, "Music volume", "Music in the menus and in levels.", pct, 100)
	optSlider("options.audio.soundvolume", 0, 100, cw, "Sound volume", "Explosions, weapons, footsteps and the interface.", pct, 100)
	if not GetBool("game.deploy") then
		optSlider("options.audio.ambiencevolume", 0, 100, cw, "Ambience volume", "Wind, birds and the background of a level.", pct, 100)
	end
	UiTranslate(0, 10)
	if optPill("Reset audio", "Reset audio", 220, 44) then
		SetInt("options.audio.musicvolume", 100)
		SetInt("options.audio.soundvolume", 100)
		SetInt("options.audio.ambiencevolume", 100)
		optFocus("Reset audio", "Every volume back to 100%.")
	end
end

local function optTabInput(cw, ch)
	optInfoBar(cw, ch - 64, "Settings on the left, what each control does on the right.")
	optHeader("Input", "How you move, look and use weapons.")
	local ctrl = GetInt("options.input.controls")
	local modes = {"Keyboard", "Touch", "Gamepad"}
	optRowBegin(cw, "Controls", "Keyboard and mouse, the on-screen touch layout, or a controller.")
	UiTranslate(-3 * 140 - 2 * 8, -19)
	for i = 1, 3 do
		if optPill(modes[i], modes[i], 140, 38, ctrl == i - 1) then
			SetInt("options.input.controls", i - 1)
			ctrl = i - 1
		end
		UiTranslate(148, 0)
	end
	optRowEnd()
	if ctrl == 1 then
		optRowBegin(cw, "Touch layout", "Drag the on-screen buttons where your thumbs want them, and resize them.")
		UiTranslate(-200, -19)
		if optPill("Edit layout", "Edit layout", 200, 38) then Command("game.touchlayout") end
		optRowEnd()
	end
	local col = (cw - 20) / 2
	UiPush()
		optSection("Settings")
		optSlider("options.input.sensitivity", 50, 150, col, "Sensitivity", "How far the view turns for a drag or mouse move.", pct, 100)
		optSlider("options.input.smoothing", 0, 100, col, "Smoothing", "Evens out shaky looking, at the cost of a little delay.", pct, 0)
		optToggle("options.input.invert", col, "Invert look", "Up looks down and down looks up.")
		optSlider("options.input.headbob", 0, 100, col, "Head bob", "How much the view sways as you walk.", pct, 0)
	UiPop()
	UiPush()
		UiTranslate(col + 20, 0)
		optSection(modes[ctrl + 1] .. " controls")
		local fly = GetInt("options.extra.flymode") == 1
		local keys
		if ctrl == 2 then
			keys = { {"Pause", "Start"}, {"Move", "Left stick"}, {"Look", "Right stick or D-pad"}, {"Up / Down", "Shoulders, triggers"},
			         {"Fast", "Square or triangle"}, {"Use tool", "Cross or circle"}, {"Mark object", "Select"},
			         {"Menus", "Left stick moves the pointer"}, {"Click", "Cross"} }
		elseif ctrl == 1 then
			keys = { {"Pause", "Button, top right"}, {"Move", "Left thumb, anywhere"}, {"Look", "Drag on the right"},
			         fly and {"Up / Down", "UP and DOWN"} or {"Jump / Crouch", "UP / DOWN"},
			         fly and {"Fast", ">>"} or {"Sprint", ">>"},
			         fly and {"Use tool", "Tap where you aim"} or {"Use weapon", "Hold FIRE"},
			         {"Weapons", "Bar at the top"}, {"Menus", "Tap as usual"} }
		else
			keys = { {"Map", "Tab"}, {"Pause", "Esc"}, {"Move", "W A S D"}, {"Jump", "Space"}, {"Crouch", "Ctrl"},
			         {"Interact", "E"}, {"Change tool", "Wheel or 1-9"}, {"Use tool", "LMB"}, {"Flashlight", "F"},
			         {"Grab", "Hold RMB"}, {"Throw", "Hold RMB + LMB"} }
		end
		for i = 1, #keys do optKey(keys[i][1], keys[i][2], col) end
	UiPop()
end

local function optTabExtra(cw, ch)
	optInfoBar(cw, ch - 64, "These are not part of the original game.")
	optHeader("Extra", "Not part of the original game. Rows marked * apply on the next level load.")
	optStep("options.extra.flymode", {0, 1}, {"First person", "Fly (original)"}, cw, "Movement",
		"First person walks with weapons; Fly is the original free camera.")
	optStep("options.extra.voxelsize", {100, 99, 75, 50, 25}, {"Original", "99%", "75%", "50%", "25%"}, cw, "Voxel size *",
		"Builds the world out of bigger bricks. Faster, but it STRONGLY changes how the world looks.")
	optToggle("options.extra.fpsoverlay", cw, "FPS overlay", "Frame rate, GPU and render settings in the corner. The tests always show it.")
	if GetInt("game.debugtools") == 1 then
		UiTranslate(0, 6)
		optSection("Developer")
		optToggle("options.extra.showcoords", cw, "Show coordinates", "Coordinates below the FPS overlay.")
		optToggle("options.extra.scope", cw, "Scope", "Aims the gun at the screen centre, with a green crosshair.")
		optToggle("options.extra.physicspaint", cw, "Physics paint", "Middle-click objects to mark them, then export them from the pause menu.")
	end
	-- Only on a device short of memory for this level: Voxel size is the one
	-- setting nothing in the game ever reaches for, so the player is told here.
	if GetInt("game.perf.lowmemory") == 1 then
		UiTranslate(0, 6)
		UiPush()
			UiAlign("top left")
			UiColor(1, 0.7, 0.3, 0.12)
			UiImageBox("common/box-solid-6.png", cw, 84, 6, 6)
			UiTranslate(18, 14)
			UiFont("font/bold.ttf", 21)
			UiColor(1, 0.85, 0.5)
			UiText("This device is short of memory")
			UiTranslate(0, 28)
			UiFont("font/regular.ttf", 19)
			UiColor(0.85, 0.85, 0.85)
			UiText("Voxel size 99% gives back a lot of frame rate and draw distance here - but it strongly changes how the world looks.")
		UiPop()
	end
end

local function optTabDisplay(cw, ch, c)
	optHeader("Display", "Window and resolution.")
	if not c.allowDisplayChanges then
		UiColor(0.8, 0.8, 0.8)
		UiFont("font/regular.ttf", 22)
		UiText("Display settings are only available from the main menu")
		return
	end
	if c.hasDisplayModes then
		optStep("options.display.mode", {0, 1, 2}, {"Fullscreen", "Window", "Borderless"}, cw, "Mode", "How the game sits on your screen.")
		if GetInt("options.display.mode") == 2 and c.displayMode ~= 2 then SetInt("options.display.resolution", 0) end
	end
	local mode = GetInt("options.display.mode")
	if mode == 2 then
		local w, h = GetDisplayResolution(2, 0)
		optRowBegin(cw, "Resolution", "Borderless uses the screen's own resolution.")
		UiAlign("right middle")
		UiColor(0.8, 0.8, 0.8)
		UiText(w .. "x" .. h)
		optRowEnd()
	else
		local values, names = {}, {}
		local nw = GetDisplayResolution(mode, 0)
		for i = 0, GetDisplayResolutionCount(mode) - 1 do
			local w, h = GetDisplayResolution(mode, i)
			values[#values + 1] = i
			names[#names + 1] = w .. "x" .. h .. (c.hasDisplayModes and "" or (" (" .. math.floor(w * 100 / nw + 0.5) .. "%)"))
		end
		if #values > 0 then optStep("options.display.resolution", values, names, cw, "Resolution", "Size of the game's picture.") end
	end
end

-- Draws the open tab on the card at x, y, w by h.
function optionsSettings(tab, x, y, w, h, c)
	UiPush()
		UiTranslate(x + 24, y + 22)
		UiAlign("top left")
		-- Controls draw their own boxes: blank buttons draw none.
		UiButtonImageBox("common/box-solid-6.png", 6, 6, 1, 1, 1, 0)
		local cw, ch = w - 48, h - 40
		if tab == "gfx" then optTabGfx(cw, ch, c)
		elseif tab == "color" then optTabColor(cw, ch)
		elseif tab == "hud" then optTabHud(cw, ch)
		elseif tab == "audio" then optTabAudio(cw, ch)
		elseif tab == "input" then optTabInput(cw, ch)
		elseif tab == "extra" then optTabExtra(cw, ch)
		elseif tab == "display" then optTabDisplay(cw, ch, c) end
	UiPop()
end

function drawOptions(scale, allowDisplayChanges)
	villageColorSync()
	if scale == 0.0 then
		gOptionsShown = false
		return true 
	end

	if not gOptionsShown then
		UiSound("common/options-on.ogg")
		gOptionsShown = true
	end

	UiModalBegin()
	
	
	local displayMode = GetInt("options.display.mode")
	local displayResolution = GetInt("options.display.resolution")
	-- Some platforms have no window modes at all (Android: one window, and it
	-- is the screen). There the Mode row is dropped, the resolutions are shown
	-- as a share of the panel, and nothing needs applying - see Display.h.
	local hasDisplayModes = GetInt("game.display.modes") == 1
	-- Ours: on a phone the Display tab is gone entirely. Its resolution pick
	-- resized the window's buffer and let the display scale it back up, which
	-- sounds cheaper than Render scale but measured 0.5% on the phone
	-- (31.87 -> 31.72 ms): the cost sits in the 3D pass, which both settings
	-- shrink equally. So one control is kept, and it gains a 25% step.
	local mobile = GetInt("game.platform.mobile") == 1
	local hasDisplayTab = not mobile
	if not hasDisplayTab and optionsTab == "display" then
		optionsTab = "gfx"
	end

	if not optionsCurrentDisplayMode then
		optionsCurrentDisplayMode = displayMode
		optionsCurrentDisplayResolution = displayResolution
	end
	
	local applyResolution = hasDisplayModes and allowDisplayChanges and optionsTab == "display" and (displayMode ~= optionsCurrentDisplayMode or displayResolution ~= optionsCurrentDisplayResolution)
	local open = true
	-- Ours: the options window, redesigned (v32). Tabs run down a sidebar on the
	-- left and the chosen tab sits on a card to its right. Every other tab's
	-- settings below are drawn exactly as before, inside the card. The custom
	-- maps importer is gone: map mods install from Play > Mods (mods.lua).
	local tabs = optionsTabs(hasDisplayTab)
	local known = false
	for i = 1, #tabs do if tabs[i][1] == optionsTab then known = true end end
	if not known then optionsTab = tabs[1][1] end

	local winW, winH = 1180, 720
	local sideW = 210
	local cardX, cardY = sideW + 40, 20
	local cardW, cardH = winW - cardX - 20, winH - 40

	UiPush()
		UiFont("font/regular.ttf", 26)

		UiColorFilter(1,1,1,scale)
		UiTranslate(UiCenter(), UiMiddle())
		UiAlign("center middle")
		UiScale(1, scale)
		UiWindow(winW, winH)
		UiAlign("top left")

		if not UiIsMouseInRect(winW, winH) and UiIsMousePressed() then
			UiSound("common/options-off.ogg")
			open = false
		end

		UiColor(.0, .0, .0, 0.75)
		UiImageBox("common/box-solid-shadow-50.png", winW, winH, -50, -50)

		-- Sidebar: one row per tab, the open one on a lighter pill.
		UiPush()
			UiTranslate(20, 20)
			UiColor(0, 0, 0, 0.35)
			UiImageBox("common/box-solid-10.png", sideW, winH - 40, 10, 10)
			UiPush()
				UiTranslate(sideW / 2, 40)
				UiAlign("center middle")
				UiFont("font/bold.ttf", 20)
				UiColor(1, 0.78, 0.32, 0.9)
				UiText("OPTIONS")
			UiPop()
			UiTranslate(sideW / 2, 100)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 26)
			UiButtonImageBox("common/box-solid-10.png", 10, 10, 1, 1, 1, 0)
			local oldTab = optionsTab
			for i = 1, #tabs do
				local id, label = tabs[i][1], tabs[i][2]
				if id == optionsTab then
					UiPush()
						UiColor(1, 1, 1, 0.14)
						UiImageBox("common/box-solid-10.png", sideW - 30, 50, 10, 10)
						UiTranslate(-(sideW - 30) / 2 + 2, 0)
						UiColor(1, 0.78, 0.32)
						UiRect(4, 26)
					UiPop()
					UiColor(1, 1, 1)
				else
					UiColor(0.72, 0.72, 0.72)
				end
				if UiTextButton(label, sideW - 30, 50) then optionsTab = id end
				UiTranslate(0, 58)
			end
			if optionsTab ~= oldTab then
				UiSound("common/click.ogg")
				gOptFocus, gOptDrag = nil, nil
			end
			UiPush()
				UiTranslate(0, winH - 170 - 58 * #tabs)
				UiFont("font/regular.ttf", 18)
				UiColor(1, 1, 1, 0.4)
				UiText("Saved automatically")
			UiPop()
		UiPop()

		-- The card the open tab draws on.
		UiPush()
			UiTranslate(cardX, cardY)
			UiColor(0, 0, 0, 0.3)
			UiImageBox("common/box-solid-10.png", cardW, cardH, 10, 10)
		UiPop()
		UiColor(1,1,1)

		-- Ours: the machine check. Started here rather than at launch, so a
		-- first run is not held up by it and a player who never opens this tab
		-- never pays for it. It re-offers itself when the machine changes -
		-- another GPU, another driver, another amount of RAM.
		if optionsTab == "gfx" and GetInt("game.perf.detectneeded") == 1
		   and not gPerfDetectAsked then
			gPerfDetectAsked = true
			Command("game.autodetect", "start")
		end
		if optionsAutoDetect(winW, winH) then
			UiPop()
			UiModalEnd()
			return open
		end

		optionsSettings(optionsTab, cardX, cardY, cardW, cardH, {mobile = mobile, allowDisplayChanges = allowDisplayChanges,
			hasDisplayModes = hasDisplayModes, displayMode = displayMode})

		UiPush()
			UiTranslate(UiCenter(), UiHeight()-50)
			UiAlign("center middle")
			if applyResolution then
				UiTranslate(0,-40)
				UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.9)
				if UiTextButton("Apply display settings", 300, 40) then
					Command("game.applydisplay")
				end
			end
		UiPop()
	UiPop()

	UiModalEnd()
	
	villageColorSync()
	return open
end

function clamp(value, mi, ma)
	if value < mi then value = mi end
	if value > ma then value = ma end
	return value
end