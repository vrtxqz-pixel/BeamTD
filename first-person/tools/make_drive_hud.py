#!/usr/bin/env python3
"""Artwork for the in-car driving HUD (v84): assets/ui/fp/drive/*.png and assets/ui/drivehud_art.lua.

The layout copies the user's reference (a phone driving game built on BeamNG's UI apps). Its gauges are
BeamNG's own apps, rendered here by headless Chrome running each app's own script on synthetic data:
Tacho2 (rev counter), Forcedinduction (boost gauge), DamageAppVehicleSimple (the damage outline),
Navigation (vehicle marker, north marker, other cars) and SimpleDash (the warning-light bar). BeamNG.ui is
MIT licensed (BEAMNG-UI-LICENSE.txt is copied next to the images); its fonts Squada One (OFL) and Roboto
(Apache 2.0) are copied with their licences. The game's own buttons (steering, pedals, round buttons, the
row of tools) are drawn here as SVG after the reference.

Sizes are UI units of a 1080-high screen (the game's UI; the user's phone is 2400 x 1080): reference
pixels (1080 x 720 screenshot) x 1.5. The moving parts are separate images whose geometry the generated
drivehud_art.lua gives hud.lua: a gauge's band is drawn from one tile (an annular sector) rotated about
the gauge centre, its needle rotated the same way, its numbers as text in the copied fonts.

Usage: make_drive_hud.py --beam-ui <BeamNG gamedata/ui> [--chrome <chrome binary>] [--assets <assets dir>]
Needs Pillow, numpy, playwright (pip) and a Chrome/Chromium; the fonts above installed for fontconfig."""
import argparse
import io
import math
import shutil
from pathlib import Path

import numpy as np
from PIL import Image

K = 1.5                    # UI units per reference pixel
TACHO_S = 0.277 * K        # UI units per Tacho2 SVG unit (reference: 0.277 px, found by template matching)
TURBO_S = 0.182 * K        # Forcedinduction
DAMAGE_S = 0.4595 * K      # DamageAppVehicleSimple
DASH_S = 1.56 * K          # SimpleDash
# The bundled cars' maxRPM (BeamNG engineInfo[1]): Covet 6700, Pessima 7000, D-Series 5800; 6500 stands
# for the engine's own cars (their revs are estimated from the speed).
CAR_RPMS = (5800, 6500, 6700, 7000)
DAMAGE_PARTS = ('bodyFL', 'bodyFR', 'bodyML', 'bodyMR', 'bodyRL', 'bodyRR', 'tireFL', 'tireFR', 'tireRL', 'tireRR',
                'wheelaxleFL', 'wheelaxleFR', 'wheelaxleRL', 'wheelaxleRR', 'brakeFL', 'brakeFR', 'brakeRL',
                'brakeRR', 'engine', 'radiator', 'fueltank', 'driveshaft')
TACHO_ICONS = ('ico_handbrake', 'ico_handbrake_on', 'ico_abs', 'ico_abs_on', 'ico_indicatorl', 'ico_indicatorl_on',
               'ico_indicatorr', 'ico_indicatorr_on', 'ico_lights', 'ico_lights_on', 'ico_lights_high',
               'ico_fuel', 'ico_fuel_on', 'ico_temp', 'ico_temp_on')


def rpm_scale(max_rpm):
    """Tacho2's scale top: maxRPM rounded to the nearest 1000, plus 1000 (JS Math.round)."""
    return int(math.floor(max_rpm / 1000 + 0.5)) * 1000 + 1000


# --------------------------------------------------------------------------------------------- browser
LEAVES_JS = """() => {
  window.__leaves = [...document.querySelectorAll('path,rect,circle,ellipse,line,polyline,polygon,text,tspan,image,use')]
    .filter(e => !e.closest('defs,clipPath,mask,pattern,linearGradient,radialGradient,marker,symbol'));
  window.__in = (e, ids) => ids.some(i => { const t = document.getElementById(i); return t && (t === e || t.contains(e)); });
  window.__before = (e, id) => !!(e.compareDocumentPosition(document.getElementById(id)) & Node.DOCUMENT_POSITION_FOLLOWING);
  // hide what pred rejects, remembering only what we hid (the app's script sets visibilities of its own)
  window.__showAll = () => { for (const e of window.__leaves) if (e.__hid) { e.style.visibility = e.__old; e.__hid = false; } };
  window.__show = pred => { window.__showAll();
    for (const e of window.__leaves) if (!pred(e)) { e.__old = e.style.visibility; e.style.visibility = 'hidden'; e.__hid = true; } };
}"""


