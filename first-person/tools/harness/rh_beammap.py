"""A BeamNG map (Grid Map, tools/beam_level.py) in the real x86_64 engine through the shim: the map mod's
own near-empty scene as the level, its map/level.bmap loaded by native/bmap_glue.h ("bmap load", as
the game does when the mod's level starts), drawn into the engine's G-buffer with BeamNG's detail
levels and the draw distance, and solid: the player stands on its terrain and on a structure, a
soft-body car spawned on it settles, drives and stays on top; then the mesh renderer (Graphics VeryLow)
draws it forward; Pause > Map is played with a finger; and the player's way in: the installed mod
announced as the menu does (FpModWeather), its level loaded by the engine, the map with it. Frames go
to <out-dir>/*/ as PPM (and PNG when Pillow is there).
  rh_beammap.py <render_run> <shim.so> <assets> <assets at Graphics VeryLow> <out-dir> <mod folder> [car.sbc]
<mod folder>: beam_level.py --mod output (mod.json, map/scene.bin, map/level.bmap); BeamNG's data is not
in git, so without it the test is skipped."""
import json
import os
import re
import shutil
import subprocess
import sys

render_run, shim, assets, assets_mesh, out = sys.argv[1:6]
modfolder = sys.argv[6] if len(sys.argv) > 6 else ''
car = sys.argv[7] if len(sys.argv) > 7 and sys.argv[7] else ''
if not modfolder or not os.path.exists(os.path.join(modfolder, 'map', 'level.bmap')):
    print('BeamNG map: no converted map mod given (BMAP_MOD=...), skipped')
    sys.exit(0)
rr, shim, out = os.path.abspath(render_run), os.path.abspath(shim), os.path.abspath(out)
assets, assets_mesh, modfolder = os.path.abspath(assets), os.path.abspath(assets_mesh), os.path.abspath(modfolder)
mesh = os.path.join(modfolder, 'map', 'level.bmap')
os.makedirs(out, exist_ok=True)
files = '/data/data/' + rr + '/files'
shutil.rmtree(files + '/softbody', ignore_errors=True)
os.makedirs(files + '/softbody')
if os.path.exists(files + '/sb_camera.txt'):  # v94: the chase camera, not the view a run before left (rh_inside's)
    os.remove(files + '/sb_camera.txt')
carname = ''
if car:
    carname = os.path.splitext(os.path.basename(car))[0]
    shutil.copy(car, os.path.join(files, 'softbody', carname + '.sbc'))


def level_assets(src, tag):
    """The harness assets (linked) with the map mod's scene as level 'beammap'."""
    d = os.path.join(out, 'assets-' + tag)
    shutil.rmtree(d, ignore_errors=True)
    for root, dirs, fs in os.walk(src):
        rel = os.path.relpath(root, src)
        os.makedirs(os.path.join(d, rel), exist_ok=True)
        for f in fs:
            os.symlink(os.path.realpath(os.path.join(root, f)), os.path.join(d, rel, f))
    shutil.copy(os.path.join(modfolder, 'map', 'scene.bin'), os.path.join(d, 'bin', 'beammap.bin'))
    return d


def run(tag, adir, lines, frames=700, touch=()):
    d = os.path.join(out, tag)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    if os.path.exists(files + '/bmap_view.txt'):
        os.remove(files + '/bmap_view.txt')  # Pause > Map's saved setting: each run starts at 1 km, detail 1
    shutil.copy(os.path.join(adir, 'options.xml'), d)
    open(os.path.join(d, 'mod.txt'), 'w').write('\n'.join(lines) + '\n')
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_DT='0.0333', RH_MOD_SCRIPT=os.path.join(d, 'mod.txt'))
    if touch:
        open(os.path.join(d, 'touch.txt'), 'w').write(''.join('%d %s\n' % t for t in touch))
        env['RH_TOUCH'] = os.path.join(d, 'touch.txt')
    with open(os.path.join(d, 'run.log'), 'w') as lf:
        rc = subprocess.run([rr, shim, adir, d, str(frames), '640', '360', 'mission:beammap', ''], env=env, cwd=d,
                            stdout=lf, stderr=subprocess.STDOUT, timeout=3600).returncode
    log = open(os.path.join(d, 'run.log'), errors='replace').read()
    try:
        from PIL import Image
        for p in re.findall(r'render_run: saved (\S+)', log):
            if os.path.exists(p):
                Image.open(p).save(os.path.splitext(p)[0] + '.png')
    except ImportError:
        pass
    return rc, log


