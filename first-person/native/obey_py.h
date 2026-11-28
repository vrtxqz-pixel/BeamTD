// Obey builder: CPython 3.12 semantics the converter's output depends on - str
// methods on Unicode text (split/strip whitespace, decimal digits), float(),
// round(), repr() of floats, math.dist, min/max, json.dumps(indent=2) - so the C++
// builder writes the same bytes as tools/tdmod_pack.py convert-map --obey.
#pragma once
#include "obey_mem.h"
#include "obey_uni.h"
#include "obey_zip.h"  // pyRepr

namespace obey {

// ---- Unicode -----------------------------------------------------------------------
// Next code point of UTF-8 text as bytes.decode("utf-8", "replace") reads it:
// U+FFFD for each maximal invalid subpart.
inline uint32_t u8next(const uint8_t*& p, const uint8_t* end) {
    uint32_t b0 = *p;
    if (b0 < 0x80) { ++p; return b0; }
    auto cont = [&](size_t k, uint32_t lo, uint32_t hi) { return p + k < end && p[k] >= lo && p[k] <= hi; };
    if (b0 < 0xC2 || b0 > 0xF4) { ++p; return 0xFFFD; }
    if (b0 < 0xE0) {
        if (!cont(1, 0x80, 0xBF)) { ++p; return 0xFFFD; }
        uint32_t c = ((b0 & 0x1F) << 6) | (p[1] & 0x3F);
        p += 2;
        return c;
    }
    if (b0 < 0xF0) {
        if (!cont(1, b0 == 0xE0 ? 0xA0 : 0x80, b0 == 0xED ? 0x9F : 0xBF)) { ++p; return 0xFFFD; }
        if (!cont(2, 0x80, 0xBF)) { p += 2; return 0xFFFD; }
        uint32_t c = ((b0 & 0x0F) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3F);
        p += 3;
        return c;
    }
    if (!cont(1, b0 == 0xF0 ? 0x90 : 0x80, b0 == 0xF4 ? 0x8F : 0xBF)) { ++p; return 0xFFFD; }
    if (!cont(2, 0x80, 0xBF)) { p += 2; return 0xFFFD; }
    if (!cont(3, 0x80, 0xBF)) { p += 3; return 0xFFFD; }
    uint32_t c = ((b0 & 0x07) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3F);
    p += 4;
    return c;
}
inline int u8put(uint32_t c, char* o) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | ((c >> 6) & 0x3F)); o[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((c >> 6) & 0x3F)); o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}
// bytes.decode("utf-8", "replace") as a new UTF-8 string (embedded NULs kept; *len).
inline char* decodeReplace(const uint8_t* b, size_t n, size_t* len) {
    char* out = (char*)xmalloc(n * 3 + 1);
    if (!out) return nullptr;
    size_t k = 0;
    const uint8_t* p = b;
    while (p < b + n) k += (size_t)u8put(u8next(p, b + n), out + k);
    out[k] = 0;
    if (len) *len = k;
    return out;
}

template <size_t N>
inline bool inSorted(const uint32_t (&a)[N], uint32_t c) {
    size_t lo = 0, hi = N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (a[m] == c) return true;
        if (a[m] < c) lo = m + 1; else hi = m;
    }
    return false;
}
inline bool pySpace(uint32_t c) { return inSorted(uni::kSpace, c); }  // str.isspace()
inline int pyDigit(uint32_t c) {  // decimal value of a Nd character, else -1
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c < 0x80) return -1;
    size_t lo = 0, hi = sizeof uni::kDigitZero / sizeof uni::kDigitZero[0];
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (uni::kDigitZero[m] + 10 <= c) lo = m + 1;
        else if (uni::kDigitZero[m] > c) hi = m;
        else return (int)(c - uni::kDigitZero[m]);
    }
    return -1;
}
inline bool pyWord(uint32_t c) {  // re's \w for str patterns
    size_t lo = 0, hi = sizeof uni::kWord / sizeof uni::kWord[0] / 2;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (uni::kWord[2 * m + 1] < c) lo = m + 1;
        else if (uni::kWord[2 * m] > c) hi = m;
        else return true;
    }
    return false;
}
// NFKD(c).encode("ascii", "ignore") for a non-ASCII character (may be empty).
inline const char* nfkdAscii(uint32_t c, size_t* n) {
    size_t lo = 0, hi = sizeof uni::kNfkdCp / sizeof uni::kNfkdCp[0];
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (uni::kNfkdCp[m] == c) {
            *n = uni::kNfkdOff[m + 1] - uni::kNfkdOff[m];
            return uni::kNfkdPool + uni::kNfkdOff[m];
        }
        if (uni::kNfkdCp[m] < c) lo = m + 1; else hi = m;
    }
    *n = 0;
    return "";
}

