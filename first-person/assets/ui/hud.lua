#include "options.lua"
#include "keyboard.lua"
#include "textfit.lua"
#include "spawn.lua"
#include "sky.lua"
#include "bmapview.lua"

-- Ours: shown in the FPS overlay, so a screenshot says which build it came from.
FP_BUILD = "v83"

function init()
	villageColorSync()
	skySync()
	sFrame = 0
	--game.respawn
	--game.deploy
	--Command("game.startlevel", "test")
	--Command("game.path.stop")
	--Command("game.map.enabled", true)

	gPaused = false
	gPauseHeight = 500

	pauseMenuAlpha = 0
	optionsAlpha = 0
end


function update()
	sFrame = sFrame + 1
end

function pauseMenu()
	local paused = GetBool("game.paused")
	if paused and not gPaused then
		SetValue("pauseMenuAlpha", 1, "easeout", 0.25)
		gPaused = true
		UiSound("hud/pause-on.ogg")
		optionsAlpha = 0
	end
	if not paused and gPaused then
		SetValue("pauseMenuAlpha", 0, "easein", 0.25)
		gPaused = false
		Command("game.player.health", 0)
		--Command("game.startlevel", "test")
		--Command("game.path.stop", true)
		UiSound("hud/pause-off.ogg")
	end
	local visible = pauseMenuAlpha
	if not paused then gSpawn.open = false gSky.open = false gMapView.open = false end
	if visible == 0 then return end

	UiModalBegin()
	if gSpawn.open then
		UiPush()
			UiBlur(visible)
			local r = spawnPanel()
		UiPop()
		UiModalEnd()
		if r == "spawned" then Command("game.unpause") end
		return
	end
	-- Ours: the Sky panel (sky.lua), with no blur: the level shows each change behind it.
	if gSky.open then
		UiPush()
			skyPanel()
		UiPop()
		UiModalEnd()
		return
	end
	-- Ours: the Map panel (bmapview.lua), a BeamNG map's draw distance and detail, no blur either.
	if gMapView.open then
		UiPush()
			mapViewPanel()
		UiPop()
		UiModalEnd()
		return
	end

	UiMute(visible, false)
	
	UiPush()
		UiBlur(visible)
		UiColor(0.7,0.7,0.7, 0.25*visible)
		UiRect(UiWidth(), UiHeight())
		UiColorFilter(1,1,1,visible*(1-optionsAlpha))

		UiTranslate(UiCenter() - mpPauseShift(), UiMiddle())
		UiAlign("center middle")
		UiColor(.0, .0, .0, 0.7*visible)
		UiScale(1, visible)
		UiImageBox("common/box-solid-shadow-50.png", 350, gPauseHeight, -50, -50)
		UiWindow(350, gPauseHeight)

		UiAlign("top left")
		-- (Not in multiplayer: the player list beside the box takes taps too.)
		if optionsAlpha == 0 and not UiIsMouseInRect(UiWidth(), UiHeight()) and UiIsMousePressed() and not (mpActive ~= nil and mpActive()) then
			Command("game.unpause")
		end

		UiPush()
			UiAlign("center middle")
			UiTranslate(UiWidth()/2, 80)

			UiFont("font/regular.ttf", 26)

			UiColor(1, 1, 1)

			local bw = 230
			local bh = 40
			local space = 7
			local sep = 20

			UiColor(.7, 1, .8, 0.2)
			UiImageBox("common/box-solid-6.png", 200, bh, 6, 6)
			UiColor(1,1,1)

			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
			if UiTextButton("Continue", 200, bh) then
				Command("game.unpause")
			end

			UiTranslate(0, bh+space)

			if UiTextButton("Options", 200, bh) then
				SetValue("optionsAlpha", 1, "easeout", 0.25)
			end
			UiTranslate(0, bh+space)

			-- Ours: the Spawn panel (spawn.lua): the level's vehicles and objects and
			-- the items of installed mods.
			if FpSpawnCatalog ~= nil and FpIsActive ~= nil and FpIsActive() then
				if UiTextButton("Spawn", 200, bh) then
					UiSound("common/click.ogg")
					spawnOpen()
				end
				UiTranslate(0, bh+space)
			end

			-- Ours: the Sky panel (sky.lua): the time of day and the sun, the sky to match.
			if FpSetSky ~= nil then
				if UiTextButton("Sky", 200, bh) then
					UiSound("common/click.ogg")
					skyOpen()
				end
				UiTranslate(0, bh+space)
			end

			-- Ours: the Map panel (bmapview.lua), only while a BeamNG map is loaded.
			if mapViewAvailable() then
				if UiTextButton("Map", 200, bh) then
					UiSound("common/click.ogg")
					mapViewOpen()
				end
				UiTranslate(0, bh+space)
			end

			local quitLabel = "Main menu"
			if mpActive ~= nil and mpActive() then
				local _, _, isHost = FpNetStatus()
				quitLabel = isHost and "Stop server" or "Leave server"
			end
			if UiTextButton(quitLabel, 200, bh) then
				if FpNetStop ~= nil then FpNetStop() end
				UiSound("common/click.ogg")
				Command("game.exitlevel")
			end

			-- Ours, not in the original: "Physics paint" marks objects with the
			-- middle mouse button, and this writes them out as a standalone
			-- simulation file. Only shown when something is actually marked.
			if GetInt("game.paint.count") > 0 then
				UiTranslate(0, bh+space)
				UiColor(1, 0.8, 0.8)
				if UiTextButton("Extract physic simulation", 260, bh) then
					UiSound("common/click.ogg")
					Command("game.paint.extract")
				end
				UiColor(1, 1, 1)
			end

			_,gPauseHeight = UiGetRelativePos()
			gPauseHeight = gPauseHeight + 80
		UiPop()
	UiPop()
	
	mpPausePanel(visible * (1 - optionsAlpha))

	if not drawOptions(optionsAlpha, false) then
		SetValue("optionsAlpha", 0, "easein", 0.25)
	end

	UiModalEnd()
