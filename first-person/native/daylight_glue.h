// Time of day in the running game (included by fp_shim.cpp inside its namespace, after
// softbody_glue.h): Pause > Sky sets the hour, the sun's compass heading and height and the
// scene's brightness; native/daylight.h turns them into the light and the sky, written into the
// level's environment every frame, and native/daylight_gl.h renders that sky into a cubemap the
// engine draws, fogs and reflects instead of the level's own. Off: the level's own sky, put back.
//
// The environment is a 132-byte block in SceneData that readSceneHeader fills in one memcpy
// (kSdEnv; the same layout on every ABI, floats):
//   0-3 sky tint (baked into the level's cubemap at load)   4 sky rotation (radians)
//   5-7 the sun's light colour (from the sky at load)     8-10 towards the sun
//   11-13 the sky (ambient) light (from the sky at load)    14 sun / sky light ratio (used at load)
//   15 sun spread   16 sun shadow length                    17 volumetric fog (god rays) scale
//   19, 20 exposure min, max   21 brightness (the auto exposure's target)
//   22-25 fog colour   26-29 fog start, distance, amount, height exponent
// read every frame by App::run (sun, light, fog scale, exposure) and the ambient pass (11-13). The
// SkyRenderer (App::loadLevel calls SkyRenderer::load(scene)) holds the cubemap, a copy of the fog
// for the sky's own shader, and the rotation that App::run, the sky and the mesh renderer turn
// the cubemap by (rot + pi about +Y). Only the floats in kOwned are written (and put back), so
// whatever else changes them at run time keeps its say.
#include "daylight_gl.h"

namespace sky {

const size_t kSdEnv = car::k64 ? 0x138 : 0x9c;  // SkyRenderer::load: Cubemap::loadDds(path, scene + this, ...)
const size_t kSkyTex = car::k64 ? 0x28 : 0x18;  // SkyRenderer: the cubemap name; then fog colour (+4), fog params (+0x14), rotation (+0x3c)
const int kEnvFloats = 33;
const int kOwned[] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 17, 19, 20, 21, 22, 23, 24, 26, 27, 28, 29};  // 26-29: v95, the weather's fog
const int kSkyRot = 14;  // in skyF()
const int kFaceSize = 256;
const float kPi = 3.14159265f;

void* gSkyR;               // the SkyRenderer (its load hook)
void* gScene;              // the SceneData it loaded from: App's own, the same object every level
int gLoads;                // levels loaded (SkyRenderer::load calls)
double gLoadingAt = -1;    // the level's scene is being read (readSceneHeader) and its sky not loaded yet
int gSeenLoad = -1;        // the load whose environment is in gOrig
float gOrig[kEnvFloats];   // the level's own environment, as loaded
GLuint gOrigTex;           // ... and its sky
float gOrigSky[16];        // its SkyRenderer floats after the texture (fog copy .. rotation)
bool gApplied;             // our sky is in the engine now
dl::Settings gSet, gMade;  // wanted; what the cubemap and gState hold
dl::State gState;
bool gHaveState;
double gMadeAt = -1;
int gApplies;
bool gOn;  // v95: our sky this frame (Custom sky on, or the weather on)
inline dl::Settings levelSun(float height);

inline float* env() {
    void* s = gScene ? gScene : gPhysScene;
    return s ? (float*)((char*)s + kSdEnv) : nullptr;
}
// A new engine in the same process (native/glgen.h): the SkyRenderer and scene were the old App's (freed:
// nothing is written through them again) and the cubemap the old context's; the setting stays and its
// sky is made again once the next level loads.
inline void newEngine() {
    gSkyR = gScene = nullptr;
    gLoads = 0;
    gLoadingAt = -1;
    gSeenLoad = -1;
    gOrigTex = 0;
    gApplied = false;
    gHaveState = false;
}
inline GLuint& skyTex() { return *(GLuint*)((char*)gSkyR + kSkyTex); }
inline float* skyF() { return (float*)((char*)gSkyR + kSkyTex) + 1; }  // [0..3] fog colour, [4..7] fog params, [14] rotation

inline bool same(const dl::Settings& a, const dl::Settings& b) {
    return a.on == b.on && fabsf(a.hours - b.hours) < 0.5f / 60 && fabsf(a.heading - b.heading) < 0.25f && fabsf(a.height - b.height) < 0.25f &&
           fabsf(a.bright - b.bright) < 0.005f && fabsf(a.overcast - b.overcast) < 0.01f;
}

