#!/usr/bin/env python3
"""Rename an APK's package in its binary AndroidManifest.xml.

Rebuilds the manifest's string pool with every string exactly equal to the old
package name replaced. Activity names stay fully qualified (they name DEX
classes, which keep their Java package). Usage as a module:
    rename_manifest_package(axml_bytes, old, new) -> bytes
or standalone: rename_package.py <in.xml> <out.xml> <old> <new>"""
import struct, sys


def _decode_pool(b, off):
    typ, hsz, size = struct.unpack_from('<HHI', b, off)
    assert typ == 0x0001, 'expected a string pool'
    count, styles, flags, sstart, ystart = struct.unpack_from('<IIIII', b, off + 8)
    assert styles == 0, 'styled strings are not supported'
    utf8 = bool(flags & 0x100)
    offs = struct.unpack_from('<%dI' % count, b, off + hsz)
    base = off + sstart
    out = []
    for o in offs:
        p = base + o
        if utf8:
            n = b[p]; p += 1
            if n & 0x80: p += 1
            n = b[p]; p += 1
            if n & 0x80: n = ((n & 0x7f) << 8) | b[p]; p += 1
            out.append(b[p:p + n].decode('utf-8'))
        else:
            n, = struct.unpack_from('<H', b, p); p += 2
            if n & 0x8000:
                n = ((n & 0x7fff) << 16) | struct.unpack_from('<H', b, p)[0]; p += 2
            out.append(b[p:p + 2 * n].decode('utf-16-le'))
    return out, flags, size, hsz


def _encode_pool(strings, flags, hsz):
    utf8 = bool(flags & 0x100)
    data = bytearray()
    offs = []
    for s in strings:
        offs.append(len(data))
        if utf8:
            enc = s.encode('utf-8')
            for n in (len(s), len(enc)):
                data += bytes([n]) if n < 0x80 else bytes([0x80 | (n >> 8), n & 0xff])
            data += enc + b'\0'
        else:
            n = len(s)
            data += struct.pack('<H', n) if n < 0x8000 else struct.pack('<HH', 0x8000 | (n >> 16), n & 0xffff)
            data += s.encode('utf-16-le') + b'\0\0'
    data += b'\0' * ((-len(data)) % 4)
    sstart = hsz + 4 * len(strings)
    body = struct.pack('<%dI' % len(strings), *offs) + bytes(data)
    header = struct.pack('<HHIIIIII', 0x0001, hsz, hsz + len(body), len(strings), 0, flags, sstart, 0)
    header += b'\0' * (hsz - len(header))
    return header + body


def rename_manifest_package(b, old, new):
    typ, hsz, size = struct.unpack_from('<HHI', b, 0)
    assert typ == 0x0003 and size == len(b), 'not a binary XML file'
    strings, flags, psize, phsz = _decode_pool(b, hsz)
    hits = sum(1 for s in strings if s == old)
    assert hits >= 1, 'package %s not found in the manifest' % old
    strings = [new if s == old else s for s in strings]
    pool = _encode_pool(strings, flags, phsz)
    rest = b[hsz + psize:]
    out = bytearray(b[:hsz]) + pool + rest
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out)


def _chunks(b, off):
    """(offset, type, size) of the XML node chunks after the string pool."""
    out = []
    while off < len(b):
        typ, hsz, size = struct.unpack_from('<HHI', b, off)
        out.append((off, typ, size))
        off += size
    return out


def add_permission(b, perm):
    """Add <uses-permission android:name=perm/> (a copy of an existing one) if missing."""
    typ, hsz, size = struct.unpack_from('<HHI', b, 0)
    assert typ == 0x0003 and size == len(b), 'not a binary XML file'
    strings, flags, psize, phsz = _decode_pool(b, hsz)
    if perm in strings:
        return b
    tag = strings.index('uses-permission')
    rest_off = hsz + psize
    chunks = _chunks(b, rest_off)
    start = end = None
    for i, (off, t, sz) in enumerate(chunks):
        if t == 0x0102 and struct.unpack_from('<I', b, off + 20)[0] == tag:
            start = (off, sz)
            for off2, t2, sz2 in chunks[i + 1:]:
                if t2 == 0x0103 and struct.unpack_from('<I', b, off2 + 20)[0] == tag:
                    end = (off2, sz2)
                    break
            break
    assert start and end, 'no uses-permission element to copy'
    new_index = len(strings)
    strings = strings + [perm]
    elem = bytearray(b[start[0]:start[0] + start[1]])
    attr_start, attr_size, attr_count = struct.unpack_from('<HHH', elem, 24)

    for k in range(attr_count):
        a = 16 + attr_start + k * attr_size
        if strings[struct.unpack_from('<I', elem, a + 4)[0]] == 'name':
            struct.pack_into('<I', elem, a + 8, new_index)       # raw value
            struct.pack_into('<I', elem, a + 16, new_index)      # typed value data (string)
    close = bytes(b[end[0]:end[0] + end[1]])
    insert_at = end[0] + end[1]
    pool = _encode_pool(strings, flags, phsz)
    rest = bytes(b[rest_off:insert_at]) + bytes(elem) + close + bytes(b[insert_at:])
    out = bytearray(b[:hsz]) + pool + rest
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out)


def list_permissions(b):
    """Names of the uses-permission elements (for checks)."""
    typ, hsz, size = struct.unpack_from('<HHI', b, 0)
    strings, flags, psize, phsz = _decode_pool(b, hsz)
    tag = strings.index('uses-permission')
    out = []
    for off, t, sz in _chunks(b, hsz + psize):
        if t == 0x0102 and struct.unpack_from('<I', b, off + 20)[0] == tag:
            attr_start, attr_size, attr_count = struct.unpack_from('<HHH', b, off + 24)
            for k in range(attr_count):
                a = off + 16 + attr_start + k * attr_size
                if strings[struct.unpack_from('<I', b, a + 4)[0]] == 'name':
                    out.append(strings[struct.unpack_from('<I', b, a + 16)[0]])
    return out


if __name__ == '__main__':
    src, dst, old, new = sys.argv[1:5]
    open(dst, 'wb').write(rename_manifest_package(open(src, 'rb').read(), old, new))