class Browser:
    def __init__(self, chrome):
        from playwright.sync_api import sync_playwright
        self._pw = sync_playwright().start()
        kw = {'args': ['--no-sandbox', '--font-render-hinting=none']}
        if chrome:
            kw['executable_path'] = chrome
        self.b = self._pw.chromium.launch(**kw)
        self.page = None

    def close(self):
        self.b.close()
        self._pw.stop()

    def open(self, url, w, h):
        if self.page:
            self.page.close()
        self.page = self.b.new_page(viewport={'width': int(math.ceil(w)), 'height': int(math.ceil(h))})
        self.page.goto(url)

    def html(self, body, w, h):
        if self.page:
            self.page.close()
        self.page = self.b.new_page(viewport={'width': int(math.ceil(w)), 'height': int(math.ceil(h))})
        self.page.set_content('<html><body style="margin:0;background:transparent">' + body + '</body></html>')

    def js(self, code, arg=None):
        return self.page.evaluate(code, arg) if arg is not None else self.page.evaluate(code)

    def shot(self):
        return Image.open(io.BytesIO(self.page.screenshot(omit_background=True))).convert('RGBA')


def svg_png(br, svg, w, h):
    """An SVG string (its own width/height = w x h UI units) as an RGBA image."""
    br.html(svg, w, h)
    return br.shot().crop((0, 0, int(math.ceil(w)), int(math.ceil(h))))


def crop_alpha(im, pad=2):
    """The image cropped to its visible pixels (+pad), and that box's top-left."""
    a = np.asarray(im)[..., 3]
    ys, xs = np.nonzero(a > 2)
    if len(xs) == 0:
        return im.crop((0, 0, 1, 1)), (0, 0)
    x0, y0 = max(0, xs.min() - pad), max(0, ys.min() - pad)
    x1, y1 = min(im.width, xs.max() + 1 + pad), min(im.height, ys.max() + 1 + pad)
    return im.crop((x0, y0, x1, y1)), (x0, y0)


# ----------------------------------------------------------------------------------------- BeamNG gauges
TACHO_UNITS = "document.wireThroughUnitSystem((v, f) => f == 'speed' ? {val: v * 3.6, unit: 'km/h'} : {val: v, unit: ''});"
TURBO_UNITS = """document.roundDec = (v, d) => Math.round(v * Math.pow(10, d)) / Math.pow(10, d);
document.wireThroughUnitSystem((v, f) => f == 'pressure' ? {val: v / 100, unit: 'Bar'} : {val: v, unit: ''});"""


def tacho_update(br, max_rpm, rpm, water=90):
    """The app's own update() for a car of max_rpm at rpm (reset first: its scale is set up once per car)."""
    br.js("""([maxRpm, rpm, water]) => {
      const s = {engineInfo: [0, maxRpm, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50, 50, 'manual'],
                 electrics: {wheelspeed: 0.0001, rpmTacho: rpm, rpm: rpm, parkingbrake: 0, abs: 0, signal_L: 0, signal_R: 0,
                             watertemp: water, oiltemp: 90, lowbeam: 0, highbeam: 0}};
      if (window.__showAll) window.__showAll();
      document.reset(); document.update(s); document.update(s); }""", [max_rpm, rpm, water])


def band_geometry(im, cx, cy):
    """Inner and outer radius (pixels) of a full band image about (cx, cy), from its alpha."""
    a = np.asarray(im)[..., 3].astype(np.float32) / 255
    ys, xs = np.nonzero(a > 0.5)
    r = np.hypot(xs + 0.5 - cx, ys + 0.5 - cy)
    return float(np.percentile(r, 0.5)), float(np.percentile(r, 99.5))


def tile(r0, r1, deg, colour=(255, 255, 255), ss=8):
    """A band tile: the annular sector r0..r1 over `deg` degrees centred on 'up', antialiased; returns the
    image and the pivot (the gauge centre) in its pixels."""
    half = math.radians(deg / 2)
    w = 2 * r1 * math.sin(half) + 4
    h = r1 - r0 * math.cos(half) + 4
    W, H = int(math.ceil(w)), int(math.ceil(h))
    px, py = W / 2, r1 + 2  # the pivot: the gauge centre below the tile
    X, Y = np.meshgrid((np.arange(W * ss) + 0.5) / ss, (np.arange(H * ss) + 0.5) / ss)
    dx, dy = X - px, py - Y
    r = np.hypot(dx, dy)
    ang = np.abs(np.arctan2(dx, dy))
    m = ((r >= r0) & (r <= r1) & (ang <= half)).astype(np.float32)
    m = m.reshape(H, ss, W, ss).mean(axis=(1, 3))
    rgba = np.zeros((H, W, 4), np.uint8)
    rgba[..., :3] = colour
    rgba[..., 3] = np.clip(m * 255 + 0.5, 0, 255).astype(np.uint8)
    return Image.fromarray(rgba, 'RGBA'), (px, py)


def text_box(br, text_id, sample):
    """Centre and height (CSS px) of a gauge text set to `sample`, and its font size in CSS px."""
    return br.js("""([id, s]) => { const t = document.getElementById(id); t.textContent = s;
      const r = t.getBoundingClientRect(); const fs = parseFloat(getComputedStyle(t).fontSize);
      const m = t.getScreenCTM(); return [r.x + r.width / 2, r.y + r.height / 2, r.height, fs * Math.hypot(m.a, m.b)]; }""",
                 [text_id, sample])