// The level's own sky back (switched off).
inline void restore() {
    float* e = env();
    if (!gApplied || !e || !gSkyR) { gApplied = false; return; }
    for (int i : kOwned) e[i] = gOrig[i];
    skyTex() = gOrigTex;
    float* k = skyF();
    for (int i = 0; i < 3; ++i) k[i] = gOrigSky[i];
    for (int i = 4; i < 8; ++i) k[i] = gOrigSky[i];  // v95: its copy of the fog's start, distance, amount, height exponent
    k[kSkyRot] = gOrigSky[kSkyRot];
    gApplied = false;
    wx::g.drawCap = 0;
}

// v95: the weather's fog over the level's (env 26-29: start, distance, amount, height exponent): at full fog
// it starts at once, hides everything by 140 m, in every direction but overhead; then nothing past that is
// drawn (wx::g.drawCap, bmap_gl.h). Into the environment and the sky's own copy of it.
inline void weatherFog(float* e, float* k) {
    const float f = wx::g.fogAmt;
    float p[4] = {gOrig[26], gOrig[27], gOrig[28], gOrig[29]};
    if (f > 0.001f) {
        const float d0 = fmaxf(p[1], 1.0f), t = powf(f, 0.6f);
        p[0] = p[0] * (1.0f - f);
        p[1] = expf(logf(d0) * (1.0f - t) + logf(140.0f) * t);
        p[2] = p[2] + (1.0f - p[2]) * wx::smooth(0.0f, 0.6f, f);
        p[3] = p[3] + (1.0f - p[3]) * f;
    }
    for (int i = 0; i < 4; ++i) e[26 + i] = p[i], k[4 + i] = p[i];
    wx::g.drawCap = f > 0.001f ? wx::hiddenPast(p) : 0.0f;
}

// BeamNG maps (v85): their sky light at kBeamAmbient of the level's (or Pause > Sky's), so the sun
// outweighs it as it does in BeamNG and the shadow maps' shadows read (the engine's sky light was as
// strong as the sun on them: everything evenly lit, flat). With Ray tracing on, the volumetric
// light (god rays) at kBeamFog: it marches the voxel volume for what shades the air, and on a
// BeamNG map nothing does, so it laid an even haze over the whole picture. Written every frame
// while a BeamNG map is loaded, put back once after.
const float kBeamAmbient = 0.6f, kBeamFog = 0.35f;
bool gBeamLit;
inline void beamLight() {
    float* e = env();
    if (!e) return;
    const bool on = bmapg::g.active;
    if (!on && !gBeamLit) return;
    const float* base = gOn && gHaveState ? &gState.ambient.x : gOrig + 11;
    for (int i = 0; i < 3; ++i) e[11 + i] = base[i] * (on ? kBeamAmbient : 1.0f);
    const float fog = gOn && gHaveState ? gState.fogScale : gOrig[17];
    e[17] = fog * (on ? kBeamFog : 1.0f);
    gBeamLit = on;
}

// The ambient passes' floor (shader_fix.h's DARK fix, v92): the linked programs that hold uFpDark,
// and the value last given them (-1: a program linked since, which starts at 0).
const int kMaxDark = 8;
GLuint gDarkProg[kMaxDark];
GLint gDarkLoc[kMaxDark];
int gNDark;
float gDarkSet = -1;
inline void noteLink(GLuint p) {
    int i = 0;
    while (i < gNDark && gDarkProg[i] != p) ++i;
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    const GLint loc = ok ? glGetUniformLocation(p, "uFpDark") : -1;
    if (loc < 0) {  // linked again without it: dropped
        if (i < gNDark) gDarkProg[i] = gDarkProg[gNDark - 1], gDarkLoc[i] = gDarkLoc[gNDark - 1], --gNDark;
        return;
    }
    if (i == gNDark) {
        if (gNDark == kMaxDark) return;
        ++gNDark;
    }
    gDarkProg[i] = p, gDarkLoc[i] = loc;
    gDarkSet = -1;
    LOG("ambient floor: program %u follows the night", p);
}
inline void setDark(float v) {
    if (v == gDarkSet || !gNDark) return;
    GLint prev = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
    for (int i = 0; i < gNDark; ++i) {
        if (!glIsProgram(gDarkProg[i])) continue;
        glUseProgram(gDarkProg[i]);
        glUniform1f(gDarkLoc[i], v);
    }
    glUseProgram((GLuint)prev);
    gDarkSet = v;
}