end

-- Ours: first-person HUD. The Fp* functions are registered by the native
-- shim (first-person/native/fp_shim.cpp); without it this draws nothing.
-- The shim also draws the held weapon in 3D and the FIRE touch button.
gFpTools = {
	{name="Sledge", img="sledge"},
	{name="Rifle", img="gun"},
	{name="Shotgun", img="shotgun"},
	{name="Pipe bomb", img="pipebomb"},
	{name="Bomb", img="bomb"},
	{name="Rocket", img="rocket"},
}

-- Text with a dark drop shadow. Not UiTextShadow: in this engine that name is
-- bound to the plain text function, so UiTextShadow(0, ...) printed a "0".
function fpShadowText(text, r, g, b)
	UiPush()
		UiTranslate(2, 2)
		UiColor(0, 0, 0, 0.7)
		UiText(text)
	UiPop()
	UiColor(r, g, b, 0.95)
	UiText(text)
end

function firstPersonHud()
	if FpSetEnabled == nil then return end
	local want = GetBool("game.freecam") and not GetBool("game.physicstest")
		and GetInt("options.extra.flymode") ~= 1
	FpSetEnabled(want)
	-- Held and placed items follow the game's own depth-of-field setting.
	if FpSetDof ~= nil then FpSetDof(GetInt("options.gfx.dof") == 1) end
	mpWatch()
	if not want or not FpIsActive() or GetBool("game.paused") then return end
	-- A spawned mod's script hides the game's HUD (hud.hide; the KVN while flying): health,
	-- weapons and crosshair go, its own HUD and the buttons for its keys stay.
	local hidden = FpScriptState ~= nil and select(5, FpScriptState()) == true
	if not hidden and fpPlayHud() then return end
	if fpScriptHud() or hidden then return end

	-- Vehicles: DRIVE (or RIDE as the passenger) beside one; inside, the driving HUD (fpDriveHud), no weapon.
	local vstate, kmh, carHealth, burning = "none", 0, 100, false
	if FpVehicle ~= nil then vstate, kmh, carHealth, burning = FpVehicle() end
	carHealth = carHealth or 100
	local inside = vstate == "driving" or vstate == "riding"
	if vstate ~= "none" and not inside then driveButton(vstate == "nearride" and "RIDE" or "DRIVE") end
	if inside then
		fpDriveHud(vstate, kmh, carHealth, burning)
		return
	end

	local _, _, _, fuse = FpGetState()
	local tool = FpGetTool()
	local info = gFpTools[tool]

	-- Crosshair: every weapon fires through the screen centre. Style, colour and
	-- size come from the HUD tab (fpCrosshair in options.lua). Over something that
	-- can be grabbed it turns into the hand, as on PC; while holding, the hand sits
	-- where the object is held (the shim draws the drag line to it).
	local grab, hx, hy = FpGrab()
	UiPush()
		if grab == 2 then
			UiTranslate(hx * UiWidth(), hy * UiHeight())
		else
			UiTranslate(UiCenter(), UiMiddle())
		end
		if grab > 0 then
			UiAlign("center middle")
			UiColor(1, 1, 1, grab == 2 and 0.8 or 1)
			UiImage("fp/hand.png")
		else
			fpCrosshair()
		end
	UiPop()

	if fuse >= 0 then
		UiPush()
			UiTranslate(UiCenter(), UiMiddle() + 60)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 26)
			fpShadowText(string.format("%.1f", fuse), 1, 0.5, 0.3)
		UiPop()
	end

	-- Weapon bar, top centre.
	local slot, gap = 110, 10
	UiPush()
		UiTranslate(UiCenter() - (#gFpTools*(slot+gap) - gap)/2, 16)
		for i = 1, #gFpTools do
			UiPush()
				if i == tool then UiColor(1, 0.85, 0.3, 0.55) else UiColor(0, 0, 0, 0.45) end
				UiImageBox("common/box-solid-6.png", slot, slot, 6, 6)
				UiColor(1, 1, 1)
				UiTranslate(slot/2, slot/2)
				UiAlign("center middle")
				UiScale(1.0, 1.0)
				UiImage("fp/" .. gFpTools[i].img .. "-icon.png")
			UiPop()
			if UiIsMouseInRect(slot, slot) and UiIsMousePressed() and i ~= tool then
				FpSetTool(i)
				UiSound("common/click.ogg")
			end
			UiTranslate(slot + gap, 0)
		end
	UiPop()
	UiPush()
		UiTranslate(UiCenter(), UiHeight() - 46)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 30)
		fpShadowText(string.upper(info.name), 1, 1, 1)
	UiPop()
end

function draw()
	UiButtonHoverColor(0.8,0.8,0.8,1)
	skySync()
	firstPersonHud()

	-- Ours ("Extra" tab): the readout is a developer overlay, so it is optional
	-- in Freecam - the mode you fly around in - and forced on in the two modes
	-- that exist to be measured, the performance test and the physics test.
	-- (The physics test runs with freecam on, hence the second flag.) When it is
	-- off nothing here is drawn at all, coordinates included.
	local showOverlay = GetInt("options.extra.fpsoverlay") == 1
	if not GetBool("game.freecam") or GetBool("game.physicstest") then
		showOverlay = true
	end

	if showOverlay then
	UiPush()
		UiTranslate(50, 50)
		UiFont("font/bold.ttf", 20)
		local str = ""
		str = str .. "FPS: " .. GetInt("game.graphics.fps") .. "\n"
		str = str .. "CPU Threads: " .. GetInt("game.cpu.threads") .. "\n"
		str = str .. "GPU vendor: " .. GetString("game.graphics.vendor") .. "\n"
		str = str .. "GPU model: " .. GetString("game.graphics.card") .. "\n"
		str = str .. "Resolution: " .. GetInt("game.graphics.width") .. "x" .. GetInt("game.graphics.height") .. "\n"
		str = str .. "Render scale: " .. GetInt("options.gfx.renderscale") .. "\n"
		local quality = "High"
		if GetInt("options.gfx.quality") == 2 then quality = "Medium" end
		if GetInt("options.gfx.quality") == 1 then quality = "Low" end
		-- Ours: step 0 is the simple mesh renderer (Es2Scene), which an ES 3.0
		-- device can now choose as well - see App::init.
		if GetInt("options.gfx.quality") <= 0 then quality = "VeryLow" end
		-- Whichever renderer is really drawing, not what the context could do.
		if GetInt("game.gfx.simple") == 1 then quality = quality .. " (simple renderer)" end
		str = str .. "Render quality: " .. quality .. "\n"
		-- Ours: as App::rayTracingOn - on unless the option is 0 (-1 is auto, on for phones).
		str = str .. "Ray tracing: " .. (GetInt("options.gfx.raytracing") ~= 0 and "On" or "Off") .. "\n"
		str = str .. "Build: first person " .. FP_BUILD .. "\n"
		str = str .. "Bindless textures: " .. GetString("game.graphics.bindless") .. "\n"
		str = str .. "Destroyed voxels: " .. GetInt("game.destroyed")
		-- Ours: frame and physics cost, with the worst frame of the last 2 s, to
		-- tell physics hitches apart from rendering or breaking ones.
		if FpGetPerf ~= nil then
			local p = {FpGetPerf()}
			str = str .. "\n" .. string.format("Frame: %.1f ms (worst %.0f)", p[1], p[2])
			local names = {"Physics", "Breaking", "Particles", "Particle draw", "World draw"}
			for i, name in ipairs(names) do
				str = str .. "\n" .. string.format("%s: %.1f ms (worst %.0f)", name, p[1 + 2*i], p[2 + 2*i])
			end
			str = str .. "\n" .. string.format("Contacts: %d of %d", p[14], p[13])
			-- Ours (v64): time spent moving shadows with their objects (shadow_motion.h).
			if p[18] ~= nil then
				str = str .. "\n" .. string.format("Moving shadows: %.1f ms (worst %.0f)", p[18], p[19])
			end
			if p[15] ~= nil then
				str = str .. "\n" .. string.format("Debris hits: %d carved of %d", p[16] - p[17], p[15])
			end
		end
		-- Ours ("Extra" tab): where the camera is and where it points, so a
		-- screenshot can be placed on the map. Level only - the menu has no
		-- readout to hang it under.
		if GetInt("options.extra.showcoords") == 1 then
			str = str .. "\n" .. string.format("Position: %.2f, %.2f, %.2f",
				GetFloat("game.camera.x"), GetFloat("game.camera.y"), GetFloat("game.camera.z"))
			str = str .. "\n" .. string.format("Rotation: yaw %.1f, pitch %.1f",
				GetFloat("game.camera.yaw"), GetFloat("game.camera.pitch"))
		end
		local w, h = UiGetTextSize(str)

		UiColor(0,0,0,0.5)
		UiImageBox("common/box-solid-10.png", w+40, h+25, 10, 10)
		UiTranslate(20, 30)
		UiColor(1,1,1,0.8)
		UiText(str)
	UiPop()
	end
	-- Ours ("Extra" tab): a crosshair at the exact point the gun fires through
	-- when Scope is on, so a shot can be lined up on a target and reported.
	if GetInt("options.extra.scope") == 1 and not GetBool("game.paused") then
		UiPush()
			UiTranslate(UiCenter(), UiMiddle())
			UiAlign("center middle")
			local gap, len, th = 6, 14, 2
			-- Dark outline first, so the crosshair reads on light surfaces too.
			UiColor(0, 0.15, 0, 0.7)
			UiRect(th+2, 5)
			UiPush() UiTranslate(0, -(gap+len/2)) UiRect(th+2, len+2) UiPop()
			UiPush() UiTranslate(0,  (gap+len/2)) UiRect(th+2, len+2) UiPop()
			UiPush() UiTranslate(-(gap+len/2), 0) UiRect(len+2, th+2) UiPop()
			UiPush() UiTranslate( (gap+len/2), 0) UiRect(len+2, th+2) UiPop()
			UiColor(0.65, 1, 0.15)
			UiRect(th, 3)
			UiPush() UiTranslate(0, -(gap+len/2)) UiRect(th, len) UiPop()
			UiPush() UiTranslate(0,  (gap+len/2)) UiRect(th, len) UiPop()
			UiPush() UiTranslate(-(gap+len/2), 0) UiRect(len, th) UiPop()
			UiPush() UiTranslate( (gap+len/2), 0) UiRect(len, th) UiPop()
		UiPop()
	end

	pauseMenu()
end

-- ---- Health, multiplayer HUD and chat (ours) -------------------------------------
-- The red hurt overlay and the fade to black are drawn natively under this HUD
-- (first-person/native/fx_gl.h); this draws the health bar, the death text,
-- other players' name tags, the chat and kill feed, and the chat keyboard.
gChatOpen = false
gMpEndT = -1

local gToolNames = { "Sledge", "Rifle", "Shotgun", "Pipe bomb", "Bomb", "Rocket" }

function mpActive()
	if FpNetStatus == nil then return false end
	local s = FpNetStatus()
	return s == "hosting" or s == "joined"
end

-- Health matters in single player and in PVP games; a multiplayer game with
-- PVP off has no damage, so no health is shown anywhere.
function healthShown()
	if not mpActive() then return true end
	local _, _, _, pvp = FpNetStatus()
	return pvp == true
end

-- The game ended under us (server closed, kicked, banned, lost): say so, then
-- go back to the menu, which shows the reason again.
function mpWatch()
	if FpNetStatus == nil then return end
	local s = FpNetStatus()
	local why = { closed = "The server was closed", kicked = "You were kicked from the server",
	              banned = "You were banned from the server", timeout = "Lost connection to the server" }
	if why[s] == nil then gMpEndT = -1 return end
	if gMpEndT < 0 then
		gMpEndT = 0
		SetString("game.mpnotice", why[s])
		if gChatOpen then gChatOpen = false FpSetUiCapture(false) end
	end
	gMpEndT = gMpEndT + GetTimeStep()
	UiPush()
		UiTranslate(UiCenter(), UiMiddle())
		UiAlign("center middle")
		UiColor(0, 0, 0, 0.7)
		UiImageBox("common/box-solid-10.png", 700, 120, 10, 10)
		UiFont("font/bold.ttf", 34)
		UiColor(1, 0.7, 0.4)
		UiText(why[s])
	UiPop()
	if gMpEndT > 2.5 then
		gMpEndT = -1
		FpNetStop()
		Command("game.exitlevel")
	end
end

local function healthBar()
	local health, dead = FpGetHealth()
	local w, h = 320, 26
	UiPush()
		UiTranslate(40, UiHeight() - 60)
		UiAlign("left middle")
		UiColor(0, 0, 0, 0.55)
		UiImageBox("common/box-solid-6.png", w + 8, h + 8, 6, 6)
		UiTranslate(4, 0)
		local f = math.max(0, math.min(1, health / 100))
		UiColor(0.75 + 0.25 * (1 - f), 0.15 + 0.6 * f, 0.15, 0.9)
		if f > 0 then UiRect(w * f, h) end
		UiTranslate(w / 2, 0)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 22)
		UiColor(1, 1, 1, 0.95)
		UiText(math.floor(health + 0.5) .. " HP")
	UiPop()
