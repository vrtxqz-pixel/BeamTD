-- Headless check of mods.lua: the Android picker hand-off, install job messages
-- and the Play entries.
-- Run: lua5.1 tools/test_mods.lua assets/ui/mods.lua
local path = arg[1]
local root = os.tmpname()
os.remove(root)
os.execute("mkdir -p " .. root)
local reg = {["game.logpath"] = root .. "/log.txt"}
local env = setmetatable({}, {__index = _G})
env.GetString = function(k) return reg[k] or "" end
env.Command = function() end
local chunk = assert(loadstring(io.open(path):read("*a"), "mods.lua"))
setfenv(chunk, env)
chunk()

local function write(p, s) local f = assert(io.open(p, "wb")) f:write(s) f:close() end
local function exists(p) local f = io.open(p, "rb") if f then f:close() return true end return false end

-- No bridge: a clear message, no request written.
env.modsPick()
assert(env.gModsNotice.bad and env.gModsNotice.text:find("picker"), "picker not ready")
assert(not exists(root .. "/map_picker.request"), "no request without the bridge")

-- With the bridge: a request; "ready" starts the native install of the copied file.
write(root .. "/map_picker.available", "1")
local installs = {}
env.FpModInstall = function(src) installs[#installs + 1] = src return true end
local job = {"idle", "", "", "", 0, 0, 0}
env.FpModJob = function() return unpack(job) end
local cleared = 0
env.FpModJobClear = function() cleared = cleared + 1 job = {"idle", "", "", "", 0, 0, 0} end
env.FpMods = function() return {} end
env.modsPick()
assert(exists(root .. "/map_picker.request") and env.gModsPicking, "request written")
env.modsTick(0.1)
assert(#installs == 0, "waits for the picker")
write(root .. "/map_picker.status", "ready\nmy.tdmod")
env.modsTick(0.1)
assert(installs[1] == "picker" and not env.gModsPicking and not exists(root .. "/map_picker.status"), "install started")
-- Cancel and error.
env.modsPick()
write(root .. "/map_picker.status", "cancelled")
env.modsTick(0.1)
assert(not env.gModsPicking and env.gModsNotice.text == "No file chosen.", "cancelled")
env.modsPick()
write(root .. "/map_picker.status", "error\nprovider failed")
env.modsTick(0.1)
assert(env.gModsNotice.bad and env.gModsNotice.text:find("provider failed"), "picker error shown")

-- Job messages: progress, success (list refreshed), failure (the reason shown).
job = {"installing", "", "", "", 0, 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.text == "Checking and installing the mod...", env.gModsNotice.text)
local refreshed = 0
env.FpMods = function() refreshed = refreshed + 1 return {{id = "a-map", name = "A Map", version = "1", author = "x", type = "map",
	desc = "", tags = {}, category = "weird", snow = 0, enabled = true, mission = "user_maps/map_1000"}} end
job = {"done", "installed", "a-map", "A Map", 0, 0, 0}
env.modsTick(0.1)
assert(refreshed == 1 and cleared == 1 and env.gModsNotice.text:find("A Map is installed"), "installed")
local play = env.modsPlayMaps()
assert(#play == 1 and play[1].kind == "mods" and play[1].mission == "user_maps/map_1000" and play[1].desc == "By x", "unknown category goes under Mod maps")
job = {"failed", "'lib/x.so': native code and apps are not allowed in mods", "", "", 0, 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.bad and env.gModsNotice.text:find("native code"), "failure reason shown")
-- Notices expire.
env.modsTick(10)
assert(env.gModsNotice == nil, "notice expires")

-- A Workshop ZIP: the bridge's copy progress and Cancel, then the build on the phone.
env.modsPick()
write(root .. "/map_picker.status", "copying")
write(root .. "/map_picker.progress", "52428800 209715200\n")
env.modsTick(0.1)
local p = env.gModsProgress
assert(p and p.done == 52428800 and p.total == 209715200 and env.modsProgressFraction(p) == 0.25, "copy progress")
assert(env.modsProgressText(p) == "Copying  50 MB of 200 MB", env.modsProgressText(p))
assert(env.modsBusy(), "busy while copying")
env.modsCancel()
assert(exists(root .. "/map_picker.cancel") and env.gModsProgress.cancelling, "copy cancel requested")
env.modsTick(0.1)
assert(env.gModsProgress.cancelling and env.modsProgressText(env.gModsProgress) == "Cancelling...", "stays cancelling")
write(root .. "/map_picker.status", "error\njava.io.IOException: Cancelled")
env.modsTick(0.1)
assert(not env.gModsPicking and env.gModsProgress == nil and env.gModsNotice.text == "Copy cancelled." and not env.gModsNotice.bad, "copy cancelled")
assert(not exists(root .. "/map_picker.cancel"), "cancel file removed")
env.modsPick()
write(root .. "/map_picker.status", "error\njava.io.IOException: Not enough free space: 300 MB are free.")
env.modsTick(0.1)
assert(env.gModsNotice.bad and env.gModsNotice.text == "File picker: Not enough free space: 300 MB are free.", env.gModsNotice.text)
write(root .. "/map_picker.progress", "1 -1\n")
env.modsPick()
assert(not exists(root .. "/map_picker.progress"), "old progress removed")
write(root .. "/map_picker.status", "copying")
write(root .. "/map_picker.progress", "1048576 -1\n")
env.modsTick(0.1)
assert(env.modsProgressFraction(env.gModsProgress) == nil and env.modsProgressText(env.gModsProgress) == "Copying  1 MB", "unknown size")
write(root .. "/map_picker.status", "ready\nRussian Town.zip")
env.modsTick(0.1)
assert(installs[#installs] == "picker" and env.gModsFile == "Russian Town.zip", "build started")
local cancels = 0
env.FpModCancel = function() cancels = cancels + 1 return true end
job = {"building", "", "", "", 0, 0, 0, "Building shapes", 30, 120}
env.modsTick(0.1)
p = env.gModsProgress
assert(p and p.title == "Building Russian Town.zip" and env.modsProgressText(p) == "Building shapes  25 %", env.modsProgressText(p))
assert(env.modsBusy(), "busy while building")
env.modsCancel()
assert(cancels == 1 and env.gModsProgress.cancelling, "build cancel")
job = {"failed", "cancelled", "", "", 0, 0, 0, "", 0, 0}
env.modsTick(0.1)
assert(env.gModsProgress == nil and env.gModsNotice.text == "Build cancelled." and not env.gModsNotice.bad, "build cancelled")
-- A finished build shows its report; a cached one only says so.
env.FpModReport = function(id) return id == "a-map" and "Built on the phone.\nLeft out: unsupported <script> entity (x3)\n" or nil end
job = {"done", "built", "a-map", "A Map", 0, 0, 0, "", 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.text:find("A Map is built and installed") and env.gModsReport and env.gModsReport.id == "a-map", "built")
assert(#env.gModsReport.lines == 2 and env.gModsReport.lines[2]:find("^Left out:"), "report lines")
env.gModsReport = nil
job = {"done", "cached", "a-map", "A Map", 0, 0, 0, "", 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.text:find("built before") and env.gModsReport == nil, "cached")
job = {"idle", "", "", "", 0, 0, 0, "", 0, 0}
env.modsTick(10)
-- A ZIP that can start more than one level ([TDWF] Widestreet): the player picks one.
local chosen = {}
env.FpModLevels = function() return {{scene = "ffa_widestreet.xml", layers = "day"}, {scene = "ffa_widestreet.xml", layers = "night"}} end
env.FpModChoose = function(i) chosen[#chosen + 1] = i return true end
job = {"choosing", "", "", "", 0, 0, 0, "", 0, 0}
env.modsTick(0.1)
local lv = env.gModsLevels
assert(lv and #lv.items == 2 and env.modsLevelLabel(lv.items[1]) == "day  (ffa_widestreet.xml)", "levels offered")
assert(env.modsLevelLabel({scene = "map.xml", layers = ""}) == "map.xml" and env.modsBusy(), "label, busy while choosing")
env.modsChooseLevel(2)
assert(chosen[1] == 2 and env.gModsLevels == nil, "level chosen")
env.modsTick(0.1)  -- still "choosing" until the build thread takes it: no second offer
assert(env.gModsLevels == nil, "offered once")
job = {"building", "", "", "", 0, 0, 0, "Building shapes", 30, 120}
env.modsTick(0.1)
assert(env.gModsProgress and env.gModsLevels == nil, "building the chosen level")
job = {"idle", "", "", "", 0, 0, 0, "", 0, 0}
env.modsTick(10)

-- No online mod library (removed with the Cloudflare worker in v66).
assert(env.modsParseLibrary == nil and env.modsLibraryLoad == nil and env.modsDownload == nil and env.gModsLib == nil, "no library")
assert(env.modsSizeText(1536 * 1024) == "1.5 MB" and env.modsSizeText(10) == "1 KB", "sizes")

-- The player's own PC game data: the picker's file goes to FpDataAdd (not FpModInstall), the
-- job ends as "done" with "data", the sidebar text follows FpDataInfo; Remove clears it.
job = {"idle", "", "", "", 0, 0, 0}
local dataInfo, added, nInstalls = {0, 0, ""}, {}, #installs
env.FpDataInfo = function() return unpack(dataInfo) end
env.FpDataAdd = function(name) added[#added + 1] = name return true end
env.FpDataClear = function() dataInfo = {0, 0, ""} return true end
env.modsRefresh()
assert(env.modsDataText() == "Zip data/vox, brush and prefab from", env.modsDataText())
env.modsPickData()
assert(env.gModsPicking and env.gModsPickFor == "data" and env.gModsNotice.text:find("data folders"), "data picker opened")
env.modsPick()
env.modsPickData()
assert(env.gModsPickFor == "data", "taps while the picker is open keep its kind")
write(root .. "/map_picker.status", "ready\nteardown-data.zip")
env.modsTick(0.1)
assert(added[1] == "teardown-data.zip" and #installs == nInstalls and env.gModsDataJob, "the file is checked as PC game data")
job = {"installing", "", "", "", 0, 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.text:find("PC game data"), env.gModsNotice.text)
dataInfo = {1, 44312366, "608 .vox, 300 brushes, 0 prefabs"}
job = {"done", "data", "", "608 .vox, 300 brushes, 0 prefabs", 0, 0, 0}
env.modsTick(0.1)
assert(not env.gModsDataJob and env.gModsNotice.text:find("PC game data added") and env.gModsNotice.text:find("Install a map again"), env.gModsNotice.text)
local line1, line2 = env.modsDataText()
assert(line1 == "1 file, 42.3 MB, this phone only" and line2 == "608 .vox, 300 brushes, 0 prefabs", line1 .. " / " .. line2)
-- the next pick is a map again
env.modsPick()
assert(env.gModsPickFor == "mod", "a map pick after the data pick")
write(root .. "/map_picker.status", "ready\nmap.zip")
env.modsTick(0.1)
assert(#installs == nInstalls + 1 and #added == 1, "map files still go to FpModInstall")
job = {"idle", "", "", "", 0, 0, 0}
-- a file that is not PC game data
env.modsPickData()
write(root .. "/map_picker.status", "ready\nphoto.zip")
env.modsTick(0.1)
job = {"failed", "no PC game data in it", "", "", 0, 0, 0}
env.modsTick(0.1)
assert(env.gModsNotice.bad and env.gModsNotice.text == "PC game data not added: no PC game data in it", env.gModsNotice.text)
env.modsDataClear()
assert(env.modsDataText() == "Zip data/vox, brush and prefab from" and env.gModsNotice.text:find("removed"), "removed")

os.execute("rm -rf " .. root)
print("mods.lua checks passed")
