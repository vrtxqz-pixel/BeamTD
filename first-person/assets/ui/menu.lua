#include "options.lua"
#include "keyboard.lua"
#include "textfit.lua"
#include "mods.lua"

bgItems = {nil, nil}
bgCurrent = 0

function bgLoad(i)
	bg = {}
	bg.i = i
	bg.t = 0
	bg.x = 0
	bg.y = 0
	bg.vx = 0
	bg.vy = 0
	bg.a = 0
	return bg
end

function bgDraw(bg)
	if bg then
		UiPush()
			local dt = GetTimeStep()
			bg.t = bg.t + dt
			bg.a = math.min(bg.t*0.6, 1.0)
			UiColor(1,1,1,bg.a)
			-- Ours: never smaller than it takes to cover the screen (gCoverScale),
			-- so the slow zoom still reads the same but no edge is ever left bare.
			UiScale(math.max(1.03 + bg.t*0.01, gCoverScale))
			UiTranslate(bg.x, bg.y)
			UiImage("menu/bg" .. bg.i .. ".jpg")
		UiPop()
	end
end

-- Ours: the Maps list. Each entry is a level packed in the APK as
-- assets/bin/<id>.bin and started with game.startmission <id>.
-- To add a map: put <id>.bin in assets/bin and add an entry here.
-- kind picks the card's icon and colour; tags show as chips (hubTagColors).
gMaps = {
	{ id = "minecraft_village", name = "Minecraft Village (mobile 0.2m)", title = "Minecraft Village", kind = "village",
	  desc = "A Minecraft-style voxel village. The lighter build, for phones.", tags = {"Mobile", "0.2 m voxels"} },
	{ id = "minecraft_village_full", name = "Minecraft Village (full 0.1m / high RAM)", title = "Minecraft Village: Full", kind = "village",
	  desc = "The same village at full detail. Needs a phone with plenty of memory.", tags = {"High RAM", "0.1 m voxels"} },
	{ id = "test", name = "Test map", title = "Test map", kind = "test",
	  desc = "The engine's test level, with room to try weapons and physics.", tags = {"Test"} },
	{ id = "minimap", name = "Mini test map", title = "Mini test map", kind = "test",
	  desc = "A small test level that loads in a moment.", tags = {"Test", "Small"} },
	{ id = "ghostlab", name = "Ghost lab (diagnostic)", title = "Ghost lab", kind = "lab",
	  desc = "A diagnostic level used while porting the game.", tags = {"Diagnostic"} },
	{ id = "breaklab2", name = "Break lab 2 (diagnostic)", title = "Break lab 2", kind = "lab",
	  desc = "A diagnostic level for breaking things and debris.", tags = {"Diagnostic", "Physics"} },
	{ id = "nycsky1", name = "NYC skyline (from .vox)", title = "NYC skyline", kind = "city",
	  desc = "A New York skyline converted from a .vox model.", tags = {".vox import", "City"} },
	{ id = "nycmap", name = "NYC streets (from .vox)", title = "NYC streets", kind = "city",
	  desc = "New York streets converted from a .vox model.", tags = {".vox import", "City"} },
}

bgIndex = 0
bgCount = 3
bgInterval = 6
bgTimer = bgInterval

function init()
	villageColorSync()
	gFade = 1
	gOptionsScale = 0
	gDebugScale = 0
	gPlayScale = 0
	gMapsFreecam = true

	bgItems[bgCurrent] = bgLoad(bgIndex)
	gDeploy = GetBool("game.deploy")

	-- Ours: back in the menu means out of any multiplayer game; say why if it ended badly.
	gMpNotice = GetString("game.mpnotice")
	SetString("game.mpnotice", "")
	if FpNetStop ~= nil then FpNetStop() end
	-- Ours: no level is running, so no map mod's snow either.
	if FpModWeather ~= nil then FpModWeather(0) end
	if modsRefresh ~= nil then modsRefresh() end
end

function mainMenu()
	UiPush()
		UiColor(0,0,0, 0.75)
		menuBar(150)
		UiColor(1,1,1)
		UiPush()
			UiTranslate(50, 20)
			UiScale(0.8)
			UiImage("menu/logo.png")
		UiPop()
		UiFont("font/regular.ttf", 36)
		UiTranslate(800, 30)
		UiTranslate(0, 50)
		UiAlign("center middle")
		UiPush()
			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1)

			local bh = 50
			local bo = 56
			-- Ours: no About (removed).
			local bw, step = 250, 300

			UiPush()
				if UiTextButton("Play", bw, bh) then
					UiSound("common/click.ogg")
					if gPlayScale == 0 then
						SetValue("gPlayScale", 1.0, "easeout", 0.25)
					else
						SetValue("gPlayScale", 0.0, "easein", 0.25)
					end
				end
			UiPop()

			UiTranslate(step, 0)

			UiPush()
				if UiTextButton("Options", bw, bh) then
					UiSound("common/click.ogg")
					SetValue("gOptionsScale", 1.0, "easeout", 0.25)
					SetValue("gPlayScale", 0.0, "easein", 0.25)
				end
			UiPop()

			UiTranslate(step, 0)

			UiPush()
				if UiTextButton("Quit", bw, bh) then
					Command("game.quit")
					SetValue("gPlayScale", 0.0, "easein", 0.25)
				end
			UiPop()
		UiPop()
	UiPop()

	-- The Play drop-down, drawn the way the release menu draws its own: a panel
	-- that unrolls vertically (UiScale on Y alone) and fades in twice as fast as
	-- it opens, so it is already readable at half height. Ours: three entries,
	-- each opening the one panel (hubOpen) on its own tab.
	if gPlayScale > 0 then
		local bw = 200
		local bh = 40
		local bo = 48
		UiPush()
			UiTranslate(672, 160)
			UiScale(1, gPlayScale)
			UiColorFilter(1,1,1,gPlayScale)
			if gPlayScale < 0.5 then
				UiColorFilter(1,1,1,gPlayScale*2)
			end
			UiColor(0,0,0,0.75)
			UiFont("font/regular.ttf", 26)
			UiImageBox("common/box-solid-10.png", 260, 25 + 3 * bo - (bo - bh) + 25, 10, 10)
			UiColor(1,1,1)
			UiButtonImageBox("common/box-outline-6.png", 6, 6, 1, 1, 1)
			UiAlign("top left")
			UiTranslate(30, 25)
			for _, e in ipairs({ {"Play", "play"}, {"Multiplayer", "mp"}, {"Mods", "mods"} }) do
				if UiTextButton(e[1], bw, bh) then
					UiSound("common/click.ogg")
					SetValue("gPlayScale", 0.0, "easein", 0.25)
					hubOpen(e[2])
				end
				UiTranslate(0, bo)
			end
		UiPop()
	end

	local vc = GetInt("game.player.health")
	local avgFps = GetInt("game.graphics.fpsavg")
	if avgFps > 0 then
		UiPush()
			UiFont("font/bold.ttf", 18)
			UiTranslate(50, 180)
			UiColor(0,0,0,0.7)
			UiImageBox("common/box-solid-10.png", 250, 90, 10, 10)
			UiTranslate(20, 30)
			UiColor(1,1,1,0.8)
			local str = "Last run\n"
			str = str .. "Average FPS: " .. avgFps .. "\n"
			str = str .. "Destroyed voxels: " .. vc
			UiText(str)
		UiPop()
	end

	if gOptionsScale > 0 then
		UiPush()
			UiBlur(gOptionsScale)
			UiColor(0.7,0.7,0.7, 0.25*gOptionsScale)
			menuFullRect()
			UiModalBegin()
			if not drawOptions(gOptionsScale, true) then
				SetValue("gOptionsScale", 0, "cosine", 0.25)
			end
			UiModalEnd()
		UiPop()
	end
