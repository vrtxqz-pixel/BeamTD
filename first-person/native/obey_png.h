// Obey builder input: heightmap PNGs for the phone, decoded to the colour channels
// Pillow's convert("RGBA") gives (tdmod_pack.Converter.heightmap reads red, green and
// blue). 8-bit gray/RGB/palette/gray+alpha/RGBA and 1/2/4-bit gray and palette,
// plain or Adam7; low-bit gray scaled to 0..255 and palette indices past PLTE black,
// as Pillow does. 16-bit images are refused (the Python obey path refuses them too).
#pragma once
#include "obey_mem.h"

namespace obey {

struct Image {
    int w = 0, h = 0;
    uint8_t* rgb = nullptr;  // w*h*3, rows top to bottom (tracked allocation)
};

inline void imageFree(Image& im) {
    xfree(im.rgb);
    im = Image();
}

inline bool isPng(const uint8_t* d, size_t n) { return n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8); }

inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// The size from IHDR, before anything is decoded (the converter checks it first).
inline bool pngSize(const uint8_t* d, size_t n, int* w, int* h) {
    if (!isPng(d, n) || n < 33 || memcmp(d + 12, "IHDR", 4) || be32(d + 8) != 13) return false;
    uint32_t W = be32(d + 16), H = be32(d + 20);
    if (!W || !H || W > 0x7fffffff || H > 0x7fffffff) return false;
    *w = (int)W;
    *h = (int)H;
    return true;
}

