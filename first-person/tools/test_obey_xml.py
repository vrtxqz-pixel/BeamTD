#!/usr/bin/env python3
"""The phone builder's XML reader (native/obey_xml.h, via tools/obey_xml_dump) against
tdmod_pack.parse_xml_bytes (ElementTree): the same tree, attributes and values for
every XML file in the given ZIPs and for a set of tricky documents, and a refusal
wherever Python refuses (messages are compared only up to the expat error name).

    python3 tools/test_obey_xml.py BUILD_DIR [map.zip ...]
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tdmod_pack as P  # noqa: E402

CASES = {
    "plain.xml": b'<?xml version="1.0" encoding="UTF-8"?>\n<scene version="5"><body pos="1 2 3"><vox file="a.vox"/></body></scene>',
    "ws-decl.xml": b'  \n<?xml version="1.0"?>\n<scene a="1"/>',
    "bom.xml": b'\xef\xbb\xbf<?xml version="1.0"?><scene/>',
    "bom-ws-decl.xml": b'\xef\xbb\xbf\n<?xml version="1.0"?><scene/>',
    "no-decl.xml": b'\n\n  <scene>text &amp; more<!-- c --><?pi x?><![CDATA[ <x> ]]></scene>\n<!-- after -->\n',
    "attr-ws.xml": b'<scene a="x\ty\nz\r\nw" b=\'q "x"\' c="&lt;&gt;&amp;&quot;&apos;&#65;&#x42;&#10;"/>',
    "attr-order.xml": b'<scene z="1" a="2" m="3"><x b="1" a="2"/></scene>',
    "invalid-utf8.xml": b'<scene name="caf\xe9 \xe2\x82 x"/>',
    "fffd.xml": '<scene name="\ufffd"/>'.encode("utf-8"),
    "cyrillic.xml": '<scene name="Деревня" tags="снег"><группа/></scene>'.encode("utf-8"),
    "mismatch.xml": b"<scene><body></scene>",
    # Teardown's editor writes voxscript colour parameters with a leading digit ([TDWF] Widestreet)
    "digit-attrs.xml": b'<scene><!-- <x 1a="no"> --><voxscript file="MOD/ground.lua"><parameters file="MOD/h.png" '
                       b'2_Dirt="0.48 0.44 0.36" tilesize="128" 1_Rock=\'0.46 > 0.4\' -x="1" .y="2"/></voxscript>'
                       b'<x\n 7_Line="0.5"><![CDATA[<y 3_z="1">]]></x></scene>',
    "digit-elem.xml": b"<scene><2x/></scene>",
    "dup-attr.xml": b'<scene a="1" a="2"/>',
    "junk.xml": b"<scene/><scene/>",
    "text-after.xml": b"<scene/> x",
    "empty.xml": b"",
    "only-ws.xml": b"   \n ",
    "undefined-entity.xml": b"<scene a='&nbsp;'/>",
    "bad-charref.xml": b"<scene a='&#0;'/>",
    "lt-in-attr.xml": b"<scene a='<'/>",
    "no-space.xml": b'<scene a="1"b="2"/>',
    "unclosed.xml": b'<scene a="1"',
    "doctype.xml": b'<!DOCTYPE x><scene/>',
    "entity-in-comment.xml": b'<scene><!-- <!entity --></scene>',
    "dashdash.xml": b"<scene><!-- a -- b --></scene>",
    "pi-xml.xml": b"<scene><?xml version='1.0'?></scene>",
    "ctrl-char.xml": b"<scene a='\x01'/>",
    "ns-default.xml": b'<scene xmlns="urn:x" a="1"><b/></scene>',
    "ns-prefix.xml": b'<p:scene xmlns:p="urn:p" p:a="1" b="2"/>',
    "ns-unbound.xml": b'<p:scene a="1"/>',
    "xml-lang.xml": b'<scene xml:lang="en"/>',
    "cdata-outside.xml": b"<![CDATA[x]]><scene/>",
    "cdata-end-in-text.xml": b"<scene> ]]> </scene>",
    "decl-gt.xml": b'<?xml version="1.0" a=">"?><scene/>',
    "crlf.xml": b'<scene\r\n  a="1"\r\n/>\r\n',
    "names.xml": b'<scene _a="1" a-b.c="2" a1="3"><x.y-z_/></scene>',
    "bad-name.xml": b'<1scene/>',
    "end-space.xml": b"<scene></scene  >",
    "deep.xml": b"<a>" * 200 + b"</a>" * 200,
}


def py_dump(name, raw):
    out = ["file\t%s" % name]
    try:
        root, replaced = P.parse_xml_bytes(raw, name=name)
    except Exception as e:
        return out + ["error"], str(e)
    out.append("replaced\t%d" % (1 if replaced else 0))

    def esc(s):
        return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")

    def walk(e, d):
        out.append(" " * d + esc(e.tag) + "".join("\t%s=%s" % (esc(k), esc(v)) for k, v in e.attrib.items()))
        for c in e:
            walk(c, d + 1)
    walk(root, 0)
    return out, None


def parse_cpp_output(text):
    """{file: (lines, error)}"""
    res, cur, lines = {}, None, []
    for line in text.split("\n"):
        if line.startswith("file\t"):
            cur = line[5:]
            res[cur] = (["file\t%s" % cur], None)
            continue
        if cur is None or not line:
            continue
        lines, err = res[cur]
        if line.startswith("error\t"):
            res[cur] = (lines + ["error"], line[6:])
        else:
            lines.append(line)
    return res


def kind(msg):
    m = re.search(r"in [^:]*: ([^:]+): line", msg or "")
    if m:
        return m.group(1)
    return (msg or "").split(" in ")[0]


def main():
    build = sys.argv[1]
    tool = os.path.join(build, "obey_xml_dump")
    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        paths = []
        for n, data in CASES.items():
            p = os.path.join(tmp, n)
            with open(p, "wb") as fh:
                fh.write(data)
            paths.append(p)
        r = subprocess.run([tool, "--file"] + paths, capture_output=True, text=True, errors="replace")
        got = parse_cpp_output(r.stdout)
        if r.returncode != 0 or "leak\t" in r.stdout:
            print("tool failed or leaked: %d %s" % (r.returncode, r.stderr[-300:]))
            fails += 1
        for n, data in CASES.items():
            want, werr = py_dump(n, data)
            have, herr = got.get(n, ([], "missing"))
            ok = want == have and (werr is None) == (herr is None)
            same_kind = werr is None or kind(werr) == kind(herr)
            print("%-24s %s%s  %s" % (n, "ok" if ok else "MISMATCH", "" if same_kind else " (message differs)",
                                      ("py: %s | c++: %s" % (werr[:60], (herr or "")[:60])) if werr or herr else ""))
            if not ok:
                fails += 1
                print("   py ", want[:6], "\n   c++", have[:6])
    for z in sys.argv[2:]:
        src = P.Source(z)
        r = subprocess.run([tool, z], capture_output=True, text=True, errors="replace", timeout=900)
        got = parse_cpp_output(r.stdout)
        if r.returncode != 0 or "leak\t" in r.stdout:
            print("%s: tool failed or leaked (%d) %s" % (os.path.basename(z), r.returncode, r.stderr[-300:]))
            fails += 1
        n_files = bad = 0
        for key, (name, zi) in src.entries.items():
            if not name.lower().endswith(".xml"):
                continue
            n_files += 1
            want, werr = py_dump(name, src.read(name))
            have, herr = got.get(name, ([], "missing"))
            if want != have or (werr is None) != (herr is None):
                bad += 1
                if bad <= 3:
                    print("   %s differs\n   py  %s\n   c++ %s" % (name, (want + [werr])[:4], (have + [herr])[:4]))
        print("%-24s %d XML files, %d differ" % (os.path.basename(z), n_files, bad))
        fails += bad
    print("%d mismatch(es)" % fails if fails else "obey_xml matches ElementTree on every document")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
