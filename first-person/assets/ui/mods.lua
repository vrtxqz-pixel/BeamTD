-- Mods (docs/TDMOD-FORMAT.md): installing .tdmod files and Workshop map ZIPs from the
-- Android picker, switching them on and off, and the map mods the Play
-- tab lists. Logic only; menu.lua draws it (hubModsTab). Mods themselves run no
-- Lua: the native side (native/mods.h) checks and unpacks them.

gMods = gMods or {}            -- installed mods (FpMods)
gModsNotice = gModsNotice or nil   -- {text, bad, until}
gModsPicking = gModsPicking or false
gModsProgress = gModsProgress or nil   -- {title, stage, done, total, bytes, cancelling}: copy or build running
gModsReport = gModsReport or nil       -- {id, name, lines, page}: a build report on screen
gModsLevels = gModsLevels or nil       -- {file, items = {{scene, layers}, ...}}: a Workshop ZIP waits for its level
-- The player's own PC game data (FpDataInfo): ZIPs of its vox, brush and prefab folders, kept
-- on this phone for the BUILT-IN/ files maps use; never part of a mod or sent anywhere.
gModsData = gModsData or {n = 0, bytes = 0, text = ""}
gModsPickFor = gModsPickFor or "mod"   -- what the picker's file is for: "mod" or "data"
gModsDataJob = gModsDataJob or false   -- FpDataAdd is checking a file

local function modsRoot()
	local log = GetString("game.logpath") or ""
	local root = string.match(log, "^(.*)/[^/]+$")
	-- tools/package_apk.py puts the installed package in place of the original one.
	if not root or root == "" then root = "/data/data/com.reteardown.xaview/files" end
	return root
end

local function modsRead(path, limit)
	local f = io.open(path, "rb")
	if not f then return nil end
	local s = f:read(limit or "*a")
	f:close()
	return s
end

function modsSay(text, bad)
	gModsNotice = {text = text, bad = bad and true or false, t = 6}
end

function modsDataRefresh()
	if not FpDataInfo then return end
	local n, bytes, text = FpDataInfo()
	gModsData = {n = n or 0, bytes = bytes or 0, text = text or ""}
end

function modsRefresh()
	gMods = FpMods and FpMods() or {}
	modsDataRefresh()
end

-- The sidebar's two lines: how to add the data, or what is added
-- ("1 file, 42.3 MB, this phone only", "608 .vox, 190 brushes, 0 prefabs").
function modsDataText()
	local d = gModsData
	if (d.n or 0) <= 0 then return "Zip data/vox, brush and prefab from", "the PC game's folder. Stays here." end
	return d.n .. (d.n == 1 and " file, " or " files, ") .. modsSizeText(d.bytes) .. ", this phone only", d.text
end

function modsPickData()
	modsPick("data")
end

function modsDataClear()
	if FpDataClear and FpDataClear() then
		modsDataRefresh()
		modsSay("PC game data removed. Maps keep its pieces until you install them again.")
	else
		modsSay("Wait for the current install to finish.", true)
	end
end

function modsFind(id)
	for i = 1, #gMods do if gMods[i].id == id then return gMods[i] end end
	return nil
end