// A (pointer, length) view of UTF-8 text.
struct Str {
    const char* p;
    size_t n;
};
inline Str S(const char* s) { return Str{s ? s : "", s ? strlen(s) : 0}; }
inline bool eq(Str a, const char* b) { size_t n = strlen(b); return a.n == n && !memcmp(a.p, b, n); }

// str.split(): calls fn(token) for each whitespace-separated token; stops when fn returns false.
template <class F>
inline void pySplit(Str s, F fn) {
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    while (p < end) {
        const uint8_t* q = p;
        uint32_t c = u8next(q, end);
        if (pySpace(c)) { p = q; continue; }
        const uint8_t* start = p;
        while (p < end) {
            q = p;
            c = u8next(q, end);
            if (pySpace(c)) break;
            p = q;
        }
        if (!fn(Str{(const char*)start, (size_t)(p - start)})) return;
    }
}
// str.strip() (whitespace)
inline Str pyStrip(Str s) {
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    while (p < end) {
        const uint8_t* q = p;
        if (!pySpace(u8next(q, end))) break;
        p = q;
    }
    const uint8_t* last = p;  // end of the last non-space character
    for (const uint8_t* q = p; q < end;) {
        bool sp = pySpace(u8next(q, end));
        if (!sp) last = q;
    }
    return Str{(const char*)p, (size_t)(last - p)};
}
// s.lower() where only the ASCII result matters (searching ASCII words, comparing to
// ASCII constants): ASCII lower-cased, U+212A KELVIN SIGN -> 'k', U+0130 -> "i" U+0307,
// any other character -> U+FFFD (its lower case is never ASCII). Returns a new string.
inline char* lowerAscii(Str s) {
    char* out = (char*)xmalloc(s.n * 2 + 4);
    if (!out) return nullptr;
    size_t k = 0;
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    while (p < end) {
        uint32_t c = u8next(p, end);
        if (c < 0x80) out[k++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        else if (c == 0x212A) out[k++] = 'k';
        else if (c == 0x130) { out[k++] = 'i'; k += (size_t)u8put(0x307, out + k); }
        else k += (size_t)u8put(0xFFFD, out + k);
    }
    out[k] = 0;
    return out;
}
// ASCII-only case-insensitive equality: `k.lower() == word` for an ASCII lower-case word.
inline bool lowerEq(const char* k, const char* word) {
    for (;; ++k, ++word) {
        unsigned char a = (unsigned char)*k;
        if (a >= 0x80) return false;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
        if (a != (unsigned char)*word) return false;
        if (!a) return true;
    }
}
inline bool contains(const char* hay, const char* needle) { return strstr(hay, needle) != nullptr; }

// Code-point length and the byte offset of code point k (s[:k]).
inline size_t u8prefix(Str s, size_t chars) {
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    for (size_t i = 0; i < chars && p < end; ++i) u8next(p, end);
    return (size_t)(p - (const uint8_t*)s.p);
}

// ---- numbers -------------------------------------------------------------------------
// float(str) of CPython 3.12. Returns false where Python raises ValueError.
inline bool pyFloat(Str s, double* out) {
    // _PyUnicode_TransformDecimalAndSpaceToASCII, then strip ASCII whitespace
    char stack[128];
    char* t = s.n * 1 + 1 <= sizeof stack ? stack : (char*)xmalloc(s.n + 1);
    if (!t) return false;
    size_t k = 0;
    bool ok = true;
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    while (p < end) {
        uint32_t c = u8next(p, end);
        if (c < 127) t[k++] = (char)c;
        else if (pySpace(c)) t[k++] = ' ';
        else {
            int d = pyDigit(c);
            t[k++] = d >= 0 ? (char)('0' + d) : '?';
        }
    }
    t[k] = 0;
    auto sp = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; };
    size_t a = 0, b = k;
    while (a < b && sp(t[a])) ++a;
    while (b > a && sp(t[b - 1])) --b;
    char clean[400];
    char* c = b - a + 1 <= sizeof clean ? clean : (char*)xmalloc(b - a + 1);
    if (!c) { if (t != stack) xfree(t); return false; }
    size_t m = 0, i = a;
    if (i < b && memchr(t + a, 0, b - a)) ok = false;
    if (ok && i < b && (t[i] == '+' || t[i] == '-')) c[m++] = t[i++];
    auto word = [&](const char* w) {
        size_t n = strlen(w);
        if (b - i != n) return false;
        for (size_t j = 0; j < n; ++j) {
            char x = t[i + j];
            if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
            if (x != w[j]) return false;
        }
        return true;
    };
    if (!ok) {
    } else if (word("inf") || word("infinity")) {
        *out = c[0] == '-' ? -INFINITY : INFINITY;
    } else if (word("nan")) {
        *out = c[0] == '-' ? -NAN : NAN;
    } else {
        // digits with single underscores between digits (PEP 515)
        auto digits = [&]() {
            size_t n0 = m;
            if (i >= b || t[i] < '0' || t[i] > '9') return false;
            while (i < b) {
                if (t[i] >= '0' && t[i] <= '9') c[m++] = t[i++];
                else if (t[i] == '_' && i + 1 < b && t[i + 1] >= '0' && t[i + 1] <= '9') ++i;
                else break;
            }
            return m > n0;
        };
        bool intPart = i < b && t[i] >= '0' && t[i] <= '9' ? digits() : false;
        bool fracPart = false;
        if (i < b && t[i] == '.') {
            c[m++] = t[i++];
            if (i < b && t[i] >= '0' && t[i] <= '9') fracPart = digits();
        }
        ok = intPart || fracPart;
        if (ok && i < b && (t[i] == 'e' || t[i] == 'E')) {
            c[m++] = t[i++];
            if (i < b && (t[i] == '+' || t[i] == '-')) c[m++] = t[i++];
            ok = digits();
        }
        if (ok && i != b) ok = false;
        if (ok) {
            c[m] = 0;
            *out = strtod(c, nullptr);
        }
    }
    if (c != clean) xfree(c);
    if (t != stack) xfree(t);
    return ok;
}
inline bool pyFloat(const char* s, double* out) { return pyFloat(S(s), out); }

