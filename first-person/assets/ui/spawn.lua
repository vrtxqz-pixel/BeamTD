-- Ours: the Spawn panel, opened from the pause menu (like PC Teardown's): pick a
-- source (the level's own vehicles and objects, or an installed mod), a category
-- and an item, then Spawn puts it in front of the player. Included by hud.lua.
--
-- The native side (fp_shim.cpp) lists what can be spawned:
--   FpSpawnCatalog() -> { {key, name, category, source, mod}, ... }, room, message
--   FpSpawnItem(key) -> true when it will appear in front of the player
--   FpCarDamage() -> the soft-body cars' damage setting; FpSetCarDamage(setting) (saved, applied at once)
-- Without the shim (FpSpawnCatalog nil) the pause menu shows no Spawn button.

gSpawn = gSpawn or { open = false, source = "All", category = "", item = "", search = "",
	scroll = {0, 0, 0}, drag = nil, searching = false, catalog = nil, room = 0, msg = "" }

local SPAWN_ROW = 46

-- How easily the soft-body cars crumple (native/softbody.h kDamage*): the share of BeamNG's beamDeform a
-- beam holds once it has given. Low keeps BeamNG's beam strengths.
SPAWN_DAMAGE = { {"Low", 1.0}, {"Normal", 0.4}, {"High", 0.2} }
SPAWN_DAMAGE_W = 3 * 112 + 2 * 8

function spawnIsSoftBody(it)
	return it ~= nil and string.sub(it.key or "", 1, 3) == "sb:"
end

-- The Damage pills at the right of the details box (a soft-body car selected).
local function damagePills()
	if FpCarDamage == nil or FpSetCarDamage == nil then return end
	local cur = FpCarDamage()
	UiPush()
		UiAlign("top left")
		UiFont("font/regular.ttf", 22)
		UiColor(1, 1, 1, 0.75)
		UiText("Damage")
		UiTranslate(0, 34)
		for i, d in ipairs(SPAWN_DAMAGE) do
			if optPill("spawndmg" .. i, d[1], 112, 44, math.abs(cur - d[2]) < 0.01) then
				FpSetCarDamage(d[2])
			end
			UiTranslate(120, 0)
		end
	UiPop()
end

local function lower(s) return string.lower(s or "") end

-- The sources in display order: All, Built-in, then the mods by name.
function spawnSources(catalog)
	local out, seen, mods = {"All"}, {}, {}
	local builtin = false
	for _, it in ipairs(catalog) do
		if not it.mod then builtin = true
		elseif not seen[it.source] then seen[it.source] = true mods[#mods + 1] = it.source end
	end
	if builtin then out[#out + 1] = "Built-in" end
	table.sort(mods, function(a, b) return lower(a) < lower(b) end)
	for _, m in ipairs(mods) do out[#out + 1] = m end
	return out
end

local function inSource(it, src)
	if src == "All" or src == "" then return true end
	if src == "Built-in" then return not it.mod end
	return it.source == src
end

local function matches(it, search)
	if search == nil or search == "" then return true end
	local s = lower(search)
	return string.find(lower(it.name), s, 1, true) ~= nil or string.find(lower(it.category), s, 1, true) ~= nil
		or string.find(lower(it.source), s, 1, true) ~= nil
end

-- Every category in the catalog (sorted), each with whether the current source and
-- search leave anything in it; then the items of the chosen category (all of them
-- when none is chosen), sorted by name.
function spawnFilter(catalog, src, cat, search)
	local cats, have = {}, {}
	for _, it in ipairs(catalog) do
		if have[it.category] == nil then have[it.category] = false cats[#cats + 1] = it.category end
		if inSource(it, src) and matches(it, search) then have[it.category] = true end
	end
	table.sort(cats, function(a, b) return lower(a) < lower(b) end)
	local catList = {}
	for _, c in ipairs(cats) do catList[#catList + 1] = {name = c, live = have[c]} end
	local items = {}
	for _, it in ipairs(catalog) do
		if inSource(it, src) and matches(it, search) and (cat == "" or it.category == cat) then items[#items + 1] = it end
	end
	table.sort(items, function(a, b)
		if lower(a.name) ~= lower(b.name) then return lower(a.name) < lower(b.name) end
		return a.key < b.key
	end)
	return catList, items
end

function spawnOpen()
	gSpawn.open = true
	gSpawn.catalog = nil
	gSpawn.drag = nil
	gSpawn.scroll = {0, 0, 0}
	if FpUiTouches ~= nil then FpUiTouches() end
end

local function refresh()
	if FpSpawnCatalog == nil then gSpawn.catalog = {} return end
	local list, room, msg = FpSpawnCatalog()
	gSpawn.catalog = list or {}
	gSpawn.room = room or 0
	gSpawn.msg = msg or ""
end

-- One list column: rows of {label, state, id}; state "on" (selected), "live",
-- "dim" (nothing there for the current filter), "head" (a group heading).
-- Dragging scrolls it; a tap without a drag picks a row. Returns the id tapped.
-- The row is the one under the finger when it went down: on phones the engine
-- forgets the pointer's position in the frame the finger lifts.
local function column(n, title, rows, w, h)
	local picked = nil
	UiPush()
		UiFont("font/regular.ttf", 24)
		UiColor(1, 1, 1, 0.75)
		UiAlign("top left")
		UiText(title)
		UiTranslate(0, 36)
		UiColor(1, 1, 1, 0.07)
		UiImageBox("common/box-solid-6.png", w, h, 6, 6)
		local total = #rows * SPAWN_ROW
		local maxScroll = math.max(0, total - (h - 16))
		local mx, my = UiGetMousePos()
		local inside = UiIsMouseInRect(w, h)
		if UiIsMousePressed() and inside then
			local row = math.floor((my - 8 + gSpawn.scroll[n]) / SPAWN_ROW) + 1
			gSpawn.drag = {n = n, y = my, s = gSpawn.scroll[n], moved = false, row = row}
		end
		local d = gSpawn.drag
		if d ~= nil and d.n == n then
			if UiIsMouseDown() then
				if math.abs(my - d.y) > 12 then d.moved = true end
				if d.moved then gSpawn.scroll[n] = d.s - (my - d.y) end
			else
				local r = rows[d.row]
				if not d.moved and r ~= nil and r[2] ~= "head" then picked = r[3] end
				gSpawn.drag = nil
			end
		end
		gSpawn.scroll[n] = math.max(0, math.min(maxScroll, gSpawn.scroll[n]))
		UiWindow(w, h, true)
		UiTranslate(14, 8 - gSpawn.scroll[n])
		for i, r in ipairs(rows) do
			local y = (i - 1) * SPAWN_ROW
			if y + SPAWN_ROW >= gSpawn.scroll[n] and y <= gSpawn.scroll[n] + h then
				UiPush()
					UiTranslate(0, y)
					if r[2] == "on" then
						UiColor(1, 1, 1, 0.12)
						UiPush() UiTranslate(-8, 2) UiRect(w - 12, SPAWN_ROW - 4) UiPop()
						UiColor(1, 0.92, 0.35)
					elseif r[2] == "head" then UiColor(1, 1, 1, 0.9)
					elseif r[2] == "dim" then UiColor(1, 1, 1, 0.35)
					else UiColor(1, 1, 1, 0.9) end
					UiFont(r[2] == "head" and "font/bold.ttf" or "font/regular.ttf", 24)
					UiTranslate(r[4] or 0, SPAWN_ROW / 2)
					UiAlign("left middle")
					UiText(textFit(r[1], w - 40 - (r[4] or 0)))
				UiPop()
			end
		end
		if maxScroll > 0 then
			UiTranslate(w - 22, gSpawn.scroll[n])
			local bar = math.max(40, (h - 16) * (h - 16) / total)
			UiColor(1, 1, 1, 0.25)
			UiTranslate(0, (h - 16 - bar) * gSpawn.scroll[n] / maxScroll)
			UiRect(5, bar)
		end
	UiPop()
	return picked
end

local function button(label, w, h, enabled)
	UiPush()
		UiFont("font/regular.ttf", 26)
		if enabled then
			UiColor(1, 1, 1)
			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
		else
			UiColor(1, 1, 1, 0.35)
			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.25)
		end
		local hit = UiTextButton(label, w, h)
	UiPop()
	return hit and enabled
end

-- Draws the panel over the pause menu. Returns "spawned" when an item was spawned
-- (the caller unpauses), "closed" when Exit was pressed, else nil.
function spawnPanel()
	if not gSpawn.open then return nil end
	if gSpawn.catalog == nil then refresh() end
	if gSpawn.searching then
		local r = kbDraw()
		if r ~= nil then
			if r == "done" then gSpawn.search = gKb.text gSpawn.scroll = {0, 0, 0} end
			gSpawn.searching = false
		end
		return nil
	end
	local result = nil
	local W, H = UiWidth(), UiHeight()
	local pw, ph = math.min(1500, W - 80), math.min(960, H - 40)
	UiPush()
		UiColor(0, 0, 0, 0.5)
		UiRect(W, H)
		UiTranslate((W - pw) / 2, (H - ph) / 2)
		UiColor(0.12, 0.12, 0.12, 0.92)
		UiImageBox("common/box-solid-10.png", pw, ph, 10, 10)
		UiWindow(pw, ph)
		UiAlign("top left")
		-- Title and search box
		UiPush()
			UiTranslate(pw / 2, 26)
			UiAlign("center top")
			UiFont("font/bold.ttf", 34)
			UiColor(1, 1, 1)
			UiText("SPAWN")
		UiPop()
		UiPush()
			local sw = 520
			UiTranslate((pw - sw) / 2, 78)
			UiColor(1, 1, 1, 0.08)
			UiImageBox("common/box-solid-6.png", sw, 48, 6, 6)
			UiColor(1, 1, 1, 0.6)
			UiImageBox("common/box-outline-6.png", sw, 48, 6, 6)
			UiTranslate(14, 24)
			UiAlign("left middle")
			UiFont("font/regular.ttf", 24)
			if gSpawn.search ~= "" then UiColor(1, 1, 1) UiText(textFit(gSpawn.search, sw - 110))
			else UiColor(1, 1, 1, 0.4) UiText("Search") end
		UiPop()
		UiPush()
			UiTranslate((pw - 520) / 2, 78)
			if UiIsMousePressed() and UiIsMouseInRect(520 - 90, 48) then
				gSpawn.searching = true
				kbOpen("Search", gSpawn.search, 30, "text")
			end
			if gSpawn.search ~= "" then
				UiTranslate(520 - 84, 4)
				UiColor(1, 1, 1, 0.8)
				if button("Clear", 80, 40, true) then gSpawn.search = "" gSpawn.scroll = {0, 0, 0} end
			end
		UiPop()

		local cat = gSpawn.catalog
		local sources = spawnSources(cat)
		local found = false
		for _, s in ipairs(sources) do if s == gSpawn.source then found = true end end
		if not found then gSpawn.source = "All" end
		local cats, items = spawnFilter(cat, gSpawn.source, gSpawn.category, gSpawn.search)
		local sel = nil
		for _, it in ipairs(items) do if it.key == gSpawn.item then sel = it end end

		local top, colH = 150, ph - 150 - 250
		local gap = 24
		local cw = (pw - 60 - 2 * gap) / 3
		UiTranslate(30, top)
		-- Source
		local rows = {}
		local modsHead = false
		for _, s in ipairs(sources) do
			local isMod = s ~= "All" and s ~= "Built-in"
			if isMod and not modsHead then rows[#rows + 1] = {"Mods", "head", nil} modsHead = true end
			rows[#rows + 1] = {s, s == gSpawn.source and "on" or "live", s, isMod and 12 or 0}
		end
		local p = column(1, "Source", rows, cw, colH)
		if p ~= nil then
			UiSound("common/click.ogg")
			gSpawn.source = p
			gSpawn.scroll[2], gSpawn.scroll[3] = 0, 0
		end
		-- Category: a second tap on the chosen one shows every category again
		UiTranslate(cw + gap, 0)
		rows = {}
		for _, c in ipairs(cats) do
			rows[#rows + 1] = {c.name, c.name == gSpawn.category and "on" or (c.live and "live" or "dim"), c.name}
		end
		p = column(2, "Category", rows, cw, colH)
		if p ~= nil then
			UiSound("common/click.ogg")
			gSpawn.category = (p == gSpawn.category) and "" or p
			gSpawn.scroll[3] = 0
		end
		-- Item
		UiTranslate(cw + gap, 0)
		rows = {}
		for _, it in ipairs(items) do rows[#rows + 1] = {it.name, it.key == gSpawn.item and "on" or "live", it.key} end
		p = column(3, "Item", rows, cw, colH)
		if p ~= nil then
			UiSound("common/click.ogg")
			gSpawn.item = p
			for _, it in ipairs(items) do if it.key == p then sel = it end end
		end
		UiTranslate(-2 * (cw + gap), colH + 36 + 18)
		-- Details
		local dw = pw - 60
		UiPush()
			UiColor(1, 1, 1, 0.07)
			UiImageBox("common/box-solid-6.png", dw, 110, 6, 6)
			UiTranslate(16, 14)
			UiAlign("top left")
			if sel ~= nil then
				local tw = dw - 32
				if spawnIsSoftBody(sel) and FpCarDamage ~= nil then
					tw = dw - 32 - SPAWN_DAMAGE_W - 24
					UiPush()
						UiTranslate(dw - 32 - SPAWN_DAMAGE_W, 0)
						damagePills()
					UiPop()
				end
				UiFont("font/regular.ttf", 30)
				UiColor(1, 1, 1)
				UiText(textFit(sel.name, tw))
				UiTranslate(0, 42)
				UiFont("font/regular.ttf", 22)
				UiColor(1, 1, 1, 0.75)
				UiText(textFit((sel.mod and ("Mod: " .. sel.source) or "Built-in: this level") .. "    Category: " .. sel.category, tw))
			elseif #cat == 0 then
				UiFont("font/regular.ttf", 24)
				UiColor(1, 1, 1, 0.6)
				UiText("Nothing to spawn here yet. Install a mod with spawnable items in Play > Mods.")
			else
				UiFont("font/regular.ttf", 24)
				UiColor(1, 1, 1, 0.6)
				UiText("Pick an item.")
			end
		UiPop()
		-- Message and buttons
		UiTranslate(0, 126)
		UiPush()
			UiFont("font/regular.ttf", 22)
			UiAlign("left middle")
			UiTranslate(0, 30)
			local msg = FpSpawnCatalog ~= nil and select(3, FpSpawnCatalog()) or ""
			if msg ~= nil and msg ~= "" then UiColor(1, 0.45, 0.35) UiText(msg) end
		UiPop()
		UiPush()
			UiTranslate(dw - 2 * 200 - 20, 6)
			UiAlign("top left")
			if button("Spawn", 200, 52, sel ~= nil) then
				UiSound("common/click.ogg")
				if FpSpawnItem ~= nil and FpSpawnItem(sel.key) then
					gSpawn.open = false
					result = "spawned"
				end
			end
			UiTranslate(220, 0)
			if button("Exit", 200, 52, true) then
				UiSound("common/click.ogg")
				gSpawn.open = false
				result = "closed"
			end
		UiPop()
	UiPop()
	return result
end
