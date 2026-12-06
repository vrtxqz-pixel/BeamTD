#include "options.lua"
#include "keyboard.lua"
#include "textfit.lua"
#include "spawn.lua"
#include "sky.lua"
#include "bmapview.lua"
#include "drivehud_art.lua"

-- Ours: shown in the FPS overlay, so a screenshot says which build it came from.
FP_BUILD = "v97"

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
			-- Ours (v85): the shadow maps' CPU time (shadowmap_gl.h), when they are on; v86: how far
			-- they reach, or why they are off (FpShadowMapInfo: smgl::Status); v88: the sun's height,
			-- and an engine sun pass that runs without the patch.
			if p[20] ~= nil and GetInt("options.fp.shadowmaps") > 0 then
				local line = string.format("Shadow maps: %.1f ms (worst %.0f)", p[20], p[21])
				if FpShadowMapInfo ~= nil then
					local st, maps, far, err, sun = FpShadowMapInfo()
					if st == 1 then
						line = line .. string.format(", %d maps to %d m, sun %d degrees up", maps, far, math.floor((sun or 0) + 0.5))
					elseif st == 2 then
						line = "Shadow maps: off (the sun pass was not found)"
					elseif st == 3 then
						line = "Shadow maps: off (the sun is too low)"
					elseif st == 4 then
						line = string.format("Shadow maps: off (the GPU refused them: 0x%04x)", err)
					elseif st == 5 then
						line = "Shadow maps: off (no camera)"
					elseif st == 6 then
						line = "Shadow maps: off (the sun pass is not patched on this GPU)"
					elseif st == 7 then
						line = "Shadow maps: off (the light is too dim for shadows: night)"
					end
				end
				str = str .. "\n" .. line
			end
			if p[15] ~= nil then
				str = str .. "\n" .. string.format("Debris hits: %d carved of %d", p[16] - p[17], p[15])
			end
			-- Ours (v89): the soft-body cars' step on its own thread (Physics above no longer holds it)
			-- and how long the frame waited for it; the GPU's own time per frame, by part.
			if p[22] ~= nil and p[22] + p[23] > 0 then
				str = str .. "\n" .. string.format("Car physics (own thread): %.1f ms (worst %.0f), frame waited %.1f ms", p[22], p[23], p[24])
			end
			if p[31] == 1 then
				str = str .. "\n" .. string.format("GPU: %.1f ms (worst %.0f): shadow maps %.1f, world %.1f, rest %.1f",
					p[26], p[27], p[28], p[29], p[30])
				-- v94: the rest by the engine's pass; v95: the rain's own part (p[41], 0 in dry weather)
				if p[40] ~= nil then
					str = str .. "\n" .. string.format("GPU rest: sun %.1f, ambient %.1f, reflections %.1f, lamps %.1f, fog %.1f, other %.1f",
						p[35], p[36], p[37], p[38], p[39], p[40])
					if p[41] ~= nil and p[41] > 0 then str = str .. string.format(", rain %.1f", p[41]) end
				end
			elseif p[31] == 2 then
				str = str .. "\nGPU: no timer queries on this GPU"
			end
			-- Ours (v90): the driven car's lamps lighting the world, or why they do not
			if p[32] ~= nil and p[32] > 0 then
				local why = {"their shader did not compile on this GPU", "the G-buffer was not found", "the light buffer was not found"}
				if p[33] < 0 then
					str = str .. "\nCar lights: off (the engine's lamp pass did not run)"
				elseif p[33] > 0 then
					str = str .. "\n" .. string.format("Car lights: %d of %d", p[33], p[32])
				else
					str = str .. "\nCar lights: off (" .. (why[p[34]] or "not drawn") .. ")"
				end
			end
			-- Ours (v92): the lit lamps' flares, and the viewport they were drawn through when the engine put the
			-- 3D picture on the screen with another one than the UI's
			if FpFlareInfo ~= nil then
				local n, px, py, pw, ph, ux, uy, uw, uh, barrel = FpFlareInfo()
				if n ~= nil and n > 0 then
					local line = string.format("Flares: %d", n)
					if pw ~= nil and uw ~= nil and (px ~= ux or py ~= uy or pw ~= uw or ph ~= uh) then
						line = line .. string.format(" in the 3D picture's %dx%d at %d,%d (the UI's %dx%d at %d,%d)", pw, ph, px, py, uw, uh, ux, uy)
					end
					-- v93: placed through the engine's barrel distortion (Options > Graphics)
					if barrel ~= nil and barrel >= 0 then
						line = line .. string.format(", through the barrel distortion (%.2f)", barrel)
					end
					str = str .. "\n" .. line
				end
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

