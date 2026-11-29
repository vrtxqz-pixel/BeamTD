"""The KVN drone (a spawn mod) in the real x86_64 engine with the shim: installed as the phone
installs it, placed through the Spawn panel's path, its own kvn.lua run by the script host.
Played with the phone's controls: look at it and tap the HUD's E button (piloting: the script
holds the camera and its own draw() is the HUD), F starts the motors, the stick pushed forward
is W (it climbs straight up), the look drag is the mouse (it tilts), then a hit sets it off
(holes, the body deleted), and after the mod's frozen frame the camera is the player's again.
Its fiber is drawn with DrawLine through the engine's line pass once a frame, and its HUD font is
read from the ZIP (v67). Its blast's smoke is thinned to 256 puffs, and from its frozen camera inside
the blast the particles draw near the overdraw budget (v71).
  rh_mod.py <render_run> <shim.so> <assets> <out-dir> <mod zip> [probe script]
<assets>: rh_assets.py output with our assets over the APK's (our hud.lua draws the buttons)."""
import os
import re
import subprocess
import sys

render_run, shim, assets, out, modzip = sys.argv[1:6]
shim, assets = os.path.abspath(shim), os.path.abspath(assets)
probe = sys.argv[6] if len(sys.argv) > 6 else None
os.makedirs(out, exist_ok=True)
rr = os.path.abspath(render_run)
# the shim's files dir: /data/data/<argv0>/files (appFile reads the process name)
files = '/data/data/' + rr + '/files'
os.makedirs(files, exist_ok=True)
subprocess.run(['rm', '-rf', files + '/spawnmods'])
env = dict(os.environ)
env['EGL_PLATFORM'] = 'surfaceless'
env['RH_FREECAM'] = '1'  # maps start in freecam, as from the phone's menu: first person and its HUD


def run(script_text, n, shots=()):
    path = os.path.join(out, 'script.txt')
    open(path, 'w').write(script_text)
    env['RH_MOD_SCRIPT'] = path
    logpath = os.path.join(out, 'run.log')
    size = os.environ.get('RH_SIZE', '480 270').split()  # window size, e.g. RH_SIZE="960 540" for a closer look
    level = os.environ.get('RH_LEVEL', 'mission:test')  # probe scripts: another level, e.g. mission:<name> for <assets>/bin/<name>.bin
    with open(logpath, 'w') as lf:  # streamed, so a long run can be watched
        # RH_CMDLINE: the engine's command line, e.g. "-memtier 2" (a phone under 4 GB: compressed voxels)
        p = subprocess.run([rr, shim, assets, out, str(n)] + size + [level if probe else 'mission:test', os.environ.get('RH_CMDLINE', '')] + [str(s) for s in shots], env=env, cwd=out,
                           stdout=lf, stderr=subprocess.STDOUT, timeout=1800)
    return p.returncode, open(logpath).read()


if probe:
    script = open(probe).read()
    frames = max(int(l.split()[0]) for l in script.splitlines() if l.strip() and not l.startswith('#')) + 5
    # "#shots <frame> ...": frames saved as frameNNNN.ppm in <out-dir>
    shots = [int(x) for l in script.splitlines() if l.startswith('#shots') for x in l.split()[1:]]
    rc, log = run(script, frames, shots)
    for l in log.splitlines():
        if l.startswith('mod '):
            print(l)
    print('exit', rc)
    sys.exit(0)

# an open spot of the test level: nothing overhead up to 40 m within 2 m of it
spots = ['40 0', '30 -30', '20 20', '-30 -30', '10 10', '0 30', '45 10', '35 5']
rc, log = run(''.join('20 ground %s\n' % p for p in spots), 25)
best = None
for m in re.finditer(r'ground ([-\d.]+) ([-\d.]+) ([-\d.]+) sky ([-\d.]+)', log):
    gx, gy, gz, sky = map(float, m.groups())
    if gy > -900 and sky >= 39.9:
        best = (gx, gy, gz)
        break
if not best:
    print(log[-3000:])
    sys.exit('rh_mod: no open spot')