end



-- Ours: the menu is laid out inside a safe 1920x1080 window, so on anything
-- wider than 16:9 - an ultrawide monitor, or a phone held sideways - that window
-- is narrower than the screen and the menu's bars used to stop short of the
-- edges, leaving two bright strips of background. The bars are drawn across the
-- overhang on both sides instead; everything inside them stays in the safe area,
-- where it is guaranteed to be visible.
gBarLeft = 0
gBarRight = 0
gBarTop = 0
gBarBottom = 0
gCoverScale = 1

-- A bar of the given height, spanning the whole screen instead of stopping at
-- the safe window.
function menuBar(h)
	UiPush()
		UiTranslate(-gBarLeft, 0)
		UiRect(gBarLeft + UiWidth() + gBarRight, h)
	UiPop()
end

-- The whole screen, drawn from inside the safe window: the dim behind the
-- options panel has to reach the corners like the bars do.
function menuFullRect()
	UiPush()
		UiTranslate(-gBarLeft, -gBarTop)
		UiRect(gBarLeft + UiWidth() + gBarRight, gBarTop + UiHeight() + gBarBottom)
	UiPop()
end

function drawBackground()
	UiPush()
		if bgTimer >= 0 then
			bgTimer = bgTimer - GetTimeStep()
			if bgTimer < 0 then
				bgIndex = math.mod(bgIndex+1, bgCount)
				bgTimer = bgInterval

				bgCurrent = 1-bgCurrent
				bgItems[bgCurrent] = bgLoad(bgIndex)
			end
		end

		UiTranslate(UiCenter(), UiMiddle())
		UiAlign("center middle")
		bgDraw(bgItems[1-bgCurrent])
		bgDraw(bgItems[bgCurrent])
	UiPop()
end


function draw()
	UiButtonHoverColor(0.8,0.8,0.8,1)
	if modsTick ~= nil then modsTick(GetTimeStep()) end

	UiPush()
		--Create a safe 1920x1080 window that will always be visible on screen
		local screenW = UiWidth()
		local screenH = UiHeight()
		local x0,y0,x1,y1 = UiSafeMargins()
		gBarLeft = x0
		gBarRight = screenW - x1
		gBarTop = y0
		gBarBottom = screenH - y1
		gCoverScale = math.max((gBarLeft + (x1-x0) + gBarRight) / (x1-x0),
		                       (y0 + (y1-y0) + (screenH - y1)) / (y1-y0))
		UiTranslate(x0,y0)
		UiWindow(x1-x0,y1-y0)

		drawBackground()
		mainMenu()
		mpMenu()

		-- Ours: a GL ES 2.0 device gets the level through the second renderer
		-- (Es2Scene), which meshes the voxels instead of ray-marching them. It
		-- is the same level, drawn more simply, so the player is told once what
		-- to expect rather than being stopped.
		-- Under the Play panel (which ends at y=300), not at the bottom edge: a
		-- phone's navigation bar sits over the bottom and would hide it.
		-- ...and not while the options window is up, which covers this spot.
		if GetInt("game.gl.es2") == 1 and gOptionsScale == 0 then
			UiPush()
				UiTranslate(UiWidth()/2, 340)
				UiAlign("center")
				UiFont("font/regular.ttf", 22)
				UiColor(1, 0.75, 0.4, 0.9)
				UiText("OpenGL ES 2.0 device - the level runs in the simplified renderer.")
			UiPop()
		end

		-- Ours: a level that failed to load says so here, instead of the game
		-- appearing to vanish. On a device with no adb (BlackBerry 10 runs
		-- Android apps in a runtime without it) this text and the log path
		-- below it are the only diagnostics the player can actually reach.
		local loadError = GetString("game.loaderror")
		if loadError ~= "" and gOptionsScale == 0 then
			UiPush()
				UiTranslate(UiWidth()/2, 380)
				UiAlign("center")
				UiFont("font/regular.ttf", 22)
				UiColor(1, 0.45, 0.4, 1)
				UiText(loadError)
				local logPath = GetString("game.logpath")
				if logPath ~= "" then
					UiTranslate(0, 28)
					UiColor(1, 0.8, 0.6, 0.8)
					UiFont("font/regular.ttf", 18)
					UiText("A log was written to " .. logPath)
				end
			UiPop()
		end
		-- Ours: the menu fades in from black, the other half of the intro's fade-out.
		if gFade > 0 then
			gFade = math.max(0, gFade - GetTimeStep()/0.8)
			UiPush()
				UiColor(0,0,0,gFade)
				menuFullRect()
			UiPop()
		end
	UiPop()
end


function handleCommand(cmd)
	if cmd == "resolutionchanged" then
		gOptionsScale = 1
		optionsTab = "display"
	end
end


function drawDebug()
	UiPush()
		UiTranslate(20, UiHeight()-20)
		UiColor(1,1,1,0.5)
		UiFont("font/regular.ttf", 20)
		if UiTextButton("Debug") then
			if gDebugScale == 0 then
				SetValue("gDebugScale", 1, "easeout", 0.25)
			else
				SetValue("gDebugScale", 0, "easein", 0.25)
			end
		end
		if gDebugScale > 0 then
			UiTranslate(0, -28)
			UiScale(1, gDebugScale)

			UiTranslate(0, -30)
			if UiTextButton("Bake missions") then
				local toBake = {}

				toBake[1] = {id="test", file="lee.xml", layers="test"}

				for i=1, #toBake do
					Command("game.bakemission", toBake[i].id,  toBake[i].file, toBake[i].layers)
				end
				print("====================================================================================")
				print("==    DONE                                                                        ==")
				print("====================================================================================")
			end
			UiTranslate(0, -20)
			if UiTextButton("Clear baked") then
				Command("game.clearbaked")
			end
		end
	UiPop()
end



-- ---- Multiplayer (ours) -------------------------------------------------------
-- One phone hosts one of the levels packed in the APK (gMaps; imported maps are
-- not offered yet), the others join it on the same Wi-Fi or on the host's
-- hotspot. The network side is native (FpNet*); this is the window for it.
gMpOpen = false
gMpTab = "join"
gMpMap = 1
gMpPvp = true
gMpCode = ""
gMpNotice = ""
gMpWaiting = false
gMpKbTarget = ""
gMpScale = 0          -- open/close animation, like gOptionsScale
gMpArmed = false      -- takes input once the opening finger is up and the panel is open
gMpOnline = false     -- host through the online relay instead of on this Wi-Fi
gMpHosting = false    -- online host waiting for its room code

function mpName()
	local n = GetString("options.mp.name")
	if n == "" then n = "Player" end
	return n
end

-- Online play goes through free public servers unless the players run their
-- own relay (server/relay.py): then its "host" or "host:port", else "".
function mpRelay()
	return GetString("options.mp.relay")
end

function mpFindMap(id)
	for i = 1, #gMaps do
		if gMaps[i].id == id then return gMaps[i] end
	end
	return nil
end

-- The native side's reason for the last failure, or `fallback`.
function mpNetDetail(fallback)
	if FpNetStatus == nil then return fallback end
	local d = select(7, FpNetStatus())
	if d ~= nil and d ~= "" then return d end
	return fallback
end