def render_tacho(br, ui, out, art):
    url = (ui / 'modules/apps/Tacho2/tacho.svg').as_uri()
    size = 660 * TACHO_S
    c = size / 2
    art['tacho'] = {'size': round(size, 2), 'faces': {}, 'icons': {}}
    br.open(url, size, size)
    br.js(f"() => {{ const s = document.documentElement; s.setAttribute('width', {size}); s.setAttribute('height', {size}); }}")
    br.js("() => {" + TACHO_UNITS + "}")
    br.js(LEAVES_JS)
    dyn = "(e => { const t = e.closest('text') || e; return !!(t.querySelector('#tacho2speed') || t.querySelector('#tacho2gear') || t.id == 'tacho2speed' || t.id == 'tacho2gear'); })"
    for scale_top in sorted({rpm_scale(r) for r in CAR_RPMS}):
        tacho_update(br, scale_top - 1000, 0)  # the face and numbers depend on the scale only
        br.js(f"() => window.__show(e => window.__before(e, 'revcurve') && !{dyn}(e) && !window.__in(e, ['temp']))")
        br.shot().save(out / f'tacho_under_{scale_top}.png', optimize=True)
    # the coolant's bar (it warms up): 21 states of BeamNG's own (water temperature 50 .. 130 C)
    art['tacho']['temp'] = {}
    for k in range(21):
        tacho_update(br, 7000, 0, 50 + 80 * k / 20)
        br.js("() => window.__show(e => window.__in(e, ['temp']))")
        im, (x, y) = crop_alpha(br.shot(), pad=1)
        if im.width > 1:
            im.save(out / f'tacho_temp_{k}.png', optimize=True)
        art['tacho']['temp'][k] = [x, y] if im.width > 1 else False
    for max_rpm in CAR_RPMS:
        tacho_update(br, max_rpm, 0)
        br.js("() => window.__show(e => window.__in(e, ['rpm_redline', 'revcurve_dashes']))")
        im, (x, y) = crop_alpha(br.shot())
        im.save(out / f'tacho_over_{max_rpm}.png', optimize=True)
        art['tacho']['faces'][max_rpm] = {'scale': rpm_scale(max_rpm), 'over': [x, y]}
    # the band at full revs, measured; and the needle at rest angle 0 (pointing up: rpm 2/3 of the scale).
    # Tiles 5 degrees wide drawn every 4 overlap, so no seam shows between them (the band is opaque).
    tacho_update(br, 7000, 8000)
    br.js("() => window.__show(e => window.__in(e, ['revcurve']))")
    r0, r1 = band_geometry(br.shot(), c, c)
    t, (px, py) = tile(r0, r1, 5.0)
    t.save(out / 'tacho_band.png', optimize=True)
    art['tacho']['band'] = {'r0': round(r0, 2), 'r1': round(r1, 2), 'deg': 5.0, 'step': 4.0, 'pivot': [px, py], 'start': 180, 'sweep': 270}
    tacho_update(br, 7000, 8000 * 2 / 3)
    br.js("() => window.__show(e => window.__in(e, ['revneedle']))")
    im, (x, y) = crop_alpha(br.shot())
    im.save(out / 'tacho_needle.png', optimize=True)
    art['tacho']['needle'] = [x - c, y - c]
    # icons, each state alone
    tacho_update(br, 7000, 0)
    for ico in TACHO_ICONS:
        br.js(f"() => {{ window.__show(e => window.__in(e, ['{ico}'])); const g = document.getElementById('{ico}');"
              f" g.style.visibility = 'visible'; g.style.display = 'inline'; }}")
        im, (x, y) = crop_alpha(br.shot())
        im.save(out / f'tacho_{ico[4:]}.png', optimize=True)
        art['tacho']['icons'][ico[4:]] = [x, y]
    # the speed and the gear: centre of their digits' box and the font size, in gauge UI units
    for key, tid, sample in (('speed', 'tacho2speed', '88'), ('gear', 'tacho2gear', '8')):
        tx, ty, th, fs = text_box(br, tid, sample)
        art['tacho'][key] = {'x': round(tx, 2), 'y': round(ty, 2), 'h': round(th, 2), 'font': round(fs, 2)}