fails = 0


def check(ok, what):
    global fails
    print('%-100s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(log, frame, start):
    for line in log.splitlines():
        if line.startswith('mod +%d: %s' % (frame, start)):
            return line.split(' -> ', 1)[1] if ' -> ' in line else ''
    return ''


def nums(s, key, n):
    m = re.search(key + ' ' + ' '.join([r'([-\d.]+)'] * n), s)
    return [float(v) for v in m.groups()] if m else None


def stat(log, frame):
    s = mod(log, frame, 'bmap stat')
    m = re.search(r'map (\S+) gen (\d+) inst (\d+) tris (\d+) draws (\d+) chunks (\d+) tertris (\d+) upload ([\d.]+) dist ([\d.]+) detail ([\d.]+) gpu (\d) err (.*)', s)
    if not m:
        return None
    g = m.groups()
    return dict(map=g[0], gen=int(g[1]), inst=int(g[2]), tris=int(g[3]), draws=int(g[4]), chunks=int(g[5]), tertris=int(g[6]), upload=float(g[7]),
                dist=float(g[8]), detail=float(g[9]), gpu=int(g[10]), err=g[11])


def carstat(log, frame):
    s = mod(log, frame, 'sb stat 0')
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) heading ([-\d.]+) speed ([-\d.]+) km/h', s)
    return [float(v) for v in m.groups()] if m else None


# The scene's spawn is Grid Map's default (beam_level.py write_mod): the player starts on its ground.
spawn_lines = [
    '+2 bmap load ' + mesh,
    '+3 bmap spawn',
    '+4 bmap ground -19.13 122.98',
    '+5 sky view 180 -3',                  # level, towards the middle of the map (the camera starts looking down)
    '+40 bmap stat', '+40 player',
    '+41 shot',
    '+60 player',
    '+61 bmap view 250 1', '+64 bmap stat', '+65 shot',
    '+66 bmap view 1000 1', '+69 bmap stat',
    '+70 bmap view 1000 0.5', '+73 bmap stat',
    '+74 bmap view 1000 1',
    '+75 tp 6.05 8 -640.76',      # Grid Map's spawn_oval, on a structure 6 m up
    '+120 player', '+121 shot',
    '+122 tp -19.13 1 122.98',
    '+123 bmap ray -19.13 3 122.98 0 -1 0 10',
    '+124 sky view 180 -12',
]
if carname:
    spawn_lines += [
        '+130 sb spawn %s' % carname,          # in front of the player, on the map (the spawn's ground search)
        '+200 sb stat 0', '+200 bmap ground 0 0', '+201 shot',
        '+202 sb drive 1 0 0',
        '+290 sb stat 0', '+291 shot',
        '+292 sb drive 0 0 1',
        '+330 sb stat 0',
    ]
end = 340 if carname else 130
rc, log = run('deferred', level_assets(assets, 'fp'), spawn_lines + ['+%d end' % end])
check(rc == 0 and 'mod: level running' in log, 'deferred: the map mod\'s scene runs as a level (rc %d)' % rc)
check(mod(log, 2, 'bmap load').startswith('loaded'), 'the map loads: %s' % mod(log, 2, 'bmap load')[:80])
s0 = stat(log, 40)
check(s0 is not None and s0['gpu'] == 1 and s0['inst'] > 0 and s0['chunks'] > 0 and s0['err'] == '-',
      'drawn into the G-buffer: %s' % (s0 and '%d instances, %d triangles, %d draws, %d terrain chunks, uploaded in %.0f ms' % (
          s0['inst'], s0['tris'], s0['draws'], s0['chunks'], s0['upload'])))
p40, p60 = nums(mod(log, 40, 'player'), 'feet', 3), nums(mod(log, 60, 'player'), 'feet', 3)
ground = mod(log, 4, 'bmap ground')
check(p40 is not None and p60 is not None and abs(p40[1] - p60[1]) < 0.05 and ground != 'none' and abs(p60[1] - float(ground)) < 0.3,
      'the player stands on the terrain: feet %s, then %s, ground %s' % (p40 and '%.2f' % p40[1], p60 and '%.2f' % p60[1], ground))