gx, gy, gz = best
print('spot %.1f %.2f %.1f' % best)
item = 'pelm-fiber-optic-kvn-kamikaze:MOD/kvn.xml'
steps = [
    (30, 'install ' + os.path.abspath(modzip)),
    (32, 'place %s %.2f %.2f %.2f' % (item, gx, gy, gz)),
    (34, 'state'),
    (60, 'lines'),
    (60, 'body fiber'),
    # standing 1.3 m behind it, eyes 1.6 m up, looking at it
    (62, 'look %.2f %.2f %.2f %.2f %.2f %.2f' % (gx, gy + 1.6, gz + 1.3, gx, gy + 0.2, gz)),
    (40, 'overlay'),
    (63, 'tapkey e'), (66, 'keybtns'),
    (70, 'state'), (70, 'reg level.kvn_drone.piloting'), (75, 'overlay'),
    (80, 'tapkey f'),
    (100, 'lines'),
    (230, 'body kvn'),
    (231, 'touch 0 1 0 0'),  # the stick forward
    (291, 'body kvn'), (291, 'state'), (291, 'lines'),
    (292, 'touch 0 1 30 0'),  # and a drag to the right
    (312, 'body kvn'),
    (313, 'touch 0 1 0 0'),
    # a hit: voxels lost -> the mod sets the charge off
    (319, 'near 0 -1000 0 1'),  # "bodies N": the scene's body count before the blast
    (320, 'perf'), (320, 'hole kvn 0.15'),
    (321, 'perf'), (322, 'touch 0 0 0 0'), (322, 'psys'),
    # the smoke's overdraw (screens of quads, mod_particles.h) from the drone's frozen view at the blast, then the player's
    (322, 'pfill'), (322, 'state'), (324, 'pfill'), (326, 'pfill'), (326, 'state'), (330, 'pfill'), (330, 'state'), (340, 'pfill'),
    (340, 'near 0 -1000 0 1'), (340, 'leftover'),
    (480, 'perf'), (480, 'body kvn'), (480, 'state'), (480, 'leftover'),
    (580, 'state'), (580, 'reg level.kvn_drone.piloting'),
]
# RH_EXTRA="<frame> <command>;...": more probe commands in this run (e.g. "300 fillbudget 0")
steps += [(int(e.split(None, 1)[0]), e.split(None, 1)[1]) for e in os.environ.get('RH_EXTRA', '').split(';') if e.strip()]
steps.sort(key=lambda s: s[0])
text = ''.join('%d %s\n' % s for s in steps)
shots = (40, 75, 280, 350)  # on the ground; piloting starts (how-to-fly hint, PAUSE); flying (the drone's camera and HUD, in the mod's own font); after the blast
rc, log = run(text, 585, shots)
modlines = [l for l in log.splitlines() if l.startswith('mod ')]
for l in modlines:
    print(l)
fails = 0