local mpStatusTexts = {
	connecting = "Connecting...",
	full = "That server is full (8 players)",
	version = "That server runs a different version of the game",
	kicked = "You were kicked from the server",
	banned = "You are banned from that server",
	closed = "The server was closed",
	timeout = "Could not reach the server - same Wi-Fi or hotspot?",
	failed = "Could not start the network - is Wi-Fi or the hotspot on?",
}

-- Ours: one panel for Play, Multiplayer and Mods (v36). The Play drop-down's
-- three entries open it on their own tab; the tabs switch inside it. It is the
-- Multiplayer panel grown a tab bar, so it opens, closes and animates the same.
gHubTab = "mp"   -- "play", "mp" or "mods"
gHubTabs = { {"play", "Play"}, {"mp", "Multiplayer"}, {"mods", "Mods"} }

function hubOpen(tab) mpOpen(tab or "play") end

function hubSetTab(tab)
	if tab == gHubTab then return end
	gHubTab = tab
	if FpNetDiscover ~= nil then FpNetDiscover(tab == "mp" and gMpTab == "join") end
end

-- ---- the look: cards on a dark panel, amber for what is chosen (v37) ----
HA = {1, 0.78, 0.32}  -- the game's accent (Options, Multiplayer)
gHubFilter = "all"
gHubPage = 1
gHubKinds = {
	village = { "Village", "fp/icon-village.png", {0.5, 0.85, 0.45} },
	city    = { "City",    "fp/icon-city.png",    {0.4, 0.8, 1} },
	test    = { "Test",    "fp/icon-cube.png",    {0.55, 0.65, 1} },
	lab     = { "Lab",     "fp/icon-flask.png",   {0.8, 0.55, 1} },
	mods    = { "Mod maps", "fp/icon-puzzle.png", {1, 0.7, 0.3} },
}
gHubKindOrder = { "village", "city", "test", "lab", "mods" }
hubTagColors = {
	["Mobile"] = {0.5, 0.9, 0.5}, ["High RAM"] = {1, 0.55, 0.4}, ["Test"] = {0.6, 0.7, 1},
	["Diagnostic"] = {0.8, 0.6, 1}, ["Physics"] = {0.8, 0.6, 1}, [".vox import"] = {0.45, 0.85, 1},
	["City"] = {0.45, 0.85, 1}, ["Mod"] = {1, 0.7, 0.3}, ["Snow"] = {0.85, 0.92, 1},
}

-- Taps go through here so the tests can press cards by id.
function hubPress(id, w, h) return UiBlankButton(w, h) end

local function hubCard(w, h, a)
	UiColor(1, 1, 1, a or 0.06)
	UiImageBox("common/box-solid-10.png", w, h, 10, 10)
end

-- An icon tinted c, size s, centred here.
function hubIcon(path, s, c, alpha)
	UiPush()
		UiAlign("center middle")
		UiColor(c[1], c[2], c[3], alpha or 1)
		local iw = UiGetImageSize(path)
		if iw ~= nil and iw > 0 then UiScale(s / iw) end
		UiImage(path)
	UiPop()
end

-- A tag chip; returns its width.
function hubChip(label, c)
	c = c or {0.75, 0.75, 0.75}
	UiPush()
		UiAlign("top left")
		UiFont("font/regular.ttf", 17)
		local tw = UiGetTextSize(label)
		UiColor(1, 1, 1, 0.07)
		UiImageBox("common/box-solid-10.png", tw + 22, 28, 10, 10)
		UiTranslate(11, 14)
		UiAlign("left middle")
		UiColor(c[1], c[2], c[3])
		UiText(label)
	UiPop()
	return UiGetTextSize(label) + 22
end