// Every frame (eglSwapBuffers, the GL thread, after the frame): a level just loaded gives its own
// environment; then ours is written over it, the cubemap rendered again when the setting moved
// (at most 5 times a second while a slider is dragged, twice on the CPU path).
inline void frame() {
    float* e = env();
    if (!e || !gSkyR || !gLoads) return;
    // between reading a level's scene and loading its sky (loading-screen frames) the block holds the
    // new level's own values: left alone, so they are what gOrig keeps and what SkyRenderer::load copies
    if (gLoadingAt >= 0 && nowSec() - gLoadingAt < 60) return;
    if (gSeenLoad != gLoads) {
        gSeenLoad = gLoads;
        gApplied = false;  // SkyRenderer::load replaced the texture and copied the level's fog and rotation
        memcpy(gOrig, e, sizeof gOrig);
        gOrigTex = skyTex();
        memcpy(gOrigSky, skyF(), sizeof gOrigSky);
    }
    // v95: the weather (weather.h) needs our sky: with Custom sky off, ours from the level's own sun
    dl::Settings want = gSet;
    if (!want.on && (wx::g.overcast > 0.001f || wx::g.fogAmt > 0.001f)) {
        want = levelSun(55.0f);
        want.on = true;
        want.bright = gSet.bright;
    }
    want.overcast = wx::g.overcast;
    gOn = want.on;
    if (!want.on) {
        restore();
        beamLight();
        setDark(0);
        return;
    }
    double now = nowSec();
    if (!gHaveState || (!same(want, gMade) && now - gMadeAt > (dlgl::gGl.cpu ? 0.5 : 0.2))) {
        dl::compute(want, &gState);
        dlgl::render(gState, kFaceSize);
        gHaveState = true;
        gMade = want;
        gMadeAt = now;
    }
    const dl::State& s = gState;
    e[4] = -kPi;  // the cubemap is in world directions: rot + pi = 0
    e[5] = s.lightColor.x, e[6] = s.lightColor.y, e[7] = s.lightColor.z;
    e[8] = s.light.x, e[9] = s.light.y, e[10] = s.light.z;
    e[11] = s.ambient.x, e[12] = s.ambient.y, e[13] = s.ambient.z;
    e[17] = s.fogScale;
    e[19] = s.expMin, e[20] = s.expMax, e[21] = s.brightness;
    e[22] = s.fog.x, e[23] = s.fog.y, e[24] = s.fog.z;
    float* k = skyF();
    k[0] = s.fog.x, k[1] = s.fog.y, k[2] = s.fog.z;
    weatherFog(e, k);
    skyTex() = dlgl::gGl.tex;
    k[kSkyRot] = -kPi;
    gApplied = true;
    ++gApplies;
    beamLight();
    setDark(s.night);
}

// The level's own sun as settings (Pause > Sky's "Level's sun"): the hour and heading that put the
// sun where the level's is, at the height given or the least that reaches it.
inline dl::Settings levelSun(float height) {
    dl::V3 d = dl::v3(0, 1, 0);
    if (gSeenLoad == gLoads && gLoads) d = dl::unit(dl::v3(gOrig[8], gOrig[9], gOrig[10]));
    float el = asinf(dl::clampf(d.y, -1.0f, 1.0f)) * (180.0f / kPi);
    dl::Settings s = dl::fromSun(d, dl::clampf(fmaxf(height, ceilf(el)), 5.0f, 90.0f));
    s.on = gSet.on;
    s.bright = gSet.bright;
    return s;
}

