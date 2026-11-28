#!/usr/bin/env python3
"""The phone builder's ZIP reader (native/obey_zip.h, via tools/obey_zip_list) against
tdmod_pack.Source (Python's zipfile): same top folder, entries in the same order,
same bytes, and the same refusals for hostile archives.

    python3 tools/test_obey_zip.py BUILD_DIR [map.zip ...]
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tdmod_pack as P  # noqa: E402


def python_listing(path):
    try:
        src = P.Source(path)
    except Exception as e:  # ConvertError and zipfile errors alike: the build stops
        return ["error"], str(e)
    out = ["top\t%s" % (src.top_folder or "")]
    for key, (name, zi) in src.entries.items():
        try:
            data = src.read(name)
        except Exception as e:
            out.append("read-error\t%s" % name)
            if isinstance(e, P.Fatal):
                break
            continue
        out.append("%s\t%d\t%s" % (name, len(data), hashlib.sha256(data).hexdigest()))
    return out, None


def cpp_listing(tool, path):
    r = subprocess.run([tool, path], capture_output=True, text=True, errors="replace", timeout=600)
    if r.returncode != 0:
        return ["crash %d" % r.returncode], r.stderr[-300:]
    lines = r.stdout.rstrip("\n").split("\n")
    if lines and lines[0].startswith("error\t"):
        return ["error"], lines[0][6:]
    if any(l.startswith("leak\t") for l in lines):
        return lines, "leak"
    return [l.split("\t")[0] + "\t" + l.split("\t")[1] if l.startswith("read-error\t") else l for l in lines], None


def stored(name, data, flags=0, method=0, crc=None, usize=None, extra=b"", local_name=None):
    """(local header + data, central record builder) for hand-made archives."""
    body = data if method == 0 else zlib.compress(data, 9)[2:-4]
    c = zlib.crc32(data) if crc is None else crc
    u = len(data) if usize is None else usize
    ln = (local_name or name).encode("utf-8") if isinstance(local_name or name, str) else (local_name or name)
    n = name.encode("utf-8") if isinstance(name, str) else name
    local = struct.pack("<IHHHHHIIIHH", 0x04034b50, 20, flags, method, 0, 0, c, len(body), u, len(ln), 0) + ln + body

    def central(off):
        return struct.pack("<IHHHHHHIIIHHHHHII", 0x02014b50, 20, 20, flags, method, 0, 0, c, len(body), u, len(n),
                           len(extra), 0, 0, 0, 0, off) + n + extra
    return local, central


def archive(items, prefix=b""):
    out, cds = bytearray(prefix), []
    for local, central in items:
        cds.append(central(len(out) - len(prefix)))
        out += local
    cd = b"".join(cds)
    off = len(out) - len(prefix)
    out += cd + struct.pack("<IHHHHIIH", 0x06054b50, 0, 0, len(items), len(items), len(cd), off, 0)
    return bytes(out)


def hostile(tmp):
    """name -> path of small archives that must be refused (or read) alike."""
    cases = {}

    def put(name, data):
        p = os.path.join(tmp, name)
        with open(p, "wb") as fh:
            fh.write(data)
        cases[name] = p

    def zf(name, entries, **kw):
        p = os.path.join(tmp, name)
        with zipfile.ZipFile(p, "w", **kw) as z:
            for n, d in entries:
                z.writestr(n, d)
        cases[name] = p

    zf("plain.zip", [("Mod/main.xml", "<scene/>"), ("Mod/a/b.vox", b"VOX " + bytes(40)), ("Mod/dir/", b"")],
       compression=zipfile.ZIP_DEFLATED)
    zf("two-tops.zip", [("A/main.xml", "<scene/>"), ("B/x.txt", "x")])
    zf("top-and-file.zip", [("A/main.xml", "<scene/>"), ("info.txt", "name=x")])
    zf("case-dup.zip", [("Mod/Main.xml", "a"), ("Mod/main.XML", "b")])
    zf("dotdot.zip", [("Mod/../evil.txt", "x")])
    zf("absolute.zip", [("/etc/evil", "x")])
    zf("drive.zip", [("C:/evil", "x")])
    zf("backslash.zip", [("Mod\\sub\\main.xml", "<scene/>")])
    zf("dots.zip", [("./Mod//./main.xml", "<scene/>")])
    zf("unicode.zip", [("Мод/Карта.xml", "<scene/>"), ("Мод/ÄÖ.vox", "v")])
    p = os.path.join(tmp, "zip64.zip")
    with zipfile.ZipFile(p, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for i in range(3):
            with z.open("Big/f%d.bin" % i, "w", force_zip64=True) as fh:
                fh.write(bytes(range(256)) * 400 + bytes([i]))
    cases["zip64.zip"] = p
    data = open(cases["plain.zip"], "rb").read()
    put("truncated.zip", data[:len(data) // 2])
    put("not-a-zip.zip", b"hello" * 100)
    put("prepended.zip", b"#!/bin/sh\nexit 0\n" + data)
    enc = stored("main.xml", b"<scene/>", flags=1)
    put("encrypted.zip", archive([enc]))
    put("bad-crc.zip", archive([stored("main.xml", b"<scene/>", crc=12345)]))
    put("bad-size.zip", archive([stored("main.xml", b"<scene/>", method=8, usize=4)]))
    put("name-differs.zip", archive([stored("main.xml", b"<scene/>", local_name="other.xml")]))
    a = stored("main.xml", b"<scene/>" * 50)
    b = stored("x.xml", b"<scene/>")
    blob = archive([a, b])
    # bomb: the second record points into the first entry (overlapping data)
    cd_at = blob.rfind(b"PK\x01\x02")
    bomb = bytearray(blob)
    struct.pack_into("<I", bomb, cd_at + 42, 0)
    put("overlap.zip", bytes(bomb))
    big = stored("huge.bin", b"\0" * 1000, usize=200 * 1024 * 1024)
    put("oversize.zip", archive([big]))
    put("deflate64.zip", archive([stored("main.xml", b"<scene/>", method=9)]))
    put("empty.zip", archive([]))
    return cases


def main():
    build = sys.argv[1]
    tool = os.path.join(build, "obey_zip_list")
    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        cases = dict(hostile(tmp))
        for z in sys.argv[2:]:
            cases[os.path.basename(z)] = z
        for name, path in cases.items():
            py, pyerr = python_listing(path)
            cc, ccerr = cpp_listing(tool, path)
            same = py == cc
            if same and pyerr is not None and ccerr is not None and isinstance(pyerr, str):
                pass  # both refused: messages may word zipfile's errors differently
            status = "ok" if same and ccerr != "leak" else "MISMATCH"
            if status != "ok":
                fails += 1
            print("%-20s %-8s %s | %s" % (name, status, ("py: " + pyerr[:70]) if pyerr else "%d entries" % (len(py) - 1),
                                          ("c++: " + ccerr[:70]) if ccerr else ""))
            if status != "ok":
                for i, (x, y) in enumerate(zip(py, cc)):
                    if x != y:
                        print("   first difference at line %d:\n   py  %s\n   c++ %s" % (i, x[:150], y[:150]))
                        break
                else:
                    print("   lengths differ: py %d, c++ %d" % (len(py), len(cc)))
    print("%d mismatch(es)" % fails if fails else "obey_zip matches tdmod_pack.Source on every archive")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
