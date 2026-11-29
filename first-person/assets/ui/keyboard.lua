-- On-screen keyboard: the game has no text box, so names, join codes and chat
-- are typed with these keys. Included by ui/menu.lua and ui/hud.lua.
--
--   kbOpen(title, text, maxLength, kind)   kind "text", "chat", "code" or "address"
--   local r = kbDraw()                     each frame, from the screen root; "done", "cancel" or nil
--   gKb.text                               the typed text
--   kbCopy(text) / kbPaste()               clipboard, when the game build has it
--
-- Keys react to every finger the moment it touches (FpUiTouches from the
-- first-person shim), not to the engine's single UI pointer: with that, a key
-- under the movement stick or the jump button, or pressed while another finger
-- was still down, did nothing.

gKb = { open = false, text = "", max = 20, caps = false, title = "", kind = "text", t = 0, flash = "", flashT = 0 }

local kbTaps, kbHeld = {}, {}

function kbOpen(title, text, maxLength, kind)
	gKb.open = true
	gKb.title = title
	gKb.text = text or ""
	gKb.max = maxLength or 20
	gKb.kind = kind or "text"
	gKb.caps = false
	gKb.flash = ""
	-- Forget the touch that opened us.
	if FpUiTouches ~= nil then FpUiTouches() end
end

function kbHasClipboard()
	return FpClipboardSet ~= nil and FpClipboardGet ~= nil
end

function kbCopy(text)
	return kbHasClipboard() and FpClipboardSet(text) == true
end

-- Clipboard text on one line, or nil.
function kbPaste()
	if not kbHasClipboard() then return nil end
	local s = FpClipboardGet()
	if s == nil then return nil end
	s = string.gsub(s, "[%c]+", " ")
	s = string.gsub(s, "^%s+", "")
	s = string.gsub(s, "%s+$", "")
	if s == "" then return nil end
	return s
end

local function kbFlash(text)
	gKb.flash = text
	gKb.flashT = 1.5
end

local function kbType(c)
	if string.len(gKb.text) < gKb.max then gKb.text = gKb.text .. c end
end

-- Index of the first touch in the rectangle, or nil.
local function inside(list, x, y, w, h)
	for i = 1, #list do
		local p = list[i]
		if p.x >= x and p.x < x + w and p.y >= y and p.y < y + h then return i end
	end
	return nil
end

-- A key at absolute (x, y); the current UI position must be the same place.
-- pad widens the touch area into the gaps so no tap lands between keys.
-- Returns the index of the tap that hit it (taps are applied in that order), or nil.
local function kbKey(label, x, y, w, h, pad)
	local native = FpUiTouches ~= nil
	local held = native and inside(kbHeld, x - pad, y - pad, w + 2 * pad, h + 2 * pad) ~= nil
	local hit
	UiPush()
		if held then UiColor(0.55, 0.55, 0.55, 0.95) else UiColor(0.25, 0.25, 0.25, 0.9) end
		UiImageBox("common/box-solid-6.png", w, h, 6, 6)
		UiColor(1, 1, 1)
		if native then
			UiPush()
				UiTranslate(w / 2, h / 2)
				UiAlign("center middle")
				UiText(label)
			UiPop()
			hit = inside(kbTaps, x - pad, y - pad, w + 2 * pad, h + 2 * pad)
		else
			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
			hit = UiTextButton(label, w, h) and 0 or nil
		end
	UiPop()
	return hit
end

