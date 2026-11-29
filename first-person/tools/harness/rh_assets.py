#!/usr/bin/env python3
"""Render-harness assets: the APK's assets (and optionally our assets over them, as package_apk.py
ships them) with options.xml set to one graphics setup and autodetect 0 (never run, so App::init's
GPU preflight runs: RH_GPUSCORE answers it). render_run reads options from its out-dir, as the
engine reads the writable options.xml: copy this options.xml there (rh_startup.py, rh_matrix.py).
  rh_assets.py <apk-assets> <out-dir> <quality 0-3> <raytracing 0/1> <renderscale %> [overlay-assets]"""
import os
import re
import shutil
import sys

src, out, q, rt, rs = sys.argv[1:6]
overlay = sys.argv[6] if len(sys.argv) > 6 else None
shutil.rmtree(out, ignore_errors=True)


def link_tree(base, dst):
    """Symlinks every file of `base` under `dst`, creating real directories."""
    for root, dirs, files in os.walk(base, followlinks=True):
        rel = os.path.relpath(root, base)
        os.makedirs(os.path.join(dst, rel), exist_ok=True)
        for f in files:
            target = os.path.join(dst, rel, f)
            if os.path.lexists(target):
                os.remove(target)
            os.symlink(os.path.abspath(os.path.join(root, f)), target)


link_tree(src, out)
if overlay:
    link_tree(overlay, out)
opt = os.path.join(out, 'options.xml')
xml = open(opt).read()
os.remove(opt)
for key, val in (('options.gfx.quality', q), ('options.gfx.raytracing', rt), ('options.gfx.renderscale', rs),
                 ('options.perf.autodetect', '0')):
    xml, n = re.subn(r'(key="%s" type="int" value=")[0-9]*(")' % re.escape(key), r'\g<1>%s\g<2>' % val, xml)
    if n != 1:
        sys.exit('rh_assets: %s not found' % key)
open(opt, 'w').write(xml)
print('rh_assets: quality %s, ray tracing %s, render scale %s%% in %s%s' % (q, rt, rs, out, ' (with %s)' % overlay if overlay else ''))
