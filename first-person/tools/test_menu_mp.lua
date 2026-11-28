-- Headless check of the multiplayer menu (menu.lua) with the engine API stubbed.
-- Run: lua5.1 tools/test_menu_mp.lua assets/ui/menu.lua
local path = arg[1]
local dir = path:match("^(.*)/[^/]*$") or "."
-- mods.lua is part of the menu (Play lists map mods); the other includes are stubbed.
local src = io.open(path):read("*a"):gsub('#include "mods.lua"', function() return io.open(dir .. "/mods.lua"):read("*a") end):gsub('#include "[^"]*"', "")
local reg = {}
local press = nil
local buttons, texts = {}, {}
local function noop() end
local env = setmetatable({}, {__index=function(_, k)
	if type(k) == "string" and k:match("^Ui") then return noop end
	return _G[k]
end})
env.GetBool = function(k) return reg[k] == true end
env.GetInt = function(k) return tonumber(reg[k]) or 0 end
env.GetFloat = function(k) return tonumber(reg[k]) or 0 end
env.GetString = function(k) return tostring(reg[k] or "") end
env.SetString = function(k, v) reg[k] = v end
env.SetInt, env.SetBool, env.SetFloat = noop, noop, noop
-- Tweens: remember them and jump to the end value (as after their duration).
local tweens = {}
env.SetValue = function(k, v, curve, t) tweens[k] = {v, curve, t} env[k] = v end
env.GetTimeStep = function() return 1/60 end
env.UiWidth = function() return 1920 end
env.UiHeight = function() return 1080 end
env.UiCenter = function() return 960 end
env.UiMiddle = function() return 540 end
env.UiGetTextSize = function() return 100, 20 end
env.UiText = function(t) texts[t] = true end
-- Buttons ignore presses after UiDisableInput (for the rest of the frame here).
local inputOff, mouseDown = false, false
env.UiDisableInput = function() inputOff = true end
env.UiIsMouseDown = function() return mouseDown end
env.UiTextButton = function(label) buttons[label] = true if label == press and not inputOff then press = nil return true end return false end
env.UiIsMouseInRect = function() return false end
local blurred = 0
env.UiBlur = function(a) blurred = a end
env.UiSlider = function(_, _, v) return v, false end
env.Command = noop
env.HasKey = function() return false end
env.ListKeys = function() return {} end

local joined, status, detail, clip = nil, "off", "", nil
env.FpNetStatus = function() return status, "lee", false, true, 0, 0, detail end
env.FpNetServers = function() return { {name="Bob", map="lee", players=1, max=8, pvp=true, code="K0M3-J117"} } end
env.FpNetDiscover = noop
env.FpNetStop = function() status = "off" end
env.FpNetJoin = function(code) joined = code status = "connecting" return true end
env.FpNetMyIps = function() return {"K0M3-J117"} end
env.FpNetHost = function() return false end
env.FpClipboardSet = function(t) clip = t return true end
env.FpClipboardGet = function() return clip end

local chunk = assert(loadstring(src, "menu.lua"))
setfenv(chunk, env)
chunk()
local kb = assert(loadstring(io.open((path:gsub("menu%.lua$", "keyboard.lua"))):read("*a"), "keyboard.lua"))
setfenv(kb, env)
kb()
local opt = assert(loadstring(io.open((path:gsub("menu%.lua$", "options.lua"))):read("*a"):gsub('#include "[^"]*"', ""), "options.lua"))
setfenv(opt, env)
opt()
local tf = assert(loadstring(io.open((path:gsub("menu%.lua$", "textfit.lua"))):read("*a"), "textfit.lua"))
setfenv(tf, env)
tf()