end

local function deathScreen()
	local health, dead, text, t = FpGetHealth()
	if not dead then return end
	local a = math.min(1, t / 1.5)
	UiPush()
		UiTranslate(UiCenter(), UiMiddle() - 40)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 54)
		UiColor(1, 0.25, 0.2, a)
		UiText(text ~= "" and text or "You died")
		UiTranslate(0, 64)
		UiFont("font/regular.ttf", 28)
		UiColor(1, 1, 1, a * 0.8)
		local left = math.max(0, math.ceil(5 - t))
		UiText(left > 0 and ("Respawning in " .. left) or "Respawning...")
	UiPop()
end

local function nameTags()
	local players = FpNetPlayers()
	UiPush()
		UiFont("font/bold.ttf", 22)
		for i = 1, #players do
			local p = players[i]
			if p.onscreen and p.alive then
				local shown = p.name
				UiPush()
					UiTranslate(p.x * UiWidth(), p.y * UiHeight())
					UiAlign("center bottom")
					UiColor(0, 0, 0, 0.6)
					UiTranslate(2, 2)
					UiText(shown)
					UiTranslate(-2, -2)
					UiColor(1, 1, 1, 0.95)
					UiText(shown)
					UiTranslate(0, 22)
					UiFont("font/regular.ttf", 18)
					UiColor(0.85, 0.85, 0.85, 0.9)
					UiText(gToolNames[p.tool] or "")
					if healthShown() then
						UiTranslate(-40, 6)
						UiAlign("left top")
						UiColor(0, 0, 0, 0.6)
						UiRect(80, 7)
						UiColor(0.9, 0.2, 0.2, 0.9)
						UiRect(80 * math.max(0, math.min(1, p.health / 100)), 7)
					end
				UiPop()
			end
		end
	UiPop()