inline const char* debugCommand(const char* cmd) {
    static char out[1500];
    out[0] = 0;
    float* e = env();
    if (!strncmp(cmd, "on", 2) && (cmd[2] == 0 || cmd[2] == ' ')) {  // "on [hours heading height bright]"
        float h = gSet.hours, hd = gSet.heading, ht = gSet.height, b = gSet.bright;
        sscanf(cmd + 2, "%f %f %f %f", &h, &hd, &ht, &b);
        gSet.on = true, gSet.hours = h, gSet.heading = hd, gSet.height = ht, gSet.bright = b;
        snprintf(out, sizeof out, "sky on: %.2f h heading %.0f height %.0f brightness %.2f", h, hd, ht, b);
    } else if (!strcmp(cmd, "off")) {
        gSet.on = false;
        snprintf(out, sizeof out, "sky off (the level's own)");
    } else if (!strncmp(cmd, "cpu ", 4)) {  // "cpu 1": the CPU path, as on a GPU that cannot render it
        dlgl::gForceCpu = atoi(cmd + 4) != 0;
        gHaveState = false;
        snprintf(out, sizeof out, "sky cpu %d", dlgl::gForceCpu ? 1 : 0);
    } else if (!strcmp(cmd, "stat")) {
        const dl::State& s = gState;
        snprintf(out, sizeof out,
                 "sky %s applied %d applies %d loads %d tex %u (ours %u %s %d px, level %u) renders %d %.1f ms sun %.3f %.3f %.3f light %.3f %.3f %.3f colour %.3f %.3f %.3f ambient %.3f %.3f %.3f fog %.3f %.3f %.3f night %.2f dark %.2f programs %d",
                 gSet.on ? "on" : "off", gApplied, gApplies, gLoads, gSkyR ? skyTex() : 0, dlgl::gGl.tex, dlgl::gGl.cpu ? "cpu" : "gpu", dlgl::gGl.size, gOrigTex,
                 dlgl::gGl.renders, dlgl::gGl.ms, s.sun.x, s.sun.y, s.sun.z, s.light.x, s.light.y, s.light.z, s.lightColor.x, s.lightColor.y, s.lightColor.z,
                 s.ambient.x, s.ambient.y, s.ambient.z, s.fog.x, s.fog.y, s.fog.z, s.night, gDarkSet, gNDark);
    } else if (!strcmp(cmd, "level") || !strcmp(cmd, "match")) {  // "match": the settings for the level's own sun
        dl::Settings s = levelSun(gSet.height);
        if (cmd[0] == 'm') gSet.on = true, gSet.hours = s.hours, gSet.heading = s.heading, gSet.height = s.height;
        dl::V3 d = dl::sunDir(s);
        snprintf(out, sizeof out, "level sun %.3f %.3f %.3f: %.2f h heading %.1f height %.0f (gives %.3f %.3f %.3f)", gOrig[8], gOrig[9], gOrig[10], s.hours,
                 s.heading, s.height, d.x, d.y, d.z);
    } else if (!strncmp(cmd, "dump ", 5)) {  // "dump file [level size]": a cubemap's six faces, mip 0, as floats
        char path[400] = "", which[8] = "";
        int size = dlgl::gGl.size;
        sscanf(cmd + 5, "%399s %7s %d", path, which, &size);
        GLuint tex = !strcmp(which, "level") ? gOrigTex : dlgl::gGl.tex;
        FILE* f = size > 0 && size <= 1024 && tex ? fopen(path, "wb") : nullptr;
        int faces = 0;
        if (f) {
            float* px = (float*)malloc((size_t)size * size * 16);
            fwrite("SKY1", 1, 4, f);
            fwrite(&size, 4, 1, f);
            for (int i = 0; i < 6 && px; ++i)
                if (dlgl::readFace(tex, i, 0, size, px)) fwrite(px, 16, (size_t)size * size, f), ++faces;
            free(px);
            fclose(f);
        }
        snprintf(out, sizeof out, "dump %s tex %u: %d faces of %d px", path, tex, faces, size);
    } else if (!strncmp(cmd, "view ", 5)) {  // "view heading pitch" (degrees): the camera looks that way
        float hd = 0, pt = 0;
        sscanf(cmd + 5, "%f %f", &hd, &pt);
        if (gCam && e_basis) {
            learnCamSigns(gCam);
            for (int it = 0; it < 4 && drv::gCamYawSign != 0 && drv::gCamPitchSign != 0; ++it) {
                Vec3 cf = camFwd(gCam);
                *camYawP(gCam) += drv::wrapPi(hd * (kPi / 180) - atan2f(cf.x, cf.z)) * drv::gCamYawSign;
                *camPitchP(gCam) += (pt * (kPi / 180) - camElevation(gCam)) * drv::gCamPitchSign;
            }
            Vec3 cf = camFwd(gCam);
            snprintf(out, sizeof out, "view: forward %.3f %.3f %.3f", cf.x, cf.y, cf.z);
        } else {
            snprintf(out, sizeof out, "view: no camera");
        }
    } else if (!e) {
        snprintf(out, sizeof out, "no scene");
    } else if (!strcmp(cmd, "env")) {
        int n = snprintf(out, sizeof out, "env");
        for (int i = 0; i < kEnvFloats && n < (int)sizeof out - 24; ++i) n += snprintf(out + n, sizeof out - n, " %d:%.4g", i, e[i]);
        if (gSkyR) {
            n += snprintf(out + n, sizeof out - n, " | sky tex %u", skyTex());
            for (int i = 0; i < 15 && n < (int)sizeof out - 24; ++i) n += snprintf(out + n, sizeof out - n, " s%d:%.4g", i, skyF()[i]);
        }
    } else if (!strncmp(cmd, "set ", 4)) {  // "set i v [v ...]": env floats from index i (until the next frame's sky)
        int i = 0, used = 0;
        const char* p = cmd + 4;
        if (sscanf(p, "%d%n", &i, &used) == 1) {
            p += used;
            float v;
            while (i >= 0 && i < kEnvFloats && sscanf(p, "%f%n", &v, &used) == 1) e[i++] = v, p += used;
        }
        snprintf(out, sizeof out, "set up to %d", i);
    } else {
        snprintf(out, sizeof out, "sky commands: on [hours heading height brightness], off, cpu 0|1, stat, level, match, dump file [level size], view heading pitch, env, set i v..");
    }
    LOG("sky %s -> %s", cmd, out);
    return out;
}

