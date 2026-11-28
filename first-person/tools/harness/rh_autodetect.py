#!/usr/bin/env python3
"""The Options machine check and ray tracing (native/start_guard.h, CheckWrites): the real x86_64
engine, alone and with the shim, starts game.autodetect as the Graphics tab does.
  rh_autodetect.py <render_run> <engine.so> <shim.so> <assets> <out-root>
<assets>: rh_assets.py output at Graphics High, ray tracing on, render scale 100%.
RH_CLOCK_JUMP=25: the check's clock passes its 20 s limit (phone asleep, app in the background)."""
import os
import re
import shutil
import subprocess
import sys

render_run, engine, shim, assets, out_root = sys.argv[1:6]
keys = ('options.gfx.raytracing', 'options.gfx.quality', 'options.gfx.renderscale', 'options.perf.memory',
        'options.extra.physics', 'options.perf.autodetect')
# name, library, environment, frames, expected values of keys (None: not checked)
cases = [
    # The engine alone: past 20 s it saves its minimum profile, ray tracing off, and marks the phone checked.
    ('engine_timeout', engine, {'RH_CLOCK_JUMP': '25'}, 20, (0, 1, 25, 0, 0, 1)),
    # Ours: nothing of it is saved, the check counts as skipped (2) and is not offered again.
    ('shim_timeout', shim, {'RH_CLOCK_JUMP': '25'}, 20, (1, 3, 100, 3, 1, 2)),
    # Ours, a check that finishes: its results are saved, ray tracing stays on, Graphics stays Low or higher.
    ('shim_finished', shim, {}, 8000, (1, None, None, None, 1, 1)),
]
failed = 0
for name, lib, extra, frames, want in cases:
    d = os.path.join(out_root, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    shutil.copy(os.path.join(assets, 'options.xml'), os.path.join(d, 'options.xml'))
    env = dict(os.environ, EGL_PLATFORM='surfaceless', RH_GPUSCORE='0', RH_AUTODETECT='1', RH_TRACE_SET='1', **extra)
    p = subprocess.run([render_run, lib, assets, d, str(frames), '320', '144', '-', ''], env=env, cwd=d,
                       capture_output=True, text=True, timeout=600)
    log = p.stdout + p.stderr
    open(os.path.join(d, 'run.log'), 'w').write(log)
    got = []
    for k in keys:
        m = re.search(r'registry %s\s+(-?\d+)' % re.escape(k), log)
        got.append(int(m.group(1)) if m else None)
    ok = p.returncode == 0 and all(w is None or g == w for g, w in zip(got, want))
    if name == 'shim_finished':
        ok = ok and got[1] is not None and got[1] >= 1 and 'machine check finished' in log
    failed += not ok
    print('%-15s %s  ray tracing %s, Graphics %s, render scale %s, memory %s, physics %s, autodetect %s%s' % (
        name, 'ok  ' if ok else 'FAIL', *got, '' if ok else '  wanted %s, exit %d' % (want, p.returncode)), flush=True)
print('machine check: %s' % ('FAILED' if failed else 'ray tracing and the Graphics step survive it'))
sys.exit(1 if failed else 0)