-- The tab bar: a rounded strip, the open tab an amber pill.
local function hubTabBar()
	local pw, gap = 190, 6
	UiPush()
		UiAlign("top left")
		UiColor(1, 1, 1, 0.06)
		UiImageBox("common/box-solid-10.png", #gHubTabs * (pw + gap) + gap, 56, 10, 10)
		UiTranslate(gap, 6)
		UiButtonImageBox("common/box-solid-10.png", 10, 10, 1, 1, 1, 0)
		for i = 1, #gHubTabs do
			local id, label = gHubTabs[i][1], gHubTabs[i][2]
			local on = gHubTab == id
			UiPush()
				if on then
					UiColor(HA[1], HA[2], HA[3])
					UiImageBox("common/box-solid-10.png", pw, 44, 10, 10)
					UiColor(0.12, 0.09, 0.04)
					UiFont("font/bold.ttf", 25)
				else
					UiColor(1, 1, 1, 0.85)
					UiFont("font/regular.ttf", 25)
				end
				if UiTextButton(label, pw, 44) then
					UiSound("common/click.ogg")
					hubSetTab(id)
				end
			UiPop()
			UiTranslate(pw + gap, 0)
		end
	UiPop()
end

-- A sidebar row (icon, label, count); true when tapped.
local function hubSideRow(id, w, label, icon, c, count, selected, disabled)
	local hit = false
	UiPush()
		UiAlign("top left")
		if selected then
			UiColor(HA[1], HA[2], HA[3], 0.16)
			UiImageBox("common/box-solid-6.png", w, 40, 6, 6)
		end
		if not disabled then hit = hubPress(id, w, 40) end
		local a = disabled and 0.4 or 1
		UiPush() UiTranslate(22, 20) hubIcon(icon, 22, selected and HA or c, a) UiPop()
		UiTranslate(44, 20)
		UiAlign("left middle")
		UiFont(selected and "font/bold.ttf" or "font/regular.ttf", 21)
		if selected then UiColor(HA[1], HA[2], HA[3]) else UiColor(1, 1, 1, 0.88 * a) end
		UiText(label)
		if count ~= nil then
			UiTranslate(w - 44 - 10, 0)
			UiAlign("right middle")
			UiFont("font/regular.ttf", 18)
			UiColor(1, 1, 1, 0.45)
			UiText(count)
		end
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

local function hubSideTitle(text)
	UiPush()
		UiAlign("top left")
		UiFont("font/bold.ttf", 22)
		UiColor(1, 1, 1)
		UiText(text)
	UiPop()
	UiTranslate(0, 36)
end

-- Built-in maps, then the enabled map mods (mods.lua).
function hubAllMaps()
	local all = {}
	for i = 1, #gMaps do all[#all + 1] = gMaps[i] end
	if modsPlayMaps ~= nil then
		for _, m in ipairs(modsPlayMaps()) do all[#all + 1] = m end
	end
	return all
end

local function hubMapsShown()
	local out = {}
	for _, m in ipairs(hubAllMaps()) do
		if gHubFilter == "all" or m.kind == gHubFilter or (gHubFilter == "mods" and m.mod) then out[#out + 1] = m end
	end
	return out
end

-- The pager: "< 1 2 >", right-aligned at the current point.
local function hubPager(pages)
	if pages <= 1 then return end
	UiPush()
		UiAlign("top left")
		UiTranslate(-(pages * 44 + 2 * 44 + 8), 0)
		UiFont("font/bold.ttf", 20)
		local function pagerButton(id, label, on, enabled)
			UiPush()
				if on then UiColor(HA[1], HA[2], HA[3], 0.9) UiImageBox("common/box-solid-10.png", 38, 38, 10, 10) end
				local hit = enabled and hubPress(id, 38, 38)
				UiTranslate(19, 19)
				UiAlign("center middle")
				if on then UiColor(0.12, 0.09, 0.04) elseif enabled then UiColor(1, 1, 1, 0.85) else UiColor(1, 1, 1, 0.25) end
				UiText(label)
			UiPop()
			UiTranslate(44, 0)
			if hit then UiSound("common/click.ogg") end
			return hit
		end
		if pagerButton("page<", "<", false, gHubPage > 1) then gHubPage = gHubPage - 1 end
		for p = 1, pages do
			if pagerButton("page" .. p, tostring(p), p == gHubPage, true) then gHubPage = p end
		end
		if pagerButton("page>", ">", false, gHubPage < pages) then gHubPage = gHubPage + 1 end
	UiPop()
end

-- One map card: icon tile, title, description, tags, and Play. true when tapped.
local function hubMapCard(m, w, h)
	local k = gHubKinds[m.kind] or gHubKinds.test
	local c = k[3]
	local hit = false
	UiPush()
		UiAlign("top left")
		hubCard(w, h)
		hit = hubPress(m.id, w, h)
		-- Icon tile.
		UiPush()
			UiTranslate(14, 14)
			UiColor(c[1] * 0.3, c[2] * 0.3, c[3] * 0.3, 0.9)
			UiImageBox("common/box-solid-10.png", h - 28, h - 28, 10, 10)
			UiTranslate((h - 28) / 2, (h - 28) / 2)
			hubIcon(k[2], (h - 28) * 0.62, c)
		UiPop()
		local x = h + 4
		local textW = w - x - 170
		UiPush()
			UiTranslate(x, 14)
			UiFont("font/bold.ttf", 26)
			UiColor(1, 1, 1)
			local title = m.title or m.name
			UiText(title)
			UiPush()
				UiTranslate(UiGetTextSize(title) + 10, 4)
				UiFont("font/regular.ttf", 19)
				UiColor(1, 1, 1, 0.45)
				UiText(k[1])
			UiPop()
			UiTranslate(0, 34)
			UiFont("font/regular.ttf", 19)
			UiColor(0.78, 0.78, 0.78)
			UiText(m.desc and textFit(m.desc, textW) or "")
			UiTranslate(0, 32)
			for _, t in ipairs(m.tags or {}) do
				UiTranslate(hubChip(t, hubTagColors[t]) + 8, 0)
			end
		UiPop()
		-- Play.
		UiPush()
			UiTranslate(w - 14 - 140, (h - 46) / 2)
			UiColor(HA[1], HA[2], HA[3])
			UiImageBox("common/box-solid-10.png", 140, 46, 10, 10)
			UiPush() UiTranslate(32, 23) hubIcon("fp/icon-play.png", 18, {0.12, 0.09, 0.04}) UiPop()
			UiTranslate(84, 23)
			UiAlign("center middle")
			UiFont("font/bold.ttf", 23)
			UiColor(0.12, 0.09, 0.04)
			UiText("Play")
		UiPop()
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

local function hubToggleRow(id, w, label, on)
	local hit = false
	UiPush()
		UiAlign("top left")
		hit = hubPress(id, w, 40)
		UiPush()
			UiTranslate(0, 20)
			UiAlign("left middle")
			UiFont("font/regular.ttf", 21)
			UiColor(1, 1, 1, 0.88)
			UiText(label)
		UiPop()
		UiTranslate(w - 60, 6)
		if on then UiColor(HA[1], HA[2], HA[3]) else UiColor(0.3, 0.3, 0.32) end
		UiImageBox("common/box-solid-10.png", 60, 28, 10, 10)
		UiTranslate(on and 34 or 3, 3)
		UiColor(1, 1, 1, on and 1 or 0.7)
		UiImageBox("common/box-solid-10.png", 23, 22, 10, 10)
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

-- The Play tab: categories and options on the left, map cards on the right.
function hubPlayTab(cw, ch)
	local sideW = 280
	UiPush()
		UiAlign("top left")
		-- Categories.
		local all = hubAllMaps()
		local catH = 36 + 30 + (1 + #gHubKindOrder) * 44
		UiPush()
			hubCard(sideW, catH)
			UiTranslate(16, 16)
			hubSideTitle("Categories")
			local iw = sideW - 32
			if hubSideRow("cat:all", iw, "All maps", "fp/icon-search.png", {0.8, 0.8, 0.8}, #all, gHubFilter == "all") then gHubFilter, gHubPage = "all", 1 end
			UiTranslate(0, 44)
			for _, kind in ipairs(gHubKindOrder) do
				local k, n = gHubKinds[kind], 0
				for i = 1, #all do if all[i].kind == kind or (kind == "mods" and all[i].mod) then n = n + 1 end end
				if hubSideRow("cat:" .. kind, iw, k[1], k[2], k[3], n, gHubFilter == kind) then gHubFilter, gHubPage = kind, 1 end
				UiTranslate(0, 44)
			end
		UiPop()
		UiTranslate(0, catH + 14)
		-- Options.
		local physics = GetInt("options.extra.physicspaint") == 1
		local optH = 36 + 30 + 44 + (physics and 52 or 0)
		UiPush()
			hubCard(sideW, optH)
			UiTranslate(16, 16)
			hubSideTitle("Options")
			if hubToggleRow("freecam", sideW - 32, "Freecam", gMapsFreecam) then gMapsFreecam = not gMapsFreecam end
			if physics then
				UiTranslate(0, 52)
				UiFont("font/regular.ttf", 22)
				if mpButton("Physics test", sideW - 32, 42) then
					mpClose()
					Command("game.freecam", true)
					Command("game.startmission", "physicstest")
				end
			end
		UiPop()
		UiTranslate(0, optH + 14)
		-- Map mods (they replace the old .bin importer).
		UiPush()
			UiColor(HA[1], HA[2], HA[3], 0.12)
			UiImageBox("common/box-solid-10.png", sideW, 88, 10, 10)
			local hit = hubPress("addmod", sideW, 88)
			UiPush() UiTranslate(40, 44) hubIcon("fp/icon-folder.png", 34, HA) UiPop()
			UiTranslate(74, 22)
			UiFont("font/bold.ttf", 22)
			UiColor(HA[1], HA[2], HA[3])
			UiText("More maps")
			UiTranslate(0, 26)
			UiFont("font/regular.ttf", 17)
			UiColor(1, 1, 1, 0.6)
			UiText("Install map mods (.tdmod)")
			if hit then
				UiSound("common/click.ogg")
				hubSetTab("mods")
			end
		UiPop()
	UiPop()

	-- Cards.
	local x = sideW + 20
	local w = cw - x
	local shown = hubMapsShown()
	local cardH, gap = 118, 10
	local per = math.max(1, math.floor((ch - 54 + gap) / (cardH + gap)))
	local pages = math.max(1, math.ceil(#shown / per))
	if gHubPage > pages then gHubPage = pages end
	UiPush()
		UiTranslate(x, 0)
		UiPush()
			UiTranslate(4, 20)
			UiAlign("left middle")
			UiFont("font/bold.ttf", 22)
			UiColor(1, 1, 1)
			local label = gHubFilter == "all" and "All maps" or gHubKinds[gHubFilter][1]
			UiText(label)
			UiTranslate(UiGetTextSize(label) + 12, 0)
			UiFont("font/regular.ttf", 20)
			UiColor(1, 1, 1, 0.5)
			UiText(#shown == 1 and "1 map" or (#shown .. " maps"))
		UiPop()
		UiPush()
			UiTranslate(w, 1)
			hubPager(pages)
		UiPop()
		UiTranslate(0, 54)
		for i = (gHubPage - 1) * per + 1, math.min(#shown, gHubPage * per) do
			local m = shown[i]
			if hubMapCard(m, w, cardH) then
				mpClose()
				if modsStartMap ~= nil then
					modsStartMap(m, gMapsFreecam)
				else
					Command("game.freecam", gMapsFreecam)
					Command("game.startmission", m.id)
				end
			end
			UiTranslate(0, cardH + gap)
		end
	UiPop()
end

-- The Mods tab (mods.lua has the logic): the installed mods.
gModsView = "installed"
gModsPage = 1
gModsConfirm = nil   -- the mod whose Delete was tapped once

-- A small filled or outlined button; true when tapped.
local function modsBtn(id, label, w, h, filled, c)
	c = c or HA
	local hit = false
	UiPush()
		UiAlign("top left")
		if filled then UiColor(c[1], c[2], c[3], 0.95) else UiColor(1, 1, 1, 0.1) end
		UiImageBox("common/box-solid-10.png", w, h, 10, 10)
		hit = hubPress(id, w, h)
		UiTranslate(w / 2, h / 2)
		UiAlign("center middle")
		UiFont("font/bold.ttf", 20)
		if filled then UiColor(0.12, 0.09, 0.04) else UiColor(1, 1, 1, 0.9) end
		UiText(label)
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

-- One mod card: icon tile, name, version and author, description, tags; the
-- buttons are drawn by the caller in the space on the right (rightW).
local function modsCard(title, sub, desc, tags, w, h, rightW, dim)
	UiPush()
		UiAlign("top left")
		hubCard(w, h)
		UiPush()
			UiTranslate(14, 14)
			UiColor(0.3, 0.21, 0.09, dim and 0.5 or 0.9)
			UiImageBox("common/box-solid-10.png", h - 28, h - 28, 10, 10)
			UiTranslate((h - 28) / 2, (h - 28) / 2)
			hubIcon("fp/icon-puzzle.png", (h - 28) * 0.55, HA, dim and 0.45 or 1)
		UiPop()
		local x = h + 4
		local textW = w - x - rightW - 20
		UiTranslate(x, 14)
		UiFont("font/bold.ttf", 25)
		UiColor(1, 1, 1, dim and 0.5 or 1)
		UiText(textFit(title, textW * 0.6))
		UiPush()
			UiTranslate(UiGetTextSize(textFit(title, textW * 0.6)) + 10, 4)
			UiFont("font/regular.ttf", 18)
			UiColor(1, 1, 1, 0.45)
			UiText(textFit(sub, textW * 0.4))
		UiPop()
		UiTranslate(0, 34)
		UiFont("font/regular.ttf", 19)
		UiColor(0.78, 0.78, 0.78, dim and 0.5 or 1)
		UiText(textFit(string.gsub(desc or "", "\n", " "), textW))
		UiTranslate(0, 32)
		for _, t in ipairs(tags or {}) do
			UiTranslate(hubChip(t, hubTagColors[t]) + 8, 0)
		end
	UiPop()
end

local function modsInstalled(w, h)
	local list = gMods
	local cardH, gap = 118, 10
	local per = math.max(1, math.floor((h - 54 + gap) / (cardH + gap)))
	local pages = math.max(1, math.ceil(#list / per))
	if gModsPage > pages then gModsPage = pages end
	UiPush()
		UiTranslate(4, 20)
		UiAlign("left middle")
		UiFont("font/bold.ttf", 22)
		UiColor(1, 1, 1)
		UiText("Installed")
		UiTranslate(UiGetTextSize("Installed") + 12, 0)
		UiFont("font/regular.ttf", 20)
		UiColor(1, 1, 1, 0.5)
		UiText(#list == 1 and "1 mod" or (#list .. " mods"))
	UiPop()
	if #list == 0 then
		UiPush()
			UiTranslate(0, 54)
			hubCard(w, h - 54)
			UiTranslate(w / 2, (h - 54) / 2 - 60)
			UiAlign("center middle")
			hubIcon("fp/icon-puzzle.png", 64, HA)
			UiTranslate(0, 80)
			UiFont("font/bold.ttf", 28)
			UiColor(1, 1, 1)
			UiText("No mods yet")
			UiTranslate(0, 36)
			UiFont("font/regular.ttf", 20)
			UiColor(0.75, 0.75, 0.75)
			UiText("Install a Workshop map ZIP or a .tdmod from your phone.")
		UiPop()
		return
	end
	local savedPage = gHubPage
	gHubPage = gModsPage
	UiPush() UiTranslate(w, 1) hubPager(pages) UiPop()
	gModsPage = gHubPage
	gHubPage = savedPage
	UiPush()
		UiTranslate(0, 54)
		for i = (gModsPage - 1) * per + 1, math.min(#list, gModsPage * per) do
			local m = list[i]
			local tags = {}
			if m.type == "map" then tags[#tags + 1] = "Map" end
			if (m.snow or 0) > 0 then tags[#tags + 1] = "Snow" end
			for _, t in ipairs(m.tags or {}) do if #tags < 4 and t ~= "Snow" then tags[#tags + 1] = t end end
			local rightW = (m.report and 4 or 3) * 110 + (m.report and 3 or 2) * 8
			local sub = (m.version ~= "" and ("v" .. m.version .. "  ") or "") .. (m.author ~= "" and ("by " .. m.author .. "  ") or "") .. modsSizeText(m.size)
			if m.type == "spawn" then sub = sub .. "  " .. (m.items or 0) .. ((m.items or 0) == 1 and " item" or " items") .. " in the pause menu's Spawn" end
			modsCard(m.name, sub, m.desc, tags, w, cardH, rightW, not m.enabled)
			UiPush()
				UiTranslate(w - 14 - rightW, (cardH - 44) / 2)
				if m.report then
					if modsBtn("modreport:" .. m.id, "Report", 110, 44, false) then modsShowReport(m.id) end
					UiTranslate(118, 0)
				end
				if m.enabled and m.type == "map" then
					if modsBtn("modplay:" .. m.id, "Play", 110, 44, true) then
						mpClose()
						local entry = nil
						for _, e in ipairs(modsPlayMaps()) do if e.modId == m.id then entry = e end end
						if entry then modsStartMap(entry, gMapsFreecam) end
					end
				end
				UiTranslate(118, 0)
				if modsBtn("modtoggle:" .. m.id, m.enabled and "On" or "Off", 110, 44, m.enabled, {0.5, 0.85, 0.45}) then
					gModsConfirm = nil
					modsToggle(m.id)
				end
				UiTranslate(118, 0)
				local sure = gModsConfirm == m.id
				if modsBtn("moddelete:" .. m.id, sure and "Sure?" or "Delete", 110, 44, sure, {1, 0.45, 0.35}) then
					if sure then gModsConfirm = nil modsDelete(m.id) else gModsConfirm = m.id end
				end
			UiPop()
			UiTranslate(0, cardH + gap)
		end
	UiPop()
end

function hubModsTab(cw, ch)
	local sideW = 280
	UiPush()
		UiAlign("top left")
		local rows = { {"installed", "Installed", "fp/icon-folder.png", #gMods} }
		local soon = { {"Vehicles", "fp/icon-city.png"}, {"Tools", "fp/icon-flask.png"}, {"Scripts", "fp/icon-puzzle.png"} }
		local catH = 36 + 30 + (#rows + #soon) * 44
		UiPush()
			hubCard(sideW, catH)
			UiTranslate(16, 16)
			hubSideTitle("Mods")
			for _, r in ipairs(rows) do
				if hubSideRow("mods:" .. r[1], sideW - 32, r[2], r[3], {0.8, 0.8, 0.8}, r[4], gModsView == r[1]) then
					gModsView = r[1]
					gModsConfirm = nil
					gModsReport = nil
				end
				UiTranslate(0, 44)
			end
			for _, r in ipairs(soon) do
				hubSideRow("mods:" .. r[1], sideW - 32, r[1] .. " (soon)", r[2], {0.8, 0.8, 0.8}, nil, false, true)
				UiTranslate(0, 44)
			end
		UiPop()
		UiTranslate(0, catH + 14)
		if modsBtn("modinstall", "Install map or mod", sideW, 56, true) then modsPick() end
		UiTranslate(0, 66)
		UiFont("font/regular.ttf", 17)
		UiColor(1, 1, 1, 0.55)
		UiText("Pick a Workshop map ZIP or")
		UiTranslate(0, 22)
		UiText("a .tdmod file on your phone.")
		UiTranslate(0, 22)
		UiText("Mods only add maps: no")
		UiTranslate(0, 22)
		UiText("scripts run on your phone.")
		-- The player's own data from the PC game for the BUILT-IN files maps use (mods.lua gModsData);
		-- two lines and the buttons fit the panel's last 100 px.
		UiTranslate(0, 30)
		UiFont("font/regular.ttf", 19)
		UiColor(1, 1, 1, 0.85)
		UiText("PC game data")
		local line1, line2 = modsDataText()
		UiFont("font/regular.ttf", 15)
		UiColor(1, 1, 1, 0.55)
		UiTranslate(0, 22)
		UiText(textFit(line1, sideW))
		UiTranslate(0, 18)
		UiText(textFit(line2, sideW))
		UiTranslate(0, 22)
		local has = (gModsData.n or 0) > 0
		if modsBtn("moddata", "Add data ZIP", has and 170 or sideW, 40, false) then modsPickData() end
		if has then
			UiPush()
				UiTranslate(180, 0)
				if modsBtn("moddataclear", "Remove", sideW - 180, 40, false, {1, 0.45, 0.35}) then modsDataClear() end
			UiPop()
		end
	UiPop()
	local x = sideW + 20
	local w = cw - x
	local h = ch
	UiPush()
		UiTranslate(x, 0)
		UiAlign("top left")
		if gModsLevels then
			modsLevelsView(w, h)
			UiPop()
			return
		end
		if gModsProgress then
			modsProgressCard(w)
			UiTranslate(0, 104)
			h = h - 104
		elseif gModsNotice then
			UiPush()
				local c = gModsNotice.bad and {1, 0.55, 0.4} or HA
				UiColor(c[1], c[2], c[3], 0.14)
				UiImageBox("common/box-solid-10.png", w, 44, 10, 10)
				UiTranslate(16, 22)
				UiAlign("left middle")
				UiFont("font/regular.ttf", 20)
				UiColor(c[1], c[2], c[3])
				UiText(textFit(gModsNotice.text, w - 32))
			UiPop()
			UiTranslate(0, 52)
			h = h - 52
		end
		if gModsReport then modsReportView(w, h)
		else modsInstalled(w, h) end
	UiPop()
end

-- A copy or build in progress: title, stage, bar and Cancel.
function modsProgressCard(w)
	local p = gModsProgress
	UiPush()
		UiColor(HA[1], HA[2], HA[3], 0.14)
		UiImageBox("common/box-solid-10.png", w, 96, 10, 10)
		UiPush()
			UiTranslate(16, 26)
			UiAlign("left middle")
			UiFont("font/bold.ttf", 22)
			UiColor(1, 1, 1)
			UiText(textFit(p.title or "", w - 190))
			UiTranslate(0, 30)
			UiFont("font/regular.ttf", 19)
			UiColor(1, 1, 1, 0.75)
			UiText(textFit(modsProgressText(p), w - 190))
		UiPop()
		local bw = w - 190
		UiTranslate(16, 76)
		UiColor(1, 1, 1, 0.12)
		UiRect(bw, 8)
		local f = modsProgressFraction(p)
		UiColor(HA[1], HA[2], HA[3])
		if f then
			UiRect(math.max(1, math.floor(bw * f)), 8)
		else
			-- unknown total: a block sweeping across
			local t = (gModsClock or 0) % 1.6 / 1.6
			UiPush() UiTranslate(math.floor((bw - bw / 5) * t), 0) UiRect(math.floor(bw / 5), 8) UiPop()
		end
	UiPop()
	UiPush()
		UiTranslate(w - 16 - 140, 26)
		if not p.cancelling and modsBtn("modcancel", "Cancel", 140, 44, false, {1, 0.45, 0.35}) then modsCancel() end
	UiPop()
end

-- A Workshop ZIP that can start more than one level (gModsLevels): which one to build.
function modsLevelsView(w, h)
	local lv = gModsLevels
	UiPush()
		UiTranslate(4, 20)
		UiAlign("left middle")
		UiFont("font/bold.ttf", 22)
		UiColor(1, 1, 1)
		UiText(textFit("Choose what to build" .. ((lv.file or "") ~= "" and (": " .. lv.file) or ""), w - 170))
	UiPop()
	UiPush()
		UiTranslate(w - 140, 0)
		if modsBtn("modlevelcancel", "Cancel", 140, 40, false, {1, 0.45, 0.35}) then
			modsCancel()
			gModsLevels, gModsLevelsAnswered = nil, true
		end
	UiPop()
	UiPush()
		UiTranslate(0, 54)
		hubCard(w, h - 54)
		UiTranslate(18, 18)
		UiAlign("top left")
		UiFont("font/regular.ttf", 18)
		UiColor(1, 1, 1, 0.7)
		UiText(textFit("On PC this map's menu starts one of these; its Lua does not run here.", w - 36))
		UiTranslate(0, 36)
		local rows = math.max(1, math.floor((h - 54 - 72) / 56))
		for i, l in ipairs(lv.items or {}) do
			if i > rows then break end
			local label = textFit(modsLevelLabel(l) .. (i == 1 and "  - default" or ""), w - 76)
			if modsBtn("modlevel" .. i, label, w - 36, 48, i == 1) then modsChooseLevel(i) end
			UiTranslate(0, 56)
		end
	UiPop()
end

-- The build report of a map built from a Workshop ZIP (gModsReport), page by page.
function modsReportView(w, h)
	local r = gModsReport
	local lineH = 30
	local per = math.max(1, math.floor((h - 54 - 60) / lineH))
	local pages = math.max(1, math.ceil(#r.lines / per))
	r.page = math.max(1, math.min(r.page or 1, pages))
	UiPush()
		UiTranslate(4, 20)
		UiAlign("left middle")
		UiFont("font/bold.ttf", 22)
		UiColor(1, 1, 1)
		UiText(textFit("Build report: " .. r.name, w - 300))
	UiPop()
	UiPush()
		UiTranslate(w - 130, 0)
		if modsBtn("modreportclose", "Close", 130, 40, true) then gModsReport = nil end
	UiPop()
	UiPush()
		UiTranslate(0, 54)
		hubCard(w, h - 54)
		UiTranslate(18, 18 + lineH / 2)
		UiAlign("left middle")
		UiFont("font/regular.ttf", 19)
		for i = (r.page - 1) * per + 1, math.min(#r.lines, r.page * per) do
			local line = r.lines[i]
			local bad = string.sub(line, 1, 9) == "Left out:"
			if bad then UiColor(1, 0.7, 0.55) else UiColor(1, 1, 1, 0.85) end
			UiText(textFit(line, w - 36))
			UiTranslate(0, lineH)
		end
	UiPop()
	if pages > 1 then
		UiPush()
			UiTranslate(w - 2 * 130 - 10, h - 54)
			if r.page > 1 and modsBtn("modreport<", "Back", 130, 38, false) then r.page = r.page - 1 end
			UiTranslate(140, 0)
			if r.page < pages and modsBtn("modreport>", "More", 130, 38, false) then r.page = r.page + 1 end
		UiPop()
	end
end

-- The panel: one width for every tab; Play and Mods fill a fixed height.
function hubPanelSize(native)
	if gHubTab == "mp" then return 1240, math.min(mpPanelHeight(native) + 16, UiHeight() - 40) end
	return 1240, math.min(700, UiHeight() - 40)
end

-- tab: the panel tab to show (default Multiplayer; the Play drop-down passes its own).
function mpOpen(tab)
	gHubTab = tab or "mp"
	gMpOpen = true
	gMpArmed = false
	gMpScale = 0
	SetValue("gMpScale", 1.0, "easeout", 0.25)
	gMpNotice = gMpNotice or ""
	if FpNetDiscover ~= nil and gHubTab == "mp" and gMpTab == "join" then FpNetDiscover(true) end
end

function mpClose()
	gMpOpen = false
	SetValue("gMpScale", 0.0, "cosine", 0.25)
	gMpWaiting = false
	gMpHosting = false
	if FpNetStop ~= nil then FpNetStop() end
end

-- A filled button in the panel's style; selected ones are amber.
function mpButton(label, w, h, selected)
	UiPush()
		if selected then UiColor(HA[1], HA[2], HA[3], 0.95) else UiColor(1, 1, 1, 0.09) end
		UiImageBox("common/box-solid-6.png", w, h, 6, 6)
		UiButtonImageBox("common/box-solid-6.png", 6, 6, 1, 1, 1, 0)
		if selected then UiColor(0.12, 0.09, 0.04) else UiColor(1, 1, 1, 0.95) end
		local hit = UiTextButton(label, w, h)
	UiPop()
	if hit then UiSound("common/click.ogg") end
	return hit
end

-- Panel height for what the current tab shows, so there is no empty block below.
function mpPanelHeight(native)
	local h = 30 + 70 + 64 + 70 + 100  -- margins, title, name, tabs, status line
	if not native then return 260 end
	if gMpTab == "join" then
		local n = #FpNetServers()
		h = h + 36 + (n == 0 and 50 or math.min(n, 4) * 54) + 10 + 36 + 46
		if FpNetOnline ~= nil then h = h + 62 end
	else
		h = h + 36 + math.ceil(#gMaps / 2) * 52 + 10 + 64 + 40 + 100
	end
	return math.min(h, UiHeight() - 40)
end

-- "Online server: <address>"; tap to change it (empty = the free public servers).
function mpRelayRow()
	UiPush()
		UiFont("font/regular.ttf", 24)
		UiColor(0.8, 0.8, 0.8)
		UiText("Online server")
		UiTranslate(170, -6)
		local r = mpRelay()
		if mpButton(r ~= "" and r or "Free public servers (no setup)", 620, 44) then
			gMpKbTarget = "relay"
			kbOpen("Your own relay server (leave empty for the free public servers)", r, 60, "address")
		end
	UiPop()
end

local function mpStart(mapId)
	gMpOpen = false
	gMpScale = 0
	gMpWaiting = false
	FpNetDiscover(false)
	Command("game.freecam", true)
	Command("game.startmission", mapId)
end

function mpMenu()
	if not gMpOpen and gMpScale <= 0 then return end
	local s = gMpScale
	UiModalBegin()
	UiPush()
		-- Blur and dim everything behind, edge to edge, like the Options window.
		UiBlur(s)
		UiColor(0.7, 0.7, 0.7, 0.25 * s)
		menuFullRect()

		-- The tap that chose Multiplayer lands where "Your name" appears; its
		-- release must not press it. Input waits for the finger to lift and the
		-- panel to finish opening (and stays off while it closes).
		if gMpOpen and not gMpArmed and s >= 1 and not UiIsMouseDown() then gMpArmed = true end
		if not gMpOpen or not gMpArmed then UiDisableInput() end

		-- Typing: only the keyboard.
		if gKb.open then
			local r = kbDraw()
			if r == "done" then
				if gMpKbTarget == "name" then
					SetString("options.mp.name", gKb.text)
				elseif gMpKbTarget == "code" then
					gMpCode = gKb.text
				elseif gMpKbTarget == "relay" then
					SetString("options.mp.relay", gKb.text)
				end
			end
			UiPop()
			UiModalEnd()
			return
		end

		local native = FpNetStatus ~= nil
		local status, map, detail = "off", "", ""
		if native then
			local _
			status, map, _, _, _, _, detail = FpNetStatus()
			detail = detail or ""
		end

		-- Joined: load the server's map, if we have it.
		if gMpWaiting and status == "joined" then
			local m = mpFindMap(map)
			if m then
				UiPop()
				UiModalEnd()
				mpStart(m.id)
				return
			end
			FpNetStop()
			gMpWaiting = false
			gMpNotice = "The server's map (" .. map .. ") is not in this game"
		elseif gMpWaiting and status ~= "connecting" then
			gMpWaiting = false
			gMpNotice = mpStatusTexts[status] or ""
			-- The native side says why (no answer, invalid code, network error...).
			if detail ~= "" and (status == "timeout" or status == "failed") then gMpNotice = detail end
		end

		-- Online host: start the level once the relay has given us a room code.
		if gMpHosting and FpNetOnline ~= nil then
			local st, _, err = FpNetOnline()
			if st == "ready" then
				gMpHosting = false
				UiPop()
				UiModalEnd()
				mpStart(gMaps[gMpMap].id)
				return
			elseif st ~= "connecting" then
				gMpHosting = false
				gMpNotice = (err ~= nil and err ~= "") and err or "Could not reach the online server"
				FpNetStop()
			end
		end

		-- Opens and closes like Options: fades and unfolds from the middle.
		local pw, ph = hubPanelSize(native)
		UiColorFilter(1, 1, 1, s)
		UiTranslate(UiCenter(), UiMiddle())
		UiAlign("center middle")
		UiScale(1, s)
		UiWindow(pw, ph)
		UiAlign("top left")
		UiColor(0, 0, 0, 0.78)
		UiImageBox("common/box-solid-shadow-50.png", pw, ph, -50, -50)
		UiTranslate(40, 30)

		-- Tabs: Play | Multiplayer | Mods.
		hubTabBar()
		UiPush()
			UiTranslate(pw - 80 - 140, 6)
			UiFont("font/regular.ttf", 24)
			if mpButton("Close", 140, 44) then mpClose() end
		UiPop()
		UiTranslate(0, 80)

		if gHubTab ~= "mp" then
			if gHubTab == "play" then hubPlayTab(pw - 80, ph - 30 - 80 - 30) else hubModsTab(pw - 80, ph - 30 - 80 - 30) end
			UiPop()
			UiModalEnd()
			return
		end

		if not native then
			UiFont("font/regular.ttf", 26)
			UiColor(1, 0.6, 0.4)
			UiText("Multiplayer needs the first-person build of the game.")
			UiPop()
			UiModalEnd()
			return
		end

		UiFont("font/regular.ttf", 28)
		UiColor(0.8, 0.8, 0.8)
		UiText("Your name")
		UiPush()
			UiTranslate(170, -6)
			if mpButton(mpName(), 420, 44) then
				gMpKbTarget = "name"
				kbOpen("Your name (others see it above your head)", GetString("options.mp.name"), 20, "text")
			end
		UiPop()
		UiTranslate(0, 64)

		if mpButton("Join a game", 300, 48, gMpTab == "join") then
			gMpTab = "join"
			FpNetDiscover(true)
		end
		UiPush()
			UiTranslate(320, 0)
			if mpButton("Host a game", 300, 48, gMpTab == "host") then
				gMpTab = "host"
				FpNetDiscover(false)
			end
		UiPop()
		UiTranslate(0, 70)

		if gMpTab == "join" then
			UiColor(0.8, 0.8, 0.8)
			UiFont("font/regular.ttf", 24)
			UiText("Games on this Wi-Fi or hotspot")
			UiTranslate(0, 36)
			UiFont("font/regular.ttf", 26)
			local servers = FpNetServers()
			if #servers == 0 then
				UiColor(0.6, 0.6, 0.6)
				UiText("Looking for games...")
				UiTranslate(0, 50)
			end
			for i = 1, math.min(#servers, 4) do
				local s = servers[i]
				local m = mpFindMap(s.map)
				local mapName = m and m.name or (s.map .. " (not in this game)")
				local pvp = s.pvp and "PVP on" or "PVP off"
				local label = s.name .. "  -  " .. mapName .. "  (" .. s.players .. "/" .. s.max .. ", " .. pvp .. ")"
				if mpButton(label, 960, 46) and not gMpWaiting then
					gMpNotice = ""
					if FpNetJoin(s.code, mpName()) then gMpWaiting = true else gMpNotice = mpNetDetail(mpStatusTexts.failed) end
				end
				UiTranslate(0, 54)
			end
			UiTranslate(0, 10)
			UiColor(0.8, 0.8, 0.8)
			UiFont("font/regular.ttf", 24)
			UiText("Or enter the host's code (Wi-Fi code or online code)")
			UiTranslate(0, 36)
			UiFont("font/regular.ttf", 26)
			local codeLabel = gMpCode ~= "" and gMpCode or "Tap to type a code"
			if mpButton(codeLabel, 360, 46) then
				gMpKbTarget = "code"
				kbOpen("Wi-Fi code like K7Q2-M9XD, or online code like K7Q2M-9XDQA", gMpCode, 12, "code")
			end
			local x = 380
			if kbHasClipboard() then
				UiPush()
					UiTranslate(x, 0)
					if mpButton("Paste", 160, 46) then
						local pasted = kbPaste()
						if pasted == nil then
							gMpNotice = "The clipboard is empty - copy the code first"
						else
							gMpCode = string.sub(string.upper(pasted), 1, 15)
							gMpNotice = ""
						end
					end
				UiPop()
				x = x + 180
			end
			UiPush()
				UiTranslate(x, 0)
				if mpButton("Join", 160, 46) and gMpCode ~= "" and not gMpWaiting then
					gMpNotice = ""
					if FpNetJoin(gMpCode, mpName(), mpRelay()) then gMpWaiting = true else gMpNotice = mpNetDetail("That join code is not valid") end
				end
			UiPop()
			if FpNetOnline ~= nil then
				UiTranslate(0, 62)
				mpRelayRow()
			end
		else
			UiColor(0.8, 0.8, 0.8)
			UiFont("font/regular.ttf", 24)
			UiText("Map (levels in the game only; your imported maps come later)")
			UiTranslate(0, 36)
			UiFont("font/regular.ttf", 24)
			for i = 1, #gMaps do
				UiPush()
					local col = (i - 1) % 2
					local row = math.floor((i - 1) / 2)
					UiTranslate(col * 490, row * 52)
					if mpButton(gMaps[i].name, 470, 44, gMpMap == i) then gMpMap = i end
				UiPop()
			end
			UiTranslate(0, math.ceil(#gMaps / 2) * 52 + 10)
			UiFont("font/regular.ttf", 26)
			if mpButton(gMpPvp and "PVP: On" or "PVP: Off", 220, 48) then gMpPvp = not gMpPvp end
			local online = gMpOnline and FpNetOnline ~= nil
			if FpNetOnline ~= nil then
				UiPush()
					UiTranslate(240, 0)
					if mpButton(online and "Play: Online" or "Play: Same Wi-Fi", 300, 48, online) and not gMpHosting then
						gMpOnline = not gMpOnline
						gMpNotice = ""
					end
				UiPop()
			end
			UiPush()
				UiTranslate(FpNetOnline ~= nil and 560 or 240, 0)
				if online and mpButton(gMpHosting and "Starting..." or "Start server", 260, 48) and not gMpHosting then
					gMpNotice = ""
					if FpNetHostOnline(gMaps[gMpMap].id, gMpPvp, mpName(), mpRelay()) then
						gMpHosting = true
					else
						gMpNotice = mpNetDetail(mpStatusTexts.failed)
					end
				elseif not online and mpButton("Start server", 260, 48) then
					if FpNetHost(gMaps[gMpMap].id, gMpPvp, mpName()) then
						UiPop()
						UiPop()
						UiModalEnd()
						mpStart(gMaps[gMpMap].id)
						return
					end
					gMpNotice = mpNetDetail(mpStatusTexts.failed)
				end
			UiPop()
			UiTranslate(0, 64)
			UiFont("font/regular.ttf", 22)
			UiColor(0.75, 0.75, 0.75)
			if online then
				UiText("Friends anywhere join with the online code in your pause menu. Nobody sees your IP.")
				UiTranslate(0, 40)
				mpRelayRow()
			end
			local codes, kinds = {}, {}
			if not online then
				UiText("Friends on the same Wi-Fi or your hotspot see this game in their list, or enter:")
				UiTranslate(0, 40)
				codes, kinds = FpNetMyIps()
				kinds = kinds or {}
			end
			-- Interfaces come best first, VPN tunnels last.
			local vpnCode = nil
			for i = #codes, 1, -1 do
				if kinds[i] == "vpn" then
					vpnCode = vpnCode or codes[i]
					table.remove(codes, i)
				end
			end
			if online then
				-- The room code appears once the server has started.
			elseif #codes == 0 and vpnCode ~= nil then
				UiFont("font/regular.ttf", 26)
				UiColor(0.8, 0.8, 0.8)
				UiText("No Wi-Fi or hotspot here, but your VPN works:")
			elseif #codes == 0 then
				UiFont("font/regular.ttf", 26)
				UiColor(1, 0.7, 0.4)
				UiText("No Wi-Fi or hotspot - turn one on (mobile data can't be joined)")
			else
				UiFont("font/bold.ttf", 30)
				UiColor(1, 1, 1)
				UiText("Join code: " .. codes[1])
				if kbHasClipboard() then
					UiPush()
						UiTranslate(420, -6)
						UiFont("font/regular.ttf", 26)
						if mpButton("Copy", 160, 44) then
							if kbCopy(codes[1]) then gMpNotice = "Join code copied" else gMpNotice = "Could not copy" end
						end
					UiPop()
				end
			end
			if vpnCode ~= nil then
				UiTranslate(0, 48)
				UiFont("font/regular.ttf", 26)
				UiColor(0.8, 0.9, 1)
				UiText("VPN code (ZeroTier / Tailscale, from anywhere): " .. vpnCode)
			end
		end

		local line = gMpNotice
		if gMpWaiting then line = mpStatusTexts.connecting end
		if line ~= "" then
			UiTranslate(0, 60)
			UiFont("font/regular.ttf", 26)
			UiColor(1, 0.7, 0.4)
			UiText(line)
		end
	UiPop()
	UiModalEnd()
end