def render_turbo(br, ui, out, art):
    url = (ui / 'modules/apps/Forcedinduction/forcedinduction.svg').as_uri()
    size = 660 * TURBO_S
    c = size / 2
    br.open(url, size, size)
    br.js(f"() => {{ const s = document.documentElement; s.setAttribute('width', {size}); s.setAttribute('height', {size}); }}")
    br.js("() => {" + TURBO_UNITS + "}")
    br.js(LEAVES_JS)

    def upd(boost):
        br.js("b => { const s = {forcedInductionInfo: {boost: b, maxBoost: 0}}; if (window.__showAll) window.__showAll();"
              " document.reset(); document.update(s); document.update(s); }", boost)
    upd(-100)
    dyn = "(e => { const t = e.closest('text') || e; return !!(t.querySelector('#pressureText') || t.id == 'pressureText'); })"
    br.js(f"() => window.__show(e => window.__before(e, 'pressureCurve') && !{dyn}(e))")
    br.shot().save(out / 'turbo_under.png', optimize=True)
    br.js("() => window.__show(e => window.__in(e, ['pressure_redline', 'pressureCurve_dashes']))")
    im, (x, y) = crop_alpha(br.shot())
    im.save(out / 'turbo_over.png', optimize=True)
    upd(150)
    br.js("() => window.__show(e => window.__in(e, ['pressureCurve']))")
    r0, r1 = band_geometry(br.shot(), c, c)
    t, (px, py) = tile(r0, r1, 5.0)
    t.save(out / 'turbo_band.png', optimize=True)
    upd(25)  # needle angle 0: half way, (-1 .. 2 bar)
    br.js("() => window.__show(e => window.__in(e, ['pressure_needle_d']))")
    im, (nx, ny) = crop_alpha(br.shot())
    im.save(out / 'turbo_needle.png', optimize=True)
    tx, ty, th, fs = text_box(br, 'pressureText', '0')
    art['turbo'] = {'size': round(size, 2), 'over': [x, y], 'needle': [nx - c, ny - c], 'min': -1, 'max': 2,
                    'band': {'r0': round(r0, 2), 'r1': round(r1, 2), 'deg': 5.0, 'step': 4.0, 'pivot': [px, py], 'start': 225, 'sweep': 270},
                    'value': {'x': round(tx, 2), 'y': round(ty, 2), 'h': round(th, 2), 'font': round(fs, 2)}}


def render_damage(br, ui, out, art):
    svg = (ui / 'modules/apps/DamageAppVehicleSimple/damage_car.svg').read_text()
    w, h = 300 * DAMAGE_S, 527 * DAMAGE_S
    br.html(f'<div style="width:{w}px;height:{h}px">' + svg + '</div>', w, h)
    br.js(f"() => {{ const s = document.querySelector('svg'); s.setAttribute('width', {w}); s.setAttribute('height', {h}); }}")
    br.js(LEAVES_JS)
    br.js("() => { document.getElementById('carGroup').style.opacity = 1; document.getElementById('dmgContainer').style.opacity = 1; }")
    art['damage'] = {'w': round(w, 2), 'h': round(h, 2), 'parts': {}}
    br.js("() => window.__show(e => !window.__in(e, ['dmgContainer']))")
    br.shot().save(out / 'dmg_base.png', optimize=True)
    for part in DAMAGE_PARTS:
        br.js(f"() => {{ const p = document.getElementById('{part}'); window.__saveFill = window.__saveFill || {{}};"
              f" window.__saveFill['{part}'] = [p.style.fill, p.style.stroke]; p.style.fill = '#ffffff'; p.style.fillOpacity = 1; p.style.stroke = 'none';"
              f" window.__show(e => window.__in(e, ['{part}'])); }}")
        im, (x, y) = crop_alpha(br.shot(), pad=1)
        im.save(out / f'dmg_{part}.png', optimize=True)
        art['damage']['parts'][part] = [x, y]
        br.js(f"() => {{ const p = document.getElementById('{part}'); p.style.fill = 'none'; p.style.stroke = ''; }}")
    br.js("() => window.__show(e => window.__in(e, ['dmgContainer']) && e.id != 'dmgText' && !e.closest('#dmgText'))")
    im, (x, y) = crop_alpha(br.shot(), pad=0)
    im.save(out / 'dmg_label.png', optimize=True)
    box = br.js("() => { const r = document.getElementById('dmgBox').getBoundingClientRect(); return [r.x, r.y, r.width, r.height]; }")
    art['damage']['label'] = {'at': [x, y], 'box': [round(v, 2) for v in box], 'font': round(18.66665649 * DAMAGE_S, 2)}


def render_nav(br, ui, out, art):
    marker = (ui / 'modules/apps/Navigation/vehicleMarker.svg').read_text()
    s = 16 * K  # the marker's square (reference: 16 px)
    br.html(f'<div style="width:{s}px;height:{s}px">' + marker + '</div>', s, s)
    br.js(f"() => {{ const v = document.querySelector('svg'); v.setAttribute('width', {s}); v.setAttribute('height', {s}); }}")
    br.shot().crop((0, 0, int(math.ceil(s)), int(math.ceil(s)))).save(out / 'nav_marker.png', optimize=True)
    n = 40 * 0.725 * K  # the north pointer's 40 px box (reference circle radius 7.25 px of 10)
    north = (f'<svg width="{n}" height="{n}" viewBox="0 0 40 40" xmlns="http://www.w3.org/2000/svg">'
             '<circle cx="20" cy="20" r="10" stroke="#FFF" stroke-width="1.5" fill="#282828"/>'
             '<text x="20" y="25" font-size="14" font-family="sans-serif" text-anchor="middle" fill="#fff">N</text></svg>')
    svg_png(br, north, n, n).save(out / 'nav_north.png', optimize=True)
    d = 9 * K
    dot = (f'<svg width="{d}" height="{d}" viewBox="0 0 26 26" xmlns="http://www.w3.org/2000/svg">'
           '<circle cx="13" cy="13" r="10" stroke="#FFFFFF" stroke-width="3" fill="#A3D39C"/></svg>')
    svg_png(br, dot, d, d).save(out / 'nav_car.png', optimize=True)
    art['nav'] = {'marker': round(s, 2), 'north': round(n, 2), 'car': round(d, 2)}


