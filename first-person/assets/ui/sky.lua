-- Ours: the Sky panel, opened from the pause menu: the time of day, where the sun stands and the
-- scene's brightness, with the sky drawn to match the light (native/daylight_glue.h), and the
-- weather (v95: rain and fog, native/weather.h and rain_gl.h). It sits at the side with no blur,
-- so the level behind it changes as the sliders move. Included by hud.lua.
-- The setting is saved (options.fp.sky.*, options.fp.weather.*) and holds in every level; Custom
-- sky off puts back the level's own sky and light (the weather then greys the level's own sun).
--
-- The native side (fp_shim.cpp):
--   FpSetSky(on, minutes, heading, height, brightness percent)
--   FpSky() -> on, minutes, heading, height, brightness percent, cpu (the CPU draws a smaller sky)
--   FpSkyLevel(height) -> minutes, heading, height that put the sun where the level's own is
--   FpSetWeather(rain percent, fog percent) (v95)
-- Without the shim (FpSetSky nil) the pause menu shows no Sky button.

gSky = gSky or { open = false }

local SKY_ON, SKY_TIME, SKY_HEADING, SKY_HEIGHT, SKY_BRIGHT =
	"options.fp.sky.on", "options.fp.sky.time", "options.fp.sky.heading", "options.fp.sky.height", "options.fp.sky.bright"
-- v95: 0-100 each; never set reads 0 (dry, clear)
local SKY_RAIN, SKY_FOG = "options.fp.weather.rain", "options.fp.weather.fog"

-- Times of the four buttons: the sun rises at 06:00 and sets at 18:00 (an equinox day).
SKY_PRESETS = { {"Sunrise", 380}, {"Noon", 720}, {"Sunset", 1060}, {"Night", 1380} }

-- The first run's values (the engine's Lua has no HasKey: a version key marks them set).
function skyDefaults()
	if GetInt("options.fp.skyversion") ~= 1 then
		SetInt(SKY_ON, 0)
		SetInt(SKY_TIME, 600)
		SetInt(SKY_HEADING, 0)
		SetInt(SKY_HEIGHT, 55)
		SetInt(SKY_BRIGHT, 100)
		SetInt("options.fp.skyversion", 1)
	end
end

-- Every frame in a level: the saved setting to the native side (which redraws the sky only when
-- it changes).
function skySync()
	if FpSetSky == nil then return end
	skyDefaults()
	FpSetSky(GetInt(SKY_ON) == 1, GetInt(SKY_TIME), GetInt(SKY_HEADING), GetInt(SKY_HEIGHT), GetInt(SKY_BRIGHT))
	if FpSetWeather ~= nil then
		FpSetWeather(math.max(0, math.min(100, GetInt(SKY_RAIN))), math.max(0, math.min(100, GetInt(SKY_FOG))))
	end
end

function skyClock(m) return string.format("%02d:%02d", math.floor(m / 60) % 24, m % 60) end
local function deg(v) return v .. "°" end
local function pct(v) return v .. "%" end

function skyOpen()
	skyDefaults()
	gSky.open = true
	gOptFocus = nil
end

