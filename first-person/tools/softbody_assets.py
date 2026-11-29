#!/usr/bin/env python3
"""Soft-body cars shipped in the APK: copies converted cars (tools/beam_convert.py .sbc files, made
from the player's own BeamNG data and never kept in git) to <apk-assets>/softbody/ and lists them in
softbody/cars.txt ("file.sbc|Name" per line), which native/softbody_glue.h reads for the Spawn panel.
  softbody_assets.py <apk-assets> <car.sbc>..."""
import os
import shutil
import struct
import sys

out, cars = sys.argv[1], sys.argv[2:]
d = os.path.join(out, 'softbody')
os.makedirs(d, exist_ok=True)
lines = []
for path in cars:
    head = open(path, 'rb').read(136)
    if len(head) < 136 or head[:4] != b'SBC1':
        sys.exit('softbody_assets: %s is not a converted car (.sbc)' % path)
    if struct.unpack_from('<I', head, 4)[0] != 2:
        sys.exit('softbody_assets: %s is an old (voxel) car; convert it again with tools/beam_convert.py' % path)
    name = head[72:136].split(b'\0')[0].decode('utf-8', 'replace').replace('|', ' ').strip() or os.path.basename(path)
    base = os.path.basename(path)
    if '|' in base or not base.endswith('.sbc'):
        sys.exit('softbody_assets: bad file name %s' % base)
    shutil.copy(path, os.path.join(d, base))
    lines.append('%s|%s' % (base, name))
    print('softbody_assets: %s (%s, %.1f MB)' % (base, name, os.path.getsize(path) / 1e6))
open(os.path.join(d, 'cars.txt'), 'w').write('\n'.join(lines) + '\n')