def render_dash(br, ui, out, art):
    svg = (ui / 'modules/apps/SimpleDash/simple-dash.svg').read_text()
    vb = svg.split('viewBox="', 1)[1].split('"', 1)[0].split()
    vw, vh = float(vb[2]), float(vb[3])
    w, h = vw * DASH_S, vh * DASH_S
    br.html(f'<div style="width:{w}px;height:{h}px">' + svg + '</div>', w, h)
    br.js(f"() => {{ const s = document.querySelector('svg'); s.setAttribute('width', {w}); s.setAttribute('height', {h}); }}")
    br.js(LEAVES_JS)
    white, green, orange = 'rgba(255, 255, 255, 0.9)', 'rgba(0, 255, 0, 0.6)', '#FF8000'
    states = {
        'fuel': (['fuel'], "fuel.style.fill = '%s'" % white),
        'fuelbar': (['fuelbar', 'fuelbar_border'], "fuelbar.style.fill = 'rgba(0,0,128,0.7)'"),
        'fuelbar_low': (['fuelbar', 'fuelbar_border'], "fuelbar.style.fill = '%s'" % orange),
        'brake': (['hbrake_outer', 'hbrake_inner'], f"hbrake_outer.style.stroke = '{white}'; hbrake_inner.style.fill = '{white}'"),
        'brake_on': (['hbrake_outer', 'hbrake_inner'], f"hbrake_outer.style.stroke = '{orange}'; hbrake_inner.style.fill = '{orange}'"),
        'left': (['blink_left'], f"blink_left.style.fill = '{white}'"),
        'left_on': (['blink_left'], f"blink_left.style.fill = '{green}'"),
        'right': (['blink_right'], f"blink_right.style.fill = '{white}'"),
        'right_on': (['blink_right'], f"blink_right.style.fill = '{green}'"),
        'abs': (['abs_outer', 'abs_inner'], f"abs_outer.style.stroke = '{white}'; abs_inner.style.fill = '{white}'"),
        'abs_on': (['abs_outer', 'abs_inner'], f"abs_outer.style.stroke = '{orange}'; abs_inner.style.fill = '{orange}'"),
        'lights': (['lights'], f"lights.style.fill = '{white}'"),
        'lights_on': (['lights'], f"lights.style.fill = '{green}'"),
        'lights_high': (['lights'], "lights.style.fill = '#00f'"),
    }
    art['dash'] = {}
    for name, (ids, paint) in states.items():
        decl = ''.join(f"const {i} = document.getElementById('{i}');" for i in ids)
        br.js("() => {" + decl + paint + "; window.__show(e => window.__in(e, " + repr(ids).replace("'", '"') + ")); }")
        im, (x, y) = crop_alpha(br.shot(), pad=1)
        im.save(out / f'dash_{name}.png', optimize=True)
        art['dash'][name] = [x, y, im.width, im.height]


# ------------------------------------------------------------------------------- the game's own buttons
WHITE = '#e9e9e9'


def svg(w, h, body, vb=None):
    """An SVG document drawn in reference pixels (vb: its viewBox), output at w x h reference px x K."""
    vb = vb or (0, 0, w, h)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w * K}" height="{h * K}" viewBox="{vb[0]} {vb[1]} {vb[2]} {vb[3]}">'
            + body + '</svg>')


def round_button(r_out, r_in, ring='rgba(74,74,72,0.82)', disc='rgba(24,24,24,0.9)', inner=''):
    """A dark disc in a grey ring, in reference px, centred; `inner` is SVG drawn around (0, 0)."""
    s = 2 * r_out + 2
    ring_r = (r_out + r_in) / 2
    body = (f'<circle cx="0" cy="0" r="{ring_r}" fill="none" stroke="{ring}" stroke-width="{r_out - r_in}"/>'
            f'<circle cx="0" cy="0" r="{r_in + 0.25}" fill="{disc}"/>' + inner)
    return svg(s, s, body, (-s / 2, -s / 2, s, s)), s * K


def chevron(left):
    pts = '7,-24 -17,0 7,24' if left else '-7,-24 17,0 -7,24'
    return f'<polyline points="{pts}" fill="none" stroke="{WHITE}" stroke-width="12.7" stroke-linecap="round" stroke-linejoin="round"/>'


ROTOR = ('<circle r="25" fill="#d4d4d4"/>'
         '<path d="M 4.5 -27.5 A 27.5 27.5 0 0 1 27.4 2.5" fill="none" stroke="#161616" stroke-width="11" stroke-linecap="round"/>'
         '<path d="M 4.5 -27.5 A 27.5 27.5 0 0 1 27.4 2.5" fill="none" stroke="#d4d4d4" stroke-width="7" stroke-linecap="round"/>'
         '<circle r="11.5" fill="#1b1b1b"/><circle r="8.6" fill="#d4d4d4"/><circle r="3.1" fill="#1b1b1b"/>'
         + ''.join(f'<circle cx="{5.6 * math.sin(math.radians(a)):.2f}" cy="{-5.6 * math.cos(math.radians(a)):.2f}" r="1.35" fill="#1b1b1b"/>'
                   for a in range(0, 360, 72)))