-- Ours: the driving HUD, after the user's reference picture (a phone driving game built on BeamNG's UI).
-- Its gauges are BeamNG's own apps drawn from their artwork (tools/make_drive_hud.py; their geometry in
-- drivehud_art.lua): the rev counter (Tacho2) top right, the boost gauge (Forcedinduction) beside it and
-- the damage outline (DamageAppVehicleSimple) under that, the minimap (Navigation) top left and the
-- warning lights (SimpleDash) along the bottom. Around them the game's own controls: < > bottom left, the
-- pedals bottom right with the brake disc (handbrake), horn, ENGINE START STOP, lights, camera and the gear
-- + / - beside them, and the row of tools (recover, photo, map, repair) on the left. Positions are the
-- reference's pixels (a 1080 x 720 screenshot) scaled to the screen's height, each kept from its own
-- edge. The shim owns the touches (FpDriveControl) and the car's state (FpDriveInfo); a passenger sees the
-- gauges, the minimap and EXIT (the door at the minimap's corner).
DRIVE_IMG = "fp/drive/"
DRIVE_DIGITS = "fp/drive/SquadaOne-Regular.ttf"
DRIVE_LABEL = "fp/drive/Roboto-Regular.ttf"
-- UiRotate's sign for a clockwise turn on the screen (BeamNG's SVG angles turn clockwise).
DRIVE_CW = 1
gDrivePhoto, gDriveMap = false, true
gDriveDmg = {msgs = {}, said = {}, cur = nil, at = -100, flashAt = {}}
gDriveRoads = {at = -100, x = 0, z = 0, segs = {}}

function fpDriveK() return UiHeight() / 720 end          -- UI units per reference pixel
local function dArt() return fpDriveK() / 1.5 end        -- the artwork is drawn for 1.5 (1080 high)
local function dImage(name) UiImage(DRIVE_IMG .. name .. ".png") end
local function dSize(name)
	local s = DRIVE_ART.size[name]
	return s[1] * dArt(), s[2] * dArt()
end
local function dRight(x) return UiWidth() - x * fpDriveK() end

-- A button image centred at (cx, cy), lighter while a finger holds it, dimmed where it does nothing in
-- this car; its touch area goes to the shim.
function fpDriveButton(ctl, name, cx, cy, held, dim, tint)
	local w, h = dSize(name)
	UiPush()
		UiTranslate(cx, cy)
		UiAlign("center middle")
		local t = tint or 1
		UiColor(t, t, t, dim and 0.38 or 1)
		UiImageBox(DRIVE_IMG .. name .. ".png", w, h, 0, 0)
		if held and not dim then
			UiColor(1, 1, 1, 0.16)
			UiImageBox(DRIVE_IMG .. "btn_glow.png", w * 0.86, h * 0.86, 0, 0)
		end
	UiPop()
	if ctl ~= nil and not dim and FpDriveControl ~= nil then FpDriveControl(ctl, cx - 0.55 * w, cy - 0.55 * h, 1.1 * w, 1.1 * h) end
end

function fpDrivePedal(ctl, x, y, held)
	local name = "pedal_" .. ctl .. (held and "_on" or "")
	local w, h = dSize(name)
	UiPush()
		UiTranslate(x, y)
		UiAlign("left top")
		-- held: the lit pedal, pushed in a little
		local s = held and 0.95 or 1
		UiTranslate(w * (1 - s) / 2, h * (1 - s))
		UiColor(1, 1, 1, 1)
		UiImageBox(DRIVE_IMG .. name .. ".png", w * s, h * s, 0, 0)
	UiPop()
	if FpDriveControl ~= nil then FpDriveControl(ctl, x - 10, y - 10, w + 20, h + 20) end
end

-- A gauge's band from its tile, turned about the cursor (the gauge's centre): `frac` of its sweep from
-- its start, tiles `deg` wide every `step` degrees, the last ending at the value.
local function dBand(b, name, frac)
	local total = b.sweep * math.max(0, math.min(1, frac))
	local half = b.deg / 2
	if total < b.deg then return end
	local a = half
	while a - half < total - 0.001 do
		local c = math.min(a, total - half)
		UiPush()
			UiRotate(DRIVE_CW * (b.start + c))
			UiTranslate(-b.pivot[1], -b.pivot[2])
			dImage(name)
		UiPop()
		a = a + b.step
	end
