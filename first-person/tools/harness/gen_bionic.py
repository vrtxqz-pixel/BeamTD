#!/usr/bin/env python3
"""Stand-in Android system libraries, so the x86_64 engine library loads in a
plain Linux (glibc) process for desktop tests of code that works on the
engine's own data (tools/harness/harness.c).

The engine needs libc/libm/libdl with symbol version LIBC (bionic) and some
Android libraries. Most libc functions are called straight through to glibc
(same x86_64 kernel ABI); the few that differ are adapted in bionic_shim.c.
Everything Android-only (assets, input, window, GL, audio) is a stub that
returns 0; the harness never reaches it.

  gen_bionic.py <engine.so> <readelf> <outdir> [more.so ...]   then builds <outdir>/*.so
(more.so: other libraries to load, e.g. the shim; their imports are added.)
"""
import os, re, subprocess, sys

engine, readelf, out = sys.argv[1:4]
extra = sys.argv[4:]
os.makedirs(out, exist_ok=True)
here = os.path.dirname(os.path.abspath(__file__))
rows = []
for lib in [engine] + extra:
    rows += subprocess.run([readelf, '--dyn-syms', '-W', lib], capture_output=True, text=True, check=True).stdout.splitlines()
libc, android = [], []
defined = set()  # by the engine or the extra libraries themselves: not stubbed
for l in rows:
    f = l.split()
    if len(f) >= 8 and f[6] != 'UND' and f[-1] and f[-1] != 'UND':
        defined.add(f[-1].split('@')[0])
for l in rows:
    f = l.split()
    if len(f) < 8 or f[6] != 'UND' or not f[-1] or f[-1] == 'UND':
        continue
    name = f[-1]
    if '@' in name:
        base, ver = name.split('@', 1)
        if ver.strip('@') == 'LIBC':
            libc.append((base, f[3]))
    elif name not in defined:
        android.append(name)

# Implemented by hand in bionic_shim.c (bionic ABI differs, or glibc lacks it).
special = set(re.findall(r'BIONIC\((\w+)\)', open(os.path.join(here, 'bionic_shim.c')).read()))
data = {'__sF', '_ctype_'}
plain = sorted({n for n, t in libc if n not in special and n not in data})

asm = ['.text']
for i, n in enumerate(plain):
    asm += ['.globl __pass_%d' % i, '.type __pass_%d,@function' % i, '__pass_%d:' % i,
            '  jmp *__pass_table+%d(%%rip)' % (8 * i), '.symver __pass_%d, %s@LIBC' % (i, n)]
asm += ['.data', '.globl __pass_table', '__pass_table:', '  .zero %d' % (8 * max(1, len(plain)))]
open(os.path.join(out, 'pass.S'), 'w').write('\n'.join(asm) + '\n')
open(os.path.join(out, 'pass_names.h'), 'w').write(
    'static const char* const kPassNames[] = {\n' + ''.join('  "%s",\n' % n for n in plain) + '};\n'
    'enum { kPassCount = %d };\n' % len(plain))
exported = sorted(set(plain) | (special & {n for n, _ in libc}) | data)
open(os.path.join(out, 'libc.map'), 'w').write('LIBC {\n  global:\n' + ''.join('    %s;\n' % n for n in exported) + '  local: *;\n};\n')
open(os.path.join(out, 'empty.map'), 'w').write('LIBC { global: __bionic_stub_marker; local: *; };\n')

stubs = ['#include <stdarg.h>', '#include <stdio.h>', '#include <string.h>',
         'static void note(const char* n) { if (getenv_once()) fprintf(stderr, "[android stub] %s\\n", n); }']
stubs.insert(3, '#include <stdlib.h>\nstatic int getenv_once(void) { static int v = -1; if (v < 0) v = getenv("HARNESS_STUBLOG") != 0; return v; }')
logf = {'__android_log_print', '__android_log_write', '__android_log_vprint', '__android_log_assert'}
for n in sorted(set(android)):
    if n == '__android_log_print':
        stubs.append('int __android_log_print(int p, const char* tag, const char* fmt, ...) { va_list a; va_start(a, fmt); fprintf(stderr, "[%s] ", tag ? tag : ""); vfprintf(stderr, fmt, a); fputc(10, stderr); va_end(a); return 1; }')
    elif n == '__android_log_vprint':
        stubs.append('int __android_log_vprint(int p, const char* tag, const char* fmt, va_list a) { fprintf(stderr, "[%s] ", tag ? tag : ""); vfprintf(stderr, fmt, a); fputc(10, stderr); return 1; }')
    elif n == '__android_log_write':
        stubs.append('int __android_log_write(int p, const char* tag, const char* t) { fprintf(stderr, "[%s] %s\\n", tag ? tag : "", t ? t : ""); return 1; }')
    elif n == '__android_log_assert':
        stubs.append('void __android_log_assert(const char* c, const char* tag, const char* fmt, ...) { fprintf(stderr, "[%s] assert %s\\n", tag ? tag : "", c ? c : ""); abort(); }')
    else:
        stubs.append('long %s(void) { note("%s"); return 0; }' % (n, n))
open(os.path.join(out, 'android_stubs.c'), 'w').write('\n'.join(stubs) + '\n')

cc = os.environ.get('CC', 'cc')


def run(args):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(' '.join(args) + '\n' + r.stdout + r.stderr)
        sys.exit(1)


run([cc, '-shared', '-fPIC', '-O1', '-o', os.path.join(out, 'libc.so'), '-I', out, os.path.join(here, 'bionic_shim.c'),
     os.path.join(out, 'pass.S'), '-Wl,--version-script=' + os.path.join(out, 'libc.map'), '-Wl,-soname,libc.so', '-ldl', '-lm'])
for lib in ('libm.so', 'libdl.so'):
    src = os.path.join(out, 'marker.c')
    open(src, 'w').write('int __bionic_stub_marker;\n')
    run([cc, '-shared', '-fPIC', '-o', os.path.join(out, lib), src, '-Wl,--version-script=' + os.path.join(out, 'empty.map'), '-Wl,-soname,' + lib])
run([cc, '-shared', '-fPIC', '-O1', '-o', os.path.join(out, 'libandroid.so'), os.path.join(out, 'android_stubs.c'), '-Wl,-soname,libandroid.so'])
for lib in ('liblog.so', 'libEGL.so', 'libGLESv3.so', 'libOpenSLES.so'):
    src = os.path.join(out, 'empty.c')
    open(src, 'w').write('int __android_empty_%s;\n' % lib.replace('.', '_'))
    run([cc, '-shared', '-fPIC', '-o', os.path.join(out, lib), src, '-Wl,-soname,' + lib, '-L', out, '-l:libandroid.so'])
print('bionic stand-ins: %d libc passthroughs, %d adapted, %d android stubs -> %s' % (len(plain), len(special & {n for n, _ in libc}), len(set(android)), out))