def check(ok, what):
    global fails
    print('%-78s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def line(frame, start):
    for l in modlines:
        if l.startswith('mod %d: %s' % (frame, start)):
            return l
    return ''


def body(frame):
    m = re.search(r'at ([-\d.]+) ([-\d.]+) ([-\d.]+) v [-\d. ]+ up ([-\d.]+) ([-\d.]+) ([-\d.]+)', line(frame, 'body kvn'))
    return tuple(map(float, m.groups())) if m else None


check(rc == 0, 'the engine ran 585 frames with the drone')
check('placed:' in line(32, 'place'), 'the drone was built and placed (the Spawn panel path)')
check(re.search(r'scripts [12] live 1 .*err \'\'', line(34, 'state')) is not None, 'kvn.lua runs (init without errors)')
check('no live' not in line(60, 'body fiber') and 'body' in line(60, 'body fiber'), 'it spawned its fiber tube (Spawn of MOD/fiber.xml)')
kb = line(66, 'keybtns')
check(all(' %s@' % k in kb for k in 'efu') and not any(' %s@' % k in kb for k in 'wasd'), 'the HUD shows E F U buttons, not W A S D (%s)' % kb[8:])
check(': button' in line(63, 'tapkey e'), 'a tap on E reaches the shim')
check("= '1'" in line(70, 'reg'), 'E while looking at it: piloting')
check('camera 1' in line(70, 'state'), 'the script holds the camera')
m = re.search(r'draws (\d+)', line(291, 'state'))
check(m is not None and int(m.group(1)) > 100, 'its draw() runs in the HUD frame (%s calls)' % (m and m.group(1)))
a, b, c = body(230), body(291), body(312)
check(a is not None and b is not None and b[1] > a[1] + 4.0, 'the stick forward is W: it climbs, drone y %s -> %s' % (a and a[1], b and b[1]))
check(b is not None and b[4] > 0.97, 'it climbs level, as the mod holds it (up y %s)' % (b and b[4]))
check(a is not None and b is not None and abs(b[0] - a[0]) + abs(b[2] - a[2]) < 2.0, 'and straight up (sideways drift < 2 m)')
check(b is not None and c is not None and c[4] < b[4] - 0.03, 'the look drag is the mouse: it tilts (up y %s -> %s)' % (b and b[4], c and c[4]))
m = re.search(r'tick ([\d.]+) ms .* holes (\d+)', line(321, 'perf'))
check(m is not None and int(m.group(2)) > 0, 'a hit sets the charge off (MakeHole calls: %s)' % (m and m.group(2)))
check(m is not None and float(m.group(1)) < 1500, 'the blast frame stays short: holes spread over frames (tick %s ms)' % (m and m.group(1)))
m = re.search(r'queued (\d+)', line(480, 'perf'))
check(m is not None and int(m.group(1)) == 0, 'all queued holes cut by then')
check('no live body' in line(480, 'body kvn'), 'the drone body is deleted')
# v70: the charge's 1 m hole is cut after the tick that deletes the drone (as Teardown splits
# bodies later in the frame): before, the drone's loose pieces stayed as ~400 debris bodies.
# And what broke off it before (the hit that sets it off) goes with its Delete (split_from.h);
# the engine cannot remove a body, so those stay in the count, hidden and asleep.
b0, b1 = (re.search(r'bodies (\d+)', line(f, 'near')) for f in (319, 340))
nb = b0 and b1 and int(b1.group(1)) - int(b0.group(1))
left = [re.search(r'leftover (\d+)', line(f, 'leftover')) for f in (340, 480)]
check(nb is not None and all(left) and all(int(m.group(1)) == 0 for m in left),
      'no drone pieces left behind: %s live of %s new bodies after a blast in the air' % (left[0] and left[0].group(1), nb))
m = re.search(r'psys (\d+) (\d+) (\d+) \d+ \d+ \d+ (\d+) (\d+)', line(322, 'psys'))
# v71: the blast's 650 smoke puffs are thinned to 256 (mod_particles.h kBurstPuffs)
check(m is not None and int(m.group(2)) == 0 and int(m.group(3)) >= 50 and 200 <= int(m.group(4)) <= 256 and int(m.group(5)) >= 300,
      'its particles as the engine\'s own: flames, smoke (no collision, at most 256), embers (systems 1/2/6/7: %s)' % (m and m.group(2, 3, 4, 5),))


def pfill(frame):  # per-system screens, total, drawn, budget
    m = re.search(r'pfill \|((?: [\d.]+){8}) \| total ([\d.]+) drawn ([\d.]+) budget ([\d.]+)', line(frame, 'pfill'))
    return ([float(x) for x in m.group(1).split()], float(m.group(2)), float(m.group(3)), float(m.group(4))) if m else None


# v71: the overdraw budget (particle_par.h) from the mod's frozen camera inside the blast. Its grey
# "No Image" screen hides the view, but the engine still draws every quad (v70: ~330 screens a frame).
# The sparks are exempt; the rest may overshoot by one particle per system (rounding up).
fr = [pfill(f) for f in (322, 324, 326)]
frozen = all('camera 1' in line(f, 'state') for f in (322, 326))
check(frozen and all(fr) and all(p[1] > 2 * p[3] and p[2] - p[0][7] <= p[3] + 1 for p in fr),
      'from its frozen camera in the blast the particles draw near the budget (%s)' %
      ', '.join('%.1f of %.1f screens' % (p[2], p[1]) for p in fr if p))
check('camera 0' in line(580, 'state') and "= '0'" in line(580, 'reg'), 'after the frozen frame the camera is the player\'s again')
foot, flying = line(40, 'overlay'), line(75, 'overlay')
weapon = ('FIRE', 'SWAP', 'JUMP', 'CROUCH')
check(all(w in foot for w in weapon), 'on foot the touch buttons are drawn (%s)' % foot[12:])
check('pilot 1' in flying and not any(w in flying for w in weapon) and flying.split("'")[1].strip() != '',
      'piloting: PAUSE stays, no weapon/jump buttons the drone does not read (%s)' % flying[12:])


def lines_at(frame):
    m = re.search(r'lines queued (\d+) draws (\d+) drawn (\d+) ticks (\d+)', line(frame, 'lines'))
    return tuple(map(int, m.groups())) if m else None


# (that lines show on screen and hide behind walls is rh_lines.py's high-contrast test)
# The fiber starts about frame 59 (when depends on llvmpipe's frame times): judged at 100.
l100, l291 = lines_at(100), lines_at(291)
check(l100 is not None and l100[0] > 0 and l100[1] > 0, 'its fiber reaches the engine\'s line pass (DrawLine: queued, draws, drawn, ticks %s)' % (l100,))
d = l100 and l291 and l291[1] - l100[1]
check(d is not None and 150 <= d <= 193, 'its lines are drawn once a frame (%s draws in 191 frames)' % d)
check('officermans_regular_ru.ttf:1' in line(291, 'lines'), 'the HUD\'s own font is read from the mod ZIP (MOD/fonts/officermans_regular_ru.ttf)')
errs = [l for l in modlines if "err '" in l and "err ''" not in l]
check(not errs, 'no script errors' + (': ' + errs[0] if errs else ''))
sys.exit(1 if fails else 0)