local function frame() buttons, texts, inputOff = {}, {}, false env.mpMenu() end
-- Opening animates like Options, and the tap that opened the panel (still
-- down over where "Your name" appears) can't press anything.
env.gMpTab = "join"
mouseDown = true
env.mpOpen()
assert(tweens.gMpScale and tweens.gMpScale[1] == 1 and tweens.gMpScale[2] == "easeout" and tweens.gMpScale[3] == 0.25, "opens with the Options animation")
press = "Player" frame()
assert(not env.gKb.open and not env.gMpArmed, "the opening tap does not open the name keyboard")
press = nil
mouseDown = false
frame()
assert(env.gMpArmed, "input on once the finger is up and the panel is open")
press = "Player" frame()
assert(env.gKb.open and env.gMpKbTarget == "name", "a new tap on the name works")
env.gKb.open = false
frame()
assert(buttons["Paste"] and buttons["Join"], "join tab has Paste and Join")
assert(blurred == 1, "the menu blurs what is behind it, like Options")
for t in pairs(texts) do assert(not t:find("%d+%.%d+%.%d+%.%d+"), "no IP address shown: " .. t) end
clip = " k0m3-j117 "
press = "Paste" frame()
assert(env.gMpCode == "K0M3-J117", "Paste fills the code: " .. tostring(env.gMpCode))
press = "Join" frame()
assert(joined == "K0M3-J117", "Join uses the code")
status, detail = "timeout", "No answer from the server after 40 tries - are both phones on the same Wi-Fi or hotspot?"
frame()
assert(env.gMpNotice == detail, "the failure says why: " .. tostring(env.gMpNotice))
status = "off"

env.gMpTab = "host"
frame()
assert(texts["Join code: K0M3-J117"] and buttons["Copy"], "host tab shows the code with Copy")
press = "Copy" frame()
assert(clip == "K0M3-J117" and env.gMpNotice == "Join code copied", "Copy copies the code")

-- Online: a room code is joined through the relay set under "Online server".
local onlineState, onlineErr, hostedWith, started = "off", "", nil, nil
local joinedRelay = nil
env.FpNetJoin = function(code, name, relayAddr) joined, joinedRelay = code, relayAddr status = "connecting" return true end
env.FpNetOnline = function() return onlineState, onlineState == "ready" and "K7Q2M9" or "", onlineErr end
env.FpNetHostOnline = function(map, pvp, name, relayAddr) hostedWith = relayAddr onlineState = "connecting" return true end
env.Command = function(c, v) if c == "game.startmission" then started = v end end
reg["options.mp.relay"] = "relay.example.com"
status = "off"
env.gMpTab = "join"
env.gMpCode = "K7Q2M9"
frame()
assert(buttons["relay.example.com"], "join tab shows the online server")
press = "Join" frame()
assert(joined == "K7Q2M9" and joinedRelay == "relay.example.com", "room code joins through the relay: " .. tostring(joinedRelay))
status = "off"
env.gMpWaiting = false

env.gMpTab = "host"
env.gMpNotice = ""
frame()
assert(buttons["Play: Same Wi-Fi"], "host can switch to online")
press = "Play: Same Wi-Fi" frame() frame()
assert(env.gMpOnline and buttons["Play: Online"], "online selected")
assert(not texts["Join code: K0M3-J117"], "no Wi-Fi code when hosting online")
press = "Start server" frame()
assert(hostedWith == "relay.example.com" and env.gMpHosting, "online host started through the relay")
frame()
assert(buttons["Starting..."] and started == nil, "waits for the room code")
onlineState = "ready" frame()
assert(started ~= nil and not env.gMpOpen, "level starts once the room exists")

-- No relay set: the free public servers, no setup.
reg["options.mp.relay"] = ""
env.gMpOpen = true
onlineState = "off"
frame()
assert(buttons["Free public servers (no setup)"], "public servers are the default")
press = "Start server" frame()
assert(hostedWith == "" and env.gMpHosting, "hosts on the public servers: " .. tostring(hostedWith))
onlineState = "ready" frame()
env.gMpTab = "join"
env.gMpCode = "K7Q2M-9XDQA"
env.gMpOpen = true
press = "Join" frame()
assert(joined == "K7Q2M-9XDQA" and joinedRelay == "", "an online code joins with no relay set")
status = "off"
env.gMpWaiting = false
env.gMpTab = "host"
reg["options.mp.relay"] = "relay.example.com"

-- The relay can't be reached: the reason is shown and the session stopped.
env.gMpOpen = true
onlineState, onlineErr = "off", ""
press = "Start server" frame()
onlineState, onlineErr = "failed", "No answer from the online server relay.example.com - is it running?"
frame()
assert(env.gMpNotice == onlineErr and not env.gMpHosting, "relay failure explained: " .. tostring(env.gMpNotice))