end

-- Chat and kill feed, left side; lines fade after 8 s (all shown while typing).
local function feed()
	local msgs = FpNetMessages()
	UiPush()
		UiTranslate(40, UiHeight() * 0.42)
		UiAlign("left top")
		UiFont("font/regular.ttf", 24)
		for i = 1, #msgs do
			local m = msgs[i]
			local a = 1
			if not gChatOpen then a = math.max(0, math.min(1, (10 - m.age) / 2)) end
			if a > 0 then
				UiColor(0, 0, 0, 0.6 * a)
				UiPush() UiTranslate(2, 2) UiText(m.text) UiPop()
				if m.kind == 1 then UiColor(1, 0.85, 0.45, a) else UiColor(1, 1, 1, a) end
				UiText(m.text)
				UiTranslate(0, 28)
			end
		end
	UiPop()
end

-- Chat button above the feed. Fill, outline, label and touch area are all
-- drawn from one top-left box (the engine's text button put its outline and
-- label off the fill, half off screen). The shim claims fingers on it, so a
-- tap never moves the player.
function chatButton()
	local x, y, w, h = 40, UiHeight() * 0.42 - 76, 150, 54
	local hit = false
	UiPush()
		UiTranslate(x, y)
		UiAlign("left top")
		UiColor(0, 0, 0, 0.45)
		UiImageBox("common/box-solid-6.png", w, h, 6, 6)
		UiColor(1, 1, 1, 0.8)
		UiImageBox("common/box-outline-6.png", w, h, 6, 6)
		if FpSetChatButton == nil then
			-- No native touch claim (older shim): the engine's pointer.
			hit = UiBlankButton(w, h)
		end
		UiPush()
			UiTranslate(w / 2, h / 2)
			UiAlign("center middle")
			UiFont("font/regular.ttf", 26)
			UiColor(1, 1, 1)
			UiText("Chat")
		UiPop()
	UiPop()
	if FpSetChatButton ~= nil then
		FpSetChatButton(x, y, w, h)
		if FpTakeChatTap() then hit = true end
	end
	return hit
end