end

-- BeamNG's Tacho2 centred at (cx, cy): its face for the car's scale, the coolant's bar, the white band to
-- the revs under the red line and ticks, the needle, the speed and gear, and its warning lamps.
function fpDriveTacho(cx, cy, info)
	local T = DRIVE_ART.tacho
	local max = info.maxRpm > 0 and info.maxRpm or 6500
	local key, best = nil, 1e9
	for r, _ in pairs(T.faces) do
		if math.abs(r - max) < best then key, best = r, math.abs(r - max) end
	end
	local face = T.faces[key]
	local c = T.size / 2
	local frac = info.rpm > 0 and info.rpm / face.scale or 0
	UiPush()
		UiTranslate(cx, cy)
		UiScale(dArt())
		UiTranslate(-c, -c)
		UiAlign("left top")
		UiColor(1, 1, 1, 1)
		dImage("tacho_under_" .. face.scale)
		local t = math.max(0, math.min(1, ((info.temp or 90) - 50) / 80))
		local tk = math.floor(t * 20 + 0.5)
		local tp = T.temp[tk]
		if tp then UiPush() UiTranslate(tp[1], tp[2]) dImage("tacho_temp_" .. tk) UiPop() end
		UiPush() UiTranslate(c, c) dBand(T.band, "tacho_band", frac) UiPop()
		UiPush() UiTranslate(face.over[1], face.over[2]) dImage("tacho_over_" .. key) UiPop()
		UiPush()
			UiTranslate(c, c)
			UiRotate(DRIVE_CW * (math.max(0, math.min(1, frac)) * 270 - 180))
			UiTranslate(T.needle[1], T.needle[2])
			dImage("tacho_needle")
		UiPop()
		UiAlign("center middle")
		UiFont(DRIVE_DIGITS, math.floor(T.speed.font + 0.5))
		UiPush() UiTranslate(T.speed.x, T.speed.y) UiText(tostring(math.floor(info.kmh + 0.5))) UiPop()
		UiFont(DRIVE_DIGITS, math.floor(T.gear.font + 0.5))
		UiPush() UiTranslate(T.gear.x, T.gear.y) UiText(info.gear ~= "" and info.gear or "N") UiPop()
		UiAlign("left top")
		local sl = (info.signal == 1 or info.signal == 3) and info.blink
		local sr = (info.signal == 2 or info.signal == 3) and info.blink
		local icons = {
			info.lights == 2 and "lights_high" or info.lights == 1 and "lights_on" or "lights",
			info.handbrake and "handbrake_on" or "handbrake",
			info.abs and "abs_on" or "abs",
			sl and "indicatorl_on" or "indicatorl",
			sr and "indicatorr_on" or "indicatorr",
			(info.fuel or 1) < 0.1 and "fuel_on" or "fuel",
			t > 0.8125 and "temp_on" or "temp",
		}
		for _, n in ipairs(icons) do
			local p = T.icons[n]
			UiPush() UiTranslate(p[1], p[2]) dImage("tacho_" .. n) UiPop()
		end
	UiPop()
end

-- BeamNG's Forcedinduction gauge centred at (cx, cy): -1 to 2 bar, the band and needle at the intake's
-- pressure, the value as the app rounds it.
function fpDriveTurbo(cx, cy, info)
	local T = DRIVE_ART.turbo
	local c = T.size / 2
	local v = math.max(T.min, math.min(T.max, info.boost or 0))
	local frac = (v - T.min) / (T.max - T.min)
	UiPush()
		UiTranslate(cx, cy)
		UiScale(dArt())
		UiTranslate(-c, -c)
		UiAlign("left top")
		UiColor(1, 1, 1, 1)
		dImage("turbo_under")
		UiPush() UiTranslate(c, c) dBand(T.band, "turbo_band", frac) UiPop()
		UiPush() UiTranslate(T.over[1], T.over[2]) dImage("turbo_over") UiPop()
		UiPush()
			UiTranslate(c, c)
			UiRotate(DRIVE_CW * (frac * 270 - 135))
			UiTranslate(T.needle[1], T.needle[2])
			dImage("turbo_needle")
		UiPop()
		local r = math.floor((info.boost or 0) * 10 + 0.5) / 10
		local s = r == math.floor(r) and string.format("%d", r) or string.format("%.1f", r)
		if s == "-0" then s = "0" end
		UiAlign("center middle")
		UiFont(DRIVE_DIGITS, math.floor(T.value.font + 0.5))
		UiPush() UiTranslate(T.value.x, T.value.y) UiText(s) UiPop()
	UiPop()
