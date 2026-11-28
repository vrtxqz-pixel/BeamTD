#!/usr/bin/env python3
"""Start-up regression for the player's Graphics step (native/start_guard.h): App::init of the
real x86_64 engine, alone and with the shim, after each of its two switches to the VeryLow mesh
renderer - a low GPU preflight score, and the start-up guard an unfinished start leaves.
  rh_startup.py <render_run> <engine.so> <shim.so> <assets> <out-root>
<assets>: rh_assets.py output at Graphics High (quality 3), autodetect 0 so the preflight runs."""
import os
import re
import shutil
import subprocess
import sys

render_run, engine, shim, assets, out_root = sys.argv[1:6]
# name, library, environment, expected (mesh renderer, options.gfx.quality, guard tripped)
cases = [
    ('engine_preflight', engine, {'RH_GPUSCORE': '1000'}, (1, 0, 0)),  # the engine alone: one low score, VeryLow
    ('shim_preflight', shim, {'RH_GPUSCORE': '1000'}, (0, 3, 0)),      # ours: no preflight, High stays
    ('engine_guard', engine, {'RH_GPUSCORE': '0', 'RH_GUARD': '1'}, (1, 0, 1)),  # one unfinished start: VeryLow
    ('shim_guard', shim, {'RH_GUARD': '1'}, (0, 3, 0)),                # ours: built again, High stays
    ('shim_guard_twice', shim, {'RH_GUARD': '2'}, (1, 0, 1)),          # two in a row: the engine's fallback
    ('shim_clean', shim, {}, (0, 3, 0)),
]
failed = 0
for name, lib, extra, want in cases:
    d = os.path.join(out_root, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    # The player's saved options (the writable options.xml App::init reads): High, ray tracing on.
    shutil.copy(os.path.join(assets, 'options.xml'), os.path.join(d, 'options.xml'))
    env = dict(os.environ, EGL_PLATFORM='surfaceless', **extra)
    p = subprocess.run([render_run, lib, assets, d, '3', '320', '144', '-', '-gputimes'], env=env, cwd=d,
                       capture_output=True, text=True, timeout=600)
    log = p.stdout + p.stderr
    open(os.path.join(d, 'run.log'), 'w').write(log)
    mesh = re.search(r'mesh renderer \(ES2 path\) (\d)', log)
    quality = re.search(r'registry options\.gfx\.quality\s+(-?\d+)', log)
    guard = re.search(r'start-up guard tripped (\d), guard left (\d), retry marker (\d)', log)
    got = (int(mesh.group(1)) if mesh else None, int(quality.group(1)) if quality else None,
           int(guard.group(1)) if guard else None)
    ok = p.returncode == 0 and got == want
    failed += not ok
    print('%-17s %s  mesh renderer %s, Graphics %s, guard tripped %s (guard left %s, retry marker %s)%s' % (
        name, 'ok  ' if ok else 'FAIL', got[0], got[1], got[2], guard.group(2) if guard else '?',
        guard.group(3) if guard else '?', '' if ok else '  wanted %s, exit %d' % (want, p.returncode)), flush=True)
print('start-up: %s' % ('FAILED' if failed else 'the Graphics step survives both switches'))
sys.exit(1 if failed else 0)