-- DRIVE / EXIT, right side between the pause button and FIRE / JUMP. Drawn
-- like the engine's controls; the shim owns its touches (FpSetDriveButton).
function driveButton(label)
	local w, h = 300, 84
	local x, y = UiWidth() - w - 60, UiHeight() * 0.25
	UiPush()
		UiTranslate(x, y)
		UiAlign("left top")
		UiColor(0, 0, 0, 0.45)
		UiImageBox("common/box-solid-10.png", w, h, 10, 10)
		UiColor(1, 1, 1, 0.85)
		UiImageBox("common/box-outline-6.png", w, h, 6, 6)
		UiTranslate(w / 2, h / 2)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 36)
		UiColor(1, 1, 1)
		UiText(label)
	UiPop()
	if FpSetDriveButton ~= nil then FpSetDriveButton(x, y, w, h) end
end

-- Ours: the driving HUD, laid out like phone driving games': steering < > bottom left, the brake and gas
-- pedals bottom right with the handbrake and horn above them, a rev counter with the speed and gear top
-- right and the damage diagram beside it, START / STOP and the camera on the right, EXIT on the left, the
-- warning lights bottom centre. The shim owns the touches (FpDriveControl) and the car's state
-- (FpDriveInfo); a passenger sees the gauges and EXIT. Images: fp/drive/ (tools/make_drive_hud.py).
DRIVE_IMG = "fp/drive/"
-- UiRotate's turn for a counter-clockwise angle (degrees; the UI's y points down).
DRIVE_ROT = -1

function fpDriveImage(name, w, h)  -- an image stretched to w x h at the cursor
	UiImageBox(DRIVE_IMG .. name, w, h, 0, 0)
end

function fpDamageColour(d)
	d = math.max(0, math.min(1, d or 0))
	if d < 0.02 then return 0.85, 0.88, 0.9 end
	if d < 0.5 then return 1, 0.85 - 0.5 * d, 0.2 end
	return 1, 0.6 - 0.9 * (d - 0.5), 0.12
end