end

-- BeamNG's damage app with its top-left at (x, y): the body's six sections by how badly they are hurt
-- (its colours: rgba(150 + d, 150 - d, 0, 0.6)), a broken-off wheel's axle and tyre red, a bent hub's tyre
-- orange, a dead engine red; parts flashing as they go (0.4 s, five times) and each message (its words)
-- shown for two seconds in turn. Shown while the car is damaged.
local DMG_BODY = {"bodyFL", "bodyFR", "bodyML", "bodyMR", "bodyRL", "bodyRR"}
local DMG_WHEEL = {{"tireFL", "wheelaxleFL", "Front Left"}, {"tireFR", "wheelaxleFR", "Front Right"},
	{"tireRL", "wheelaxleRL", "Rear Left"}, {"tireRR", "wheelaxleRR", "Rear Right"}}
function fpDriveDamage(x, y, info)
	local D, st, now = DRIVE_ART.damage, gDriveDmg, GetTime()
	local fills, any = {}, false
	local function say(key, text)
		if not st.said[key] then
			st.said[key] = true
			st.msgs[#st.msgs + 1] = text
		end
	end
	local function part(n, col, flash)
		if flash and st.flashAt[n] == nil then st.flashAt[n] = now end
		fills[n] = col
		any = true
	end
	for i, n in ipairs(DMG_BODY) do
		local z = info.zone[i] or 0
		if z > 0.02 then
			local d = z * 105
			part(n, {math.min(255, 150 + d) / 255, math.max(0, 150 - d) / 255, 0, 0.6}, false)
		end
	end
	for i, w in ipairs(DMG_WHEEL) do
		local s = info.wheel[i] or 0
		if s == 2 then
			part(w[2], {1, 0, 0, 0.6}, true)
			part(w[1], {1, 0, 0, 0.6}, true)
			say(w[2], w[3] .. " Axle Broken")
		elseif s == 1 then
			part(w[1], {1, 132 / 255, 0, 0.6}, true)
		end
	end
	if info.health <= 0 then
		part("engine", {1, 0, 0, 0.6}, true)
		say("engine", "Engine Disabled")
	end
	if not any then  -- as new (repaired, or another car)
		st.msgs, st.said, st.flashAt, st.cur = {}, {}, {}, nil
		return
	end
	if (st.cur == nil or now - st.at > 2) and #st.msgs > 0 then
		st.cur = table.remove(st.msgs, 1)
		st.at = now
	elseif st.cur ~= nil and now - st.at > 2 then
		st.cur = nil
	end
	UiPush()
		UiTranslate(x, y)
		UiScale(dArt())
		UiAlign("left top")
		for n, col in pairs(fills) do
			local op = 1
			local f0 = st.flashAt[n]
			if f0 ~= nil and now - f0 < 2 then
				local f = ((now - f0) / 0.4) % 1
				op = math.abs(1 - 2 * f)
			end
			local p = D.parts[n]
			UiColor(col[1], col[2], col[3], col[4] * op)
			UiPush() UiTranslate(p[1], p[2]) dImage("dmg_" .. n) UiPop()
		end
		UiColor(1, 1, 1, 1)
		dImage("dmg_base")
		if st.cur ~= nil then
			local L = D.label
			UiPush() UiTranslate(L.at[1], L.at[2]) dImage("dmg_label") UiPop()
			UiPush()
				UiTranslate(L.box[1] + L.box[3] / 2, L.box[2] + L.box[4] / 2)
				UiAlign("center middle")
				UiFont(DRIVE_LABEL, math.floor(L.font + 0.5))
				UiColor(1, 1, 1, 1)
				UiText(st.cur)
			UiPop()
		end
	UiPop()
end

-- A line from (x0, y0) to (x1, y1), w wide (a rectangle turned along it, its ends out by half the width),
-- kept inside 0..cw x 0..ch: its middle line cut to that box less half its width (Liang-Barsky). The
-- engine's clipping window (UiWindow's clip) drew nothing at all on the harness.
local function dLine(x0, y0, x1, y1, w, cw, ch)
	local m = w / 2
	local dx, dy = x1 - x0, y1 - y0
	local t0, t1 = 0, 1
	local ps = {-dx, dx, -dy, dy}
	local qs = {x0 - m, cw - m - x0, y0 - m, ch - m - y0}
	for i = 1, 4 do
		local p, q = ps[i], qs[i]
		if p == 0 then
			if q < 0 then return end
		else
			local t = q / p
			if p < 0 then
				if t > t1 then return end
				if t > t0 then t0 = t end
			else
				if t < t0 then return end
				if t < t1 then t1 = t end
			end
		end
	end
	local ax, ay, bx, by = x0 + t0 * dx, y0 + t0 * dy, x0 + t1 * dx, y0 + t1 * dy
	local ex, ey = bx - ax, by - ay
	local len = math.sqrt(ex * ex + ey * ey)
	if len < 0.01 then return end
	UiPush()
		UiTranslate((ax + bx) / 2, (ay + by) / 2)
		UiRotate(DRIVE_CW * math.deg(math.atan2(ey, ex)))
		UiRect(len + w, w)
	UiPop()
