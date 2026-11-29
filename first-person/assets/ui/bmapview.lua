-- Ours: the Map panel, opened from the pause menu while a BeamNG map (a map mod's map/level.bmap,
-- native/bmap_glue.h) is loaded: how far BeamNG's models are drawn and how much detail the map keeps
-- with distance. It sits at the side with no blur, so the map behind it shows each choice. The
-- shim saves the setting (files/bmap_view.txt) for every BeamNG map. Included by hud.lua.
--
-- The native side (fp_shim.cpp):
--   FpMapView() -> nil without a BeamNG map, else draw distance (m), detail (0.5 .. 2)
--   FpSetMapView(draw distance, detail)
-- Without the shim or a BeamNG map the pause menu shows no Map button.

gMapView = gMapView or { open = false }

MAPVIEW_DISTS = { {"250 m", 250}, {"500 m", 500}, {"1 km", 1000}, {"2 km", 2000} }
MAPVIEW_DETAILS = { {"Low", 0.5}, {"Normal", 1}, {"High", 2} }

function mapViewAvailable()
	return FpMapView ~= nil and FpSetMapView ~= nil and FpMapView() ~= nil
end

function mapViewOpen()
	gMapView.open = true
	gOptFocus = nil
end

local function pills(id, items, w, cur, set, label, info)
	local gap = 10
	local bw = (w - gap * (#items - 1)) / #items
	UiPush()
		for i, it in ipairs(items) do
			if optPill(id .. i, it[1], bw, 48, math.abs(cur - it[2]) < 0.01 * it[2]) then
				set(it[2])
				gOptFocus = {label, info}
			end
			UiTranslate(bw + gap, 0)
		end
	UiPop()
	UiTranslate(0, 48 + 18)
end

-- Draws the panel over the paused level. Returns "closed" when Back was pressed or the map is
-- gone, else nil.
function mapViewPanel()
	if not gMapView.open then return nil end
	local dist, detail = nil, nil
	if FpMapView ~= nil then dist, detail = FpMapView() end
	if dist == nil or FpSetMapView == nil then
		gMapView.open = false
		return "closed"
	end
	local result = nil
	local W, H = UiWidth(), UiHeight()
	local pw, ph = math.min(760, W - 80), math.min(520, H - 40)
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
			UiText("MAP")
		UiPop()
		UiTranslate(0, 60)
		optSection("Draw distance")
		pills("mapview.dist.", MAPVIEW_DISTS, cw, dist, function(v) FpSetMapView(v, detail) end, "Draw distance",
			"How far BeamNG's models are drawn: buildings, props, trees and roads. The ground is always drawn, coarser far away. Shorter is faster.")
		optSection("Detail")
		pills("mapview.detail.", MAPVIEW_DETAILS, cw, detail, function(v) FpSetMapView(dist, v) end, "Detail",
			"How soon BeamNG's simpler models and a coarser ground take over with distance. Low is faster, High is sharper.")
		UiTranslate(0, 4)
		if optPill("mapview.back", "Back", cw, 48, false) then
			gMapView.open = false
			result = "closed"
		end
		UiTranslate(0, 48 + 22)
		local f = gOptFocus
		UiPush()
			UiFont("font/regular.ttf", 21)
			UiColor(1, 1, 1, 0.62)
			UiWordWrap(cw)
			if f ~= nil then UiText(f[2])
			else UiText("The map behind this panel shows each change. The setting holds for every BeamNG map.") end
		UiPop()
	UiPop()
	return result
end