-- A round touch button: its disc (brighter while held), icon or label, and touch area for the shim.
function fpDriveRound(ctl, cx, cy, r, icon, label, held, lit)
	UiPush()
		UiTranslate(cx, cy)
		UiAlign("center middle")
		if held then UiColor(0.85, 0.87, 0.9, 0.42) else UiColor(0.05, 0.05, 0.06, 0.55) end
		fpDriveImage("disc.png", 2 * r, 2 * r)
		UiColor(1, 1, 1, held and 0.95 or 0.5)
		fpDriveImage("ring.png", 2 * r, 2 * r)
		if lit then UiColor(1, 0.62, 0.18, 1) else UiColor(1, 1, 1, held and 1 or 0.9) end
		if icon ~= nil then fpDriveImage(icon, 1.1 * r, 1.1 * r) end
		if label ~= nil then
			UiFont("font/bold.ttf", math.floor(r * 0.34))
			for i, line in ipairs(label) do
				UiPush()
					UiTranslate(0, (i - (#label + 1) / 2) * r * 0.36)
					UiText(line)
				UiPop()
			end
		end
	UiPop()
	if ctl ~= nil and FpDriveControl ~= nil then FpDriveControl(ctl, cx - 1.1 * r, cy - 1.1 * r, 2.2 * r, 2.2 * r) end
end

function fpDrivePedal(ctl, x, y, w, h, held)
	UiPush()
		UiTranslate(x, y)
		UiAlign("left top")
		-- held: the brighter pedal, pushed in a little
		local s = held and 0.94 or 1
		UiTranslate(w * (1 - s) / 2, h * (1 - s))
		UiColor(1, 1, 1, held and 1 or 0.92)
		fpDriveImage("pedal_" .. ctl .. (held and "_on" or "") .. ".png", w * s, h * s)
	UiPop()
	if FpDriveControl ~= nil then FpDriveControl(ctl, x - 10, y - 10, w + 20, h + 20) end
end

-- Something at angle a (radians, counter-clockwise from the right) and distance d from the cursor.
function fpDriveAt(a, d)
	UiTranslate(math.cos(a) * d, -math.sin(a) * d)
end

-- The rev counter (or, with no engine to read, a speedometer): a segmented arc lit up to the value, red
-- past the rev limit, its numbers inside, the speed and gear in the middle.
function fpDriveTach(cx, cy, r, info)
	local revs = info.rpm >= 0 and info.maxRpm > 0
	local top = revs and math.max(math.ceil(math.max(info.maxRpm, info.redRpm) / 1000), 4) or 200
	local step = revs and 1 or 40
	local value = revs and info.rpm / 1000 or info.kmh
	local red = revs and info.redRpm / 1000 or top + 1
	local a0, a1 = math.rad(225), math.rad(-45)
	local function ang(v) return a0 + (a1 - a0) * math.max(0, math.min(1, v / top)) end
	UiPush()
		UiTranslate(cx, cy)
		UiAlign("center middle")
		UiColor(1, 1, 1, 1)
		fpDriveImage("gauge.png", 2 * r, 2 * r)
		local n = 54
		local seg = 0.84 * r * math.abs(a1 - a0) / n
		for i = 0, n - 1 do
			local v = top * (i + 0.5) / n
			local a = ang(v)
			UiPush()
				fpDriveAt(a, 0.84 * r)
				UiRotate(DRIVE_ROT * (math.deg(a) + 90))
				if v <= value then
					if v >= red then UiColor(1, 0.22, 0.15, 1) else UiColor(1, 1, 1, 0.95) end
				elseif v >= red then UiColor(0.75, 0.12, 0.1, 0.7) else UiColor(1, 1, 1, 0.16) end
				UiRect(seg * 0.78, 0.11 * r)
			UiPop()
		end
		UiFont("font/bold.ttf", math.floor(r * 0.17))
		for v = 0, top, step do
			UiPush()
				fpDriveAt(ang(v), 0.6 * r)
				if v >= red then UiColor(1, 0.35, 0.3, 0.95) else UiColor(1, 1, 1, 0.85) end
				UiText(tostring(v))
			UiPop()
		end
		UiColor(1, 1, 1, 1)
		UiFont("font/bold.ttf", math.floor(r * 0.5))
		UiPush()
			UiTranslate(0, -0.06 * r)
			UiText(tostring(math.floor(info.kmh + 0.5)))
		UiPop()
		UiFont("font/bold.ttf", math.floor(r * 0.15))
		UiPush()
			UiTranslate(0, 0.25 * r)
			UiColor(1, 1, 1, 0.75)
			UiText("km/h")
		UiPop()
		if info.gear ~= "" then
			UiFont("font/bold.ttf", math.floor(r * 0.3))
			UiPush()
				UiTranslate(0, 0.53 * r)
				UiColor(1, 0.62, 0.18, 1)
				UiText(info.gear)
			UiPop()
		end
		if revs then
			UiFont("font/bold.ttf", math.floor(r * 0.11))
			UiPush()
				UiTranslate(0, 0.79 * r)
				UiColor(1, 1, 1, 0.6)
				UiText("x1000 rpm")
			UiPop()
		end
	UiPop()
end

-- Seen from above, front up: the body's four quarters coloured by their damage, the wheels white,
-- orange when damaged, red when broken off, and what is broken said under it.
function fpDriveDamage(cx, cy, info)
	local bw, bh, ww, wh = 40, 80, 16, 40
	UiPush()
		UiTranslate(cx, cy)
		UiAlign("left top")
		UiPush()
			UiTranslate(-bw - 22 - ww, -bh - 18)
			UiColor(1, 1, 1, 0.85)
			UiImageBox(DRIVE_IMG .. "strip.png", 2 * (bw + 22 + ww), 2 * bh + 36, 20, 20)
		UiPop()
		for q = 1, 4 do
			local right, rear = (q == 2 or q == 4), q >= 3
			local r, g, b = fpDamageColour(info.zone[q])
			UiPush()
				UiTranslate(right and 3 or -bw - 3, rear and 3 or -bh - 3)
				UiColor(r, g, b, info.zone[q] > 0.02 and 0.75 or 0.35)
				UiRect(bw, bh)
			UiPop()
		end
		for q = 1, 4 do
			local right, rear = (q == 2 or q == 4), q >= 3
			local st = info.wheel[q] or 0
			UiPush()
				UiTranslate(right and bw + 10 or -bw - 10 - ww, (rear and 0.55 or -0.55) * bh - wh / 2)
				if st == 2 then UiColor(1, 0.18, 0.12, 0.6 + 0.4 * math.abs(math.sin(GetTime() * 5)))
				elseif st == 1 then UiColor(1, 0.6, 0.15, 0.95)
				else UiColor(0.85, 0.88, 0.9, 0.7) end
				UiRect(ww, wh)
			UiPop()
		end
		UiColor(0.85, 0.88, 0.9, 0.5)
		for _, y in ipairs({-0.55 * bh, 0.55 * bh}) do
			UiPush()
				UiTranslate(-bw - 10, y - 2)
				UiRect(2 * bw + 20, 4)
			UiPop()
		end
		local names = {"Front left", "Front right", "Rear left", "Rear right"}
		local msg = nil
		for q = 1, 4 do
			if (info.wheel[q] or 0) == 2 then msg = names[q] .. " wheel broken"; break end
		end
		if msg == nil and info.health <= 0 then msg = "Engine dead" end
		if msg ~= nil then
			UiTranslate(0, bh + 40)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 24)
			fpShadowText(msg, 1, 0.35, 0.25)
		end
	UiPop()
end

-- The warning lights: handbrake, a wheel broken off, the engine (off or hurt), ABS while braking hard, fire.
function fpDriveLights(cx, y, info)
	local wheelOff = false
	for q = 1, 4 do if (info.wheel[q] or 0) == 2 then wheelOff = true end end
	local redC, amber = {1, 0.22, 0.15}, {1, 0.62, 0.12}
	local lights = {
		{"handbrake.png", info.handbrake, redC},
		{"brake_warn.png", wheelOff, redC},
		{"engine.png", info.health < 50 or (info.engineCtl and not info.engine), info.health <= 0 and redC or amber},
		{"abs.png", info.held.brake and info.kmh > 15, amber},
		{"fire.png", info.burning, redC},
	}
	local s, gap = 64, 22
	local w = #lights * s + (#lights + 1) * gap
	UiPush()
		UiTranslate(cx - w / 2, y)
		UiAlign("left top")
		UiColor(1, 1, 1, 1)
		UiImageBox(DRIVE_IMG .. "strip.png", w, s + 24, 20, 20)
		UiTranslate(gap, 12)
		for _, l in ipairs(lights) do
			if l[2] then UiColor(l[3][1], l[3][2], l[3][3], 1) else UiColor(1, 1, 1, 0.22) end
			fpDriveImage(l[1], s, s)
			UiTranslate(s + gap, 0)
		end
	UiPop()
end

function fpDriveHud(vstate, kmh, carHealth, burning)
	local info = FpDriveInfo ~= nil and FpDriveInfo() or nil
	if type(info) ~= "table" then
		info = {driver = vstate == "driving", kmh = kmh, rpm = -1, maxRpm = 0, redRpm = 0, gear = "", health = carHealth,
			burning = burning, engine = true, engineCtl = false, handbrake = false, cam = 0,
			zone = {0, 0, 0, 0}, wheel = {0, 0, 0, 0}, held = {}}
	end
	local W, H = UiWidth(), UiHeight()
	local held = info.held or {}
	info.held = held
	fpDriveTach(W - 380, 178, 150, info)
	fpDriveDamage(W - 650, 165, info)
	fpDriveLights(W / 2, H - 112, info)
	-- EXIT, and the chase camera's distance
	local ew, eh = 200, 84
	local ex, ey = 60, H * 0.5
	UiPush()
		UiTranslate(ex, ey)
		UiAlign("left top")
		UiColor(0.05, 0.05, 0.06, 0.5)
		UiImageBox("common/box-solid-10.png", ew, eh, 10, 10)
		UiColor(1, 1, 1, 0.6)
		UiImageBox("common/box-outline-6.png", ew, eh, 6, 6)
		UiTranslate(20, eh / 2 - 26)
		UiColor(1, 1, 1, 0.95)
		fpDriveImage("exit.png", 52, 52)
		UiTranslate(116, 26)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 34)
		UiText("EXIT")
	UiPop()
	if FpSetDriveButton ~= nil then FpSetDriveButton(ex, ey, ew, eh) end
	fpDriveRound("camera", ex + ew + 75, ey + eh / 2, 46, "camera.png", nil, false, info.cam ~= 0)
	if not info.driver then
		UiPush()
			UiTranslate(W / 2, H - 150)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 26)
			fpShadowText("Passenger", 0.85, 0.85, 0.85)
		UiPop()
	else
		fpDriveRound("left", 200, H - 230, 110, "chev_left.png", nil, held.left)
		fpDriveRound("right", 460, H - 230, 110, "chev_right.png", nil, held.right)
		local gx, gy, gw, gh = W - 265, H - 345, 165, 280
		local bx, by, bw, bh = gx - 195, H - 285, 160, 220
		fpDrivePedal("brake", bx, by, bw, bh, held.brake)
		fpDrivePedal("gas", gx, gy, gw, gh, held.gas)
		fpDriveRound("handbrake", bx + bw / 2, by - 95, 64, "handbrake.png", nil, held.handbrake, info.handbrake and held.handbrake)
		fpDriveRound("horn", gx + gw / 2, gy - 82, 50, "horn.png", nil, held.horn)
		if info.engineCtl then
			fpDriveRound("engine", W - 150, 400, 62, nil, {"ENGINE", "START", "STOP"}, false, info.engine)
		end
	end
	local warn = nil
	if info.burning then warn = "FIRE! GET OUT"
	elseif info.health <= 0 then warn = "ENGINE DEAD" end
	if warn ~= nil then
		UiPush()
			UiTranslate(UiCenter(), H * 0.3)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 42)
			local blink = info.burning and (0.6 + 0.4 * math.sin(GetTime() * 12)) or 1
			fpShadowText(warn, 1, 0.3 * blink, 0.15 * blink)
		UiPop()
	end