HORN = ('<g fill="none" stroke="#d6d6d6" stroke-linecap="round" stroke-linejoin="round">'
        '<path d="M -16.5 -9.5 C -14 -4 -14 4 -16.5 9.5" stroke-width="3"/>'
        '<path d="M -15.2 -6.8 L -6 -2.2 L 13.5 -2.2" stroke-width="2.6"/>'
        '<path d="M -15.2 6.8 L -6 2.2" stroke-width="2.6"/>'
        '<ellipse cx="6.5" cy="3.6" rx="10.6" ry="5.2" stroke-width="2.8"/>'
        '<path d="M -6 2.2 L -3.6 2.2" stroke-width="2.6"/></g>')
HEADLIGHT = ('<g fill="none" stroke="#e6e6e6" stroke-linecap="butt">'
             + ''.join(f'<line x1="-17.3" y1="{y}" x2="-2.7" y2="{y}" stroke-width="2.4"/>' for y in (-9.4, -4.7, 0, 4.7, 9.4))
             + '<path d="M 0.2 -11.4 L 5.5 -11.4 C 13.2 -11.4 17.6 -6.2 17.6 0 C 17.6 6.2 13.2 11.4 5.5 11.4 L 0.2 11.4 Z" stroke-width="2.8" stroke-linejoin="round"/></g>')
VIEWFINDER = ('<g fill="none" stroke="#e6e6e6" stroke-width="3.1" stroke-linecap="butt" stroke-linejoin="miter">'
              '<path d="M -14.4 -5.2 L -14.4 -14.4 L -5.2 -14.4"/><path d="M 5.2 -14.4 L 14.4 -14.4 L 14.4 -5.2"/>'
              '<path d="M 14.4 5.2 L 14.4 14.4 L 5.2 14.4"/><path d="M -5.2 14.4 L -14.4 14.4 L -14.4 5.2"/>'
              '<circle r="6.4"/></g>')
PLUS = f'<g stroke="#bdbdbd" stroke-width="3.8" stroke-linecap="butt"><line x1="-10.5" y1="0" x2="10.5" y2="0"/><line x1="0" y1="-10.5" x2="0" y2="10.5"/></g>'
MINUS = f'<line x1="-10" y1="0" x2="10" y2="0" stroke="#bdbdbd" stroke-width="3.8"/>'
ENGINE = ('<rect x="-7.4" y="-18.6" width="14.8" height="5.6" rx="1.4" fill="#e17a24"/>'
          '<text x="0" y="-6.2" font-family="Open Sans" font-weight="600" font-size="4.6" fill="#bdbdbd" text-anchor="middle" letter-spacing="0.15">ENGINE</text>'
          '<text x="0" y="3.6" font-family="Open Sans" font-weight="700" font-size="9.6" fill="#f2f2f2" text-anchor="middle">START</text>'
          '<text x="0" y="14.2" font-family="Open Sans" font-weight="700" font-size="9.6" fill="#f2f2f2" text-anchor="middle">STOP</text>')


def pedal(gas, held):
    fill = 'rgba(30,30,30,0.9)' if not held else 'rgba(58,58,58,0.94)'
    edge = 'rgba(120,120,120,0.75)' if not held else 'rgba(220,220,220,0.95)'
    bar = 'rgba(78,78,78,0.95)' if not held else 'rgba(190,190,190,0.98)'
    if not gas:
        w, h = 80, 121
        shape = f'<rect x="0.75" y="0.75" width="{w - 1.5}" height="{h - 1.5}" rx="8" fill="{fill}" stroke="{edge}" stroke-width="1.5"/>'
        bars = ''.join(f'<rect x="12" y="{y - 4}" width="56" height="8" rx="4" fill="{bar}"/>' for y in (17.4, 39.4, 60.9, 82.8, 104.6))
    else:
        w, h = 86, 159
        shape = (f'<path d="M 0.75 66 L 24.5 6.5 Q 26.6 0.75 32.6 0.75 L 77.2 0.75 Q 85.25 0.75 85.25 8.8 L 85.25 150.2 '
                 f'Q 85.25 158.25 77.2 158.25 L 8.8 158.25 Q 0.75 158.25 0.75 150.2 Z" fill="{fill}" stroke="{edge}" stroke-width="1.5"/>')
        rows = ((25, 35), (47.3, 25.7), (69.3, 18.3), (91, 12.7), (112.7, 12.7), (135, 12.7))
        bars = ''.join(f'<rect x="{x0}" y="{y - 4}" width="{74 - x0}" height="8" rx="4" fill="{bar}"/>' for y, x0 in rows)
    return svg(w, h, shape + bars), (w * K, h * K)