end

-- BeamNG's Navigation minimap in the reference's box (top left): its 60 % grey panel and light border,
-- the car a third up from the bottom with the map turned so it drives up, a 50 m grid, the roads
-- (FpMapRoads: drawn three times their half-width wide, dirt brown, tracks olive, roads light grey), the
-- other cars as its green dots, the north marker on the edge towards north; zoomed out with speed.
function fpDriveMap(info)
	local k = fpDriveK()
	local x, y, w, h = 9.5 * k, 14.5 * k, 270 * k, 123 * k
	local m = FpMiniMap ~= nil and FpMiniMap() or nil
	UiPush()
		UiTranslate(x, y)
		UiAlign("left top")
		UiColor(50 / 255, 50 / 255, 50 / 255, 0.6)
		UiRect(w, h)
		if type(m) == "table" then
			UiPush()
				local cx, cy = w / 2, h * 2 / 3
				local s = 24.4 / 50 * dArt() * 1.147 / (1 + (1 + 1.5 * info.kmh) / 150)  -- UI units a metre
				local fx, fz, rx, rz = m.fx, m.fz, -m.fz, m.fx
				local function P(X, Z)
					local dx, dz = X - m.x, Z - m.z
					return cx + (dx * rx + dz * rz) * s, cy - (dx * fx + dz * fz) * s
				end
				local reach = math.sqrt(w * w + h * h) / s
				UiAlign("center middle")
				UiColor(1, 1, 1, 0.3)
				-- BeamNG's grid is 1 m wide, a hairline its SVG smooths; a rectangle under a pixel wide drops out
				-- in pieces when turned, so a pixel at least (lw)
				local lw = 1.25 * k
				local g0x, g0z = math.floor((m.x - reach) / 50) * 50, math.floor((m.z - reach) / 50) * 50
				for gx = g0x, m.x + reach, 50 do
					local ax, ay = P(gx, m.z - reach)
					local bx, by = P(gx, m.z + reach)
					dLine(ax, ay, bx, by, lw, w, h)
				end
				for gz = g0z, m.z + reach, 50 do
					local ax, ay = P(m.x - reach, gz)
					local bx, by = P(m.x + reach, gz)
					dLine(ax, ay, bx, by, lw, w, h)
				end
				local R = gDriveRoads
				local now = GetTime()
				if FpMapRoads ~= nil and (now - R.at > 1 or math.abs(m.x - R.x) + math.abs(m.z - R.z) > 60) then
					R.at, R.x, R.z = now, m.x, m.z
					local flat = FpMapRoads(m.x, m.z, 900) or {}
					local segs = {{}, {}, {}}
					for i = 1, #flat - 5, 6 do
						local d = flat[i + 5]
						local b = d <= 0.1 and 1 or d < 0.9 and 2 or 3
						local t = segs[b]
						t[#t + 1] = {flat[i], flat[i + 1], flat[i + 2], flat[i + 3], math.min(math.max(flat[i + 4], 0), 5) * 3}
					end
					R.segs = segs
				end
				local cols = {{150, 120, 100}, {150, 150, 120}, {220, 220, 220}}
				for b = 1, 3 do
					UiColor(cols[b][1] / 255, cols[b][2] / 255, cols[b][3] / 255, 1)
					for _, sg in ipairs(R.segs[b] or {}) do
						local ax, ay = P(sg[1], sg[2])
						local bx, by = P(sg[3], sg[4])
						local ww = math.max(lw, sg[5] * s)
						if math.max(ax, bx) > -ww and math.min(ax, bx) < w + ww and math.max(ay, by) > -ww and math.min(ay, by) < h + ww then
							dLine(ax, ay, bx, by, ww, w, h)
						end
					end
				end
				UiColor(1, 1, 1, 1)
				local cars = m.cars or {}
				local dw, dh = dSize("nav_car")
				for i = 1, #cars - 1, 2 do
					local px, py = P(cars[i], cars[i + 1])
					if px > dw / 2 and px < w - dw / 2 and py > dh / 2 and py < h - dh / 2 then
						UiPush() UiTranslate(px, py) UiImageBox(DRIVE_IMG .. "nav_car.png", dw, dh, 0, 0) UiPop()
					end
				end
				local mw, mh = dSize("nav_marker")
				UiPush() UiTranslate(cx, cy) UiImageBox(DRIVE_IMG .. "nav_marker.png", mw, mh, 0, 0) UiPop()
			UiPop()
			-- the north marker: from the middle towards north, on the edge (BeamNG: three quarters out, kept in)
			local nx, ny = P(m.x + (m.nx or 0) * 100, m.z + (m.nz or -1) * 100)
			local cx, cy = w / 2, h * 2 / 3
			local ux, uy = nx - cx, ny - cy
			local l = math.sqrt(ux * ux + uy * uy)
			if l > 0.001 then
				ux, uy = ux / l, uy / l
				local nw, nh = dSize("nav_north")
				local px = math.max(nw * 0.35, math.min(w - nw * 0.35, w / 2 + ux * w * 0.75))
				local py = math.max(nh * 0.35, math.min(h - nh * 0.35, h / 2 + uy * h * 0.75))
				UiPush() UiTranslate(px, py) UiAlign("center middle") UiColor(1, 1, 1, 1) UiImageBox(DRIVE_IMG .. "nav_north.png", nw, nh, 0, 0) UiPop()
			end
		end
		UiAlign("left top")
		UiColor(180 / 255, 180 / 255, 180 / 255, 0.8)
		UiRect(w, 2)
		UiPush() UiTranslate(0, h - 2) UiRect(w, 2) UiPop()
		UiRect(2, h)
		UiPush() UiTranslate(w - 2, 0) UiRect(2, h) UiPop()
	UiPop()
end

-- EXIT: the door at the minimap's top-left corner (the reference's), its touch area larger than itself.
function fpDriveExit()
	local k = fpDriveK()
	local cx, cy = 19.75 * k, 24 * k
	local w, h = dSize("exit_door")
	UiPush()
		UiTranslate(cx, cy)
		UiAlign("center middle")
		UiColor(1, 1, 1, 1)
		UiImageBox(DRIVE_IMG .. "exit_door.png", w, h, 0, 0)
	UiPop()
	if FpSetDriveButton ~= nil then FpSetDriveButton(cx - w, cy - h, 2 * w, 2 * h) end