s250, s1000, shalf = stat(log, 64), stat(log, 69), stat(log, 73)
check(s250 and s1000 and s250['inst'] < s1000['inst'], 'a 250 m draw distance draws fewer instances: %s < %s' % (s250 and s250['inst'], s1000 and s1000['inst']))
check(shalf and s1000 and shalf['tertris'] < s1000['tertris'], 'detail 0.5 draws coarser terrain: %s < %s triangles' % (
    shalf and shalf['tertris'], s1000 and s1000['tertris']))
p120 = nums(mod(log, 120, 'player'), 'feet', 3)
check(p120 is not None and p120[1] > 5.0, 'on the structure at spawn_oval the player stands 5+ m up: feet %s' % (p120 and '%.2f' % p120[1]))
r = mod(log, 123, 'bmap ray')
check(r and float(r) < 4.0, 'a ray down from 3 m meets the ground: %s m' % r)
if carname:
    c200, c290, c330 = carstat(log, 200), carstat(log, 290), carstat(log, 330)
    g0 = mod(log, 200, 'bmap ground')
    check('queued' in mod(log, 130, 'sb spawn'), 'the soft-body car spawns on the map: %s' % mod(log, 130, 'sb spawn')[:70])
    check(c200 is not None and c200[1] > -2 and c200[1] < 3, 'it settles on the map: at %s' % (c200 and '%.2f %.2f %.2f' % tuple(c200[:3])))
    dr = re.search(r'drawn (\d+) tris (\d+)', mod(log, 200, 'sb stat 0'))
    check(dr and int(dr.group(1)) >= 1 and int(dr.group(2)) > 0, 'it is drawn with the map: %s' % (dr and dr.group(0)))
    moved = c200 and c290 and ((c290[0] - c200[0]) ** 2 + (c290[2] - c200[2]) ** 2) ** 0.5
    check(moved and moved > 5 and abs(c290[1] - c200[1]) < 1.5, 'it drives on the map: %s m in 3 s at %s km/h, height %s' % (
        moved and '%.1f' % moved, c290 and '%.0f' % c290[4], c290 and '%.2f' % c290[1]))
    check(c330 is not None and abs(c330[4]) < abs(c290[4]), 'it brakes on the map: %s km/h' % (c330 and '%.0f' % c330[4]))
shots = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
check(len(shots) >= 3, 'deferred: %d frames saved' % len(shots))

# the mesh renderer (Graphics VeryLow): drawn forward before the particles
rc, log = run('veryLow', level_assets(assets_mesh, 'q0'), ['+2 bmap load ' + mesh, '+5 sky view 180 -3', '+40 bmap stat', '+40 player', '+41 shot', '+60 player', '+61 end'])
s = stat(log, 40)
check(rc == 0 and s is not None and s['inst'] > 0 and s['gpu'] == 1, 'VeryLow: drawn forward: %s' % (s and '%d instances, %d draws' % (s['inst'], s['draws'])))
q40, q60 = nums(mod(log, 40, 'player'), 'feet', 3), nums(mod(log, 60, 'player'), 'feet', 3)
check(q40 is not None and q60 is not None and abs(q40[1] - q60[1]) < 0.05, 'VeryLow: the player stands still on the map')

# Pause > Map (assets/ui/bmapview.lua) with a finger; 640x360 is the UI's 1920x1080 at 1/3. The pause
# menu (Continue, Options, Spawn, Sky, Map, Main menu): Map centred at (960, 610.5). The panel: the
# distance pills from x 70, 167.5 wide and 177.5 apart, at y 394..442 (250 m the first); the detail
# pills 226.7 wide and 236.7 apart at y 490..538 (High the third); Back centred at (420, 584).
def ui(x, y):
    return '%.2f %.2f' % (x / 3, y / 3)


touch = [(50, 'pause'), (70, 'down ' + ui(960, 610.5)), (73, 'up'),
         (90, 'down ' + ui(70 + 83.75, 418)), (93, 'up'),
         (105, 'down ' + ui(70 + 2 * 236.67 + 113.3, 514)), (108, 'up'),
         (125, 'down ' + ui(420, 584)), (128, 'up'), (140, 'cmd game.unpause')]