LEFT_ICONS = {  # the row of tools left of centre: reset, photo, road, repair (reference px about each centre)
    # the reference's arrows: arcs 4.4 wide at 14.9, each ending in a head pointing on round (down at the
    # right, up at the left) that stands out past the ring
    'reset': (36, 36, '<g fill="none" stroke="#c4c4c4" stroke-width="4.4" stroke-linecap="butt">'
                      '<path d="M -13.16 -7 A 14.9 14.9 0 0 1 12.2 -8.55"/><path d="M 13.16 7 A 14.9 14.9 0 0 1 -12.2 8.55"/></g>'
                      '<path d="M 6 -6 L 16 -12 L 16.5 0.5 Z" fill="#c4c4c4"/><path d="M -6 6 L -16 12 L -16.5 -0.5 Z" fill="#c4c4c4"/>'),
    'photo': (34, 28, '<path d="M -16 -6.8 Q -16 -9.6 -13.2 -9.6 L -6.6 -9.6 L -3.8 -13.4 L 3.8 -13.4 L 6.6 -9.6 L 13.2 -9.6 '
                      'Q 16 -9.6 16 -6.8 L 16 10.2 Q 16 13 13.2 13 L -13.2 13 Q -16 13 -16 10.2 Z" fill="#c4c4c4"/>'
                      '<circle cx="0" cy="1.6" r="8.2" fill="#2a2a2a"/><circle cx="0" cy="1.6" r="5.6" fill="#c4c4c4"/>'
                      '<circle cx="10.6" cy="-5.2" r="1.6" fill="#2a2a2a"/>'),
    'road': (38, 30, '<path d="M -6.8 -13.8 L 6.8 -13.8 L 18 13.8 L -18 13.8 Z" fill="#c4c4c4"/>'
                     + ''.join(f'<rect x="-2.6" y="{y}" width="5.2" height="5" fill="#2b2b2b"/>' for y in (-11.2, -3.6, 4.2))),
    'tools': (36, 34, '<g fill="none" stroke="#c4c4c4" stroke-width="2.4" stroke-linejoin="round" stroke-linecap="round">'
                      '<path d="M -11.6 -13.6 A 6.4 6.4 0 1 0 -4.6 -6.6 L 13.8 11.8 L 11.8 13.8 L -6.6 -4.6 A 6.4 6.4 0 0 1 -13.6 -11.6 L -9.6 -7.6 L -7.6 -9.6 Z"/>'
                      '<path d="M 15.6 -15.6 L 11.6 -14.2 L -5.2 2.6 L -2.6 5.2 L 14.2 -11.6 Z"/>'
                      '<path d="M -5.2 2.6 L -13.4 10.8 Q -15.4 12.8 -13.4 14.8 Q -11.4 16.8 -9.4 14.8 L -2.6 5.2"/></g>'),
}
HAZARD = ('<g fill="none" stroke="rgba(255,255,255,0.9)" stroke-linejoin="round">'
          '<path d="M 0 -17.6 L 19.4 16.6 L -19.4 16.6 Z" stroke-width="3.1"/>'
          '<path d="M 0 -6.4 L 9.4 10.4 L -9.4 10.4 Z" stroke-width="2.6"/></g>')
FOG = ('<g fill="none" stroke="rgba(255,255,255,0.9)" stroke-linecap="round" stroke-linejoin="round">'
       '<path d="M 5.4 -13.4 L 7.8 -13.4 C 16.8 -13.4 21.6 -7.4 21.6 0 C 21.6 7.4 16.8 13.4 7.8 13.4 L 5.4 13.4 Z" stroke-width="3"/>'
       + ''.join(f'<line x1="-21.4" y1="{y + 6.2}" x2="-4.6" y2="{y}" stroke-width="2.6"/>' for y in (-8.6, -0.6, 7.4))
       + '<path d="M -12.8 -15.8 C -9.4 -11.4 -16.2 -5.6 -12.8 -1.2 C -9.4 3.2 -16.2 9 -12.8 13.4" stroke-width="2.2"/></g>')
DOOR = ('<rect x="-9.75" y="-9" width="19.5" height="18" rx="1.2" fill="rgba(8,8,8,0.92)"/>'
        '<rect x="-6.4" y="-6.2" width="12.8" height="12.4" fill="#ff8a1f"/>'
        '<path d="M -1.4 -6.2 L 3.6 -6.2 L 3.6 6.2 L -1.4 6.2 L -1.4 -2.4 L -3.4 -2.4 L -3.4 -4.4 L -1.4 -6.2 Z" fill="#141414"/>')