end

-- BeamNG's SimpleDash along the bottom with the reference's hazard and fog lamps either side: its lamps
-- white when off, the indicators green while they blink, low beam green, high beam blue, handbrake and ABS
-- orange. The driver's finger switches the indicators and the hazard lights.
function fpDriveBar(info)
	local k, W = fpDriveK(), UiWidth()
	UiPush()
		UiTranslate(W / 2 - 224 * k, 655 * k)
		UiAlign("left top")
		UiColor(22 / 255, 22 / 255, 22 / 255, 0.78)
		UiRect(439 * k, 60 * k)
	UiPop()
	local sl = (info.signal == 1 or info.signal == 3) and info.blink
	local sr = (info.signal == 2 or info.signal == 3) and info.blink
	local lamps = {
		{-194.2, (info.signal == 3 and info.blink) and "dash_hazard_on" or "dash_hazard", "hazard"},
		{-159.15, (info.fuel or 1) < 0.1 and "dash_fuelbar_low" or "dash_fuelbar"},
		{-135, "dash_fuel"},
		{-87, info.handbrake and "dash_brake_on" or "dash_brake"},
		{-32.15, sl and "dash_left_on" or "dash_left", "sigleft"},
		{21.65, sr and "dash_right_on" or "dash_right", "sigright"},
		{76.35, info.abs and "dash_abs_on" or "dash_abs"},
		{130.85, info.lights == 2 and "dash_lights_high" or info.lights == 1 and "dash_lights_on" or "dash_lights"},
		{183.35, "dash_fog"},
	}
	for _, l in ipairs(lamps) do
		local cx, cy = W / 2 + l[1] * k, 683.4 * k
		local w, h = dSize(l[2])
		UiPush()
			UiTranslate(cx, cy)
			UiAlign("center middle")
			UiColor(1, 1, 1, 1)
			UiImageBox(DRIVE_IMG .. l[2] .. ".png", w, h, 0, 0)
		UiPop()
		if l[3] ~= nil and info.driver and FpDriveControl ~= nil then
			FpDriveControl(l[3], cx - 25 * k, 655 * k, 50 * k, 60 * k)
		end
	end
