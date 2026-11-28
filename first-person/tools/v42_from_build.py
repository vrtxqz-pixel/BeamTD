#!/usr/bin/env python3
"""Rebuild the build's APK_DIR (the extracted v4.2 APK) from a packaged Breakdown APK, for
workspaces that only have a Breakdown release. The engine ships in the Breakdown APK as
libTeardownCore.so with two same-length edits made by tools/patch_soname.py (DT_SONAME and the
hard-coded files folder); both are undone here so `make` can patch it again. Everything else is
copied as packaged (its assets and DEX are already the first-person ones; the DEX patch is
idempotent).

Usage: v42_from_build.py <breakdown.apk> <out-dir> [<package>]
Checks that patch_soname.py turns each restored engine back into the packaged one, byte for byte."""
import os, subprocess, sys, zipfile
from pathlib import Path

OLD_PACKAGE = 'com.reteardown.xaview'
ORIG_SONAME = b'libTeardownPerfTest_Recompile.so'
ABIS = ('arm64-v8a', 'armeabi-v7a', 'x86', 'x86_64')

apk, out = sys.argv[1], Path(sys.argv[2])
package = sys.argv[3] if len(sys.argv) > 3 else 'com.breakdown.zylxdev'
here = Path(__file__).resolve().parent

with zipfile.ZipFile(apk) as z:
    for info in z.infolist():
        name = info.filename
        if name.startswith('META-INF/') or name.endswith('/'):
            continue
        parts = Path(name).parts
        if name.startswith('/') or '..' in parts:
            raise SystemExit('unsafe entry name: %r' % name)
        if name.startswith('lib/') and name.endswith('/libTeardownPerfTest_Recompile.so'):
            continue  # the shim; the engine takes this name below
        data = z.read(info)
        if name.startswith('lib/') and name.endswith('/libTeardownCore.so'):
            b = bytearray(data)
            new = b'libTeardownCore.so'
            i = b.find(new + b'\0' * (len(ORIG_SONAME) - len(new) + 1))
            assert i > 0 and b.count(new + b'\0') == 1, name
            b[i:i + len(ORIG_SONAME)] = ORIG_SONAME
            new_path = b'/Android/data/' + package.encode() + b'/files/'
            old_path = b'/Android/data/' + OLD_PACKAGE.encode() + b'/files/'
            padded = b'/' * (len(old_path) - len(new_path)) + new_path
            assert b.count(padded + b'\0') == 1, (name, padded)
            j = b.index(padded + b'\0')
            b[j:j + len(old_path)] = old_path
            data = bytes(b)
            name = name.replace('libTeardownCore.so', 'libTeardownPerfTest_Recompile.so')
        dst = out / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)

with zipfile.ZipFile(apk) as z:
    for abi in ABIS:
        packaged = z.read('lib/%s/libTeardownCore.so' % abi)
        tmp = out / ('.roundtrip-%s.so' % abi)
        subprocess.run([sys.executable, str(here / 'patch_soname.py'), str(out / 'lib' / abi / 'libTeardownPerfTest_Recompile.so'),
                        str(tmp), 'libTeardownCore.so', OLD_PACKAGE, package], check=True, stdout=subprocess.DEVNULL)
        same = tmp.read_bytes() == packaged
        os.remove(tmp)
        print('%s: engine restored, round trip %s' % (abi, 'identical' if same else 'DIFFERENT'))
        assert same, abi