inline bool pngDecode(const uint8_t* d, size_t n, Image& im, Err& e, uint64_t maxPixels, const Progress* prog = nullptr) {
    im = Image();
    if (!isPng(d, n)) return fail(e, "cannot identify image file");
    uint32_t W = 0, H = 0;
    int depth = 0, ctype = -1, interlace = 0;
    uint8_t plte[768];
    int plteN = 0;
    Bytes idat;
    bool ok = true, ended = false, first = true;
    for (size_t p = 8; ok && !ended;) {
        if (p + 12 > n) { ok = fail(e, "image file is truncated"); break; }
        uint32_t len = be32(d + p);
        const uint8_t* type = d + p + 4;
        if (len > n || p + 12 + len > n) { ok = fail(e, "image file is truncated"); break; }
        const uint8_t* body = d + p + 8;
        uint32_t crc = (uint32_t)crc32(crc32(0, nullptr, 0), type, len + 4);
        if (crc != be32(body + len)) { ok = fail(e, "broken PNG file (bad header checksum in %.4s)", (const char*)type); break; }
        if (first && memcmp(type, "IHDR", 4)) { ok = fail(e, "broken PNG file (IHDR missing)"); break; }
        if (!memcmp(type, "IHDR", 4)) {
            if (!first || len != 13) { ok = fail(e, "broken PNG file (bad IHDR)"); break; }
            W = be32(body);
            H = be32(body + 4);
            depth = body[8];
            ctype = body[9];
            interlace = body[12];
            if (!W || !H || W > 0x7fffffff || H > 0x7fffffff || body[10] || body[11] || interlace > 1) {
                ok = fail(e, "broken PNG file (bad IHDR)");
                break;
            }
            if (depth == 16) { ok = fail(e, "16-bit heightmap images are not supported"); break; }
            bool good = (ctype == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                        (ctype == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                        ((ctype == 2 || ctype == 4 || ctype == 6) && depth == 8);
            if (!good) { ok = fail(e, "unsupported PNG colour type %d / bit depth %d", ctype, depth); break; }
            if ((uint64_t)W * H > maxPixels) { ok = fail(e, "image too large (%u x %u)", W, H); break; }
        } else if (!memcmp(type, "PLTE", 4)) {
            if (len % 3 || len > 768) { ok = fail(e, "broken PNG file (bad PLTE)"); break; }
            memcpy(plte, body, len);
            plteN = (int)(len / 3);
        } else if (!memcmp(type, "IDAT", 4)) {
            if (!idat.add(body, len)) ok = fail(e, "out of memory");
        } else if (!memcmp(type, "IEND", 4)) {
            ended = true;
        } else if (!(type[0] & 0x20)) {
            ok = fail(e, "broken PNG file (unknown critical chunk %.4s)", (const char*)type);
        }
        first = false;
        p += 12 + len;
    }
    if (ok && ctype == 3 && !plteN) ok = fail(e, "broken PNG file (no palette)");
    if (ok && !idat.n) ok = fail(e, "image file is truncated");
    int channels = ctype == 2 ? 3 : ctype == 4 ? 2 : ctype == 6 ? 4 : 1;
    size_t bitsPerPixel = (size_t)channels * (size_t)depth, bpp = bitsPerPixel < 8 ? 1 : bitsPerPixel / 8;
    // the filtered data size over all passes
    static const int x0s[7] = {0, 4, 0, 2, 0, 1, 0}, y0s[7] = {0, 0, 4, 0, 2, 0, 1}, dxs[7] = {8, 8, 4, 4, 2, 2, 1}, dys[7] = {8, 8, 8, 4, 4, 2, 2};
    uint64_t total = 0;
    int passes = interlace ? 7 : 1;
    for (int pass = 0; ok && pass < passes; ++pass) {
        uint64_t pw = interlace ? (W + (uint64_t)dxs[pass] - 1 - (uint64_t)x0s[pass]) / (uint64_t)dxs[pass] : W;
        uint64_t ph = interlace ? (H + (uint64_t)dys[pass] - 1 - (uint64_t)y0s[pass]) / (uint64_t)dys[pass] : H;
        if (W <= (uint32_t)x0s[pass]) pw = 0;
        if (H <= (uint32_t)y0s[pass]) ph = 0;
        if (pw && ph) total += ph * (1 + (pw * bitsPerPixel + 7) / 8);
    }
    uint8_t* raw = ok ? (uint8_t*)xmalloc((size_t)total + 1) : nullptr;
    if (ok && !raw) ok = fail(e, "out of memory");
    if (ok) {
        z_stream z;
        memset(&z, 0, sizeof z);
        z.zalloc = zAlloc;
        z.zfree = zFree;
        if (inflateInit(&z) != Z_OK) ok = fail(e, "out of memory");
        else {
            z.next_in = idat.p;
            z.avail_in = (uInt)idat.n;
            z.next_out = raw;
            z.avail_out = (uInt)total;
            int r = inflate(&z, Z_FINISH);
            if (z.total_out != total || (r != Z_STREAM_END && r != Z_BUF_ERROR && r != Z_OK)) ok = fail(e, "image file is truncated");
            inflateEnd(&z);
        }
    }
    idat.release();
    if (ok) {
        im.rgb = (uint8_t*)xmalloc((size_t)W * H * 3);
        if (!im.rgb) ok = fail(e, "out of memory");
        else memset(im.rgb, 0, (size_t)W * H * 3);
    }
    uint8_t* prev = nullptr;
    size_t off = 0;
    for (int pass = 0; ok && pass < passes; ++pass) {
        uint64_t pw = interlace ? (W + (uint64_t)dxs[pass] - 1 - (uint64_t)x0s[pass]) / (uint64_t)dxs[pass] : W;
        uint64_t ph = interlace ? (H + (uint64_t)dys[pass] - 1 - (uint64_t)y0s[pass]) / (uint64_t)dys[pass] : H;
        if (W <= (uint32_t)x0s[pass]) pw = 0;
        if (H <= (uint32_t)y0s[pass]) ph = 0;
        if (!pw || !ph) continue;
        size_t stride = (size_t)((pw * bitsPerPixel + 7) / 8);
        xfree(prev);
        prev = (uint8_t*)xcalloc(stride);
        if (!prev) { ok = fail(e, "out of memory"); break; }
        for (uint64_t y = 0; ok && y < ph; ++y) {
            if (!(y & 63) && cancelled(prog)) { ok = cancelErr(e); break; }
            uint8_t f = raw[off];
            uint8_t* row = raw + off + 1;
            off += 1 + stride;
            for (size_t x = 0; x < stride; ++x) {
                int a = x >= bpp ? row[x - bpp] : 0, b = prev[x], c = x >= bpp ? prev[x - bpp] : 0;
                int v;
                switch (f) {
                    case 0: v = 0; break;
                    case 1: v = a; break;
                    case 2: v = b; break;
                    case 3: v = (a + b) / 2; break;
                    case 4: {
                        int pp = a + b - c, pa = pp > a ? pp - a : a - pp, pb = pp > b ? pp - b : b - pp, pc = pp > c ? pp - c : c - pp;
                        v = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                        break;
                    }
                    default: v = -1;
                }
                if (v < 0) { ok = fail(e, "broken PNG file (bad filter type %d)", f); break; }
                row[x] = (uint8_t)(row[x] + v);
            }
            if (!ok) break;
            memcpy(prev, row, stride);
            uint64_t yy = interlace ? (uint64_t)y0s[pass] + y * (uint64_t)dys[pass] : y;
            for (uint64_t x = 0; x < pw; ++x) {
                uint64_t xx = interlace ? (uint64_t)x0s[pass] + x * (uint64_t)dxs[pass] : x;
                uint8_t* o = im.rgb + (yy * W + xx) * 3;
                if (depth < 8) {
                    size_t bit = (size_t)x * (size_t)depth;
                    unsigned v = (unsigned)(row[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
                    if (ctype == 0) {
                        uint8_t g = (uint8_t)(v * 255 / ((1u << depth) - 1));
                        o[0] = o[1] = o[2] = g;
                    } else if ((int)v < plteN) {
                        memcpy(o, plte + v * 3, 3);
                    }
                } else if (ctype == 0 || ctype == 4) {
                    o[0] = o[1] = o[2] = row[x * (uint64_t)channels];
                } else if (ctype == 3) {
                    unsigned v = row[x];
                    if ((int)v < plteN) memcpy(o, plte + v * 3, 3);
                } else {
                    memcpy(o, row + x * (uint64_t)channels, 3);
                }
            }
        }
    }
    xfree(prev);
    xfree(raw);
    if (!ok) { imageFree(im); return false; }
    im.w = (int)W;
    im.h = (int)H;
    return true;
}

}  // namespace obey