// tdmod_pack._NUM_PREFIX.match(tok): [+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)? (Unicode \d).
// Returns the matched byte length (0: no match).
inline size_t numPrefix(Str s) {
    const uint8_t *b = (const uint8_t*)s.p, *end = b + s.n, *p = b;
    auto digit = [&](const uint8_t* at, const uint8_t** next) {
        if (at >= end) return false;
        const uint8_t* q = at;
        if (pyDigit(u8next(q, end)) < 0) return false;
        *next = q;
        return true;
    };
    auto digits = [&]() { int n = 0; const uint8_t* q; while (digit(p, &q)) { p = q; ++n; } return n; };
    if (p < end && (*p == '+' || *p == '-')) ++p;
    const uint8_t* q;
    if (digit(p, &q)) {
        digits();
        if (p < end && *p == '.') { ++p; digits(); }
    } else if (p < end && *p == '.' && digit(p + 1, &q)) {
        ++p;
        digits();
    } else {
        return 0;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        const uint8_t* save = p;
        ++p;
        if (p < end && (*p == '+' || *p == '-')) ++p;
        if (!digits()) p = save;
    }
    return (size_t)(p - b);
}

// tdmod_pack.nums(s, n, fallback). Raises ConvertError "invalid numeric attribute %r".
inline bool nums(Str s, bool present, int n, double fallback, double* out, Err& e) {
    for (int i = 0; i < n; ++i) out[i] = present ? 0.0 : fallback;
    if (!present) return true;
    int k = 0;
    pySplit(s, [&](Str tok) {
        size_t m = numPrefix(tok);
        double v = 0.0;
        if (m) pyFloat(Str{tok.p, m}, &v);
        out[k++] = v;
        return k < n;
    });
    for (int i = 0; i < n; ++i) {
        if (!isfinite(out[i])) {
            char* z = (char*)xmalloc(s.n + 1);
            char rep[200];
            if (z) {
                memcpy(z, s.p, s.n);
                z[s.n] = 0;
                pyRepr(z, rep, sizeof rep);
                xfree(z);
            } else {
                rep[0] = 0;
            }
            return fail(e, "invalid numeric attribute %s", rep);
        }
    }
    return true;
}
inline bool nums(const char* s, int n, double fallback, double* out, Err& e) { return nums(S(s), s != nullptr, n, fallback, out, e); }

