#!/usr/bin/env python3
"""Runs the render harness over a matrix of graphics setups and prints GPU cost per setup.
  rh_matrix.py <out-root> <frames> [shim.so]   (from first-person/, after building build/rh/render_run)
Each setup starts from saved options (the writable options.xml App::init reads), as on a phone."""
import os
import re
import subprocess
import sys

out_root, frames = sys.argv[1], sys.argv[2]
lib = sys.argv[3] if len(sys.argv) > 3 else '/tmp/apk/x/lib/x86_64/libTeardownPerfTest_Recompile.so'
assets = os.environ.get('RH_ASSETS', '/tmp/rh/a_q3_rt1')
# name, Graphics step (0 = VeryLow, the mesh renderer), ray tracing
setups = [
    ('mesh_rt1', 0, 1), ('mesh_rt0', 0, 0),
    ('low_rt1', 1, 1), ('low_rt0', 1, 0),
    ('high_rt1', 3, 1), ('high_rt0', 3, 0),
]
only = os.environ.get('RH_ONLY')
scale = os.environ.get('RH_SCALE', '50')
base = open(os.path.join(assets, 'options.xml')).read()


def saved(xml, key, val):
    out, n = re.subn(r'(key="%s" type="int" value=")-?[0-9]*(")' % re.escape(key), r'\g<1>%s\g<2>' % val, xml)
    if n != 1:
        sys.exit('rh_matrix: %s not in options.xml' % key)
    return out


for name, quality, rt in setups:
    if only and name not in only.split(','):
        continue
    d = os.path.join(out_root, name)
    os.makedirs(d, exist_ok=True)
    xml = saved(saved(saved(base, 'options.gfx.quality', quality), 'options.gfx.raytracing', rt),
                'options.gfx.renderscale', scale)
    open(os.path.join(d, 'options.xml'), 'w').write(xml)
    env = dict(os.environ, EGL_PLATFORM='surfaceless', LD_LIBRARY_PATH='build/harness:build/lib/x86_64', RH_GPUSCORE='0')
    p = subprocess.run(['build/rh/render_run', lib, assets, d, frames, '640', '288',
                        'mission:minecraft_village', '-gputimes', str(int(frames) - 1)],
                       env=env, capture_output=True, text=True, timeout=3000)
    log = p.stdout
    open(os.path.join(d, 'run.log'), 'w').write(log + p.stderr)
    total = re.search(r'gpu zone frame total\s+([0-9.]+)', log)
    mesh = re.search(r'mesh renderer \(ES2 path\) (\d)', log)
    tris = re.search(r'([0-9]+) draw calls, ([0-9]+) triangles per frame', log)
    zones = re.findall(r'gpu zone (.+?)\s+([0-9.]+) ms/frame', log)
    top = sorted(((float(ms), z.strip()) for z, ms in zones if z.strip() != 'frame total'), reverse=True)[:6]
    print('%-9s exit %d mesh %s total %s ms, %s draws, %s triangles | %s' % (
        name, p.returncode, mesh.group(1) if mesh else '?', total.group(1) if total else '?',
        tris.group(1) if tris else '?', tris.group(2) if tris else '?',
        ', '.join('%s %.1f' % (z, ms) for ms, z in top)), flush=True)
