#!/usr/bin/env python3
"""Copy an engine .so, rename its DT_SONAME in place (new name must not be longer) and,
when given old and new package names, repoint its hard-coded external files folder.
Usage: patch_soname.py <src.so> <dst.so> <soname> [<old-package> <new-package>]"""
import struct, sys

src, dst, new = sys.argv[1], sys.argv[2], sys.argv[3].encode()
b = bytearray(open(src, 'rb').read())
assert b[:4] == b'\x7fELF'
is64 = b[4] == 2
if is64:
    phoff, = struct.unpack_from('<Q', b, 0x20); phentsize, phnum = struct.unpack_from('<HH', b, 0x36)
else:
    phoff, = struct.unpack_from('<I', b, 0x1c); phentsize, phnum = struct.unpack_from('<HH', b, 0x2a)
loads, dyn = [], None
for i in range(phnum):
    o = phoff + i * phentsize
    if is64:
        t, _, off, va, _, fsz = struct.unpack_from('<IIQQQQ', b, o)
    else:
        t, off, va, _, fsz = struct.unpack_from('<IIIII', b, o)
    if t == 1: loads.append((va, off, fsz))
    if t == 2: dyn = (off, fsz)
def v2o(va):
    for lva, off, fsz in loads:
        if lva <= va < lva + fsz: return va - lva + off
    raise ValueError(hex(va))
fmt, sz = ('<qQ', 16) if is64 else ('<iI', 8)
strtab = soname = None
for o in range(dyn[0], dyn[0] + dyn[1], sz):
    tag, val = struct.unpack_from(fmt, b, o)
    if tag == 5: strtab = val
    if tag == 14: soname = val
    if tag == 0: break
p = v2o(strtab) + soname
end = b.index(0, p)
old = bytes(b[p:end])
assert len(new) <= len(old), (old, new)
b[p:end] = new + b'\0' * (len(old) - len(new))
print('%s: SONAME %s -> %s' % (dst, old.decode(), new.decode()))

# Optional package rename: the engine builds its shared-folder list from
# "/Android/data/<package>/files/" with the length compiled in, so the new path
# must keep the exact byte length. Extra leading slashes pad it ("//x" == "/x").
if len(sys.argv) > 5:
    old_pkg, new_pkg = sys.argv[4].encode(), sys.argv[5].encode()
    old_path = b'/Android/data/' + old_pkg + b'/files/'
    new_path = b'/Android/data/' + new_pkg + b'/files/'
    assert len(new_path) <= len(old_path), 'new package name is longer than the old one'
    new_path = b'/' * (len(old_path) - len(new_path)) + new_path
    hits = b.count(old_path + b'\0')
    assert hits == 1, 'expected one %s, found %d' % (old_path, hits)
    i = b.index(old_path + b'\0')
    b[i:i + len(old_path)] = new_path
    print('%s: %s -> %s' % (dst, old_path.decode(), new_path.decode()))
open(dst, 'wb').write(b)