-- Enabled map mods as Play tab entries (gMaps fields plus mod, mission, snow).
gModKinds = { village = true, city = true, test = true, lab = true }
function modsPlayMaps()
	local out = {}
	for i = 1, #gMods do
		local m = gMods[i]
		if m.enabled and m.type == "map" then
			local tags = { "Mod" }
			for _, t in ipairs(m.tags or {}) do if #tags < 3 then tags[#tags + 1] = t end end
			if (m.snow or 0) > 0 and #tags < 4 then
				local has = false
				for _, t in ipairs(tags) do has = has or t == "Snow" end
				if not has then tags[#tags + 1] = "Snow" end
			end
			out[#out + 1] = { id = "mod:" .. m.id, title = m.name, name = m.name, mod = true,
				kind = gModKinds[m.category] and m.category or "mods",
				desc = (m.desc ~= "" and string.gsub(m.desc, "\n", " ") or ("By " .. m.author)),
				tags = tags, mission = m.mission, snow = m.snow or 0, modId = m.id }
		end
	end
	return out
end

-- Starts a map: a map mod brings its weather, every other map clears it.
function modsStartMap(m, freecam)
	if FpModWeather then FpModWeather(m.mod and m.snow or 0, m.mod and m.modId or nil) end
	Command("game.freecam", freecam)
	Command("game.startmission", m.mod and m.mission or m.id)
end

-- The Android picker (the same bridge the old map importer used): a request
-- file, then a status file; the chosen file is copied to map_picker_input.bin
-- (map_picker.progress: "<bytes copied> <total or -1>", map_picker.cancel stops it).
-- A .tdmod is installed; a Workshop map ZIP is built on the phone first.
function modsBusy()
	local job = FpModJob and FpModJob() or "idle"
	return gModsPicking or job == "installing" or job == "building" or job == "choosing"
end

-- kind: "data" for the player's PC game data, else a map or mod. True when the picker opened.
function modsPick(kind)
	if gModsPicking then return end
	local job = FpModJob and FpModJob() or "idle"
	if job == "installing" or job == "building" or job == "choosing" then modsSay("Wait for the current install to finish.", true) return end
	local root = modsRoot()
	if not modsRead(root .. "/map_picker.available", 120) then
		modsSay("The Android file picker is not ready. Fully close and reopen the game.", true)
		return
	end
	os.remove(root .. "/map_picker.status")
	os.remove(root .. "/map_picker.progress")
	os.remove(root .. "/map_picker.cancel")
	local temp = root .. "/map_picker.request.tmp"
	local f = io.open(temp, "wb")
	if not f then modsSay("Cannot open the file picker.", true) return end
	local ok = f:write("pick")
	local closed = f:close()
	if not ok or not closed or not os.rename(temp, root .. "/map_picker.request") then
		modsSay("Cannot open the file picker.", true)
		return
	end
	gModsPicking = true
	gModsPickFor = kind == "data" and "data" or "mod"  -- set only once it opens: a pick in flight keeps its kind
	if gModsPickFor == "data" then modsSay("Choose a ZIP of the PC game's data folders (vox, brush, prefab)...")
	else modsSay("Choose a Workshop map ZIP or a .tdmod file...") end
	return true
end

-- Stops the picker's copy or the map build.
function modsCancel()
	if gModsPicking then
		local f = io.open(modsRoot() .. "/map_picker.cancel", "wb")
		if f then f:write("1") f:close() end
	elseif FpModCancel then
		FpModCancel()
	end
	if gModsProgress then gModsProgress.cancelling = true end
end

local function modsPollPicker()
	if not gModsPicking then return end
	local root = modsRoot()
	local status = modsRead(root .. "/map_picker.status", 1024)
	if not status then return end
	if status == "copying" then
		local p = modsRead(root .. "/map_picker.progress", 64) or ""
		local done, total = string.match(p, "^(%d+) (%-?%d+)")
		local was = gModsProgress
		gModsProgress = {title = "Copying the file", stage = "Copying", done = tonumber(done) or 0, total = tonumber(total) or -1,
			bytes = true, cancelling = was and was.cancelling}
		return
	end
	gModsProgress = nil
	os.remove(root .. "/map_picker.progress")
	if string.sub(status, 1, 6) == "ready\n" then
		os.remove(root .. "/map_picker.status")
		gModsPicking = false
		gModsFile = string.sub(status, 7, 80)
		if gModsPickFor == "data" then
			gModsPickFor = "mod"
			if FpDataAdd and FpDataAdd(gModsFile) then
				gModsDataJob = true
				modsSay("Checking your PC game data...")
			else
				modsSay("Could not add the PC game data.", true)
			end
		elseif FpModInstall and FpModInstall("picker") then modsSay("Checking the file...")
		else modsSay("Could not start installing.", true) end
	elseif status == "cancelled" then
		os.remove(root .. "/map_picker.status")
		gModsPicking = false
		modsSay("No file chosen.")
	elseif string.sub(status, 1, 6) == "error\n" then
		os.remove(root .. "/map_picker.status")
		os.remove(root .. "/map_picker.cancel")
		gModsPicking = false
		local why = string.gsub(string.sub(status, 7, 160), "^java%.[%w%.]*Exception: ", "")
		if why == "Cancelled" then modsSay("Copy cancelled.") else modsSay("File picker: " .. why, true) end
	end
end

local function modsPollJob()
	if not FpModJob then return end
	local state, msg, id, name, _, _, _, stage, done, all = FpModJob()
	if state ~= "building" and not gModsPicking then gModsProgress = nil end
	if state ~= "choosing" then gModsLevels, gModsLevelsAnswered = nil, false end
	if state == "installing" then
		gModsNotice = {text = gModsDataJob and "Checking and adding your PC game data..." or "Checking and installing the mod...", bad = false, t = 1}
	elseif state == "building" then
		local was = gModsProgress
		gModsProgress = {title = "Building " .. (gModsFile and gModsFile ~= "" and gModsFile or "the map"), stage = stage or "",
			done = done or 0, total = all or 0, bytes = stage == "Checking the file", cancelling = was and was.cancelling}
		gModsNotice = nil
	elseif state == "choosing" then
		if not gModsLevels and not gModsLevelsAnswered then gModsLevels = {file = gModsFile, items = FpModLevels and FpModLevels() or {}} end
		gModsNotice = nil
	elseif state == "done" then
		FpModJobClear()
		modsRefresh()
		if msg == "data" then
			gModsDataJob = false
			modsSay("PC game data added (" .. (name or "") .. "). Install a map again to build it with these files.")
		elseif msg == "built" then
			modsSay(name .. " is built and installed. Find it in Play.")
			modsShowReport(id)
		elseif msg == "cached" then
			modsSay(name .. " was built before: installed again. Find it in Play.")
		else
			modsSay(name .. " is installed. Find it in Play.")
		end
	elseif state == "failed" then
		FpModJobClear()
		if gModsDataJob then
			gModsDataJob = false
			modsSay("PC game data not added: " .. msg, true)
		elseif msg == "cancelled" then modsSay("Build cancelled.") else modsSay("Not installed: " .. msg, true) end
	end
end

-- A Workshop ZIP that can start more than one level (on PC its menu picks one; its Lua does
-- not run here): the player picks which to build (FpModLevels, FpModChoose; the first is
-- the default).
function modsLevelLabel(l)
	if (l.layers or "") ~= "" then return l.layers .. "  (" .. l.scene .. ")" end
	return l.scene
end

function modsChooseLevel(i)
	if FpModChoose and FpModChoose(i) then gModsLevels, gModsLevelsAnswered = nil, true end
end

-- 0..1 for the progress bar, or nil when the total is unknown.
function modsProgressFraction(p)
	if not p or (p.total or 0) <= 0 then return nil end
	return math.max(0, math.min(1, (p.done or 0) / p.total))
end

function modsProgressText(p)
	if not p then return "" end
	if p.cancelling then return "Cancelling..." end
	if p.bytes then
		local s = string.format("%.0f MB", (p.done or 0) / 1048576)
		if (p.total or 0) > 0 then s = s .. " of " .. string.format("%.0f MB", p.total / 1048576) end
		return p.stage .. "  " .. s
	end
	if (p.total or 0) > 0 then return p.stage .. "  " .. math.floor(100 * modsProgressFraction(p) + 0.5) .. " %" end
	return p.stage
end

-- The build report of a map built from a Workshop ZIP, as lines (gModsReport).
function modsShowReport(id)
	local text = FpModReport and FpModReport(id) or nil
	if not text then gModsReport = nil return end
	local lines = {}
	for line in string.gmatch(text, "[^\n]+") do lines[#lines + 1] = line end
	local m = modsFind(id)
	gModsReport = {id = id, name = m and m.name or id, lines = lines, page = 1}
end

-- Every frame while the menu is up.
function modsTick(dt)
	gModsClock = (gModsClock or 0) + (dt or 0)
	modsPollPicker()
	modsPollJob()
	if gModsNotice and gModsNotice.t then
		gModsNotice.t = gModsNotice.t - (dt or 0)
		if gModsNotice.t <= 0 then gModsNotice = nil end
	end
end

function modsToggle(id)
	local m = modsFind(id)
	if not m or not FpModSetEnabled then return end
	if FpModSetEnabled(id, not m.enabled) then modsRefresh() end
end

function modsDelete(id)
	local m = modsFind(id)
	if m and FpModDelete and FpModDelete(id) then
		modsRefresh()
		modsSay(m.name .. " was deleted.")
	end
end

function modsSizeText(bytes)
	if (bytes or 0) >= 1048576 then return string.format("%.1f MB", bytes / 1048576) end
	return string.format("%d KB", math.max(1, math.floor((bytes or 0) / 1024)))
end