end

-- Ours: the scripts of spawned mods (the KVN drone...). Their own draw() runs in this frame, and
-- the keys they read get buttons below DRIVE's place (the shim claims their touches like DRIVE's)
-- unless the touch controls already give them: the stick is W/A/S/D, the look drag the mouse,
-- JUMP / CROUCH space / ctrl. Returns true while a script holds the camera (piloting): the rest
-- of our HUD is hidden then.
SCRIPT_STICK_KEYS = {w=true, a=true, s=true, d=true, up=true, down=true, left=true, right=true,
	space=true, jump=true, ctrl=true, crouch=true}
gScriptErr, gScriptErrAt = "", -100
-- How to fly, the first 12 s of each piloting: which thumb gives the script which of the keys it
-- reads (the stick its W/A/S/D, the look drag its mouse). Nothing tells a phone player otherwise:
-- the mod's own controls are a PC's.
gPilotSince = nil
PILOT_HINT_S = 12
function fpPilotHint(piloting, keys, mouse)
	if not piloting then gPilotSince = nil return end
	if gPilotSince == nil then gPilotSince = GetTime() end
	local t = GetTime() - gPilotSince
	if t > PILOT_HINT_S then return end
	local a = math.min(1, (PILOT_HINT_S - t) / 1.5)
	local used = {}
	for i = 1, #keys do used[keys[i]] = true end
	local dirs = {}
	for _, d in ipairs({{"up", "w"}, {"down", "s"}, {"left", "a"}, {"right", "d"}}) do
		if used[d[2]] then dirs[#dirs + 1] = d[1] .. " = " .. string.upper(d[2]) end
	end
	local rows = {}
	if #dirs > 0 then rows[#rows + 1] = "Left thumb, stick:   " .. table.concat(dirs, "    ") end
	if mouse then rows[#rows + 1] = "Right thumb, drag:   the mouse" end
	if #rows == 0 then return end
	-- top centre: a mod's HUD (the KVN's) keeps its readouts at the edges and the centre line
	local w, h = 1100, 76 + 50 * #rows
	UiPush()
		UiTranslate(UiCenter() - w / 2, UiHeight() * 0.12)
		UiAlign("left top")
		UiColor(0, 0, 0, 0.6 * a)
		UiImageBox("common/box-solid-10.png", w, h, 10, 10)
		UiTranslate(w / 2, 40)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 36)
		UiColor(1, 1, 1, a)
		UiText("TOUCH CONTROLS")
		UiFont("font/regular.ttf", 32)
		UiColor(1, 1, 1, 0.92 * a)
		for i = 1, #rows do
			UiTranslate(0, 50)
			UiText(rows[i])
		end
	UiPop()