-- Same Wi-Fi hosting also offers a ZeroTier/Tailscale address.
press = "Play: Online" frame()
assert(not env.gMpOnline, "back to same Wi-Fi")
env.FpNetMyIps = function() return {"K0M3-J117", "AB12-CD34"}, {"local", "vpn"} end
frame()
assert(texts["Join code: K0M3-J117"] and texts["VPN code (ZeroTier / Tailscale, from anywhere): AB12-CD34"], "Wi-Fi and VPN codes shown")
env.FpNetMyIps = function() return {"AB12-CD34"}, {"vpn"} end
frame()
assert(texts["VPN code (ZeroTier / Tailscale, from anywhere): AB12-CD34"] and not texts["No Wi-Fi or hotspot - turn one on (mobile data can't be joined)"], "VPN only")
-- Closing animates out too.
env.mpClose()
assert(tweens.gMpScale[1] == 0 and not env.gMpOpen, "closes with an animation")
env.init()
-- The main menu: no About button (removed at the user's request).
buttons = {}
env.mainMenu()
assert(buttons["Play"] and buttons["Options"] and buttons["Quit"] and not buttons["About"], "no About button")
-- The Play drop-down: Play, Multiplayer, Mods only; each opens the one panel on its tab.
env.mpClose()
env.gPlayScale = 1
buttons = {}
env.mainMenu()
assert(buttons["Play"] and buttons["Multiplayer"] and buttons["Mods"], "drop-down entries")
assert(not buttons["Start test"] and not buttons["Freecam"] and not buttons["Maps"], "Start test, Freecam and Maps removed")
press = "Mods" buttons = {} env.mainMenu()
assert(env.gMpOpen and env.gHubTab == "mods" and tweens.gPlayScale[1] == 0, "Mods opens the panel on Mods")
env.gMpArmed, env.gMpScale = true, 1
frame()
assert(buttons["Play"] and buttons["Multiplayer"] and buttons["Mods"] and texts["No mods yet"] and buttons["Mods"], "tab bar and the empty Mods tab")
assert(not texts["Your name"], "Multiplayer content not on the Mods tab")
press = "Play" frame() frame()
local hubPressed, hubSeen = nil, {}
env.hubPress = function(id) hubSeen[id] = true if id == hubPressed then hubPressed = nil return true end return false end
frame()
assert(env.gHubTab == "play" and hubSeen[env.gMaps[1].id] and hubSeen["addmod"] and hubSeen["freecam"] and texts["Minecraft Village"] and texts["Mobile"], "Play tab: map cards with tags, the map mods card, freecam")
hubPressed = "freecam" frame()
assert(env.gMapsFreecam == false, "freecam switch")
env.gMapsFreecam = true
hubPressed = "cat:city" frame() frame()
assert(env.gHubFilter == "city" and texts["NYC skyline"] and not texts["Test map"], "category filter")
hubPressed = "cat:all" frame()
hubPressed = "page2" frame() frame()
assert(env.gHubPage == 2 and texts["NYC streets"], "second page")
hubPressed = "page1" frame()
local startedMap = nil
local oldCommand = env.Command
env.Command = function(c, v) if c == "game.startmission" then startedMap = v end end
hubPressed = env.gMaps[1].id frame()
assert(startedMap == env.gMaps[1].id and not env.gMpOpen, "a map starts and the panel closes")
env.Command = oldCommand

-- Map mods: listed with the built-in maps, started with their weather; the Mods
-- tab switches them off and deletes them; there is no online library.
local mods = { {id = "snow-town", name = "Snow Town", version = "1.0", author = "Igor", type = "map", desc = "Snowy",
	tags = {"City"}, category = "city", snow = 0.4, enabled = true, slot = 1000, mission = "user_maps/map_1000", size = 3000000} }
local weather, toggled, deleted = nil, nil, nil
env.FpMods = function() return mods end
env.FpModWeather = function(a) weather = a end
env.FpModSetEnabled = function(id, on) toggled = {id, on} mods[1].enabled = on return true end
env.FpModDelete = function(id) deleted = id table.remove(mods, 1) return true end
env.FpModJob = function() return "idle", "", "", "", 0, 0, 0 end
env.FpModJobClear = function() end
env.modsRefresh()
env.hubOpen("play")
env.gMpArmed, env.gMpScale = true, 1
env.gHubFilter, env.gHubPage = "mods", 1
hubSeen = {} frame()
assert(texts["Snow Town"] and hubSeen["mod:snow-town"] and texts["Mod"], "a map mod card in Play")
env.Command = function(c, v) if c == "game.startmission" then startedMap = v end end
hubPressed = "mod:snow-town" frame()
assert(startedMap == "user_maps/map_1000" and weather == 0.4 and not env.gMpOpen, "a map mod starts with its snow")
hubPressed = env.gMaps[1].id
env.hubOpen("play") env.gMpArmed, env.gMpScale = true, 1 env.gHubFilter = "all" frame()
assert(startedMap == env.gMaps[1].id and weather == 0, "a built-in map clears the snow")
env.Command = oldCommand
env.hubOpen("mods") env.gMpArmed, env.gMpScale = true, 1
frame()
assert(texts["Snow Town"] and hubSeen["modtoggle:snow-town"] and hubSeen["modinstall"], "installed list")
assert(not hubSeen["mods:library"] and not texts["Library"], "no Library row")
hubPressed = "modtoggle:snow-town" frame()
assert(toggled[1] == "snow-town" and toggled[2] == false, "switched off")
frame()
assert(#env.modsPlayMaps() == 0, "a switched-off mod leaves Play")
hubPressed = "moddelete:snow-town" frame()
assert(deleted == nil and env.gModsConfirm == "snow-town", "delete asks first")
hubPressed = "moddelete:snow-town" frame()
assert(deleted == "snow-town", "deleted on the second tap")
env.FpMods, env.FpModWeather = nil, nil
env.gMods = {}
env.gModsView = "installed"
env.hubOpen("play")
env.gMpArmed, env.gMpScale = true, 1
press = "Multiplayer" frame() frame()
assert(env.gHubTab == "mp" and texts["Your name"], "Multiplayer tab shows the multiplayer panel")
env.mpClose()
env.gPlayScale = 0
print("menu multiplayer checks passed")

-- ---- No accounts: nothing to link or verify ----
assert(env.accountPanel == nil and env.accountLocked == nil and env.accountBadge == nil, "no account panel, lock or badge")
assert(env.friendsJoin == nil and env.gFr == nil, "no friends system")
reg["options.mp.name"] = "zyl_dev"
assert(env.mpName() == "zyl_dev", "multiplayer uses the typed name")
reg["options.mp.name"] = ""
assert(env.mpName() == "Player", "or Player")
env.gMpNotice = ""
env.mpOpen()
assert(env.gMpNotice == "", "multiplayer opens with nothing to verify")
env.mpClose()
mouseDown = false

-- ---- Options window: sidebar tabs ----
local function opts(canEdit) buttons, texts, inputOff = {}, {}, false return env.drawOptions(1, canEdit ~= false) end
reg["game.platform.mobile"] = 1  -- a phone: no Display tab
env.optionsTab = nil
opts()
assert(env.optionsTab == "gfx", "Performance is the first tab")
for _, t in ipairs({"Performance", "Color", "HUD", "Audio", "Input", "Extra"}) do assert(buttons[t], "tab " .. t) end
assert(not buttons["Account"] and not buttons["Maps"], "no Account tab, and custom maps are no longer in Options")
env.optionsTab = "audio"
opts()
assert(texts["Music volume"], "other tabs still draw their settings")
-- Settings rows: controls are pressed through optButton(id).
local optPress = nil
env.optButton = function(id) if id == optPress then optPress = nil return true end return false end
env.SetInt = function(k, v) reg[k] = v end
assert(buttons["HUD"] and buttons["Color"], "HUD and Color tabs")
env.optionsTab = "gfx"
press = "Battery saver" optPress = "Battery saver" opts()
assert(reg["options.gfx.renderscale"] == 50 and reg["options.perf.processor"] == 1 and reg["options.gfx.raytracing"] == 0, "Battery saver preset applied")
assert(env.optPresetIs(env.gOptPresets[1][3]) and not env.optPresetIs(env.gOptPresets[3][3]), "preset recognised")
reg["options.gfx.dof"] = 0
optPress = "options.gfx.dof" opts()
assert(reg["options.gfx.dof"] == 1, "switch turns on")
reg["options.gfx.quality"] = 3
optPress = "options.gfx.quality" opts()
assert(reg["options.gfx.quality"] == 0, "stepper wraps past the last step")
optPress = "options.gfx.quality<" opts()
assert(reg["options.gfx.quality"] == 3, "left arrow steps back")
-- Sharp upscaling (native/upscale.h): a Graphics row, sent to the shim by villageColorSync.
local upscale = nil
env.FpSetUpscale = function(on) upscale = on end
reg["options.gfx.upscale"] = nil
opts()
assert(texts["Sharp upscaling"] and upscale == false, "sharp upscaling row, off by default")
optPress = "options.gfx.upscale" opts() opts()
assert(reg["options.gfx.upscale"] == 1 and upscale == true, "turned on and sent to the shim")
optPress = "options.gfx.upscale" opts() opts()
assert(reg["options.gfx.upscale"] == 0 and upscale == false, "and off again")
env.FpSetUpscale = nil
-- Moving shadows (native/shadow_motion.h): On by default (set once), a three-step row.
local shadows = nil
env.FpSetMovingShadows = function(m) shadows = m end
reg["options.fp.shadowsversion"] = nil
reg["options.gfx.movingshadows"] = nil
env.villageColorSync()
assert(reg["options.gfx.movingshadows"] == 1 and shadows == 1, "moving shadows On by default")
reg["options.gfx.movingshadows"] = 0
env.villageColorSync()
assert(shadows == 0, "a player's Off is kept (the default is set once)")
opts()
assert(texts["Moving shadows"], "moving shadows row")
optPress = "options.gfx.movingshadows" opts()
assert(reg["options.gfx.movingshadows"] == 1, "stepped to On")
optPress = "options.gfx.movingshadows" opts() opts()
assert(reg["options.gfx.movingshadows"] == 2 and shadows == 2, "Smooth, sent to the shim")
env.FpSetMovingShadows = nil
env.optionsTab = "hud"
reg["options.hud.hidenametags"] = nil
opts()
assert(texts["Name tags"] and texts["On"], "name tags on by default")
optPress = "options.hud.hidenametags" opts()
assert(reg["options.hud.hidenametags"] == 1, "hiding name tags stores 1")
optPress = "options.hud.crosshair" opts()
assert(reg["options.hud.crosshair"] == 1, "crosshair style steps")
env.optionsTab = "color"
optPress = "Grayscale" opts()
assert(reg["options.gfx.saturation"] == 0, "Grayscale look")
optPress = "Reset color" opts()
assert(reg["options.gfx.saturation"] == 120 and reg["options.gfx.usergamma"] == 100, "color reset")
env.optionsTab = "input"
optPress = "Touch" opts()
assert(reg["options.input.controls"] == 1, "Touch controls chosen")
opts()
assert(texts["TOUCH CONTROLS"] and texts["Hold FIRE"], "touch control list shown")
env.optionsTab = "audio"
-- v61: the machine check's 20 s timeout profile saved by older builds is undone, once.
local function putAll(t) for k, v in pairs(t) do reg[k] = v end end
local timeoutProfile = {["options.gfx.raytracing"]=0, ["options.gfx.quality"]=1, ["options.gfx.renderscale"]=25,
	["options.perf.memory"]=0, ["options.extra.physics"]=0, ["options.perf.processor"]=1}
putAll(timeoutProfile) reg["options.fp.checkrepair"] = nil
env.villageColorSync()
assert(reg["options.gfx.raytracing"] == 1 and reg["options.gfx.renderscale"] == 50 and reg["options.perf.memory"] == 3
	and reg["options.extra.physics"] == 1 and reg["options.perf.processor"] == 2 and reg["options.gfx.quality"] == 1
	and reg["options.fp.checkrepair"] == 1, "timeout profile repaired: ray tracing back on")
putAll(timeoutProfile)
env.villageColorSync()
assert(reg["options.gfx.raytracing"] == 0, "repaired once only: later choices stay")
putAll(env.gOptPresets[1][3]) reg["options.fp.checkrepair"] = nil
env.villageColorSync()
assert(reg["options.gfx.raytracing"] == 0 and reg["options.gfx.renderscale"] == 50, "a player's Battery saver is not touched")
env.SetInt = noop
print("options window checks passed")
env.mpOpen()
env.gMpArmed, env.gMpScale, env.gMpNotice = true, 1, ""
-- An older build (it still sends an account pass) is a different version.
status, detail = "connecting", ""
env.gMpWaiting = true
status, detail = "version", ""
frame()
assert(env.gMpNotice == "That server runs a different version of the game", "older build explained: " .. env.gMpNotice)
status, detail = "off", ""
env.mpClose()
env.gMpNotice = ""
print("menu checks without accounts passed")
