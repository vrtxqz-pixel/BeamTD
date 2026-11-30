// The engine's own shaders, corrected as it compiles them (glShaderSource, hooked in fp_shim.cpp).
//
// Normal smoothing: the pass that smooths the G-buffer's normals for pixels nearer than its
// maxSmoothDist (4 m along the view) added and normalised them as the G-buffer stores them
// (n * 0.5 + 0.5), not as normals. Everything within 4 m was lit with its normal turned about 23
// degrees (flat ground: up became (-0.27, 0.92, -0.27)), the light changing in a hard line across
// the ground 4 m ahead, on every map since the first Teardown mobile build. The fix decodes the
// normals before the sum and encodes the result; past 4 m it writes back what it read, as before.
//
// A shader is changed only when every piece below is found exactly once in it; anything else
// (another engine build's text, a shader already fixed) is compiled as the engine gave it.
#pragma once

#include <stdlib.h>
#include <string.h>

namespace sfix {

struct Edit { const char* find; const char* repl; };

const char* const kSmoothMark = "const float maxSmoothDist = 4.0;";
const Edit kSmooth[3] = {
    {"    vec3 n = texture(uNormal, vTexCoord).xyz;\n    float depth = linear(vTexCoord);",
     "    vec3 n = texture(uNormal, vTexCoord).xyz * 2.0 - 1.0;\n    float depth = linear(vTexCoord);"},
    {"                n += texture(uNormal, tc).xyz * t;",
     "                n += (texture(uNormal, tc).xyz * 2.0 - 1.0) * t;"},
    {"        n /= l;\n    }\n    glFragColor = vec4(n, 1.0);",
     "        n /= l;\n    }\n    glFragColor = vec4(n * 0.5 + 0.5, 1.0);"},
};

inline int count(const char* s, const char* sub) {
    int n = 0;
    for (const char* p = strstr(s, sub); p; p = strstr(p + 1, sub)) ++n;
    return n;
}

// The fixed source (malloc'd, the caller frees it), or nullptr when src is not a shader we fix.
inline char* patch(const char* src) {
    if (!src || !strstr(src, kSmoothMark)) return nullptr;
    const int nEdit = (int)(sizeof kSmooth / sizeof kSmooth[0]);
    size_t len = strlen(src);
    for (int i = 0; i < nEdit; ++i) {
        if (count(src, kSmooth[i].find) != 1) return nullptr;
        len += strlen(kSmooth[i].repl) - strlen(kSmooth[i].find);
    }
    char* out = (char*)malloc(len + 1);
    if (!out) return nullptr;
    char* o = out;
    const char* s = src;
    for (;;) {  // the edits in the order they appear in the source
        const char* at = nullptr;
        int which = -1;
        for (int i = 0; i < nEdit; ++i) {
            const char* p = strstr(s, kSmooth[i].find);
            if (p && (!at || p < at)) at = p, which = i;
        }
        if (!at) break;
        memcpy(o, s, (size_t)(at - s));
        o += at - s;
        const size_t rl = strlen(kSmooth[which].repl);
        memcpy(o, kSmooth[which].repl, rl);
        o += rl;
        s = at + strlen(kSmooth[which].find);
    }
    const size_t rest = strlen(s);
    memcpy(o, s, rest + 1);
    return out;
}

// glShaderSource's arguments joined (len null or a negative entry: that string is NUL-terminated)
// and fixed; nullptr when there is nothing to fix.
inline char* patchParts(int n, const char* const* str, const int* len) {
    if (n <= 0 || !str) return nullptr;
    size_t total = 0;
    for (int i = 0; i < n; ++i) {
        if (!str[i]) return nullptr;
        total += len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
    }
    char* all = (char*)malloc(total + 1);
    if (!all) return nullptr;
    size_t at = 0;
    for (int i = 0; i < n; ++i) {
        const size_t l = len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
        memcpy(all + at, str[i], l);
        at += l;
    }
    all[at] = 0;
    char* fixed = patch(all);
    free(all);
    return fixed;
}

}  // namespace sfix
