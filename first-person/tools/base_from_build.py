#!/usr/bin/env python3
"""A base for tools/package_apk.py from a packaged Breakdown APK, for workspaces that only have a
Breakdown release (no v4.2 APK): the manifest's package and launcher label get their v4.2 names back
(exact string-pool entries, as package_apk.py renamed them) and META-INF is dropped. Everything else
is copied as packaged; package_apk.py replaces the libraries and assets and signs the result.

Usage: base_from_build.py <breakdown.apk> <out-base.apk> [<package>]"""
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rename_package import rename_manifest_package  # noqa: E402

OLD_PACKAGE, OLD_LABEL, LABEL = 'com.reteardown.xaview', 'Teardown Mobile', 'Breakdown'

src, dst = sys.argv[1:3]
package = sys.argv[3] if len(sys.argv) > 3 else 'com.breakdown.zylxdev'
with zipfile.ZipFile(src) as zi, zipfile.ZipFile(dst, 'w') as zo:
    for info in zi.infolist():
        if info.filename.startswith('META-INF/'):
            continue
        data = zi.read(info)
        if info.filename == 'AndroidManifest.xml':
            data = rename_manifest_package(data, package, OLD_PACKAGE)
            data = rename_manifest_package(data, LABEL, OLD_LABEL)
        zo.writestr(info, data)
print('%s: base for package_apk.py (%s -> %s, %s -> %s)' % (dst, package, OLD_PACKAGE, LABEL, OLD_LABEL))
