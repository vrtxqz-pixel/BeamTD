// Dumps every XML file of a Workshop ZIP as the phone builder parses it
// (native/obey_xml.h): per file "file\t<name>" then the tree as indented
// "tag k=v ..." lines, or "error\t<message>". tools/test_obey_xml.py compares
// it with tdmod_pack.parse_xml_bytes (ElementTree).
// Build: c++ -std=c++17 -O2 -Wall -Wextra -Werror -o obey_xml_dump tools/obey_xml_dump.cpp -lz
#include "../native/obey_xml.h"
#include "../native/obey_zip.h"

static void esc(const char* s) {  // one line per node: \ \n \t escaped
    for (; *s; ++s) {
        if (*s == '\\') printf("\\\\");
        else if (*s == '\n') printf("\\n");
        else if (*s == '\t') printf("\\t");
        else putchar(*s);
    }
}

static void dump(const obey::XNode* n, int depth) {
    printf("%*s", depth, "");
    esc(n->tag);
    for (int i = 0; i < n->nattrs; ++i) {
        printf("\t");
        esc(n->attrs[i].key);
        printf("=");
        esc(n->attrs[i].val);
    }
    printf("\n");
    for (int i = 0; i < n->nkids; ++i) dump(n->kids[i], depth + 1);
}

static void parse(const char* name, const uint8_t* d, size_t n) {
    obey::XDoc doc;
    obey::Err e = obey::Err();
    printf("file\t%s\n", name);
    if (!obey::xmlParse(d, n, name, doc, e)) {
        printf("error\t%s\n", e.msg);
        return;
    }
    printf("replaced\t%d\n", doc.replaced ? 1 : 0);
    dump(doc.root, 0);
    obey::xmlFree(doc);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: obey_xml_dump <zip> | --file <xml>...\n");
        return 2;
    }
    obey::memReset((size_t)1 << 32, nullptr);
    if (!strcmp(argv[1], "--file")) {
        for (int i = 2; i < argc; ++i) {
            FILE* f = fopen(argv[i], "rb");
            if (!f) continue;
            obey::Bytes b;
            uint8_t buf[65536];
            size_t k;
            while ((k = fread(buf, 1, sizeof buf, f)) > 0) b.add(buf, k);
            fclose(f);
            const char* base = strrchr(argv[i], '/');
            parse(base ? base + 1 : argv[i], b.p ? b.p : (const uint8_t*)"", b.n);
            b.release();
        }
    } else {
        obey::Source s;
        obey::Err e = obey::Err();
        if (!obey::sourceOpen(s, argv[1], e)) { printf("zip-error\t%s\n", e.msg); return 0; }
        obey::Bytes b;
        for (size_t i = 0; i < s.entries.n; ++i) {
            const char* nm = s.entries[i].name;
            size_t l = strlen(nm);
            if (l < 4 || strcasecmp(nm + l - 4, ".xml")) continue;
            e = obey::Err();
            if (!obey::sourceRead(s, (int)i, b, e)) { printf("file\t%s\nread-error\n", nm); continue; }
            parse(nm, b.p, b.n);
        }
        b.release();
        obey::sourceClose(s);
    }
    if (obey::mem().used) printf("leak\t%llu\n", (unsigned long long)obey::mem().used);
    return 0;
}
