// Decodes PNG files like the phone builder (native/obey_png.h) and prints
// "name\tw\th\tsha256(rgb)" or "name\terror\t<message>". tools/test_obey_png.py
// compares it with Pillow's convert("RGBA") colour channels.
// Build: c++ -std=c++17 -O2 -Wall -Wextra -Werror -o obey_png_dump tools/obey_png_dump.cpp -lz
#include "../native/obey_png.h"
#include "../native/obey_zip.h"

static void one(const char* name, const uint8_t* d, size_t n) {
    obey::Image im;
    obey::Err e = obey::Err();
    if (!obey::pngDecode(d, n, im, e, 64ull << 20)) {
        printf("%s\terror\t%s\n", name, e.msg);
        return;
    }
    uint8_t h[32];
    char hex[65];
    obey::sha256(im.rgb, (size_t)im.w * im.h * 3, h);
    obey::hexOf(h, 32, hex);
    printf("%s\t%d\t%d\t%s\n", name, im.w, im.h, hex);
    obey::imageFree(im);
}

int main(int argc, char** argv) {
    obey::memReset((size_t)1 << 32, nullptr);
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        size_t l = strlen(a);
        if (l > 4 && !strcasecmp(a + l - 4, ".zip")) {
            obey::Source s;
            obey::Err e = obey::Err();
            if (!obey::sourceOpen(s, a, e)) continue;
            obey::Bytes b;
            for (size_t k = 0; k < s.entries.n; ++k) {
                const char* nm = s.entries[k].name;
                size_t m = strlen(nm);
                if (m < 4 || strcasecmp(nm + m - 4, ".png")) continue;
                e = obey::Err();
                if (obey::sourceRead(s, (int)k, b, e)) one(nm, b.p, b.n);
            }
            b.release();
            obey::sourceClose(s);
            continue;
        }
        FILE* f = fopen(a, "rb");
        if (!f) continue;
        obey::Bytes b;
        uint8_t buf[65536];
        size_t k;
        while ((k = fread(buf, 1, sizeof buf, f)) > 0) b.add(buf, k);
        fclose(f);
        const char* base = strrchr(a, '/');
        one(base ? base + 1 : a, b.p ? b.p : (const uint8_t*)"", b.n);
        b.release();
    }
    if (obey::mem().used) printf("leak\t%llu\n", (unsigned long long)obey::mem().used);
    return 0;
}