end
function fpScriptHud()
	if FpScriptState == nil then return false end
	local piloting, keys, err, live, _, mouse = FpScriptState()
	if live == nil or live == 0 then return false end
	UiPush()
		FpScriptDraw()
	UiPop()
	fpPilotHint(piloting, keys, mouse)
	local shown = {}
	for i = 1, #keys do
		if not SCRIPT_STICK_KEYS[keys[i]] and #shown < 6 then shown[#shown + 1] = keys[i] end
	end
	local w, h, gap = 110, 84, 14
	local x0, y = UiWidth() - 60 - #shown * w - (#shown - 1) * gap, UiHeight() * 0.25 + h + 24
	for i = 1, #shown do
		local x = x0 + (i - 1) * (w + gap)
		UiPush()
			UiTranslate(x, y)
			UiAlign("left top")
			UiColor(0, 0, 0, 0.45)
			UiImageBox("common/box-solid-10.png", w, h, 10, 10)
			UiColor(1, 1, 1, 0.85)
			UiImageBox("common/box-outline-6.png", w, h, 6, 6)
			UiTranslate(w / 2, h / 2)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 36)
			UiColor(1, 1, 1)
			UiText(string.upper(shown[i]))
		UiPop()
		if FpSetKeyButton ~= nil then FpSetKeyButton(i, shown[i], x, y, w, h) end
	end
	-- A script error stays on screen for 8 s, so a phone test can report it.
	if err ~= nil and err ~= "" then
		if err ~= gScriptErr then gScriptErr, gScriptErrAt = err, GetTime() end
		if GetTime() - gScriptErrAt < 8 then
			UiPush()
				UiTranslate(UiCenter(), 120)
				UiAlign("center middle")
				UiFont("font/regular.ttf", 22)
				fpShadowText("Mod script error: " .. err, 1, 0.45, 0.35)
			UiPop()
		end
	end
	return piloting
end

-- Returns true while the chat keyboard is open (the rest of the HUD is hidden).
function fpPlayHud()
	if FpGetHealth == nil then return false end
	local mp = mpActive()
	if gChatOpen then
		feed()
		local r = kbDraw()
		if r ~= nil then
			if r == "done" and gKb.text ~= "" then FpNetChat(gKb.text) end
			gChatOpen = false
			FpSetUiCapture(false)
		end
		return true
	end
	if mp then
		if GetInt("options.hud.hidenametags") ~= 1 then nameTags() end
		feed()
		if chatButton() then
			gChatOpen = true
			kbOpen("Message everyone", "", 100, "chat")
			FpSetUiCapture(true)
		end
	end
	if healthShown() then healthBar() end
	deathScreen()
	return false
end

-- Pause menu: who is here; the host can kick, ban and switch PVP.
gCodeCopiedT = 0

-- In multiplayer the pause box (350 wide) and the player list sit side by side,
-- centred together with a gap; the list used to start inside the box.
local PAUSE_W, PAUSE_GAP = 350, 24
local function mpPanelWidth() return 640 end
function mpPauseShift()
	if mpActive == nil or not mpActive() then return 0 end
	return (PAUSE_W + PAUSE_GAP + mpPanelWidth()) / 2 - PAUSE_W / 2
end

function mpPausePanel(visible)
	if not mpActive() then return end
	local status, map, isHost, pvp = FpNetStatus()
	local players = FpNetPlayers()
	local w = mpPanelWidth()
	local h = 150 + #players * 52 + (isHost and 70 or 0)
	UiPush()
		UiColorFilter(1, 1, 1, visible)
		UiTranslate(UiCenter() - mpPauseShift() + PAUSE_W / 2 + PAUSE_GAP, UiMiddle() - h / 2)
		UiColor(0, 0, 0, 0.75)
		UiImageBox("common/box-solid-10.png", w, h, 10, 10)
		UiWindow(w, h)
		UiAlign("top left")
		UiTranslate(30, 24)
		UiFont("font/bold.ttf", 28)
		UiColor(1, 1, 1)
		UiText("Players (" .. #players .. "/8)")
		UiTranslate(0, 36)
		UiFont("font/regular.ttf", 20)
		UiColor(0.75, 0.75, 0.75)
		local where = map .. (pvp and "  -  PVP on" or "  -  PVP off")
		local joinCode = nil
		if isHost then
			local st, room = "off", ""
			if FpNetOnline ~= nil then st, room = FpNetOnline() end
			if st == "ready" then
				joinCode = room
				where = where .. "  -  online code " .. joinCode
			elseif st == "off" then
				local codes = FpNetMyIps()
				if #codes > 0 then
					joinCode = codes[1]
					where = where .. "  -  code " .. joinCode
				end
			end
		end
		UiText(where)
		if joinCode ~= nil and kbHasClipboard() then
			UiPush()
				UiTranslate(w - 60 - 110, -4)
				UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
				UiColor(1, 1, 1)
				if UiTextButton(gCodeCopiedT > 0 and "Copied" or "Copy", 110, 30) and kbCopy(joinCode) then gCodeCopiedT = 1.5 end
			UiPop()
			gCodeCopiedT = math.max(0, gCodeCopiedT - GetTimeStep())
		end
		UiTranslate(0, 40)
		UiFont("font/regular.ttf", 24)
		UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1, 0.8)
		for i = 1, #players do
			local p = players[i]
			UiPush()
				local label = p.name
				if p.host then label = label .. " (host)" end
				if p.me then label = label .. " (you)" end
				UiColor(p.alive and 1 or 0.6, p.alive and 1 or 0.6, p.alive and 1 or 0.6)
				UiText(label)
				if healthShown() then
					UiPush()
						UiTranslate(300, 0)
						UiColor(0.9, 0.3, 0.3)
						UiText(p.alive and (math.floor(p.health + 0.5) .. " HP") or "dead")
					UiPop()
				end
				if isHost and not p.me then
					UiTranslate(390, -6)
					UiColor(1, 1, 1)
					if UiTextButton("Kick", 90, 38) then UiSound("common/click.ogg") FpNetKick(p.id, false) end
					UiTranslate(100, 0)
					UiColor(1, 0.6, 0.6)
					if UiTextButton("Ban", 90, 38) then UiSound("common/click.ogg") FpNetKick(p.id, true) end
					UiTranslate(-490, 6)
				end
			UiPop()
			UiTranslate(0, 52)
		end
		if isHost then
			UiTranslate(0, 10)
			UiColor(1, 1, 1)
			if UiTextButton(pvp and "PVP: On" or "PVP: Off", 200, 44) then
				UiSound("common/click.ogg")
				FpNetSetPvp(not pvp)
			end
		end
	UiPop()
end
