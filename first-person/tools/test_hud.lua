-- Headless check of hud.lua's first-person HUD with the engine API stubbed.
-- Run: lua5.1 tools/test_hud.lua assets/ui/hud.lua
local path = arg[1]
local src = io.open(path):read("*a"):gsub('#include "[^"]*"', "")

local reg = {["game.freecam"]=true, ["options.extra.flymode"]=0}
local mouse = {x=0, y=0, down=false, pressed=false}
local stack, cur = {}, {x=0, y=0}
local calls = {fire=0, tool=nil, enabled=nil, images={}}

local function noop() end
local env = setmetatable({}, {__index=function(_, k)
	if k:match("^Ui") then return noop end
	return _G[k]
end})
env.GetBool = function(k) return reg[k] == true end
env.GetInt = function(k) return tonumber(reg[k]) or 0 end
env.GetFloat = function(k) return tonumber(reg[k]) or 0 end
env.GetString = function(k) return tostring(reg[k] or "") end
env.GetTimeStep = function() return 1/60 end
env.GetTime = function() return 12.5 end
env.UiWidth = function() return 2400 end
env.UiHeight = function() return 1080 end
env.UiCenter = function() return 1200 end
env.UiMiddle = function() return 540 end
env.UiPush = function() stack[#stack+1] = {x=cur.x, y=cur.y} end
env.UiPop = function() cur = table.remove(stack) end
env.UiTranslate = function(x, y) cur.x = cur.x + x; cur.y = cur.y + (y or 0) end
env.UiIsMouseInRect = function(w, h) return mouse.x >= cur.x and mouse.x <= cur.x+w and mouse.y >= cur.y and mouse.y <= cur.y+h end
env.UiIsMouseDown = function() return mouse.down end
env.UiIsMousePressed = function() return mouse.pressed end
env.UiImage = function(p) calls.images[p] = true end
calls.texts = {}
calls.shadowCalls = 0
-- The engine binds UiTextShadow to plain text drawing (it would print its first argument).
env.UiTextShadow = function() calls.shadowCalls = calls.shadowCalls + 1 end
env.UiText = function(t) calls.texts[t] = cur.y end
env.UiGetTextSize = function() return 100, 20 end
env.UiGetRelativePos = function() return 0, 0 end
env.FpSetEnabled = function(on) calls.enabled = on end
env.FpIsActive = function() return calls.enabled end
env.FpGetTool = function() return calls.tool or 2 end
env.FpSetTool = function(t) calls.tool = t end
env.FpGetState = function() return true, 4.5, calls.fire, calls.fire > 0 and 2.5 or -1 end
env.FpFire = function() calls.fire = calls.fire + 1 end
local grabState = {0, 0.5, 0.5, false}
env.FpGrab = function() return grabState[1], grabState[2], grabState[3], grabState[4] end
env.FpSetDof = function(on) calls.dof = on end
env.FpGetPerf = function() return 90, 370, 6.2, 31, 0, 2, 41, 70, 12, 20, 8, 15, 4200, 180, 40, 9, 3 end
env.UiGetTextSize = env.UiGetTextSize or function() return 300, 200 end
env.GetString = env.GetString or function() return "" end
env.GetFloat = env.GetFloat or function() return 0 end

local chunk = assert(loadstring(src, "hud.lua"))
setfenv(chunk, env)
chunk()
-- hud.lua includes keyboard.lua; load it into the same environment.
local kbPath = path:gsub("hud%.lua$", "keyboard.lua")
local kb = assert(loadstring(io.open(kbPath):read("*a"), "keyboard.lua"))
setfenv(kb, env)
kb()
-- ...and options.lua (the options window).
local opt = assert(loadstring(io.open((path:gsub("hud%.lua$", "options.lua"))):read("*a"):gsub('#include "[^"]*"', ""), "options.lua"))
setfenv(opt, env)
opt()
local tf = assert(loadstring(io.open((path:gsub("hud%.lua$", "textfit.lua"))):read("*a"), "textfit.lua"))
setfenv(tf, env)
tf()
local sp = assert(loadstring(io.open((path:gsub("hud%.lua$", "spawn.lua"))):read("*a"), "spawn.lua"))
setfenv(sp, env)
sp()
local sk = assert(loadstring(io.open((path:gsub("hud%.lua$", "sky.lua"))):read("*a"), "sky.lua"))
setfenv(sk, env)
sk()
local bv = assert(loadstring(io.open((path:gsub("hud%.lua$", "bmapview.lua"))):read("*a"), "bmapview.lua"))
setfenv(bv, env)
bv()
-- ...and the driving HUD's generated artwork geometry (tools/make_drive_hud.py).
local da = assert(loadstring(io.open((path:gsub("hud%.lua$", "drivehud_art.lua"))):read("*a"), "drivehud_art.lua"))
setfenv(da, env)
da()
calls.commands = {}
calls.buttons = {}
local press = nil  -- UiTextButton returns true for this label once
env.Command = function(c) calls.commands[#calls.commands+1] = c end
env.SetValue = function() end
env.drawOptions = function() return true end  -- from options.lua
env.SetString = function(k, v) reg[k] = v end
env.UiTextButton = function(label)
	calls.buttons[label] = true
	if label == press then press = nil return true end
	return false
end

env.pauseMenuAlpha, env.optionsAlpha = 0, 0
env.draw()
assert(calls.enabled == true, "first person should enable in freecam")

-- Tap the 6th weapon slot (bar is centred at the top: 6*120-10 = 710 wide).
mouse.x, mouse.y, mouse.pressed = 1200 - 355 + 5*120 + 40, 60, true
env.pauseMenuAlpha, env.optionsAlpha = 0, 0
env.draw()
assert(calls.tool == 6, "tapping slot 6 should select the rocket, got " .. tostring(calls.tool))

-- FIRE and the held weapon belong to the native shim now: the script must
-- neither fire on a held touch nor draw a 2D weapon.
mouse.x, mouse.y, mouse.pressed, mouse.down = 2400 - 150 - 70 + 75, 1080*0.36 + 75, false, true
env.draw() env.draw() env.draw()
assert(calls.fire == 0, "the HUD script should not fire on its own, got " .. calls.fire)

-- Grabbing: the crosshair turns into the hand over something to grab; while holding,
-- the hand sits where the object is held.
mouse.pressed, mouse.down = false, false
calls.images["fp/hand.png"] = nil
env.draw()
assert(not calls.images["fp/hand.png"], "no hand when nothing can be grabbed")
grabState = {1, 0.5, 0.5, false}
env.draw()
assert(calls.images["fp/hand.png"], "the hand over something to grab")
local handAt
env.UiImage = function(p) calls.images[p] = true; if p == "fp/hand.png" then handAt = {cur.x, cur.y} end end
grabState = {2, 0.7, 0.6, false}
env.draw()
assert(handAt and math.abs(handAt[1] - 0.7 * 2400) < 1 and math.abs(handAt[2] - 0.6 * 1080) < 1,
	"while holding the hand sits where the object is held")
env.UiImage = function(p) calls.images[p] = true end
grabState = {0, 0.5, 0.5, false}

reg["options.extra.flymode"] = 1
env.pauseMenuAlpha, env.optionsAlpha = 0, 0
env.draw()
assert(calls.enabled == false, "fly mode should disable first person")

for _, n in ipairs({"sledge", "gun", "shotgun", "pipebomb", "bomb", "rocket"}) do
	assert(calls.images["fp/" .. n .. "-icon.png"], "icon not drawn: " .. n)
	assert(not calls.images["fp/" .. n .. ".png"], "2D weapon still drawn: " .. n)
end
-- Weapon name: capitals, at the bottom of the screen.
assert(calls.texts["ROCKET"] and calls.texts["ROCKET"] > 1080 - 100, "weapon name should be ROCKET at the bottom")
assert(calls.texts["Rocket"] == nil, "weapon name should be in capitals")
assert(calls.shadowCalls == 0, "UiTextShadow draws its first argument as text in this engine; do not call it")
for t in pairs(calls.texts) do assert(t ~= "0", "a stray 0 was drawn") end
assert(calls.texts["RIFLE"] and calls.texts["GUN"] == nil, "the gun is called RIFLE")
reg["options.gfx.dof"] = 1
reg["options.extra.flymode"] = 0
env.draw()
assert(calls.dof == true, "the game DoF option should reach the shim")
reg["options.gfx.dof"] = 0
env.draw()
assert(calls.dof == false, "DoF off should reach the shim")
reg["options.extra.fpsoverlay"] = 1
env.draw()
local perf = false
for t in pairs(calls.texts) do if t:find("Physics: 6.2 ms %(worst 31%)") and t:find("Particles: 41.0 ms %(worst 70%)") and t:find("Contacts: 180 of 4200") and t:find("Debris hits: 6 carved of 40") then perf = true end end
assert(perf, "the FPS overlay should show the frame/physics/contacts readout")
-- Vehicles: DRIVE next to one; while driving EXIT and the speed, no weapon HUD.
local vstate, vkmh, vhealth, vfire, driveRect = "none", 0, 100, false, nil
env.FpVehicle = function() return vstate, vkmh, vhealth, vfire end
env.FpSetDriveButton = function(x, y, w, h) driveRect = {x, y, w, h} end
calls.texts = {}
env.pauseMenuAlpha, env.optionsAlpha = 0, 0
env.draw()
assert(not calls.texts["DRIVE"] and driveRect == nil, "no DRIVE away from cars")
vstate = "near"
calls.texts = {}
env.draw()
assert(calls.texts["DRIVE"] and driveRect and driveRect[3] == 300, "DRIVE beside a car, touch area given to the shim")
vstate, vkmh = "driving", 36.4
calls.texts, calls.images = {}, {}
driveRect = nil
env.UiImageBox = function(p) calls.images[p] = true end
env.draw()
assert(driveRect and calls.texts["36"], "EXIT (the door at the minimap's corner) and the speed while driving")
assert(not calls.images["fp/rocket-icon.png"], "no weapon bar while driving")
assert(not calls.texts["ENGINE DEAD"] and not calls.texts["FIRE! GET OUT"], "no car warnings on a healthy car")
for t in pairs(calls.texts) do assert(not t:find(" HP$"), "no health bar in a car (the reference has none)") end
-- v84: the driving HUD after the user's reference: BeamNG's gauges and warning lamps, the game's controls
-- (their touch areas to the shim: FpDriveControl), the car's state from FpDriveInfo.
local ctl, dinfo = {}, nil
env.FpDriveControl = function(name, x, y, w, h) ctl[name] = {x, y, w, h} end
env.FpDriveInfo = function() return dinfo end
dinfo = {driver=true, kmh=52.6, rpm=4200, maxRpm=6700, redRpm=6500, gear="3", health=100, burning=false, engine=true,
	engineCtl=true, soft=true, manual=false, handbrake=false, abs=false, boost=-0.62, temp=82, fuel=1, lights=1, signal=1,
	blink=true, cam=0, zone={0.8, 0.1, 0.3, 0, 0, 0.2}, wheel={2, 0, 0, 1}, held={gas=true}, tapped={}}
calls.texts, calls.images = {}, {}
env.draw()
for _, n in ipairs({"left", "right", "gas", "brake", "handbrake", "horn", "engine", "camera", "lights", "up", "down",
		"sigleft", "sigright", "hazard", "recover", "photo", "map", "repair"}) do
	assert(ctl[n] and ctl[n][3] > 0 and ctl[n][4] > 0, "driving HUD control " .. n .. " given to the shim")
end
assert(ctl.left[1] < 1200 and ctl.right[1] < 1200 and ctl.gas[1] > 1200 and ctl.brake[1] > 1200, "steering left, pedals right")
assert(ctl.brake[1] + ctl.brake[3] <= ctl.gas[1] + 1 and ctl.left[1] + ctl.left[3] <= ctl.right[1], "no two controls overlap")
assert(calls.texts["53"] and calls.texts["3"] and calls.texts["-0.6"], "speed, gear and the boost gauge")
assert(calls.texts["Front Left Axle Broken"], "a wheel broken off said as BeamNG's damage app says it")
assert(calls.images["fp/drive/tacho_under_8000.png"] and calls.images["fp/drive/tacho_over_6700.png"], "BeamNG's rev counter for the car's scale")
assert(calls.images["fp/drive/dash_left_on.png"] and calls.images["fp/drive/dash_lights_on.png"] and calls.images["fp/drive/tacho_indicatorl_on.png"],
	"the left indicator blinking and low beam on, on the bar and the rev counter")
-- The minimap from FpMiniMap and FpMapRoads; FpMapView stays the Map panel's (the engine registers both, and
-- the v84 minimap first read the panel's numbers and drew an empty box).
local rects = 0
env.UiRect = function() rects = rects + 1 end
env.FpMapView = function() return 1000, 1 end
env.FpMiniMap = function() return {x=0, z=0, fx=0, fz=-1, nx=0, nz=-1, cars={8, -12}} end
env.FpMapRoads = function() return {-200, 0, 200, 0, 4, 1, 0, -150, 0, 150, 2, 0.5} end
calls.images = {}
env.draw()
assert(calls.images["fp/drive/nav_marker.png"] and calls.images["fp/drive/nav_car.png"] and calls.images["fp/drive/nav_north.png"],
	"the minimap: the car's arrow, another car's dot and north")
assert(rects > 12, "the minimap's grid and roads drawn")
env.UiRect, env.FpMapView, env.FpMiniMap, env.FpMapRoads = nil, nil, nil, nil
-- One of the engine's own cars: no recover, repair, gear + / - or START / STOP.
ctl = {}
dinfo.soft, dinfo.engineCtl = false, false
env.draw()
assert(ctl.gas and not ctl.recover and not ctl.repair and not ctl.up and not ctl.down and not ctl.engine, "an engine car: what it cannot do is dimmed")
-- Photo: everything but its button hidden until it is tapped again.
dinfo.soft, dinfo.engineCtl = true, true
dinfo.tapped = {photo=true}
ctl = {}
env.draw()
assert(ctl.photo and not ctl.gas and not ctl.left, "photo: only its button")
dinfo.tapped = {photo=true}
ctl = {}
env.draw()
dinfo.tapped = {}
assert(ctl.gas and ctl.photo, "photo again: the HUD back")
-- A passenger: the gauges, the minimap and EXIT, no controls.
ctl, dinfo = {}, {driver=false, kmh=20, rpm=0, maxRpm=0, redRpm=0, gear="", health=100, burning=false, engine=true,
	engineCtl=false, soft=false, handbrake=false, cam=0, zone={0, 0, 0, 0, 0, 0}, wheel={0, 0, 0, 0}, held={}, tapped={}}
vstate, vkmh = "riding", 20
calls.texts = {}
driveRect = nil
env.draw()
assert(driveRect and calls.texts["20"], "passenger HUD: EXIT and the speed")
assert(not ctl.gas and not ctl.left and not ctl.engine and not ctl.sigleft, "a passenger has no pedals, steering, START / STOP or indicators")
env.FpDriveInfo, env.FpDriveControl = nil, nil
vstate, vkmh = "driving", 36.4
-- A second seat: RIDE beside a car someone drives; a passenger sees EXIT and the speed.
vstate = "nearride"
calls.texts = {}
env.draw()
assert(calls.texts["RIDE"] and not calls.texts["DRIVE"], "RIDE beside a car with a free passenger seat")
vstate, vkmh = "riding", 20
calls.texts, calls.images = {}, {}
driveRect = nil
env.draw()
assert(driveRect and calls.texts["20"], "passenger HUD")
assert(not calls.images["fp/rocket-icon.png"], "no weapon bar as a passenger")
-- A wrecked car, then a burning one.
vstate, vhealth = "driving", 0
calls.texts = {}
env.draw()
assert(calls.texts["ENGINE DEAD"], "ENGINE DEAD when the car is wrecked")
vhealth, vfire = 30, true
calls.texts = {}
env.draw()
assert(calls.texts["FIRE! GET OUT"], "fire warning while the hood burns")
vhealth, vfire = 100, false
vstate = "none"
-- Spawned mods' scripts: their draw() runs; the keys they read that the stick, look drag and
-- JUMP / CROUCH don't cover get buttons whose touch areas go to the shim; piloting hides our HUD.
local sPilot, sKeys, sErr, sLive, sDraws, keyRects, sHide, sMouse = false, {"w", "a", "s", "d", "e", "f", "u"}, "", 0, 0, {}, false, true
env.FpScriptState = function() return sPilot, sKeys, sErr, sLive, sHide, sMouse end
env.FpScriptDraw = function() sDraws = sDraws + 1 end
env.FpSetKeyButton = function(i, k, x, y, w, h) keyRects[i] = {k, x, y, w, h} end
calls.texts = {}
env.draw()
assert(sDraws == 0 and not calls.texts["E"] and #keyRects == 0, "no script HUD without live scripts")
sLive = 1
calls.texts, calls.images = {}, {}
env.draw()
assert(sDraws == 1, "the scripts' draw() runs in the HUD frame")
assert(calls.texts["E"] and calls.texts["F"] and calls.texts["U"] and not calls.texts["W"] and not calls.texts["A"], "buttons for E F U, the stick gives W A S D")
assert(#keyRects == 3 and keyRects[1][1] == "e" and keyRects[2][1] == "f" and keyRects[3][1] == "u", "their touch areas go to the shim in order")
assert(keyRects[3][2] + keyRects[3][4] == 2400 - 60 and keyRects[1][3] > 1080 * 0.25 + 84, "right-aligned, below DRIVE's place")
assert(calls.images["fp/rocket-icon.png"], "on foot with a live drone: the weapon HUD stays")
sPilot = true
calls.images = {}
env.draw()
assert(sDraws == 2 and not calls.images["fp/rocket-icon.png"], "piloting: the script's view, no weapon HUD")
-- how to fly: which thumb gives the script which keys, the first 12 s of each piloting
local tNow = 100
env.GetTime = function() return tNow end
sPilot = false
env.draw()
sPilot, calls.texts = true, {}
env.draw()
assert(calls.texts["TOUCH CONTROLS"] and calls.texts["Left thumb, stick:   up = W    down = S    left = A    right = D"]
	and calls.texts["Right thumb, drag:   the mouse"], "piloting shows how the stick and the look drag give the script its keys")
sKeys, sMouse, calls.texts = {"e", "w"}, false, {}
env.draw()
assert(calls.texts["Left thumb, stick:   up = W"] and not calls.texts["Right thumb, drag:   the mouse"], "only the keys and the mouse the script reads")
sKeys, sMouse, tNow, calls.texts = {"w", "a", "s", "d", "e", "f", "u"}, true, 113, {}
env.draw()
assert(not calls.texts["TOUCH CONTROLS"] and calls.texts["E"], "the hint goes after 12 s, the key buttons stay")
env.GetTime = function() return 12.5 end
sDraws = 2
sErr = "kvn.lua:12: boom"
calls.texts = {}
env.draw()
local errShown = false
for t in pairs(calls.texts) do if t:find("kvn.lua:12: boom", 1, true) then errShown = true end end
assert(errShown, "a script error is shown")
sPilot, sErr, sHide = false, "", true
calls.texts, calls.images, keyRects = {}, {}, {}
env.draw()
assert(not calls.images["fp/rocket-icon.png"] and calls.texts["E"] and #keyRects == 3 and sDraws == 4,
	"hud.hide from a script: no weapon HUD; its draw() and key buttons stay")
sPilot, sErr, sLive, keyRects, sHide = false, "", 0, {}, false
-- The Spawn panel (spawn.lua) from the pause menu: sources, categories, items,
-- search; Spawn resumes the game, a refusal keeps the panel open with the reason.
local spawned, spawnOk, spawnMsg = nil, true, ""
local catalog = {
	{key = "car:1", name = "Pickup", category = "Car", source = "Built-in", mod = false},
	{key = "car:2", name = "Front loader", category = "Heavy machinery", source = "Built-in", mod = false},
	{key = "pelm-kvn:MOD/kvn.xml", name = "KVN", category = "Drone", source = "[Pelm] Fiber-Optic KVN Kamikaze Drone", mod = true},
}
env.FpSpawnCatalog = function() return catalog, 11, spawnMsg end
env.FpSpawnItem = function(k) spawned = k return spawnOk end
-- the pure filters
local srcs = env.spawnSources(catalog)
assert(srcs[1] == "All" and srcs[2] == "Built-in" and srcs[3] == "[Pelm] Fiber-Optic KVN Kamikaze Drone" and #srcs == 3, "sources")
local cats, items = env.spawnFilter(catalog, "Built-in", "", "")
assert(#cats == 3 and cats[1].name == "Car" and cats[2].name == "Drone" and not cats[2].live and cats[3].live, "categories, Drone dim for Built-in")
assert(#items == 2 and items[1].name == "Front loader" and items[2].name == "Pickup", "built-in items sorted")
cats, items = env.spawnFilter(catalog, "All", "", "kvn")
assert(#items == 1 and items[1].key == "pelm-kvn:MOD/kvn.xml", "search finds the drone")
cats, items = env.spawnFilter(catalog, "All", "Car", "")
assert(#items == 1 and items[1].name == "Pickup", "category filter")
-- the button replaces Spawn car
env.UiGetMousePos = function() return mouse.x - cur.x, mouse.y - cur.y end
local textX = {}
local plainText = env.UiText
env.UiText = function(t) plainText(t) textX[t] = cur.x end
reg["game.paused"] = true
env.pauseMenuAlpha = 1
calls.enabled = true
calls.buttons, calls.commands, calls.texts = {}, {}, {}
env.draw()
assert(calls.buttons["Spawn"] and not calls.buttons["Spawn car  +"], "Spawn in the pause menu")
press = "Spawn"
env.draw()
assert(env.gSpawn.open, "Spawn opens the panel")
calls.buttons, calls.texts = {}, {}
env.draw()
assert(calls.texts["SPAWN"] and calls.texts["Source"] and calls.texts["Category"] and calls.texts["Item"], "panel columns")
assert(calls.texts["KVN"] and calls.texts["Pickup"] and calls.texts["Built-in"] and calls.texts["Drone"], "panel lists everything under All")
-- A tap as the phone's engine reports it (App::updateTouchControls in menus): the finger's
-- position, pressed, while it is down; in the frame it lifts the position is the window's
-- stale mouse position (touches never move it), not the finger's.
local function tap(label)
	mouse.x, mouse.y = textX[label] + 5, calls.texts[label]
	mouse.down, mouse.pressed = true, true
	env.draw()
	mouse.pressed = false
	env.draw()
	mouse.down = false
	mouse.x, mouse.y = 0, 0
	env.draw()
end
tap("KVN")
assert(env.gSpawn.item == "pelm-kvn:MOD/kvn.xml", "tapping an item selects it: " .. tostring(env.gSpawn.item))
-- a drag scrolls, it does not pick: down on Pickup, move 60 units, lift
env.gSpawn.item = nil
mouse.x, mouse.y = textX["Pickup"] + 5, calls.texts["Pickup"]
mouse.down, mouse.pressed = true, true
env.draw()
mouse.pressed, mouse.y = false, mouse.y - 60
env.draw()
mouse.down, mouse.x, mouse.y = false, 0, 0
env.draw()
assert(env.gSpawn.item == nil, "a drag does not pick a row")
tap("KVN")
calls.texts = {}
env.draw()
assert(calls.texts["Mod: [Pelm] Fiber-Optic KVN Kamikaze Drone    Category: Drone"], "details name the mod and category")
-- a refusal keeps it open with the reason
spawnOk, spawnMsg = false, "No room in front of you"
press, calls.commands, calls.texts = "Spawn", {}, {}
env.draw()
calls.texts = {}
env.draw()
assert(spawned == "pelm-kvn:MOD/kvn.xml" and env.gSpawn.open and #calls.commands == 0 and calls.texts["No room in front of you"], "refused: stays open, says why")
-- source filter: tap Built-in, the drone leaves the Item column
tap("Built-in")
calls.texts = {}
env.draw()
assert(env.gSpawn.source == "Built-in" and not calls.texts["KVN"] and calls.texts["Pickup"], "Built-in source")
-- spawn the pickup: the game resumes
spawnOk, spawnMsg = true, ""
tap("Pickup")
press, calls.commands = "Spawn", {}
env.draw()
assert(spawned == "car:1" and not env.gSpawn.open and calls.commands[#calls.commands] == "game.unpause", "Spawn spawns and resumes")
-- Exit closes the panel and leaves the game paused
press = "Spawn" env.draw()
press, calls.commands = "Exit", {}
env.draw()
assert(not env.gSpawn.open and #calls.commands == 0, "Exit closes")
env.UiText = plainText
env.FpSpawnCatalog, env.FpSpawnItem = nil, nil
calls.buttons = {}
env.draw()
assert(not calls.buttons["Spawn"], "no Spawn button without the shim's catalog")
reg["game.paused"] = false
env.pauseMenuAlpha = 0
print("hud first-person checks passed")

-- ---- Health, death, multiplayer HUD, chat and the pause player list ----
local health, dead, deathText, deadT = 100, false, "", 0
env.FpGetHealth = function() return health, dead, deathText, deadT end
reg["options.extra.fpsoverlay"] = 0
local function frame() calls.texts = {} calls.buttons = {} env.draw() end

frame()
assert(calls.texts["100 HP"], "single player shows the health bar")
assert(not calls.texts["Chat"], "no chat outside multiplayer")
health, dead, deathText, deadT = 0, true, "Killed by Bob (Rifle)", 2.2
frame()
assert(calls.texts["Killed by Bob (Rifle)"] and calls.texts["Respawning in 3"], "death screen names the killer")
health, dead, deathText, deadT = 64, false, "", 0

local status, isHost = "joined", false
local captured, chatSent, kicked, stopped = false, nil, nil, false
local chatRect, chatTap = nil, false
env.FpSetChatButton = function(x, y, w, h) chatRect = {x, y, w, h} end
env.FpTakeChatTap = function() local t = chatTap chatTap = false return t end
local pvpOn = true
env.FpNetStatus = function() return status, "minecraft_village", isHost, pvpOn, 2, 2 end
env.FpNetPlayers = function()
	return { {id=1, name="Bob", health=80, alive=true, host=true, me=false, tool=2, onscreen=true, x=0.5, y=0.4},
	         {id=2, name="Zyl", health=64, alive=true, host=false, me=true, tool=6, onscreen=false, x=0, y=0} }
end
env.FpNetMessages = function() return { {text="Bob: hi there", age=1, kind=0}, {text="Bob joined", age=12, kind=1} } end
env.FpNetChat = function(t) chatSent = t end
env.FpSetUiCapture = function(on) captured = on end
env.FpNetKick = function(id, ban) kicked = {id, ban} end
env.FpNetSetPvp = function() end
env.FpNetMyIps = function() return {"K0M3-J117"} end
env.FpNetStop = function() stopped = true status = "off" end

frame()
assert(calls.texts["64 HP"], "health bar in a PVP game")
pvpOn = false
frame()
assert(not calls.texts["64 HP"], "no health bar with PVP off")
assert(calls.texts["Bob"], "name tags still shown")
pvpOn = true
assert(calls.texts["Bob"] and calls.texts["Rifle"], "name tag with the weapon in hand")
assert(not calls.texts["Zyl"], "no tag over yourself")
assert(calls.texts["Bob: hi there"], "chat feed shown")
chatTap = true
frame()
assert(captured and env.gKb.open, "Chat opens the keyboard and takes the touch input")
frame()
assert(calls.buttons["q"] and calls.buttons["Send"], "keyboard keys drawn")
press = "h" frame()
press = "i" frame()
assert(env.gKb.text == "hi", "typing: '" .. env.gKb.text .. "'")
press = "Send" frame()
assert(chatSent == "hi" and not captured and not env.gKb.open, "Send posts the message and gives input back")

-- The shim owns the Chat button's touches: it gets the drawn box, and its tap opens chat.
frame()
assert(chatRect and chatRect[1] == 40 and chatRect[3] == 150 and chatRect[4] == 54, "Chat box handed to the shim")
assert(not env.gKb.open, "no tap, no keyboard")
chatTap = true
frame()
assert(captured and env.gKb.open, "a native Chat tap opens the keyboard")
press = "Send" frame()
env.gKb.open = false
captured = false

-- Host's pause menu: player list with Kick / Ban, Stop server.
status, isHost = "hosting", true
reg["game.paused"] = true
env.pauseMenuAlpha = 1
frame()
assert(calls.texts["Players (2/8)"] and calls.texts["80 HP"], "pause menu lists players with health")
pvpOn = false
frame()
assert(calls.texts["Players (2/8)"] and not calls.texts["80 HP"], "no health in the list with PVP off")
pvpOn = true
frame()
assert(calls.buttons["Stop server"] and calls.buttons["PVP: On"], "host controls")
press = "Ban"
frame()
assert(kicked and kicked[1] == 1 and kicked[2] == true, "ban the other player")

-- No accounts: no Report button or profile card; the list and the name tags show the typed names.
env.FpNetPlayers = function()
	return { {id=1, name="Bob", health=80, alive=true, host=true, me=false, tool=2, onscreen=true, x=0.5, y=0.4},
	         {id=2, name="Zyl", health=64, alive=true, host=false, me=true, tool=6, onscreen=false, x=0, y=0} }
end
isHost = false
frame()
assert(calls.texts["Bob (host)"] and not calls.buttons["Report"], "the plain name in the list, no Report")
reg["game.paused"] = false
env.pauseMenuAlpha = 0
frame()
assert(calls.texts["Bob"], "name tag shows the typed name")
isHost = true

-- Kicked: tell the player, then back to the menu with the reason.
status = "kicked"
for i = 1, 200 do frame() end
assert(stopped and calls.commands[#calls.commands] == "game.exitlevel", "leaves the level after being kicked")
assert(reg["game.mpnotice"] == "You were kicked from the server", "the menu gets the reason")
print("hud multiplayer checks passed")

-- Keyboard on raw touches (FpUiTouches): every finger counts, wherever it lands,
-- so two keys tapped in the same frame both type. Plus paste and copy.
local taps, clip = {}, nil
calls.textPos = {}
local plainText = env.UiText
env.UiText = function(t) plainText(t) calls.textPos[t] = {x=cur.x, y=cur.y} end
env.FpUiTouches = function() local t = taps taps = {} return t, {} end
env.FpClipboardSet = function(t) clip = t return true end
env.FpClipboardGet = function() return clip end
local function tap(label)
	local p = calls.textPos[label]
	assert(p, "key not drawn: " .. label)
	taps[#taps + 1] = {x=p.x, y=p.y}
end
status, isHost = "joined", false
reg["game.paused"] = false
stopped = false
chatTap = true
frame()
assert(env.gKb.open, "chat keyboard open (native touches)")
frame()
assert(not calls.buttons["q"], "keys no longer use the engine's single-pointer buttons")
tap("h") tap("i") frame()
assert(env.gKb.text == "hi", "two fingers in one frame type both keys: '" .. env.gKb.text .. "'")
tap("z") tap("?") tap("1") frame()
assert(env.gKb.text == "hiz?1", "corner keys work: '" .. env.gKb.text .. "'")
clip = "  yo\n"
tap("Paste") frame()
assert(env.gKb.text == "hiz?1yo", "paste appends the clipboard on one line: '" .. env.gKb.text .. "'")
tap("Copy") frame()
assert(clip == "hiz?1yo", "copy puts the text on the clipboard")
-- A tap in the gap between two keys still hits one of them.
local a, b = calls.textPos["q"], calls.textPos["w"]
taps[1] = {x=(a.x + b.x) / 2 - 2, y=a.y}
frame()
assert(env.gKb.text == "hiz?1yoq", "a tap in the gap is not lost: '" .. env.gKb.text .. "'")
tap("Send") frame()
assert(chatSent == "hiz?1yoq" and not env.gKb.open, "Send with a touch")

-- Code keyboard: capitals, pasted codes upper-cased.
env.kbOpen("Join code", "", 12, "code")
frame()
clip = "k0m3-j117"
env.gKb.open = true
env.kbOpen("Join code", "", 12, "code")
env.UiWidth = function() return 2400 end
calls.textPos = {}
env.kbDraw()
tap("Paste")
env.kbDraw()
assert(env.gKb.text == "K0M3-J117", "pasted code upper-cased: '" .. env.gKb.text .. "'")
env.gKb.open = false

-- The host copies the join code from the pause menu.
status, isHost = "hosting", true
env.FpNetMyIps = function() return {"K0M3-J117"} end
reg["game.paused"] = true
env.pauseMenuAlpha = 1
clip = nil
frame()
assert(calls.buttons["Copy"], "pause menu has a Copy button for the join code")
press = "Copy"
frame()
assert(clip == "K0M3-J117", "Copy puts the join code on the clipboard")
reg["game.paused"] = false
env.pauseMenuAlpha = 0
-- FPS overlay: the ray-tracing state (as App::rayTracingOn) and the build.
local function overlayText()
	for t in pairs(calls.texts) do if type(t) == "string" and t:find("Render quality:", 1, true) then return t end end
end
reg["options.extra.fpsoverlay"] = 1
for _, c in ipairs({{-1, "Ray tracing: On"}, {1, "Ray tracing: On"}, {0, "Ray tracing: Off"}}) do
	reg["options.gfx.raytracing"] = c[1]
	calls.texts = {}
	env.draw()
	local t = overlayText()
	assert(t and t:find(c[2], 1, true) and t:find("Build: first person v", 1, true), "overlay for ray tracing " .. c[1] .. ": " .. tostring(t))
end
reg["options.extra.fpsoverlay"] = 0
-- v64: the moving-shadow time, appended after the debris hits (older layouts end at 17 values).
local perf17 = env.FpGetPerf
env.FpGetPerf = function() return 90, 370, 6.2, 31, 0, 2, 41, 70, 12, 20, 8, 15, 4200, 180, 40, 9, 3, 1.4, 6 end
reg["options.extra.fpsoverlay"] = 1
calls.texts = {}
env.draw()
local t = overlayText()
assert(t and t:find("Moving shadows: 1.4 ms (worst 6)", 1, true) and t:find("Debris hits: 6 carved of 40", 1, true),
	"moving-shadow time in the overlay, the other lines where they were: " .. tostring(t))
env.FpGetPerf = perf17
calls.texts = {}
env.draw()
assert(not overlayText():find("Moving shadows", 1, true), "an older shim: no such line")
-- v90: the driven car's lamp lights (values 32-34: how many it casts, how many were drawn or -1, why not)
for _, c in ipairs({{4, 4, 0, "Car lights: 4 of 4"}, {2, -1, 0, "Car lights: off (the engine's lamp pass did not run)"},
		{2, 0, 2, "Car lights: off (the G-buffer was not found)"}, {0, 0, 0, nil}}) do
	env.FpGetPerf = function() return 90, 370, 6.2, 31, 0, 2, 41, 70, 12, 20, 8, 15, 4200, 180, 40, 9, 3, 1.4, 6, 0.5, 2,
		3.1, 7, 0.0, 0.1, 12.5, 20, 1.0, 6.0, 5.5, 1, c[1], c[2], c[3] end
	calls.texts = {}
	env.draw()
	local t = overlayText()
	if c[4] then
		assert(t and t:find(c[4], 1, true) and t:find("GPU: 12.5 ms", 1, true), "the car lights line: " .. tostring(t))
	else
		assert(t and not t:find("Car lights", 1, true), "no car lights line while none cast light: " .. tostring(t))
	end
end
env.FpGetPerf = perf17
-- v92: the flares, and the viewport they went through when the 3D picture's is not the UI's; v93: and the
-- engine's barrel distortion they followed (-1 or nothing: its pass did not run)
env.FpGetPerf = function() return 90, 370, 6.2, 31, 0, 2, 41, 70, 12, 20, 8, 15, 4200, 180, 40, 9, 3, 1.4, 6, 0.5, 2,
	3.1, 7, 0.0, 0.1, 12.5, 20, 1.0, 6.0, 5.5, 1, 4, 4, 0 end
for _, c in ipairs({{{2, 0, 0, 2400, 1080, 0, 0, 2400, 1080}, "Flares: 2", "3D picture"},
		{{2, -126, -57, 2652, 1194, 0, 0, 2400, 1080}, "Flares: 2 in the 3D picture's 2652x1194 at -126,-57 (the UI's 2400x1080 at 0,0)", nil},
		{{8, 0, 0, 2400, 1080, 0, 0, 2400, 1080, 1}, "Flares: 8, through the barrel distortion (1.00)", "3D picture"},
		{{8, 0, 0, 2400, 1080, 0, 0, 2400, 1080, -1}, "Flares: 8", "barrel"},
		{{0, 0, 0, 2400, 1080, 0, 0, 2400, 1080, 1}, nil, "Flares"}}) do
	env.FpFlareInfo = function() return (table.unpack or unpack)(c[1]) end
	calls.texts = {}
	env.draw()
	local t = overlayText()
	assert(t, "the overlay drawn")
	if c[2] then assert(t:find(c[2], 1, true), "the flares line: " .. t) end
	if c[3] then assert(not t:find(c[3], 1, true), "the flares line without " .. c[3] .. ": " .. t) end
end
env.FpFlareInfo = nil
env.FpGetPerf = perf17
reg["options.extra.fpsoverlay"] = 0
print("hud overlay checks passed")
print("hud keyboard and clipboard checks passed")

-- v75: the Sky panel (sky.lua). Every frame the HUD hands the saved setting to the shim; the
-- pause menu's Sky opens the panel (no blur: the level shows the change); a slider moved with the
-- sky off switches it on; presets and Level's sun set it; Back returns to the pause menu.
local skySet
local weatherSet
env.SetInt = function(k, v) reg[k] = v end
env.FpSetSky = function(on, m, hd, ht, b) skySet = {on, m, hd, ht, b} end
env.FpSetWeather = function(r, f) weatherSet = {r, f} end
env.FpSkyLevel = function(ht) assert(ht == 55, "Level's sun asks at the set height") return 690.4, 344.4, 56 end
local optPress, prevOptButton = nil, env.optButton
env.optButton = function(id) if id == optPress then optPress = nil return true end return false end
local blurs = 0
local skyTextX, prevUiText = {}, env.UiText
env.UiText = function(t) calls.texts[t] = cur.y skyTextX[t] = cur.x end
env.UiBlur = function() blurs = blurs + 1 end
reg["game.paused"] = false
env.pauseMenuAlpha = 0
env.draw()
assert(skySet and skySet[1] == false and skySet[2] == 600 and skySet[3] == 0 and skySet[4] == 55 and skySet[5] == 100,
	"first run: the sky off, 10:00, heading 0, height 55, 100%")
assert(weatherSet and weatherSet[1] == 0 and weatherSet[2] == 0, "first run: no rain, no fog (v95)")
reg["game.paused"] = true
env.pauseMenuAlpha = 1
calls.buttons = {}
env.draw()
assert(calls.buttons["Sky"], "Sky in the pause menu")
press = "Sky"
env.draw()
assert(env.gSky.open, "Sky opens the panel")
calls.texts, calls.buttons, blurs = {}, {}, 0
env.draw()
assert(calls.texts["SKY & WEATHER"] and calls.texts["Custom sky"] and calls.texts["Time of day"] and calls.texts["Sun direction"]
	and calls.texts["Sun height"] and calls.texts["Brightness"] and calls.texts["Rain"] and calls.texts["Fog"], "the panel's rows")
assert(calls.texts["Rain"] - calls.texts["Brightness"] == 56 and calls.texts["Fog"] - calls.texts["Rain"] == 56,
	"Rain and Fog: two more rows under Brightness")
assert(calls.texts["10:00"] and calls.texts["55°"] and calls.texts["100%"] and calls.texts["0%"] and calls.texts["Off"], "the values")
assert(blurs == 0 and not calls.buttons["Continue"], "no blur, no pause box behind it")
-- drag the time slider half its track (280 units: half the day) with the sky off
local rowX, rowY = skyTextX["Time of day"] - 18, calls.texts["Time of day"] - 25
mouse.x, mouse.y, mouse.down, mouse.pressed = rowX + 316 + 20, rowY + 25, true, true
env.draw()
mouse.pressed = false
mouse.x = mouse.x + 140
env.draw()
mouse.down = false
env.draw()
assert(reg["options.fp.sky.time"] == 1320, "half the track is half the day: " .. tostring(reg["options.fp.sky.time"]))
assert(reg["options.fp.sky.on"] == 1 and skySet[1] == true and skySet[2] == 1320, "moving it switched the sky on, and the shim has it")
mouse.x, mouse.y = 0, 0
calls.texts = {}
env.draw()
assert(calls.texts["22:00"] and calls.texts["On"], "the panel shows 22:00, On")
-- Sunset, then the level's own sun
optPress = "sky.preset.3"
env.draw()
assert(reg["options.fp.sky.time"] == 1060 and skySet[2] == 1060, "Sunset: 17:40")
optPress = "sky.level"
env.draw()
assert(reg["options.fp.sky.time"] == 690 and reg["options.fp.sky.heading"] == 344 and reg["options.fp.sky.height"] == 56
	and skySet[1] == true and skySet[2] == 690 and skySet[3] == 344 and skySet[4] == 56, "Level's sun: 11:30, 344°, 56°")
-- the switch: off puts the level's sky back (the shim told so), the values stay
optPress = "options.fp.sky.on"
env.draw()
assert(reg["options.fp.sky.on"] == 0 and skySet[1] == false and skySet[2] == 690, "Custom sky off")
-- v95: the Rain slider dragged half its track (140 of 280 units: 50%) with the sky off: the shim has the
-- weather at once, and Custom sky stays off (the weather greys the level's own sun)
calls.texts = {}
env.draw()
rowX, rowY = skyTextX["Rain"] - 18, calls.texts["Rain"] - 25
mouse.x, mouse.y, mouse.down, mouse.pressed = rowX + 316 + 20, rowY + 25, true, true
env.draw()
mouse.pressed = false
mouse.x = mouse.x + 140
env.draw()
mouse.down = false
env.draw()
assert(reg["options.fp.weather.rain"] == 50 and weatherSet[1] == 50 and weatherSet[2] == 0,
	"half the Rain track is 50%, and the shim has it: " .. tostring(reg["options.fp.weather.rain"]))
assert(reg["options.fp.sky.on"] == 0 and skySet[1] == false, "moving the rain leaves Custom sky off")
reg["options.fp.weather.fog"] = 140
env.draw()
assert(weatherSet[2] == 100, "a saved value out of range reaches the shim clamped")
reg["options.fp.weather.fog"] = 30
mouse.x, mouse.y = 0, 0
calls.texts = {}
env.draw()
assert(calls.texts["50%"] and calls.texts["30%"] and weatherSet[1] == 50 and weatherSet[2] == 30, "the panel shows Rain 50%, Fog 30%")
-- Back: the pause menu again; unpausing closes the panel too
optPress = "sky.back"
env.draw()
assert(not env.gSky.open, "Back closes the panel")
calls.buttons = {}
env.draw()
assert(calls.buttons["Continue"] and calls.buttons["Sky"], "the pause menu is back")
env.gSky.open = true
reg["game.paused"] = false
env.draw()
assert(not env.gSky.open, "unpausing closes it")
env.pauseMenuAlpha = 0
-- the saved setting holds: a new level's HUD (init) hands it over at once
skySet = nil
weatherSet = nil
env.init()
assert(skySet and skySet[1] == false and skySet[2] == 690 and skySet[3] == 344, "init applies the saved setting")
assert(weatherSet and weatherSet[1] == 50 and weatherSet[2] == 30, "and the saved weather")
-- a shim without the weather (an older library): the panel has no Rain or Fog rows, nothing called
env.FpSetWeather, weatherSet = nil, nil
reg["game.paused"] = true
env.pauseMenuAlpha = 1
env.gSky.open = true
calls.texts = {}
env.draw()
assert(calls.texts["Brightness"] and not calls.texts["Rain"] and not calls.texts["Fog"] and weatherSet == nil, "no FpSetWeather: no weather rows")
env.gSky.open = false
reg["game.paused"] = false
env.pauseMenuAlpha = 0
env.draw()
-- without the shim: no Sky button, nothing called
env.FpSetSky, env.FpSkyLevel = nil, nil
reg["game.paused"] = true
env.pauseMenuAlpha = 1
calls.buttons = {}
env.draw()
assert(not calls.buttons["Sky"], "no shim: no Sky button")
reg["game.paused"] = false
env.pauseMenuAlpha = 0
print("hud sky panel checks passed")

-- v78: the Map panel (bmapview.lua), a BeamNG map's draw distance and detail. No Map button
-- without the shim or without a BeamNG map; the pills set the shim's view (it keeps the setting);
-- Back, unpausing or the map going away close the panel.
local mapView, mapSet = nil, {}
reg["game.paused"] = true
env.pauseMenuAlpha = 1
calls.buttons = {}
env.draw()
assert(not calls.buttons["Map"], "no shim: no Map button")
env.FpMapView = function() if mapView then return mapView[1], mapView[2] end return nil end
env.FpSetMapView = function(d, k) mapSet[#mapSet + 1] = {d, k} mapView = {d, k} end
calls.buttons = {}
env.draw()
assert(not calls.buttons["Map"], "no BeamNG map: no Map button")
mapView = {1000, 1}
calls.buttons = {}
env.draw()
assert(calls.buttons["Map"], "a BeamNG map: Map in the pause menu")
press = "Map"
env.draw()
assert(env.gMapView.open, "Map opens the panel")
calls.texts, calls.buttons, blurs = {}, {}, 0
env.draw()
assert(calls.texts["MAP"] and calls.texts["DRAW DISTANCE"] and calls.texts["DETAIL"], "the panel's rows")
assert(calls.texts["250 m"] and calls.texts["1 km"] and calls.texts["2 km"] and calls.texts["Low"] and calls.texts["Normal"]
	and calls.texts["High"], "the choices")
assert(blurs == 0 and not calls.buttons["Continue"] and #mapSet == 0, "no blur, no pause box, nothing set by looking")
optPress = "mapview.dist.1"
env.draw()
assert(#mapSet == 1 and mapSet[1][1] == 250 and mapSet[1][2] == 1, "250 m keeps the detail")
optPress = "mapview.detail.3"
env.draw()
assert(#mapSet == 2 and mapSet[2][1] == 250 and mapSet[2][2] == 2, "High keeps the distance")
env.draw()
assert(#mapSet == 2, "nothing set again while nothing is pressed")
optPress = "mapview.back"
env.draw()
assert(not env.gMapView.open, "Back closes the panel")
calls.buttons = {}
env.draw()
assert(calls.buttons["Continue"] and calls.buttons["Map"], "the pause menu is back")
env.gMapView.open = true
mapView = nil
env.draw()
assert(not env.gMapView.open, "the map gone (level left): the panel closes")
env.gMapView.open = true
reg["game.paused"] = false
env.draw()
assert(not env.gMapView.open, "unpausing closes it")
env.FpMapView, env.FpSetMapView = nil, nil
print("hud map panel checks passed")

-- v80: the Spawn panel's Damage pills (spawn.lua), shown only while a soft-body car is selected; a pill
-- sets the shim's damage setting (it saves it and applies it to the cars already out too).
local dmg, dmgSet = 0.4, {}
env.FpCarDamage = function() return dmg end
env.FpSetCarDamage = function(s) dmgSet[#dmgSet + 1] = s dmg = s end
local prevCatalog = env.FpSpawnCatalog
local dmgCatalog = {
	{key = "car:1", name = "Pickup", category = "Car", source = "Built-in", mod = false},
	{key = "sb:0", name = "Ibishu Covet", category = "Soft-body car", source = "BeamNG", mod = false},
}
env.FpSpawnCatalog = function() return dmgCatalog, 3, "" end
reg["game.paused"] = true
env.pauseMenuAlpha = 1
env.spawnOpen()
env.gSpawn.source, env.gSpawn.category, env.gSpawn.search = "All", "", ""
env.gSpawn.item = "car:1"
calls.texts = {}
env.draw()
assert(env.gSpawn.open and calls.texts["Pickup"] and not calls.texts["Damage"], "no Damage pills for an engine vehicle")
env.gSpawn.item = "sb:0"
calls.texts = {}
env.draw()
assert(calls.texts["Damage"] and calls.texts["Low"] and calls.texts["Normal"] and calls.texts["High"], "Damage pills for a soft-body car")
assert(#dmgSet == 0, "nothing set by looking")
optPress = "spawndmg3"
env.draw()
assert(#dmgSet == 1 and dmgSet[1] == 0.2, "High sets 0.2")
optPress = "spawndmg1"
env.draw()
assert(#dmgSet == 2 and dmgSet[2] == 1.0, "Low sets BeamNG's values (1.0)")
env.draw()
assert(#dmgSet == 2 and env.gSpawn.open, "nothing set again while nothing is pressed; the panel stays")
env.FpCarDamage, env.FpSetCarDamage = nil, nil
calls.texts = {}
env.draw()
assert(not calls.texts["Damage"], "no shim: no Damage pills")

env.FpSpawnCatalog = prevCatalog
env.gSpawn.open = false
reg["game.paused"] = false
print("hud damage pills checks passed")
env.pauseMenuAlpha = 0
env.optButton, env.UiBlur, env.UiText = prevOptButton, nil, prevUiText