// Lua (assets/ui/sky.lua): FpSetSky(on, minutes, heading, height, brightness percent), every frame
// from the HUD: taken when it differs from the last call (so the harness's "sky on" holds);
// FpSky() -> on, minutes, heading, height, brightness percent, whether the CPU draws the sky;
// FpSkyLevel(height) -> minutes, heading, height for the level's own sun.
inline int luaSet(lua_State* L) {
    static double last[5] = {-1, -1, -1, -1, -1};
    double a[5] = {l_toboolean(L, 1) ? 1.0 : 0.0, l_tonumber(L, 2), l_tonumber(L, 3), l_tonumber(L, 4), l_tonumber(L, 5)};
    if (!memcmp(a, last, sizeof a)) return 0;
    memcpy(last, a, sizeof a);
    gSet.on = a[0] != 0;
    gSet.hours = dl::clampf((float)a[1] / 60.0f, 0.0f, 24.0f);
    gSet.heading = fmodf(fmodf((float)a[2], 360.0f) + 360.0f, 360.0f);
    gSet.height = dl::clampf((float)a[3], 5.0f, 90.0f);
    gSet.bright = dl::clampf((float)a[4] / 100.0f, 0.25f, 2.0f);
    return 0;
}
inline int luaGet(lua_State* L) {
    l_pushboolean(L, gSet.on);
    l_pushnumber(L, gSet.hours * 60.0f);
    l_pushnumber(L, gSet.heading);
    l_pushnumber(L, gSet.height);
    l_pushnumber(L, gSet.bright * 100.0f);
    l_pushboolean(L, dlgl::gGl.cpu);
    return 6;
}
inline int luaLevel(lua_State* L) {
    dl::Settings s = levelSun(dl::clampf((float)l_tonumber(L, 1), 5.0f, 90.0f));
    l_pushnumber(L, s.hours * 60.0f);
    l_pushnumber(L, s.heading);
    l_pushnumber(L, s.height);
    return 3;
}
// v95: FpSetWeather(rain percent, fog percent), every frame from the HUD (sky.lua): taken when it differs from
// the last call, so the harness's "rain set" holds (weather.h; rain_gl.h does the rest)
inline int luaWeather(lua_State* L) {
    static double last[2] = {-1, -1};
    double a[2] = {l_tonumber(L, 1), l_tonumber(L, 2)};
    if (!memcmp(a, last, sizeof a)) return 0;
    memcpy(last, a, sizeof a);
    wx::g.rain = dl::clampf((float)a[0] / 100.0f, 0.0f, 1.0f);
    wx::g.fog = dl::clampf((float)a[1] / 100.0f, 0.0f, 1.0f);
    return 0;
}

}  // namespace sky

// SkyRenderer::load (hooked): a level's sky. The engine deletes the old cubemap here: the level's,
// never ours.
typedef void (*SkyLoadFn)(void* self, const void* scene);
SkyLoadFn o_skyLoad;
void h_skyLoad(void* self, const void* scene) {
    if (self == sky::gSkyR && sky::gApplied) sky::skyTex() = sky::gOrigTex;
    sky::gApplied = false;
    sky::gSkyR = self;
    sky::gScene = (void*)scene;
    o_skyLoad(self, scene);
    ++sky::gLoads;
    sky::gLoadingAt = -1;
}
// readSceneHeader (hooked): a scene is being read; when it is the level's (App's SceneData, or before
// the first level) its environment arrives in this call. Other reads (tdMain's tools) are not ours.
typedef int (*SceneHeaderFn)(void* reader, void* stats, void* scene);
SceneHeaderFn o_sceneHeader;
int h_sceneHeader(void* reader, void* stats, void* scene) {
    if (!sky::gScene || scene == sky::gScene) sky::gLoadingAt = nowSec();
    return o_sceneHeader(reader, stats, scene);
}
int lua_FpSetSky(lua_State* L) { return sky::luaSet(L); }
int lua_FpSky(lua_State* L) { return sky::luaGet(L); }
int lua_FpSkyLevel(lua_State* L) { return sky::luaLevel(L); }
int lua_FpSetWeather(lua_State* L) { return sky::luaWeather(L); }
