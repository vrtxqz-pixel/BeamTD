"""The Spawn panel played with a finger as a phone's engine hands it to the menus (render_run
RH_TOUCH): pause, tap Spawn in the pause menu, tap a category, tap an item, tap Spawn. The item
(a generated spawn mod, make_line_mod.py) must spawn and the game resume. v67 picked rows from where
the finger was when it lifted, which phones no longer report: nothing could be picked.
  rh_spawnui.py <render_run> <shim.so> <assets> <out-dir>
<assets>: rh_assets.py output with our assets over the APK's (hud.lua, spawn.lua)."""
import os
import re
import subprocess
import sys

render_run, shim, assets, out = sys.argv[1:5]
shim, assets, out = os.path.abspath(shim), os.path.abspath(assets), os.path.abspath(out)
os.makedirs(out, exist_ok=True)
rr = os.path.abspath(render_run)
files = '/data/data/' + rr + '/files'  # the shim's files dir (appFile reads the process name)
os.makedirs(files, exist_ok=True)
subprocess.run(['rm', '-rf', files + '/spawnmods', files + '/softbody'])  # soft-body cars (rh_softbody.py) add a category
modzip = os.path.join(out, 'line-test.zip')
subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'make_line_mod.py'), modzip], check=True)

# 480x270 window = UI 1920x1080 at 0.25 px a unit. Pause menu: Spawn is the third button (Sky below it), centre
# (960, 540). Panel: columns from x 240 / 728 / 1216, 464 wide; row i centred at 277 + 46 (i-1);
# Spawn button centre (1360, 982). Category rows: Car, Heavy machinery, Test, Truck (the test
# level's cars and the mod's item); with Test picked the Item column holds only Lines.
def px(u):
    return u * 0.25


def tap(frame, ux, uy):
    return ['%d down %.2f %.2f' % (frame, px(ux), px(uy)), '%d up' % (frame + 3)]


touch = ['40 pause'] + tap(60, 960, 540) + tap(80, 850, 277 + 2 * 46) + tap(95, 1340, 277) + tap(110, 1360, 982)
mods = ['30 install ' + modzip, '70 spawnui', '92 spawnui', '107 spawnui', '125 spawnui', '130 state', '140 spawnui']
open(os.path.join(out, 'touch.txt'), 'w').write('\n'.join(touch) + '\n')
open(os.path.join(out, 'mod.txt'), 'w').write('\n'.join(mods) + '\n')
env = dict(os.environ)
env.update(EGL_PLATFORM='surfaceless', RH_FREECAM='1', RH_TOUCH=os.path.join(out, 'touch.txt'), RH_MOD_SCRIPT=os.path.join(out, 'mod.txt'))
with open(os.path.join(out, 'run.log'), 'w') as lf:
    rc = subprocess.run([rr, shim, assets, out, '145', '480', '270', 'mission:test', '', '70', '92', '107', '135'], env=env, cwd=out,
                        stdout=lf, stderr=subprocess.STDOUT, timeout=1200).returncode
log = open(os.path.join(out, 'run.log')).read()
lines = [l for l in log.splitlines() if l.startswith('mod ') or l.startswith('touch ')]
for l in lines:
    print(l)
fails = 0


def check(ok, what):
    global fails
    print('%-78s %s' % (what, 'ok' if ok else 'FAIL'))
    if not ok:
        fails += 1


def mod(frame, start):
    for l in lines:
        if l.startswith('mod %d: %s' % (frame, start)):
            return l
    return ''


def catalog(frame):
    m = re.search(r'catalog (\d+)', mod(frame, 'spawnui'))
    return int(m.group(1)) if m else -1


check(rc == 0, 'the engine ran (exit %d)' % rc)
check(catalog(70) > 0, 'a tap on Spawn in the pause menu opens the Spawn panel (catalog reads %d)' % catalog(70))
check("ok'" in mod(125, 'spawnui') and 'line-test' in mod(125, 'spawnui'),
      'a tap on a category, then an item, then Spawn spawns it: %s' % mod(125, 'spawnui')[9:])
check(re.search(r'scripts 2 ', mod(130, 'state')) is not None, 'the spawned item\'s scripts run (%s)' % mod(130, 'state')[11:40])
check(catalog(140) == catalog(125), 'the panel closed and the game resumed (catalog reads %d -> %d)' % (catalog(125), catalog(140)))
print('spawn panel: picked with phone touches' if not fails else '%d spawn panel checks failed' % fails)
sys.exit(1 if fails else 0)