// Python's min(a, b) / max(a, b): the first argument unless the second compares smaller/larger.
inline double pyMin(double a, double b) { return b < a ? b : a; }
inline double pyMax(double a, double b) { return b > a ? b : a; }
// numpy.maximum (NaN propagates)
inline double npMaximum(double a, double b) { return (a >= b || a != a) ? a : b; }
inline float npMaximumF(float a, float b) { return (a >= b || a != a) ? a : b; }

// math.floor()/int() of a float: Python ints are unbounded, so huge values are kept
// as (integral) doubles; inf and NaN raise.
inline bool pyFloor(double x, double* out, Err& e) {
    if (x != x) return fatal(e, "cannot convert float NaN to integer");
    if (isinf(x)) return fatal(e, "cannot convert float infinity to integer");
    *out = floor(x);
    return true;
}
inline bool pyCeil(double x, double* out, Err& e) {
    if (x != x) return fatal(e, "cannot convert float NaN to integer");
    if (isinf(x)) return fatal(e, "cannot convert float infinity to integer");
    *out = ceil(x);
    return true;
}
// Python's a // b for ints (b > 0)
inline int64_t floordiv(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

// math.dist for 3-vectors (CPython 3.12 vector_norm).
inline double vectorNorm(int n, double* vec, double max, bool foundNan) {
    if (isinf(max)) return max;
    if (foundNan) return NAN;
    if (max == 0.0 || n <= 1) return max;
    int maxE;
    frexp(max, &maxE);
    if (maxE < -1023) {
        for (int i = 0; i < n; ++i) vec[i] /= 2.2250738585072014e-308;
        return 2.2250738585072014e-308 * vectorNorm(n, vec, max / 2.2250738585072014e-308, foundNan);
    }
    double scale = ldexp(1.0, -maxE), csum = 1.0, frac1 = 0.0, frac2 = 0.0;
    for (int i = 0; i < n; ++i) {
        double x = vec[i] * scale;
        double hi = x * x, lo = fma(x, x, -hi);
        double s = csum + hi, sl = (csum - s) + hi;
        csum = s;
        frac1 += lo;
        frac2 += sl;
    }
    double h = sqrt(csum - 1.0 + (frac1 + frac2));
    double hi = -h * h, lo = fma(-h, h, -hi);
    double s = csum + hi, sl = (csum - s) + hi;
    csum = s;
    frac1 += lo;
    frac2 += sl;
    double x = csum - 1.0 + (frac1 + frac2);
    h += x / (2.0 * h);
    return h / scale;
}
inline double pyDist(const double* p, const double* q) {
    double d[3], max = 0.0;
    bool nan = false;
    for (int i = 0; i < 3; ++i) {
        d[i] = fabs(p[i] - q[i]);
        nan |= d[i] != d[i];
        if (d[i] > max) max = d[i];
    }
    return vectorNorm(3, d, max, nan);
}

// round(x, nd): the double nearest the correctly rounded decimal.
inline double pyRound(double x, int nd) {
    if (!isfinite(x)) return x;
    char buf[400];
    snprintf(buf, sizeof buf, "%.*f", nd, x);
    return strtod(buf, nullptr);
}

// repr(float): shortest round-trip digits, Python's layout.
inline void floatRepr(double x, char* out, size_t n) {
    if (x != x) { snprintf(out, n, "nan"); return; }
    if (isinf(x)) { snprintf(out, n, x < 0 ? "-inf" : "inf"); return; }
    if (x == 0) { snprintf(out, n, signbit(x) ? "-0.0" : "0.0"); return; }
    char buf[48], digits[24];
    int exp10 = 0, nd = 0;
    for (int prec = 1; prec <= 17; ++prec) {
        snprintf(buf, sizeof buf, "%.*e", prec - 1, x);
        bool hit = strtod(buf, nullptr) == x;
        if (!hit && prec < 17) {
            // the nearest prec-digit decimal may miss where its neighbour still rounds to x
            // (the interval of a power of two is lopsided): try both neighbours
            char* e = strchr(buf, 'e');
            int ex = atoi(e + 1);
            char mant[24];
            int mk = 0;
            for (char* q = buf; q < e; ++q)
                if (*q >= '0' && *q <= '9') mant[mk++] = *q;
            mant[mk] = 0;
            for (int dir = -1; dir <= 1 && !hit; dir += 2) {
                char m2[24];
                memcpy(m2, mant, (size_t)mk + 1);
                int ex2 = ex, i = mk - 1;
                if (dir > 0) {
                    while (i >= 0 && m2[i] == '9') m2[i--] = '0';
                    if (i < 0) { m2[0] = '1'; ex2++; } else m2[i]++;
                } else {
                    while (i >= 0 && m2[i] == '0') m2[i--] = '9';
                    if (i < 0) continue;
                    m2[i]--;
                    if (m2[0] == '0') {
                        if (mk == 1) continue;
                        memmove(m2, m2 + 1, (size_t)mk);
                        m2[mk - 1] = '9';
                        ex2--;
                    }
                }
                char b2[48];
                snprintf(b2, sizeof b2, "%s%c.%se%d", x < 0 ? "-" : "", m2[0], m2 + 1, ex2);
                if (strtod(b2, nullptr) == x) {
                    hit = true;
                    snprintf(buf, sizeof buf, "%s", b2);
                }
            }
        }
        if (hit) break;
    }
    char* e = strchr(buf, 'e');
    exp10 = atoi(e + 1);
    for (char* q = buf; q < e; ++q)
        if (*q >= '0' && *q <= '9') digits[nd++] = *q;
    while (nd > 1 && digits[nd - 1] == '0') --nd;
    digits[nd] = 0;
    int decpt = exp10 + 1;  // value = 0.digits * 10^decpt
    size_t k = 0;
    char o[64];
    if (x < 0) o[k++] = '-';
    if (decpt > -4 && decpt <= 16) {
        if (decpt <= 0) {
            o[k++] = '0';
            o[k++] = '.';
            for (int i = 0; i < -decpt; ++i) o[k++] = '0';
            for (int i = 0; i < nd; ++i) o[k++] = digits[i];
        } else {
            for (int i = 0; i < decpt; ++i) o[k++] = i < nd ? digits[i] : '0';
            o[k++] = '.';
            if (nd > decpt) for (int i = decpt; i < nd; ++i) o[k++] = digits[i];
            else o[k++] = '0';
        }
        o[k] = 0;
    } else {
        o[k++] = digits[0];
        if (nd > 1) {
            o[k++] = '.';
            for (int i = 1; i < nd; ++i) o[k++] = digits[i];
        }
        snprintf(o + k, sizeof o - k, "e%c%02d", decpt - 1 < 0 ? '-' : '+', abs(decpt - 1));
    }
    snprintf(out, n, "%s", o);
}

// ---- json.dumps(obj, indent=2) -------------------------------------------------------
struct Json {
    Bytes* b;
    int depth = 0;
    int count[64] = {0};
    bool ok = true;
    bool keyPending = false;
    void item() {
        if (keyPending) { keyPending = false; return; }
        if (depth > 0) {
            if (count[depth]++) ok &= b->addc(',');
            ok &= b->addc('\n');
            for (int i = 0; i < depth * 2; ++i) ok &= b->addc(' ');
        }
    }
    void str(Str s) {  // ensure_ascii
        ok &= b->addc('"');
        const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
        while (p < end) {
            uint32_t c = u8next(p, end);
            char t[16];
            if (c == '"') ok &= b->add("\\\"");
            else if (c == '\\') ok &= b->add("\\\\");
            else if (c == '\n') ok &= b->add("\\n");
            else if (c == '\r') ok &= b->add("\\r");
            else if (c == '\t') ok &= b->add("\\t");
            else if (c == '\b') ok &= b->add("\\b");
            else if (c == '\f') ok &= b->add("\\f");
            else if (c >= 0x20 && c < 0x7F) ok &= b->addc((char)c);
            else if (c < 0x10000) { snprintf(t, sizeof t, "\\u%04x", c); ok &= b->add(t); }
            else {
                uint32_t v = c - 0x10000;
                snprintf(t, sizeof t, "\\u%04x\\u%04x", 0xD800 + (v >> 10), 0xDC00 + (v & 0x3FF));
                ok &= b->add(t);
            }
        }
        ok &= b->addc('"');
    }
    void key(const char* k) {
        item();
        str(S(k));
        ok &= b->add(": ");
        keyPending = true;
    }
    void open(char c) {
        item();
        ok &= b->addc(c);
        if (depth < 63) count[++depth] = 0;
    }
    void close(char c) {
        if (count[depth]) {
            ok &= b->addc('\n');
            for (int i = 0; i < (depth - 1) * 2; ++i) ok &= b->addc(' ');
        }
        --depth;
        ok &= b->addc(c);
    }
    void obj() { open('{'); }
    void endObj() { close('}'); }
    void arr() { open('['); }
    void endArr() { close(']'); }
    void s(const char* v) { item(); if (v) str(S(v)); else ok &= b->add("null"); }
    void s(Str v) { item(); str(v); }
    void i(int64_t v) { item(); ok &= b->addf("%lld", (long long)v); }
    void f(double v) {
        item();
        char t[40];
        if (v != v) snprintf(t, sizeof t, "NaN");
        else if (isinf(v)) snprintf(t, sizeof t, v < 0 ? "-Infinity" : "Infinity");
        else floatRepr(v, t, sizeof t);
        ok &= b->add(t);
    }
    void bl(bool v) { item(); ok &= b->add(v ? "true" : "false"); }
    void null() { item(); ok &= b->add("null"); }
};

// ---- text helpers of convert_map ----------------------------------------------------
// tdmod_pack.ascii_text(s, limit, default) into out (printable ASCII).
inline void asciiText(Str s, size_t limit, const char* dflt, char* out, size_t outCap) {
    char* t = (char*)xmalloc(s.n * 4 + 8);
    if (!t) { snprintf(out, outCap, "%s", dflt); return; }
    size_t k = 0;
    const uint8_t *p = (const uint8_t*)s.p, *end = p + s.n;
    while (p < end) {
        uint32_t c = u8next(p, end);
        const char* a;
        size_t an;
        char one;
        if (c < 0x80) { one = (char)c; a = &one; an = 1; }
        else a = nfkdAscii(c, &an);
        for (size_t j = 0; j < an; ++j) {
            char x = a[j];
            x = (x >= 32 && x < 127) ? x : ' ';
            if (x == ' ' && k && t[k - 1] == ' ') continue;  // re.sub(r"[ \t]+", " ")
            t[k++] = x;
        }
    }
    size_t a0 = 0, b0 = k;
    while (a0 < b0 && t[a0] == ' ') ++a0;
    while (b0 > a0 && t[b0 - 1] == ' ') --b0;
    size_t n = b0 - a0 < limit ? b0 - a0 : limit;
    while (n && t[a0 + n - 1] == ' ') --n;
    if (!n) snprintf(out, outCap, "%s", dflt);
    else snprintf(out, outCap, "%.*s", (int)n, t + a0);
    xfree(t);
}

}  // namespace obey
