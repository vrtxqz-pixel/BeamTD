// Lists a Workshop ZIP the way the phone builder sees it (native/obey_zip.h): the
// top folder, then every entry with its size and SHA-256, or the error. Compared
// with tdmod_pack.Source by tools/test_obey_zip.py.
// Build: c++ -std=c++17 -O2 -Wall -Wextra -Werror -o obey_zip_list tools/obey_zip_list.cpp -lz
#include "../native/obey_zip.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: obey_zip_list <zip> [budget-mb]\n");
        return 2;
    }
    obey::memReset(argc > 2 ? (size_t)atol(argv[2]) << 20 : (size_t)1 << 32, nullptr);
    obey::Source s;
    obey::Err e = obey::Err();
    if (!obey::sourceOpen(s, argv[1], e)) {
        printf("error\t%s\n", e.msg);
        return 0;
    }
    printf("top\t%s\n", s.topFolder);
    obey::Bytes b;
    for (size_t i = 0; i < s.entries.n; ++i) {
        e = obey::Err();
        if (!obey::sourceRead(s, (int)i, b, e)) {
            printf("read-error\t%s\t%s\n", s.entries[i].name, e.msg);
            if (e.fatal) break;
            continue;
        }
        uint8_t d[32];
        char hex[65];
        obey::sha256(b.p, b.n, d);
        obey::hexOf(d, 32, hex);
        printf("%s\t%llu\t%s\n", s.entries[i].name, (unsigned long long)b.n, hex);
    }
    b.release();
    obey::sourceClose(s);
    if (obey::mem().used) printf("leak\t%llu\n", (unsigned long long)obey::mem().used);
    return 0;
}