def render_buttons(br, out, art):
    b = {}

    def save(name, svg_text, wh):
        svg_png(br, svg_text, wh[0], wh[1]).save(out / f'{name}.png', optimize=True)
        b[name] = [round(wh[0], 2), round(wh[1], 2)]

    for side in ('left', 'right'):
        s, px = round_button(51.5, 43.5, ring='rgba(70,70,70,0.78)', disc='rgba(22,22,22,0.94)', inner=chevron(side == 'left'))
        save(f'steer_{side}', s, (px, px))
    for name, (ro, ri, inner, ring) in {
            'btn_handbrake': (35.5, 30.8, ROTOR, 'rgba(76,76,74,0.82)'),
            'btn_horn': (25.0, 22.4, HORN, 'rgba(92,90,88,0.8)'),
            'btn_lights': (24.0, 20.8, HEADLIGHT, 'rgba(70,68,66,0.82)'),
            'btn_camera': (25.5, 22.8, VIEWFINDER, 'rgba(60,60,60,0.7)'),
            'btn_engine': (32.5, 28.3, ENGINE, 'rgba(62,62,58,0.85)'),
            'btn_plus': (17.2, 17.0, PLUS, 'rgba(0,0,0,0)'),
            'btn_minus': (17.0, 16.8, MINUS, 'rgba(0,0,0,0)')}.items():
        disc = 'rgba(32,32,30,0.86)' if name in ('btn_plus', 'btn_minus') else 'rgba(22,22,22,0.9)'
        s, px = round_button(ro, ri, ring=ring, disc=disc, inner=inner)
        save(name, s, (px, px))
    s, px = round_button(51.5, 43.5, ring='rgba(0,0,0,0)', disc='rgba(255,255,255,1)')
    save('btn_glow', s, (px, px))  # the pressed look, tinted and scaled to the button
    for gas in (False, True):
        for held in (False, True):
            s, wh = pedal(gas, held)
            save(f"pedal_{'gas' if gas else 'brake'}{'_on' if held else ''}", s, wh)
    for name, (w, h, body) in LEFT_ICONS.items():
        save(f'tool_{name}', svg(w, h, body, (-w / 2, -h / 2, w, h)), (w * K, h * K))
    save('dash_hazard', svg(44, 40, HAZARD, (-22, -20, 44, 40)), (44 * K, 40 * K))
    save('dash_hazard_on', svg(44, 40, HAZARD.replace('rgba(255,255,255,0.9)', 'rgba(255,40,30,0.95)'), (-22, -20, 44, 40)), (44 * K, 40 * K))
    save('dash_fog', svg(48, 34, FOG, (-24, -17, 48, 34)), (48 * K, 34 * K))
    save('exit_door', svg(19.5, 18, DOOR, (-9.75, -9, 19.5, 18)), (19.5 * K, 18 * K))
    art['buttons'] = b


# ----------------------------------------------------------------------------------------------- main
def lua_value(v, ind=''):
    if isinstance(v, dict):
        items = []
        for k, x in v.items():
            key = f'[{k}]' if isinstance(k, int) else (k if str(k).isidentifier() else f'["{k}"]')
            items.append(f'{ind}\t{key} = {lua_value(x, ind + chr(9))}')
        return '{\n' + ',\n'.join(items) + '\n' + ind + '}'
    if isinstance(v, (list, tuple)):
        return '{' + ', '.join(lua_value(x, ind) for x in v) + '}'
    if isinstance(v, bool):
        return 'true' if v else 'false'
    if isinstance(v, float):
        return f'{v:.3f}'.rstrip('0').rstrip('.') if abs(v) < 1e6 else str(v)
    return str(v)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--beam-ui', required=True, type=Path, help="BeamNG's gamedata/ui folder")
    ap.add_argument('--chrome', help='a Chrome/Chromium binary (default: playwright\'s)')
    ap.add_argument('--assets', type=Path, default=Path(__file__).resolve().parent.parent / 'assets')
    a = ap.parse_args()
    out = a.assets / 'ui/fp/drive'
    if out.exists():
        for f in out.glob('*.png'):
            f.unlink()
    out.mkdir(parents=True, exist_ok=True)
    art = {}
    br = Browser(a.chrome)
    try:
        render_tacho(br, a.beam_ui, out, art)
        render_turbo(br, a.beam_ui, out, art)
        render_damage(br, a.beam_ui, out, art)
        render_nav(br, a.beam_ui, out, art)
        render_dash(br, a.beam_ui, out, art)
        render_buttons(br, out, art)
    finally:
        br.close()
    common = a.beam_ui / 'common'
    art['size'] = {f.stem: [Image.open(f).width, Image.open(f).height] for f in sorted(out.glob('*.png'))}
    shutil.copy(a.beam_ui / 'LICENSE', out / 'BEAMNG-UI-LICENSE.txt')
    for f in ('SquadaOne-Regular.ttf', 'SquadaOne-LICENSE.txt', 'Roboto-Regular.ttf', 'Roboto-LICENSE.txt'):
        shutil.copy(common / f, out / f)
    (a.assets / 'ui/drivehud_art.lua').write_text(
        '-- Generated by tools/make_drive_hud.py: the driving HUD artwork\'s geometry (UI units). Do not edit.\n'
        'DRIVE_ART = ' + lua_value(art) + '\n')
    print('wrote', len(list(out.glob('*.png'))), 'images and', a.assets / 'ui/drivehud_art.lua')


if __name__ == '__main__':
    main()