function kbDraw()
	if not gKb.open then return nil end
	local dt = GetTimeStep()
	gKb.t = gKb.t + dt
	gKb.flashT = math.max(0, gKb.flashT - dt)
	if FpUiTouches ~= nil then kbTaps, kbHeld = FpUiTouches() end
	local result = nil
	-- Keys hit this frame, applied in the order the fingers came down.
	local hits = {}
	local function onHit(i, f) if i ~= nil then hits[#hits + 1] = { i = i, f = f, n = #hits } end end
	local W, H = UiWidth(), UiHeight()
	local code = gKb.kind == "code"
	local rows
	if code then
		rows = { "1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM-" }
	elseif gKb.kind == "username" then
		rows = { "1234567890", "qwertyuiop", "asdfghjkl_", "zxcvbnm" }  -- usernames: letters, digits, _
	elseif gKb.kind == "address" then
		rows = { "1234567890", "qwertyuiop", "asdfghjkl:", "zxcvbnm.-" }
	else
		rows = { "1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm,.?" }
	end
	local keys
	if code then
		keys = { { "Delete", 2 }, { "Paste", 2 }, { "Cancel", 2 }, { "Done", 2 } }
	else
		keys = { { "Shift", 1.5 }, { "Space", 3 }, { "Delete", 1.5 }, { "Paste", 1.5 }, { "Copy", 1.5 }, { "Cancel", 1.5 }, { "Done", 1.5 } }
	end
	if not kbHasClipboard() then
		local kept = {}
		for i = 1, #keys do
			if keys[i][1] ~= "Paste" and keys[i][1] ~= "Copy" then kept[#kept + 1] = keys[i] end
		end
		keys = kept
	end
	local units = 10
	local bottom = 0
	for i = 1, #keys do bottom = bottom + keys[i][2] end
	units = math.max(units, bottom)
	local gap = 8
	local pad = gap / 2
	local kw = math.floor(math.min(120, (W - 60) / units - gap))
	local kh = math.floor(math.min(78, H * 0.085))
	local panelH = (#rows + 1) * (kh + gap) + 110
	local top = H - panelH
	UiPush()
		UiTranslate(0, top)
		UiColor(0, 0, 0, 0.88)
		UiRect(W, panelH)
		UiPush()
			UiTranslate(W / 2, 14)
			UiAlign("center top")
			UiFont("font/regular.ttf", 24)
			UiColor(0.75, 0.75, 0.75)
			local title = gKb.title
			if gKb.flashT > 0 then title = gKb.flash end
			UiText(title)
			UiTranslate(0, 34)
			UiFont("font/bold.ttf", 34)
			UiColor(1, 1, 1)
			local cursor = (math.floor(gKb.t * 2) % 2 == 0) and "_" or " "
			UiText(gKb.text .. cursor)
		UiPop()
		local y = top + 100
		UiTranslate(0, 100)
		UiFont("font/bold.ttf", 30)
		UiAlign("top left")
		for r = 1, #rows do
			local row = rows[r]
			local n = string.len(row)
			local x = (W - (n * (kw + gap) - gap)) / 2
			UiPush()
				UiTranslate(x, 0)
				for i = 1, n do
					local c = string.sub(row, i, i)
					local shown = c
					if gKb.caps then shown = string.upper(c) end
					onHit(kbKey(shown, x, y, kw, kh, pad), function() kbType(shown) end)
					UiTranslate(kw + gap, 0)
					x = x + kw + gap
				end
			UiPop()
			UiTranslate(0, kh + gap)
			y = y + kh + gap
		end
		-- Bottom row.
		UiFont("font/regular.ttf", 26)
		local total = 0
		for i = 1, #keys do total = total + keys[i][2] * (kw + gap) end
		local x = (W - total + gap) / 2
		UiTranslate(x, 0)
		for i = 1, #keys do
			local label, u = keys[i][1], keys[i][2]
			local w = u * (kw + gap) - gap
			local shown = label
			if label == "Shift" and gKb.caps then shown = "SHIFT" end
			if label == "Done" and gKb.kind == "chat" then shown = "Send" end
			onHit(kbKey(shown, x, y, w, kh, pad), function()
				if label == "Shift" then gKb.caps = not gKb.caps
				elseif label == "Space" then kbType(" ")
				elseif label == "Delete" then gKb.text = string.sub(gKb.text, 1, -2)
				elseif label == "Paste" then
					local s = kbPaste()
					if s == nil then
						kbFlash("The clipboard is empty")
					else
						if code then s = string.upper(s) end
						gKb.text = string.sub(gKb.text .. s, 1, gKb.max)
					end
				elseif label == "Copy" then
					if gKb.text ~= "" and kbCopy(gKb.text) then kbFlash("Copied") end
				elseif label == "Cancel" then result = "cancel"
				elseif label == "Done" then result = "done" end
			end)
			UiTranslate(w + gap, 0)
			x = x + w + gap
		end
	UiPop()
	table.sort(hits, function(a, b) if a.i ~= b.i then return a.i < b.i end return a.n < b.n end)
	for k = 1, #hits do
		if result == nil then hits[k].f() end
	end
	if result then gKb.open = false end
	return result
end
