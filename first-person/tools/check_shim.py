#!/usr/bin/env python3
"""Static link check for the shim against the engine on every ABI.

For each ABI: every hooked symbol must have exactly one PLT (JUMP_SLOT) relocation in the
engine, every symbol the shim dlsym()s must be exported, and the engine's SONAME must have
been renamed. Usage: check_shim.py <build-dir> <readelf>"""
import re, subprocess, sys

build, readelf = sys.argv[1], sys.argv[2]
src = open(__file__.rsplit('/', 2)[0] + '/native/fp_shim.cpp').read()
hooked = re.findall(r'\{"(\w+)", \(void\*\)h_', src)
called = re.findall(r'sym\(core, "(\w+)"', src)
ok = True
for abi in ('arm64-v8a', 'armeabi-v7a', 'x86', 'x86_64'):
    core = '%s/lib/%s/libTeardownCore.so' % (build, abi)
    rel = subprocess.run([readelf, '-r', '-W', core], capture_output=True, text=True).stdout
    dyn = subprocess.run([readelf, '--dyn-syms', '-W', core], capture_output=True, text=True).stdout
    soname = subprocess.run([readelf, '-d', core], capture_output=True, text=True).stdout
    exported = {l.split()[-1] for l in dyn.splitlines() if (' FUNC ' in l or ' OBJECT ' in l) and ' UND ' not in l}
    problems = []
    for s in hooked:
        n = sum(1 for l in rel.splitlines() if ('JUMP_SLOT' in l or 'JMP_SLOT' in l) and re.search(r'\s%s(@\S+)?(\s|$)' % re.escape(s), l))
        if n != 1: problems.append('%s has %d PLT slots' % (s, n))
    for s in called:
        if s not in exported: problems.append('%s not exported' % s)
    if '[libTeardownCore.so]' not in soname: problems.append('SONAME not renamed')
    print('%-12s hooks=%d calls=%d %s' % (abi, len(hooked), len(called), 'OK' if not problems else problems))
    ok &= not problems
sys.exit(0 if ok else 1)