end

function fpDriveHud(vstate, kmh, carHealth, burning)
	local info = FpDriveInfo ~= nil and FpDriveInfo() or nil
	if type(info) ~= "table" then
		info = {driver = vstate == "driving", kmh = kmh, rpm = 0, maxRpm = 6500, redRpm = 6500, gear = "N",
			health = carHealth, burning = burning, engine = true, engineCtl = false, soft = false, manual = false,
			handbrake = false, abs = false, boost = 0, temp = 90, fuel = 1, lights = 0, signal = 0, blink = false,
			cam = 0, zone = {0, 0, 0, 0, 0, 0}, wheel = {0, 0, 0, 0}, held = {}, tapped = {}}
	end
	local held, tapped = info.held or {}, info.tapped or {}
	info.held = held
	if tapped.photo then gDrivePhoto = not gDrivePhoto end
	if tapped.map then gDriveMap = not gDriveMap end
	local k = fpDriveK()
	if gDrivePhoto then  -- photo: everything hidden but this button
		fpDriveButton("photo", "tool_photo", 115 * k, 412.4 * k, held.photo, false)
		return
	end
	fpDriveTacho(dRight(106.6), 97.4 * k, info)
	fpDriveTurbo(dRight(265.9), 71.1 * k, info)
	fpDriveDamage(dRight(337.5), 133.9 * k, info)
	if gDriveMap then fpDriveMap(info) end
	fpDriveExit()
	fpDriveBar(info)
	if info.driver then
		fpDriveButton("left", "steer_left", 86.7 * k, 525.4 * k, held.left)
		fpDriveButton("right", "steer_right", 212 * k, 525.4 * k, held.right)
		local tools = {{"recover", "tool_reset", 55, not info.soft}, {"photo", "tool_photo", 115, false},
			{"map", "tool_road", 176.3, false}, {"repair", "tool_tools", 236.9, not info.soft}}
		for _, t in ipairs(tools) do fpDriveButton(t[1], t[2], t[3] * k, 412.4 * k, held[t[1]], t[4]) end
		fpDrivePedal("brake", dRight(292.7), 478.3 * k, held.brake)
		fpDrivePedal("gas", dRight(185), 455 * k, held.gas)
		fpDriveButton("handbrake", "btn_handbrake", dRight(202.8), 409.2 * k, held.handbrake)
		fpDriveButton("horn", "btn_horn", dRight(126), 387.5 * k, held.horn)
		fpDriveButton("lights", "btn_lights", dRight(51.2), 356.7 * k, held.lights)
		fpDriveButton("camera", "btn_camera", dRight(65), 420.5 * k, held.camera)
		fpDriveButton("engine", "btn_engine", dRight(140), 249.5 * k, held.engine, not info.engineCtl, info.engine and 1 or 0.6)
		fpDriveButton("up", "btn_plus", dRight(47.8), 500 * k, held.up, not info.soft)
		fpDriveButton("down", "btn_minus", dRight(47.8), 577 * k, held.down, not info.soft)
	end
	local warn = nil
	if info.burning then warn = "FIRE! GET OUT"
	elseif info.health <= 0 then warn = "ENGINE DEAD" end
	if warn ~= nil then
		UiPush()
			UiTranslate(UiCenter(), UiHeight() * 0.3)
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
	-- not in a car: the driving HUD is the reference's, without the player's health
	local vs = FpVehicle ~= nil and FpVehicle() or "none"
	if healthShown() and vs ~= "driving" and vs ~= "riding" then healthBar() end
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