rc, log = run('panel', level_assets(assets, 'fp'), ['+2 bmap load ' + mesh, '+5 sky view 180 -3', '+66 shot', '+75 bmap stat', '+80 shot',
                                                    '+95 bmap stat', '+110 bmap stat', '+111 shot', '+130 shot', '+150 bmap stat', '+151 end'],
              touch=touch)
p75, p95, p110, p150 = stat(log, 75), stat(log, 95), stat(log, 110), stat(log, 150)
check(rc == 0 and p75 and p75['dist'] == 1000 and p75['detail'] == 1, 'panel: paused, Map tapped: 1 km, detail 1 (%s)' % (p75 and '%g %g' % (p75['dist'], p75['detail'])))
check(p95 and p95['dist'] == 250 and p95['detail'] == 1, 'the 250 m pill: %s' % (p95 and '%g m, detail %g' % (p95['dist'], p95['detail'])))
check(p110 and p110['dist'] == 250 and p110['detail'] == 2, 'the High pill: %s' % (p110 and '%g m, detail %g' % (p110['dist'], p110['detail'])))
saved = open(files + '/bmap_view.txt').read().split() if os.path.exists(files + '/bmap_view.txt') else []
check(p150 and p150['dist'] == 250 and p150['detail'] == 2 and saved == ['250', '2.00'],
      'Back, then playing on: the setting holds and is saved (%s)' % ' '.join(saved))
shots = [p for p in re.findall(r'render_run: saved (\S+)', log) if os.path.exists(p)]
check(len(shots) == 4, 'panel: %d frames saved (the pause menu, the panel, its choices, the menu again)' % len(shots))

# The player's way in, Play > the map: the mod as the installer leaves it (files/mods/<id>/), the menu
# announcing it (FpModWeather; the harness's "modplay"), the engine loading its level: the map comes
# with it, no "bmap load". A restart keeps it; another map started from the menu drops it.
mid = json.load(open(os.path.join(modfolder, 'mod.json')))['id']
inst = os.path.join(files, 'mods', mid)
shutil.rmtree(inst, ignore_errors=True)
os.makedirs(os.path.join(inst, 'map'))
shutil.copy(os.path.join(modfolder, 'mod.json'), inst)
shutil.copy(mesh, os.path.join(inst, 'map', 'level.bmap'))
installed = os.path.join(inst, 'map', 'level.bmap')
rc, log = run('play', level_assets(assets, 'fp'), ['+2 bmap stat', '+3 modplay ' + mid, '+40 bmap stat', '+40 player', '+41 sky view 180 -3',
                                                   '+60 shot', '+100 bmap stat', '+101 modplay', '+140 bmap stat', '+141 end'],
              touch=[(8, 'cmd game.startmission beammap'), (72, 'cmd game.startmission beammap'), (106, 'cmd game.startmission test')])
q2, q40, q100, q140 = stat(log, 2), stat(log, 40), stat(log, 100), stat(log, 140)
check(rc == 0 and q2 and q2['map'] == 'none', 'play: started without the menu, no map (%s)' % (q2 and q2['map']))
check(mod(log, 3, 'modplay').endswith(installed), 'the menu announces the mod: %s' % mod(log, 3, 'modplay')[-60:])
check(q40 and q40['map'] == installed and q40['inst'] > 0 and q40['err'] == '-',
      'its level loads and the map with it: %s' % (q40 and '%s, %d instances' % (os.path.basename(os.path.dirname(os.path.dirname(q40['map']))), q40['inst'])))
pp = nums(mod(log, 40, 'player'), 'feet', 3)
check(pp is not None and abs(pp[1]) < 0.3, 'the player stands on it at the spawn: feet %s' % (pp and '%.2f' % pp[1]))
check(q100 and q100['map'] == installed and q40 and q100['gen'] == q40['gen'], 'a restart keeps it, not read again (load %s, %s)' % (
    q40 and q40['gen'], q100 and q100['gen']))
check(mod(log, 101, 'modplay').endswith('none') and q140 and q140['map'] == 'none', 'another map from the menu: the BeamNG map is gone (%s)' % (
    q140 and q140['map']))
shutil.rmtree(inst, ignore_errors=True)
print('rh_beammap: %s' % ('all checks passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