-- Draws the panel over the paused level. Returns "closed" when Back was pressed, else nil.
function skyPanel()
	if not gSky.open then return nil end
	local result = nil
	local W, H = UiWidth(), UiHeight()
	local pw, ph = math.min(760, W - 80), math.min(800, H - 40)
	local cw = pw - 60
	UiPush()
		UiTranslate(40, (H - ph) / 2)
		UiColor(0.06, 0.06, 0.07, 0.84)
		UiImageBox("common/box-solid-10.png", pw, ph, 10, 10)
		UiWindow(pw, ph)
		UiAlign("top left")
		UiTranslate(30, 24)
		UiPush()
			UiFont("font/bold.ttf", 34)
			UiColor(1, 1, 1)
			UiText("SKY & WEATHER")
		UiPop()
		UiTranslate(0, 60)
		local was = {GetInt(SKY_ON), GetInt(SKY_TIME), GetInt(SKY_HEADING), GetInt(SKY_HEIGHT), GetInt(SKY_BRIGHT)}
		optToggle(SKY_ON, cw, "Custom sky", "Your own time of day, with the sky drawn to match its light. Off: the level's own sky and light.")
		optSlider(SKY_TIME, 0, 1439, cw, "Time of day", "Where the sun stands, or at night the moon. The sun rises at 06:00 and sets at 18:00.", skyClock, 600)
		optSlider(SKY_HEADING, 0, 359, cw, "Sun direction", "The compass direction of the noon sun. It rises a quarter turn to the left of it and sets a quarter turn to the right.", deg, 0)
		optSlider(SKY_HEIGHT, 5, 90, cw, "Sun height", "How high the sun climbs at noon: low for long shadows all day, 90 for straight overhead.", deg, 55)
		optSlider(SKY_BRIGHT, 25, 200, cw, "Brightness", "The scene's exposure: 100% is the game's own, more lifts the night too.", pct, 100)
		-- v95: the weather works with Custom sky on or off, so moving it leaves the switch alone
		if FpSetWeather ~= nil then
			optSlider(SKY_RAIN, 0, 100, cw, "Rain", "Rain falls, the ground gets wet and puddles form, with drops on the screen. Wet roads grip less, puddles even less at speed. 0% is dry.", pct, 0)
			optSlider(SKY_FOG, 0, 100, cw, "Fog", "Mist over the level: at 100% you see about 140 m, and nothing farther is drawn. Rain brings some mist too.", pct, 0)
		end
		-- moving the sky with it off switches it on: that is what the player wants to see
		if was[1] == 0 and (GetInt(SKY_TIME) ~= was[2] or GetInt(SKY_HEADING) ~= was[3] or GetInt(SKY_HEIGHT) ~= was[4] or GetInt(SKY_BRIGHT) ~= was[5]) then
			SetInt(SKY_ON, 1)
		end
		UiTranslate(0, 10)
		local gap = 10
		local bw = (cw - gap * (#SKY_PRESETS - 1)) / #SKY_PRESETS
		local now = GetInt(SKY_TIME)
		UiPush()
			for i, p in ipairs(SKY_PRESETS) do
				if optPill("sky.preset." .. i, p[1] .. "  " .. skyClock(p[2]), bw, 48, GetInt(SKY_ON) == 1 and now == p[2]) then
					SetInt(SKY_TIME, p[2])
					SetInt(SKY_ON, 1)
				end
				UiTranslate(bw + gap, 0)
			end
		UiPop()
		UiTranslate(0, 48 + gap)
		local hw = (cw - gap) / 2
		UiPush()
			if optPill("sky.level", "Level's sun", hw, 48, false) and FpSkyLevel ~= nil then
				local m, hd, ht = FpSkyLevel(GetInt(SKY_HEIGHT))
				SetInt(SKY_TIME, math.floor(m + 0.5) % 1440)
				SetInt(SKY_HEADING, math.floor(hd + 0.5) % 360)
				SetInt(SKY_HEIGHT, math.max(5, math.min(90, math.floor(ht + 0.5))))
				SetInt(SKY_ON, 1)
				gOptFocus = {"Level's sun", "The sun where the level's own stands, in a sky of ours."}
			end
			UiTranslate(hw + gap, 0)
			if optPill("sky.back", "Back", hw, 48, false) then
				gSky.open = false
				result = "closed"
			end
		UiPop()
		UiTranslate(0, 48 + 22)
		-- what the last row touched does, or a tip
		local f = gOptFocus
		UiPush()
			UiFont("font/regular.ttf", 21)
			UiColor(1, 1, 1, 0.62)
			UiWordWrap(cw)
			if f ~= nil then UiText(f[2])
			else UiText("The level behind this panel shows each change. Off puts the level's own sky and light back.") end
		UiPop()
	UiPop()
	skySync()
	return result
end
