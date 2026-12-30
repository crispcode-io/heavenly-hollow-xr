// Desktop preview: the same Game / SandSim / Renderer as the headset build, in a window.
//   Mouse: right-drag orbit, wheel zoom. Keys: 0 hand, 1 scoop, 2 bottle.
//   Left mouse: dig / push / spray. Shift+left: mist. Q: tilt the scoop to pour. A: smooth sand.
// Scripted capture for verification:  sandbox_desktop --script demo --out <dir>
// Bare hands under drop-outs and joint tremble, filters off and on: --script handtest (headless; SANDBOX_SEEDS=n noise seeds).
// Text: --lang en|zh-Hans picks the language (beating the one chosen on the settings panel, kept in garden.bin.lang),
// G switches it while running, --script textcheck checks every string fits, --script settings tests the panel.
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
// macOS: a GLFW window and GL 4.1 core context in place of Win32 + WGL (glload_mac.cpp loads the GL functions).
#include <GLFW/glfw3.h>
#include <mach-o/dyld.h>
#include <algorithm>
#include <climits>
#include <cstdlib>
#endif
#include "core/assets.h"
#include "game/creature_asset.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "core/jobs.h"
#include "core/log.h"
#include "core/audio.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/garden_walk.h"
#include "game/meshes.h"
#include "game/text.h"

#if defined(__APPLE__)
#include "mac_garden_session.h"
#include <memory>
int runMacControlsCheck();
bool startMacOffscreenGL();
void stopMacOffscreenGL();
#endif

int runTextCheck();   // text_check.cpp
// film.cpp: a keyed camera (--cam) and a frame pipe into ffmpeg (--capture) for the store trailer
bool filmLoad(const std::string& path);
bool filmActive();
bool filmCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist, float& fovDeg, float& hour, int& clean);
bool filmOpen(const std::string& out, int w, int h);
void filmFrame(const uint8_t* rgba, int w, int h);
void filmClose();
void filmLogVisitors(const Game& g);
void filmCast(Game& g);
void filmPin(Game& g);
void filmSet(Game& g);
void filmLife(Game& g);
void filmSay(Game& g, int f);
#include "render/gl.h"
#include "render/renderer.h"
#include "sim/terrain.h"

// director_test.cpp: "--script director"
extern const int kDirectorTestFrames;
void directorTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void directorTestStep(Game& g, int f, FrameInput& in, std::string& shot);
// firstten_test.cpp: "--script firstten": the First Lantern played through by scripted hands
extern const int kFirstTenFrames;
void firstTenTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void firstTenTestStep(Game& g, int f, FrameInput& in, std::string& shot);
// turn_test.cpp: "--script turn"
extern const int kTurnTestFrames;
extern const int kFinaleTestFrames;
extern const int kWelcomeTestFrames;
void welcomeTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void welcomeTestStep(Game& g, int f, FrameInput& in, std::string& shot);
// levels_test.cpp: "--script levels": the gardener's path from a new garden, levels 1 to 4
extern const int kLevelsTestFrames;
void levelsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void levelsTestStep(Game& g, int f, FrameInput& in, std::string& shot);
void finaleTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void finaleTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& outDir);
bool turnTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void turnTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& outDir);
// hand_test.cpp: "--script handtest" (headless): bare hands under drop-outs and tremble, filters off and on
int runHandTest(int seeds);
// acts_test.cpp: "--script handacts" (headless): the scoop's trowel hold and pour, a tool held with the index finger free,
// buttons that sink and fire once; each as it was and as it is now
int runActsTest();
int runGardenWalkCheck();
int runKuroPetCheck();
// settings_test.cpp: "--script settings"
extern const int kSettingsTestFrames;
void settingsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
extern const int kMenuTestFrames;
void menuTestSetup(const std::string& script, const std::string& outDir, Game& game);
void menuTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void menuTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kCNoteTestFrames;
void cnoteTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void cnoteTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kFanTestFrames;
void fanTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void fanTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kRoomTestFrames;
void roomTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void roomTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kGripTestFrames;
void gripTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void gripTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kKuroTalkTestFrames;
void kuroTalkTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void kuroTalkTestStep(Game& g, int f, FrameInput& in, std::string& shot);
extern const int kKuroBodyTestFrames;
void kuroBodyTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void kuroBodyTestStep(Game& g, int f, FrameInput& in, std::string& shot);
void settingsTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& langArg);
// props_test.cpp: "--script props"
extern const int kPropsTestFrames;
void propsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void propsTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::function<void()>& waitSim);
// ground_test.cpp: "--script earthland" (where moved earth lands) and "--script stack" (how high sand stacks); no window
int runEarthLandTest();
int runStackTest();
// seed_test.cpp: "--script seedsee" (a seed you can see is alive)
extern const int kSeedTestFrames;
bool seedTestWritesGround(int f);
void seedTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist);
void seedTestStep(Game& g, int f, FrameInput& in, std::string& shot);

#if defined(_WIN32)
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
typedef HGLRC(WINAPI* PFNWGLCREATECONTEXTATTRIBSARBPROC)(HDC, HGLRC, const int*);
typedef BOOL(WINAPI* PFNWGLSWAPINTERVALEXTPROC)(int);
#endif

namespace {
int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
int gWidth = 1280, gHeight = 800;
bool gQuit = false;
float gWheel = 0;
bool gKeys[256] = {};
int gMouseX = 0, gMouseY = 0;
bool gLmb = false, gRmb = false;

#if !defined(_WIN32)
struct POINT { int x, y; };   // the last mouse position (the Win32 type the loop below uses)

// GLFW callbacks, feeding the same globals as wndProc does on Windows. gWidth and gHeight are the framebuffer's size
// in pixels (twice the window's points on a Retina screen); the mouse is scaled to match.
void onFramebufferSize(GLFWwindow*, int w, int h) { gWidth = std::max(1, w); gHeight = std::max(1, h); }
void onCursor(GLFWwindow* win, double x, double y) {
    int ww = 1, wh = 1;
    glfwGetWindowSize(win, &ww, &wh);
    gMouseX = int(x * gWidth / std::max(1, ww));
    gMouseY = int(y * gHeight / std::max(1, wh));
}
void onButton(GLFWwindow*, int button, int action, int) {
    if (button == GLFW_MOUSE_BUTTON_LEFT) gLmb = action == GLFW_PRESS;
    if (button == GLFW_MOUSE_BUTTON_RIGHT) gRmb = action == GLFW_PRESS;   // a two-finger click on a trackpad
}
void onScroll(GLFWwindow*, double, double dy) { gWheel += float(dy); }   // a wheel notch is 1, as WM_MOUSEWHEEL / 120
void onKey(GLFWwindow*, int key, int, int action, int) {
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) gQuit = true;
    // gKeys is indexed by Windows virtual-key codes. The game reads '0'-'9' and 'A'-'Z', which are the same numbers
    // as GLFW's key codes for those keys.
    if ((key >= GLFW_KEY_0 && key <= GLFW_KEY_9) || (key >= GLFW_KEY_A && key <= GLFW_KEY_Z)) gKeys[key] = action != GLFW_RELEASE;
}
void onClose(GLFWwindow*) { gQuit = true; }
#else
LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CLOSE: gQuit = true; return 0;
        case WM_SIZE: gWidth = std::max(1, int(LOWORD(lp))); gHeight = std::max(1, int(HIWORD(lp))); return 0;
        case WM_MOUSEWHEEL: gWheel += GET_WHEEL_DELTA_WPARAM(wp) / 120.f; return 0;
        case WM_KEYDOWN: if (wp < 256) gKeys[wp] = true; if (wp == VK_ESCAPE) gQuit = true; return 0;
        case WM_KEYUP: if (wp < 256) gKeys[wp] = false; return 0;
        case WM_MOUSEMOVE: gMouseX = short(LOWORD(lp)); gMouseY = short(HIWORD(lp)); return 0;
        case WM_LBUTTONDOWN: gLmb = true; SetCapture(h); return 0;
        case WM_LBUTTONUP: gLmb = false; ReleaseCapture(); return 0;
        case WM_RBUTTONDOWN: gRmb = true; SetCapture(h); return 0;
        case WM_RBUTTONUP: gRmb = false; ReleaseCapture(); return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}
#endif

// ---- minimal PNG writer (stored deflate) ----
uint32_t crc32(const uint8_t* d, size_t n, uint32_t c = 0xffffffffu) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t k = i;
            for (int j = 0; j < 8; ++j) k = (k & 1) ? 0xedb88320u ^ (k >> 1) : k >> 1;
            table[i] = k;
        }
        init = true;
    }
    for (size_t i = 0; i < n; ++i) c = table[(c ^ d[i]) & 0xff] ^ (c >> 8);
    return c;
}
void writePNG(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(h) * (w * 3 + 1));
    for (int y = h - 1; y >= 0; --y) {
        raw.push_back(0);
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = &rgba[(size_t(y) * w + x) * 4];
            raw.insert(raw.end(), {p[0], p[1], p[2]});
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw.size();) {
        size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);
        z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8));
        z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
        z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
        off += n;
    }
    uint32_t ad = (b << 16) | a;
    z.insert(z.end(), {uint8_t(ad >> 24), uint8_t(ad >> 16), uint8_t(ad >> 8), uint8_t(ad)});
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { LOGE("Can't write %s", path.c_str()); return; }
    auto be32 = [&](uint32_t v) { uint8_t t[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)}; std::fwrite(t, 1, 4, f); };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        be32(uint32_t(data.size()));
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), data.begin(), data.end());
        std::fwrite(td.data(), 1, td.size(), f);
        be32(crc32(td.data(), td.size()) ^ 0xffffffffu);
    };
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr = {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w),
                                 uint8_t(h >> 24), uint8_t(h >> 16), uint8_t(h >> 8), uint8_t(h), 8, 2, 0, 0, 0};
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    std::fclose(f);
}

}  // namespace

// Files under assets/ (core/assets.h): looked for beside the executable and up to three folders above it, then the
// current folder, so it works from build/desktop/ and from the repository root.
static bool readDiskAsset(const char* path, std::vector<uint8_t>& out) {
#if defined(_WIN32)
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
#else
    char exe[PATH_MAX] = {}, raw[PATH_MAX] = {};
    uint32_t rawSize = sizeof(raw);
    if (_NSGetExecutablePath(raw, &rawSize) != 0 || !realpath(raw, exe)) exe[0] = 0;
#endif
    std::string dir(exe);
    dir = dir.substr(0, dir.find_last_of("/\\") + 1);
    const char* ups[] = {"", "../", "../../", "../../../"};
    std::vector<std::string> tries;
    // SANDBOX_ASSET_DIR: a folder looked in first, to try a file on the desktop before it is in assets/ (a model still
    // being made, say).
    if (const char* extra = std::getenv("SANDBOX_ASSET_DIR")) tries.push_back(std::string(extra) + "/" + path);
#if defined(__APPLE__)
    if (dir.ends_with(".app/Contents/MacOS/")) {
        tries.push_back(dir + "../Resources/GameAssets/" + path);
    } else
#endif
    {
        for (const char* u : ups) tries.push_back(dir + u + "assets/" + path);
        tries.push_back(std::string("assets/") + path);
    }
    for (const std::string& f : tries) {
        FILE* fp = std::fopen(f.c_str(), "rb");
        if (!fp) continue;
        std::fseek(fp, 0, SEEK_END); long n = std::ftell(fp); std::fseek(fp, 0, SEEK_SET);
        out.resize(size_t(n));
        size_t got = std::fread(out.data(), 1, out.size(), fp);
        std::fclose(fp);
        if (got == out.size()) return true;
    }
    return false;
}

int main(int argc, char** argv) {
    setAssetReader(readDiskAsset);
    std::string script, outDir = ".";
    bool bench = false;
    int layoutArg = -1, shadowArg = 2048, plotArg = -2;
    std::string wavPath;   // --wav file: write what would be heard during a scripted run
    bool soundTest = false; // --soundtest: with --wav, play the test cue list (assets/sound/test) instead of the real one
    bool debugSun = false, debugPlaces = false;   // --sun: the time skip on the settings panel; --places: the PLACES board open from the start
    int crowdArg = 0;      // --crowd N: keep N Pottles on the plot (the crowd benchmark; --script crowd times it)
    int crowdMixArg = 0;   // --crowdmix 1: the crowd is a mix of every kind with a model, not all Pottles
    int lodArg = -1;       // --lod 0..2: draw every skinned creature at this LOD (default: by distance)
    int skinFastArg = 1;   // --skinfast 0: shade creatures entirely per pixel (to compare looks and cost)
    // The crowd savings (Renderer::skinCull and the rest), each switched off by its flag for timing: --cull 0 (draw and
    // pose every creature, in view or not), --blobs 0 (every creature casts its body, not a blob; D: blobs from D out),
    // --animrate 0 (pose
    // every creature every frame), --tribudget 0 (no triangle budget; N: N thousand), --weights2 0 (four weights on LOD 2).
    int cullArg = -1, animRateArg = -1, triBudgetArg = -1, weights2Arg = -1;
    float blobsArg = -1;   // --blobs D: blob shadows from D (metres over size) out; 0 none
    int weatherArg = -1;   // --weather 0..3: hold the weather (0 clear .. 3 rain), beating a script's own choice
    bool abShots = false;  // --abshots 1: "crowd" saves each still twice, the second with every crowd saving off (_before)
    float timeArg = -1, daySpeed = -1;
    bool newGarden = false;
    bool firstTen = false;     // --firstten: the First Lantern starts whatever is saved (a fresh garden, kept apart from yours)
    std::string camPath, capPath;   // --cam <file.cam>: a keyed camera; --capture <file.mp4>: frames --capfrom..--capto into ffmpeg
    int capFrom = 0, capTo = -1;
    bool offscreen = false;    // Mac scripted capture without a window
    bool noMusic = false;           // --nomusic: the --wav without the music
    std::string recordPath;    // --record <file>: both hands' joints at 30 Hz, for the lesson's ghost hand
    std::string langArg;   // --lang en|zh-Hans: the language of the game's text (default: the saved choice, else English)
    int width = 1280, height = 800;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--script" && i + 1 < argc) script = argv[++i];
        else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--bench") bench = true;
        else if (a == "--layout" && i + 1 < argc) layoutArg = std::atoi(argv[++i]);
        else if (a == "--time" && i + 1 < argc) timeArg = float(std::atof(argv[++i]));
        else if (a == "--dayspeed" && i + 1 < argc) daySpeed = float(std::atof(argv[++i]));
        else if (a == "--shadows" && i + 1 < argc) shadowArg = std::atoi(argv[++i]);
        else if (a == "--newgarden") newGarden = true;
        else if (a == "--plot" && i + 1 < argc) plotArg = std::atoi(argv[++i]);
        else if (a == "--wav" && i + 1 < argc) wavPath = argv[++i];
        else if (a == "--soundtest") soundTest = true;
        else if (a == "--crowd" && i + 1 < argc) crowdArg = std::atoi(argv[++i]);
        else if (a == "--crowdmix" && i + 1 < argc) crowdMixArg = std::atoi(argv[++i]);
        else if (a == "--lod" && i + 1 < argc) lodArg = std::atoi(argv[++i]);
        else if (a == "--skinfast" && i + 1 < argc) skinFastArg = std::atoi(argv[++i]);
        else if (a == "--cull" && i + 1 < argc) cullArg = std::atoi(argv[++i]);
        else if (a == "--blobs" && i + 1 < argc) blobsArg = float(std::atof(argv[++i]));
        else if (a == "--animrate" && i + 1 < argc) animRateArg = std::atoi(argv[++i]);
        else if (a == "--tribudget" && i + 1 < argc) triBudgetArg = std::atoi(argv[++i]);
        else if (a == "--weights2" && i + 1 < argc) weights2Arg = std::atoi(argv[++i]);
        else if (a == "--weather" && i + 1 < argc) weatherArg = std::atoi(argv[++i]);
        else if (a == "--abshots" && i + 1 < argc) abShots = std::atoi(argv[++i]) != 0;
        else if (a == "--size" && i + 2 < argc) { width = std::atoi(argv[++i]); height = std::atoi(argv[++i]); }
        else if (a == "--lang" && i + 1 < argc) langArg = argv[++i];
        else if (a == "--sun") debugSun = true;
        else if (a == "--places") debugPlaces = true;
        else if (a == "--firstten") firstTen = true;
        else if (a == "--record" && i + 1 < argc) recordPath = argv[++i];
        else if (a == "--cam" && i + 1 < argc) camPath = argv[++i];
        else if (a == "--capture" && i + 1 < argc) capPath = argv[++i];
        else if (a == "--capfrom" && i + 1 < argc) capFrom = std::atoi(argv[++i]);
        else if (a == "--capto" && i + 1 < argc) capTo = std::atoi(argv[++i]);
        else if (a == "--nomusic") noMusic = true;
#if defined(__APPLE__)
        else if (a == "--offscreen") offscreen = true;
#endif
    }
    if (offscreen && script.empty()) { LOGE("--offscreen requires a --script"); return 1; }
    if (!langArg.empty()) setLanguage(langArg);
    // "textcheck": does every string fit where it is drawn, in every language (text_check.cpp)? No window needed.
    if (script == "textcheck") return runTextCheck();
#if defined(__APPLE__)
    if (script == "maccontrols") return runMacControlsCheck();
#endif
    // "handtest": bare hands under bad tracking, with the hand filters off and on (hand_test.cpp). No window needed.
    if (script == "handtest") return runHandTest(std::getenv("SANDBOX_SEEDS") ? std::atoi(std::getenv("SANDBOX_SEEDS")) : 3);
    if (script == "earthland") return runEarthLandTest();
    if (script == "stack") return runStackTest();
    // "handacts": the three hand fixes of 2026-11-17, old against new (acts_test.cpp). No window needed.
    if (script == "gardenwalkcheck") return runGardenWalkCheck();
    if (script == "kuropet") return runKuroPetCheck();
    if (script == "handacts") return runActsTest();
    gWidth = width; gHeight = height;

    if (script == "tooltest") {
        // The hoe and the rake, by rule, on each kind of ground: is the strip flat, are the lines
        // there, and is every grain accounted for?
        JobPool pool;
        pool.start(3);
        Game game;
        game.freshGarden = true;
        game.setPlot(0);
        game.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, GameMode::Sandbox, Layout::Garden);
        for (int f = 0; f < 600 && game.phase != Phase::Playing; ++f) {
            FrameInput in;
            in.dt = 1.f / 72;
            Haptics hp;
            game.update(in, hp);
        }
        SandSim& sim = game.sim;
        const float dx = sim.dx, dt = 1.f / 72;
        struct Spot { const char* name; float x, z; };
        const Spot spots[4] = {{"soil bed", 0.58f, 0.80f}, {"lawn", 0.70f, 0.62f}, {"sand", 0.25f, 0.82f}, {"snow", 0.17f, 0.20f}};
        auto total = [&] {
            double s = 0;
            for (int j = 0; j < sim.nz; ++j)
                for (int i = 0; i < sim.nx; ++i) s += sim.h[sim.idx(i, j)];
            return s * dx * dx;
        };
        for (int tool = 0; tool < 2; ++tool)
            for (const Spot& sp : spots) {
                float cx = sp.x * sim.width(), cz = sp.z * sim.depth();
                int ci = int(cx / dx), cj = int(cz / dx);
                // Rough the patch up first: bumps and hollows of a few millimetres.
                for (int j = cj - 20; j <= cj + 20; ++j)
                    for (int i = ci - 16; i <= ci + 16; ++i)
                        if (i > 0 && j > 0 && i < sim.nx - 1 && j < sim.nz - 1)
                            sim.h[sim.idx(i, j)] += 0.003f * std::sin(i * 0.9f) * std::cos(j * 0.7f);
                auto stats = [&](float& mean, float& sd) {
                    double s = 0, s2 = 0;
                    int n = 0;
                    for (int j = cj - 10; j <= cj + 10; ++j)
                        for (int i = ci - 8; i <= ci + 8; ++i) { float v = sim.h[sim.idx(i, j)]; s += v; s2 += v * v; ++n; }
                    mean = float(s / n);
                    sd = float(std::sqrt(std::max(0.0, s2 / n - (s / n) * (s / n))));
                };
                float m0, sd0, m1, sd1;
                stats(m0, sd0);
                int ground = sim.groundAt(sim.idx(ci, cj));
                double before = total();
                SandSim::Carry carry;
                float blocked = 0;
                // Four passes, drawn toward the near edge at walking pace (9 cm/s).
                for (int pass = 0; pass < 4; ++pass)
                    for (int f = 0; f < 60; ++f) {
                        float z = cz - 0.04f + 0.00125f * f;
                        if (tool == 0) {
                            // The hoe, pushed 8 mm into the ground: one furrow down the middle of the patch.
                            vec3 a = {cx - 0.03f, m0 - 0.008f, z}, b = {cx + 0.03f, m0 - 0.008f, z};
                            blocked = std::max(blocked, sim.till(a, b, dx * 1.6f, kHoeRules, dt).blocked);
                        } else {
                            // The rake: level and gather under the head, then comb.
                            float lvl = 0;
                            for (int k = 0; k < 7; ++k) lvl += sim.sandAt(cx + (k - 3) * 0.013f, z) / 7.f;
                            vec3 a = {cx - 0.039f, lvl + 0.0012f, z}, b = {cx + 0.039f, lvl + 0.0012f, z};
                            sim.grade(a, b, dx * 1.2f, kRakeGradeRules, dt, carry, 0.012f);
                            blocked = std::max(blocked, sim.comb({cx, m0 - 0.003f, z}, {1, 0}, 0.043f, 0.0065f, 0.024f, 0.013f, kRakeRules, dt).blocked);
                        }
                    }
                stats(m1, sd1);
                double after = total() + carry.vol;
                // The rake's lines: height across the head at the middle of the pass, in tenths of a millimetre about the mean.
                std::string prof;
                {
                    char buf[16];
                    float rowMean = 0;
                    for (int i = ci - 8; i <= ci + 8; ++i) rowMean += sim.h[sim.idx(i, cj)] / 17.f;
                    for (int i = ci - 8; i <= ci + 8; ++i) { std::snprintf(buf, sizeof(buf), "%+.0f ", (sim.h[sim.idx(i, cj)] - rowMean) * 1e4f); prof += buf; }
                }
                static const char* gn[G_Count] = {"dry sand", "wet sand", "soil", "lawn", "tall grass", "snow"};
                LOGI("%s on %s (%s): roughness %.2f -> %.2f mm, turf %.2f, loose %.1f mm, worst blocked %.1f mm, sand lost %.3f ml | across (0.1 mm): %s", tool ? "rake" : "hoe", sp.name,
                     gn[ground], sd0 * 1000.f, sd1 * 1000.f, sim.grassAt(cx, cz), sim.looseAt(cx, cz) * 1000.f, blocked * 1000.f, (before - after) * 1e6, prof.c_str());
            }
        return 0;
    }
    if (script == "simtest") {
        // Headless settling test: how fast does a fresh box and a poured pile go back to sleep?
        JobPool pool;
        pool.start(3);
        SandSim sim;
        sim.init(288, 176, 0.0025f, &pool);
        sim.loadTerrain(makeTerrain(Layout::Sandbox, 288, 176, 0.0025f, 7));
        auto report = [&](const char* label, int steps) {
            for (int k = 0; k < steps; ++k) {
                std::vector<float> before = sim.h;
                sim.step(1.f / 72);
                if (k % (steps > 500 ? 72 : 24) == 0 || k == steps - 1) {
                    float maxd = 0; int mi = 0, mj = 0;
                    for (int j = 0; j < sim.nz; ++j)
                        for (int i = 0; i < sim.nx; ++i) {
                            float d = std::fabs(sim.h[sim.idx(i, j)] - before[sim.idx(i, j)]);
                            if (d > maxd) { maxd = d; mi = i; mj = j; }
                        }
                    int c = sim.idx(mi, mj);
                    LOGI("%s step %4d: active %3d water %3d, talus x%d %.2f ms, water %.2f ms, max dh %.2e at (%d,%d) m %.2f w %.1e",
                         label, k, sim.statActiveTiles, sim.statWaterTiles, sim.statTalusIters, sim.statTalusMs,
                         sim.statWaterMs, maxd, mi, mj, sim.m[c], sim.w[c]);
                }
            }
        };
        report("fresh", 240);
        for (int k = 0; k < 400; ++k) sim.deposit(0.36f, 0.22f, 4e-7f, 0.0f);
        report("dry pile", 360);
        for (int k = 0; k < 400; ++k) sim.deposit(0.18f, 0.22f, 4e-7f, 0.45f);
        report("damp pile", 360);
        for (int k = 0; k < 400; ++k) sim.deposit(0.56f, 0.22f, 4e-7f, 0.05f);
        report("m0.05 pile", 120);
        // Mist a strip for 3 s (like the demo), then let it drain.
        {
            Rng rng(5);
            for (int k = 0; k < 216; ++k) {
                for (int d = 0; d < 9; ++d)
                    sim.addWater(rng.range(0.45f, 0.65f), rng.range(0.30f, 0.36f), 6e-6f / 72 / 9, 0, 0, 1.6f);
                sim.step(1.f / 72);
            }
            report("after mist", 1440);
        }
        return 0;
    }

#if !defined(_WIN32)
    GLFWwindow* window = nullptr;
    if (offscreen) {
        if (!startMacOffscreenGL()) return 1;
    } else {
        glfwSetErrorCallback([](int code, const char* message) { LOGE("GLFW error %d: %s", code, message); });
        if (!glfwInit()) { LOGE("glfwInit failed"); return 1; }
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);   // macOS gives its newest core context, 4.1
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
        glfwWindowHint(GLFW_DEPTH_BITS, 24);
        window = glfwCreateWindow(gWidth, gHeight, script.empty() ? "Heavenly Hollow" : "Sandbox (desktop preview)", nullptr, nullptr);
        if (!window) { LOGE("No GL 3.3 core context"); glfwTerminate(); return 1; }
        glfwMakeContextCurrent(window);
        if (!script.empty()) {
            // Interactive runs draw at the Retina framebuffer's full size. Scripted runs shrink the window so the
            // framebuffer is --size pixels and the stills come out the same size as on Windows.
            int fw = gWidth, fh = gHeight;
            glfwGetFramebufferSize(window, &fw, &fh);
            if (fw != gWidth || fh != gHeight) glfwSetWindowSize(window, gWidth * gWidth / std::max(1, fw), gHeight * gHeight / std::max(1, fh));
        }
        glfwSetFramebufferSizeCallback(window, onFramebufferSize);
        glfwSetCursorPosCallback(window, onCursor);
        glfwSetMouseButtonCallback(window, onButton);
        glfwSetScrollCallback(window, onScroll);
        glfwSetKeyCallback(window, onKey);
        glfwSetWindowCloseCallback(window, onClose);
        glfwGetFramebufferSize(window, &gWidth, &gHeight);
        glfwSwapInterval(script.empty() ? 1 : 0);
    }
    if (!loadGLFunctions()) {
        if (window) glfwTerminate();
        else stopMacOffscreenGL();
        return 1;
    }
#else
    HINSTANCE inst = GetModuleHandleA(nullptr);
    WNDCLASSA wc = {};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "SandboxDesk";
    RegisterClassA(&wc);
    RECT rc = {0, 0, gWidth, gHeight};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("SandboxDesk", "Sandbox (desktop preview)", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60,
                              rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    HDC dc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    pfd.cDepthBits = 24;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    HGLRC tmp = wglCreateContext(dc);
    wglMakeCurrent(dc, tmp);
    auto createCtx = (PFNWGLCREATECONTEXTATTRIBSARBPROC)wglGetProcAddress("wglCreateContextAttribsARB");
    int attribs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3, WGL_CONTEXT_PROFILE_MASK_ARB,
                     WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
    HGLRC ctx = createCtx ? createCtx(dc, nullptr, attribs) : nullptr;
    if (!ctx) { LOGE("No GL 3.3 core context"); return 1; }
    wglMakeCurrent(dc, ctx);
    wglDeleteContext(tmp);
    if (!loadGLFunctions()) return 1;
    auto swapInterval = (PFNWGLSWAPINTERVALEXTPROC)wglGetProcAddress("wglSwapIntervalEXT");
    if (swapInterval) swapInterval(script.empty() ? 1 : 0);
#endif
    LOGI("GL: %s / %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));

    JobPool pool;
    int hw = int(std::thread::hardware_concurrency());
    if (const char* wk = std::getenv("SANDBOX_WORKERS")) pool.start(std::atoi(wk));   // 0 = single thread, for profiling
    else pool.start(std::max(1, std::min(3, hw - 2)));  // same worker count as the headset build
    Game game;
    GameMode gm = script.rfind("tide", 0) == 0 || std::getenv("SANDBOX_TIDE") ? GameMode::Tide : GameMode::Sandbox;
    Layout lay = script.empty() || script == "garden" || script == "look" || script == "critter" || script == "animals" || script == "pottle" || script == "brand" || script == "crowd" || script == "mood" || script == "planting" || script == "lang" || script == "turn" || script == "finale" || script == "welcome" || script == "levels" || script == "settings" || script == "ring1" || script == "cast" || script == "kit" || script == "ring2" || script == "house" || script == "ring3" || script == "ring4" || script == "ring5" || script == "legends" || script == "props" || script == "seedsee" ? Layout::Garden : Layout::Beach;
    if (script == "demo") lay = Layout::Sandbox;
    // Interactive runs keep your gardens (garden1.bin.* .. garden3.bin.*, beside the program; garden.bin.* from before
    // the journal becomes Garden 1) and open the garden journal first (SANDBOX_NOMENU=1 goes straight in).
    const bool menuScript = script.rfind("mainmenu", 0) == 0;
    if (script.empty()) {
        game.slotBase = "garden";
#if defined(__APPLE__)
        if (const char* base = std::getenv("SANDBOX_GARDEN_BASE"); base && *base) game.slotBase = base;
        game.menuFirst = false;   // The Mac journal opens over the garden.
#else
        game.menuFirst = std::getenv("SANDBOX_NOMENU") == nullptr;
#endif
        Game::migrateLegacySave(game.slotBase);
        game.slot = Game::lastSlotOf(game.slotBase);
        game.savePath = Game::slotPath(game.slotBase, game.slot);
    }
    if (menuScript) { lay = Layout::Garden; menuTestSetup(script, outDir, game); }
    if (script == "cnote" || script == "fan" || script == "room" || script == "kurotalk" || script == "grip" || script == "kurobody" || script == "walklook") lay = Layout::Garden;
    if (script == "director") lay = Layout::Garden;
    if (script == "firstten") { lay = Layout::Garden; firstTen = true; }
    if (firstTen) {
        // The same ten minutes every time: a new garden, saved apart from yours (garden.bin.review), so yours is kept.
        lay = Layout::Garden;
        newGarden = true;
        if (!game.savePath.empty()) {
            if (langArg.empty())
                if (std::string saved = Game::savedLanguage(game.langBase()); !saved.empty()) setLanguage(saved);   // your language, though
            game.savePath += ".review";
        }
    }
#if defined(__APPLE__)
    game.pointerGardenTools = window && script.empty();
#endif
    game.firstTen = firstTen;
    game.levelsOn = script.empty() || script == "levels" || menuScript;   // the other scripts test other things with everything open
    game.debugSun = debugSun;
    game.debugPlaces = debugPlaces;
    if (const char* sp = std::getenv("SANDBOX_SAVE")) game.savePath = sp;   // scripted save / load check
    // The language chosen on the settings panel is kept beside the garden; --lang beats it.
    if (langArg.empty())
        if (std::string saved = Game::savedLanguage(game.langBase()); !saved.empty()) setLanguage(saved);
    if (std::getenv("SANDBOX_SCALAR")) game.sim.simd = false;               // reference water passes, for comparing
    game.freshGarden = newGarden;
    // Scripted runs test hands that dig (the scripts were written for them) unless told otherwise.
    if (!script.empty()) game.handsDig = std::getenv("SANDBOX_GENTLE") == nullptr;
    // SANDBOX_HANDFILTER=0: bare hands as they were before 2026-11-16, without the hand filters (game/hand_filter.h).
    if (const char* hf = std::getenv("SANDBOX_HANDFILTER"); hf && std::atoi(hf) == 0) game.handTuning.allOff();
    // SANDBOX_ACTS=0: the scoop, the hold and the buttons as they were before 2026-11-17 (Game::acts). Or a sum of what
    // to keep: 1 the scoop's trowel hold and early pour, 2 a tool held with the index finger free, 4 sinking buttons.
    if (const char* ae = std::getenv("SANDBOX_ACTS")) {
        const int m = std::atoi(ae);
        if (!(m & 1)) { game.acts.trowel = false; game.acts.pourDeg = 0; }
        if (!(m & 2)) game.acts.freeIndex = false;
        if (!(m & 4)) game.acts.sinkButtons = false;
    }
    // SANDBOX_TROWEL_DEG: try another angle for the scoop's trowel hold (Game::acts.trowelDeg).
    if (const char* td = std::getenv("SANDBOX_TROWEL_DEG")) game.acts.trowelDeg = float(std::atof(td));
    // Plot size: --plot 0..3, else the size last used (interactive) or small (scripts).
    game.setPlot(plotArg >= 0 ? plotArg : (script.empty() ? -1 : 0));
    if (layoutArg >= 0 && layoutArg < kLayoutCount) lay = Layout(layoutArg);
    game.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, gm, lay);
    if (timeArg >= 0) game.timeOfDay = timeArg;
    if (daySpeed >= 0) game.daySpeed = daySpeed;
    else if (!script.empty()) game.daySpeed = 0;   // scripted captures hold the light still
    AsyncTask simTask;
    float simDt = 1.f / 72;
    simTask.start([&] { game.stepSim(simDt); });

    Renderer renderer;
    GardenWalk walkLook;   // --script walklook: a seated garden visit, drawn as the headset draws it
    if (script == "walklook") renderer.gardenWalk = &walkLook;
    RenderOptions ro;
#if defined(__APPLE__)
    std::unique_ptr<MacGardenSession> macGarden;
    if (window && script.empty()) macGarden = std::make_unique<MacGardenSession>(window);
    ro.desktopPointer = bool(macGarden);
#endif
    ro.gles = false;
    ro.multiview = false;
    ro.passthrough = false;
    ro.shadowSize = shadowArg;
    if (cullArg >= 0) renderer.skinCull = cullArg;
    if (blobsArg >= 0) renderer.skinBlobFrom = blobsArg;
    if (animRateArg >= 0) renderer.skinAnimRate = animRateArg;
    if (triBudgetArg >= 0) renderer.skinTriBudget = triBudgetArg;
    if (weights2Arg >= 0) renderer.skinTwoWeights = weights2Arg;
    if (!renderer.init(ro)) LOGE("Renderer init reported shader errors");
    // Toon experiment (2026-11-24): SANDBOX_TOON="light,normals,texture,outline" (e.g. "2,1,1,0.0009"), SANDBOX_TOONDUMP=<dir>.
    if (const char* tv = std::getenv("SANDBOX_TOON")) {
        float ol = 0.f;
        std::sscanf(tv, "%d,%d,%d,%f", &renderer.toonLight, &renderer.toonNormals, &renderer.toonTexture, &ol);
        renderer.toonOutline = ol;
        LOGI("Toon: light %d, normals %d, texture %d, outline %.5f", renderer.toonLight, renderer.toonNormals, renderer.toonTexture, ol);
    }
    if (const char* td = std::getenv("SANDBOX_TOONDUMP")) renderer.toonDump = td;

    // Offscreen MSAA sRGB target, resolved for display and capture.
    GLuint msFbo = 0, msColor = 0, msDepth = 0, rsFbo = 0, rsColor = 0;
    int fbW = 0, fbH = 0;
    auto makeTargets = [&](int w, int h) {
        if (msFbo) {
            glDeleteFramebuffers(1, &msFbo); glDeleteRenderbuffers(1, &msColor); glDeleteRenderbuffers(1, &msDepth);
            glDeleteFramebuffers(1, &rsFbo); glDeleteRenderbuffers(1, &rsColor);
        }
        glEnable(0x8DB9);   // GL_FRAMEBUFFER_SRGB: desktop GL only encodes into an sRGB target when asked (GLES always does), so the preview matches the headset
        glGenRenderbuffers(1, &msColor);
        glBindRenderbuffer(GL_RENDERBUFFER, msColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_SRGB8_ALPHA8, w, h);
        glGenRenderbuffers(1, &msDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, msDepth);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, w, h);
        glGenFramebuffers(1, &msFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth);
        glGenRenderbuffers(1, &rsColor);
        glBindRenderbuffer(GL_RENDERBUFFER, rsColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_SRGB8_ALPHA8, w, h);
        glGenFramebuffers(1, &rsFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, rsFbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rsColor);
        fbW = w; fbH = h;
    };

    // Seated view: eyes ~45 cm above the table, 50 cm back from the box centre.
    const float viewK = Game::kW / 0.72f;   // step back for bigger plots
    float camYaw = 0, camPitch = -0.62f, camDist = 0.72f * viewK;
    double benchSim = 0, benchSimMax = 0, benchUpdate = 0, benchUpload = 0, benchRender = 0, benchUpdateMax = 0;
    double benchWater = 0, benchTalus = 0, benchWT = 0, benchST = 0, benchIters = 0, benchPass[3] = {0, 0, 0};
    int benchN = 0;
    vec3 camTarget = game.boxPose.p + vec3(0, 0.02f, -0.03f);
    HandDriver driver;
    int toolKey = 0;

    std::vector<Seg> segs;
    std::vector<int> shots;
    Audio audio;
    if (!wavPath.empty()) audio.loadSounds(loadAsset, soundTest ? "sound/test/cues.txt" : "sound/cues.txt");
    if (noMusic) audio.setVolume(SoundBus::Music, 0.f);
    if (!camPath.empty()) filmLoad(camPath);
    float filmFov = -1.f, filmHour = -1.f;   // (the hour is set again just before the update: a script may set its own)
#if defined(__APPLE__)
    // macOS: interactive runs are heard live through CoreAudio (core/audio.cpp); the Windows preview has no output.
    // SANDBOX_VOLUME=0..100 sets the loudness (default 70, as on the headset; 0 = no sound).
    const float liveVolume = std::getenv("SANDBOX_VOLUME") ? std::atoi(std::getenv("SANDBOX_VOLUME")) / 100.f : 0.7f;
    bool liveSound = false;
    int musicSeen = game.musicLevel, soundSeen = game.soundLevel;
    int lastCaptionVoice = -1;
    bool desktopCaptionOnly = false;
    if (script.empty() && wavPath.empty() && liveVolume > 0) {
        audio.loadSounds(loadAsset, soundTest ? "sound/test/cues.txt" : "sound/cues.txt");
        audio.setMaster(liveVolume);
        audio.setVolume(SoundBus::Effects, Game::levelGain(game.soundLevel));
        audio.setVolume(SoundBus::Music, noMusic ? 0.f : Game::levelGain(game.musicLevel));
        liveSound = audio.start();
    }
#endif
    // "--script musiccheck" (2026-11-20): nine minutes of the music alone, rendered offline; logs each stretch of quiet
    // (the gap between playlist tracks) and passes if one comes after a whole track and the music starts again.
    if (script == "musiccheck") {
        Audio mus;
        mus.loadSounds(loadAsset, "sound/cues.txt");
        SoundCues idle;
        idle.playing = true;
        idle.hour = 11.f;
        mus.setCues(idle);
        const int sec = Audio::kRate;
        std::vector<float> buf(size_t(sec) * 2);
        int quietRun = 0, gaps = 0, loudAfterGap = 0;
        bool sawGap = false;
        for (int t = 0; t < 9 * 60; ++t) {
            for (int part = 0; part < 10; ++part) mus.render(buf.data() + size_t(part) * (sec / 10) * 2, sec / 10);
            double e = 0;
            for (float v : buf) e += double(v) * v;
            const float db = float(10.0 * std::log10(e / double(buf.size()) + 1e-12));
            if (db < -55.f) ++quietRun;
            else {
                if (quietRun >= 3) { ++gaps; sawGap = t > 200; LOGI("musiccheck: quiet %d s ending at %d s", quietRun, t); }
                else if (sawGap) ++loudAfterGap;
                quietRun = 0;
            }
        }
        const bool ok = gaps >= 1 && loudAfterGap > 30;
        LOGI("musiccheck: %s (%d gaps, %d s of music after the first gap past 200 s)", ok ? "passed" : "FAILED", gaps, loudAfterGap);
        return ok ? 0 : 1;
    }
    std::vector<float> wavBuf;
    std::vector<int16_t> wavOut;
    vec3 handsFocus(0, 0, 0);
    // "look": still captures from a set of camera presets once the layout has settled.
    struct Cam { float yaw, pitch, dist; vec3 off; };
    std::vector<Cam> lookCams = {
        {0.00f, -0.80f, 0.95f, {0, 0.0f, 0.0f}},       // overview
        {0.55f, -0.55f, 0.80f, {0, 0.0f, 0.0f}},       // three-quarter
        {0.00f, -0.62f, 0.72f, {0, 0.02f, -0.03f}},    // seated
        {-0.30f, -0.42f, 0.30f, {0.05f, 0.03f, 0.0f}},  // close, low, on the shoreline
        {0.00f, -1.30f, 0.85f, {0, 0.0f, 0.0f}},       // top-down
    };
    const int kLookAt = 200 + 520;
    int lookAt = kLookAt;
    if (script == "look") {
        segs = {{0, 600, 0, Idle, .5f, 1.3f, .5f, 1.3f}};
        for (int k = 0; k < int(lookCams.size()); ++k) shots.push_back(kLookAt + k);
    } else if (script == "garden") {
        segs = gardenSegments();
        lookAt = 200 + segs.back().f1 + 1700;   // let the seed sprout and the grass come up
        for (int k = 0; k < int(lookCams.size()); ++k) shots.push_back(lookAt + k);
    } else if (script == "castle") {
        segs = castleSegments();
        lookAt = 200 + segs.back().f1 + 60;
        for (int k = 0; k < int(lookCams.size()); ++k) shots.push_back(lookAt + k);
        shots.push_back(200 + 400);
    } else if (script == "demo") {
        segs = demoSegments();
        shots = {120, 200, 345, 470, 700, 920, 1130, 1250, 1400, 1800};
    } else if (script == "tide" || script == "tide-raw") {
        segs = tideSegments(script == "tide");
        for (int f : {60, 920, 1530, 2620, 3000, 3700, 4100, 4780, 5200, 5860, 6300, 6940, 7400, 9990}) shots.push_back(200 + f);
    }
    const int kPlayStart = 200;  // the build animation runs first
    int lastFrame = segs.empty() ? -1 : kPlayStart + segs.back().f1;
    if (script == "look" || script == "castle" || script == "garden") lastFrame = lookAt + int(lookCams.size());
    if (script == "menu") lastFrame = 900;
    if (script == "hands") {
        lastFrame = kPlayStart + kHandsScriptFrames + 20;
        for (int f : {85, 100, 180, 240, 305, 330, 410, 475, 505, 545, 660, 695, 815, 835, 950, 1000, 1050, 1135, 1185, 1272, 1400, 1470, 1500}) shots.push_back(kPlayStart + f);
    }
    if (script == "critter") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 9000; }
    // "animals": leave a fresh garden alone for a while and see who comes.
    if (script == "animals") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 6400; shots = {3000, 4600, 6300, 6350}; }
    if (script == "resize") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 2900; }
    // "pottle": the skinned Pottle through its clips: crawl, idle, look around, tuck and peek, bow, happy, blink, sleepy lids.
    const int kPottleF0 = 260;
    if (script == "pottle") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPottleF0 + 2500; }
    // "brand": the refreshed look: title, bench, cards, a spirit wandering in and blooming, rain, night.
    if (script == "brand") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 2700; }
    // "ring1": M1 of docs/game_loop: the first ring of Nuvlets placed as residents round the plot, a still of all of
    // them, a close look at each, everyone told to do their job, a blighted plant for the Ladybird, and night (sleep).
    // The log says which kinds have a model, which lures and homes the default garden meets, and what each job did.
    if (script == "ring1") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 3500; }
    // "cast": every kind with a model on the table, in batches of up to 20 (the table holds 24): each batch by day
    // (idle and wandering) and by night (asleep). The log names any kind whose model did not load.
    const int kCastPer = 700;
    if (script == "cast") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 40 + kCastPer * 5; }
    // "kit": the Ring II world kit set out on the table (grown trees, a sapling, moonflowers, stones, a leaf pile, the
    // nest box, the perch, four trinkets) with a few residents for scale; stills by day, at night and of the prop tray.
    if (script == "kit") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 900; }
    // "ring2": Ring II comes in. Six Ring I residents light the lanterns that open it; the world kit is set out (grown
    // trees, one by the pond, a sapling, moonflowers, stones in the tall grass and by the pond, a leaf pile, the nest box,
    // a perch among flowers, trinkets); then a grey day, dusk, night and rain. The log says, for each Ring II kind,
    // whether its lure and home are met, and who came, bloomed and settled in each part of the day.
    const int kRing2Phase = 2400;
    if (script == "ring2") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 200 + kRing2Phase * 4; }
    // "ring3": the farmyard. Sixteen residents light the lanterns that open Ring III and go to sleep in the Lantern House
    // (their lanterns stay lit, the table stays free); the farmyard is set out by script; then a clear day, dusk, night
    // and rain. The log gives each Ring III kind's lure and home, and who came and settled.
    if (script == "ring3") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 200 + kRing2Phase * 4; }
    // "ring4": the wild edge. Thirty residents (the Cloverbun and the Bee among them) light the lanterns that open Ring IV and
    // sleep in the Lantern House; the wild edge is set out by script (hard dirt, a den, a hollow log, a big pond with a bank,
    // shallows, a stream, a lotus, a ledge and a nest, an apple tree, long grass on the west edge, a wallow, a wilted bed);
    // then dawn, day, a sunshower, dusk, night and rain (a drought comes after 20 s without rain in this test).
    if (script == "ring4") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 200 + kRing2Phase * 6; }
    // "ring5": far shores. 42 residents (the Ant among them) light the lanterns that open Ring V and sleep in the Lantern
    // House; bamboo, three trees in a row, a paddy, a faded bed, dry sand by the water with a flat stone and a sprout, pond
    // stones in the water, snow down to the water, a snowfield, a dry lawn and hard ground with a den are set out by script;
    // then day, dusk, night and rain (a drought after 20 s without rain in this test).
    if (script == "ring5") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 200 + kRing2Phase * 4; }
    // "legends": 32 residents (the Croc among them, 22 of them friends) light the lanterns that open the legends' ring and
    // sleep in the Lantern House; a deep pond with a stone bridge, stepping stones, a grown parasol tree, a spring basin, a
    // hut with a lantern, a cucumber and a dish stone in the pond, two sick flowers, a stone gate with a flower beside it, a
    // shrine, a big patch of tall grass, two young saplings and a lightning tree are set out by script; then day, rain,
    // dusk, night, dawn and morning (a drought after 20 s without rain in this test).
    if (script == "legends") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 200 + kRing2Phase * 6; }
    // "house": the Lantern House. 24 residents fill the table; a hand held out low beside one brings it onto the hand,
    // the hand carries it to the house door and holds still, and it goes in to sleep (its lantern stays lit). More are sent
    // in; stills of the shelves by day and night. Then a still hand at the first window brings that sleeper out onto the
    // hand, and it steps off where the hand rests in the garden. Last, the house is saved and read back.
    if (script == "house") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 1700; }
    // "lang": the game's text in the language given by --lang: the title, the bench, a run of hints (one wrapped by
    // the plaque), the three banners and both cards. Run it once per language into separate --out folders.
    if (script == "lang") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 1000; }
    if (script == "director") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kDirectorTestFrames; }
    if (script == "firstten") { segs = {{0, 1000000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kFirstTenFrames; }
    if (!recordPath.empty()) game.lesson.recorder.start(recordPath);
    std::string langHint;   // "lang": the hint shown this frame (set after Game::update, which writes its own)
    // "planting": working the ground and planting, by script: the hoe tills three furrows, the rake pulls half of them
    // flat, a hole is poked, one seed is pinched from the pouch, carried to the hole, set down in it, covered, and
    // comes up. Stills of each, and the log says whether each step did what it should.
    if (script == "planting") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 1500; shots.clear(); }
    int handsSeeds0 = 0, handsSprouted0 = 0;
    vec3 handsHole(0, 0, 0);
    // "mood": the look of the world, the same eight stills every time: overcast day (wide, low and close), rain, dusk,
    // night (wide, by the lantern, low across the plot). For judging light, colour, mist and glow against the key art.
    if (script == "mood") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 2140; if (crowdArg <= 0) crowdArg = 7; }
    // "crowd": the crowd benchmark: --crowd N Pottles (default 50; --crowdmix 1 for every kind with a model) wandering
    // and reacting, timed from two fixed seats: the seated view over the whole plot (frames 600-1099) and a close, low
    // view where most of the crowd is out of the picture (1200-1999). Costs per seat are logged at the end
    // (tools/crowd_bench.py runs it with each optimisation switched off in turn).
    if (script == "crowd") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = 2000; if (crowdArg <= 0) crowdArg = 50; }
    // "turn": the garden turned by the rim, the stick and the bench arrows while sand pours and animals walk (turn_test.cpp).
    if (script == "turn") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kTurnTestFrames; }
    // "finale": Lantern Night at the first dusk with 60 lanterns, every ring and a legend; once (finale_test.cpp).
    if (script == "finale") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kFinaleTestFrames; }
    // "welcome": the welcome rules at test scale: a want holds before its wisp comes, one guest at a time, a gap
    // between arrivals, settling only after eating (welcome_test.cpp).
    if (script == "welcome") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kWelcomeTestFrames; }
    if (menuScript) { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kMenuTestFrames; }   // from frame 0: the journal comes first
    if (script == "cnote") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kCNoteTestFrames; }
    if (script == "fan") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kFanTestFrames; }
    if (script == "room") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kRoomTestFrames; }
    if (script == "kurotalk") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kKuroTalkTestFrames; }
    if (script == "kurobody") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kKuroBodyTestFrames; }
    if (script == "grip") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kGripTestFrames; }
    // "--script walklook" (2026-11-27): stills of a seated garden visit as the headset draws it: the prop shop at the
    // table, then in the bed the movement coach, the menu, the Garden Kit's tool belt and the sprayer at work.
    if (script == "walklook") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + 520; }
    // "levels": a new garden on the gardener's path, levels 1 to 4 at the game's own timers (levels_test.cpp).
    if (script == "levels") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kLevelsTestFrames; }
    // "settings": the settings panel opened from the bench, the language switched and back, the panel closed (settings_test.cpp).
    if (script == "settings") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kSettingsTestFrames; }
    if (script == "seedsee") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kSeedTestFrames; }
    // "props": creatures going round trees and props, perching, and the light and build jobs (props_test.cpp).
    if (script == "props") { segs = {{0, 100000, 0, Idle, .5f, 1.3f, .5f, 1.3f}}; lastFrame = kPlayStart + kPropsTestFrames; }
    // Crowd bench sums per seat (0 wide, 1 close): cpu frame, behaviour, posing + submitting, draws, eye and shadow
    // triangles, poses from clips, palette rows, culled, blob shadows, creatures at LOD 0/1/2.
    struct CrowdSum { double cpu = 0, upd = 0, skin = 0, draws = 0, eyeTris = 0, shTris = 0, poses = 0, rows = 0, culled = 0, blobs = 0, demoted = 0, poseMs = 0, lod[3] = {0, 0, 0}, cpuMax = 0; int n = 0; };
    CrowdSum crowdSum[2];
    int crowdN = 0;
    std::string eventShot;   // set to save a named still this frame
    int stage = 0, stageF = 0, fed = 0;
    vec3 offerPos, carryFrom;

    double tPrev = nowSeconds(), statT = tPrev;
    int frames = 0, frame = 0;
    double simAcc = 0, simMax = 0, upAcc = 0;
    int statFrames = 0;
    std::vector<uint8_t> pixels;
    POINT lastMouse = {gMouseX, gMouseY};
    const bool renderOnDemand = offscreen && !bench && script != "crowd" && !std::getenv("SANDBOX_FILMLOG");
    while (!gQuit && (lastFrame < 0 || frame <= lastFrame)) {
#if defined(_WIN32)
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
#else
        if (window) glfwPollEvents();
        if (macGarden) {
            simTask.wait();
            if (gQuit || macGarden->wantsQuit) break;
            if (macGarden->handleInterface(game)) {
                glfwWaitEventsTimeout(0.04);
                tPrev = nowSeconds();
                continue;
            }
        }
#endif
        if (fbW != gWidth || fbH != gHeight) makeTargets(gWidth, gHeight);
        double tNow = nowSeconds();
        float dt = script.empty() ? float(std::min(0.05, tNow - tPrev)) : 1.f / 72;
        tPrev = tNow;

        // Camera.
        if (gRmb) {
            camYaw -= (gMouseX - lastMouse.x) * 0.006f;
            camPitch = clampf(camPitch - (gMouseY - lastMouse.y) * 0.006f, -1.5f, -0.05f);
        }
        lastMouse = {gMouseX, gMouseY};
        camDist = clampf(camDist * std::pow(0.9f, gWheel), 0.2f, 3.f);
        gWheel = 0;
#if defined(__APPLE__)
        if (macGarden) macGarden->camera(game, dt, camTarget, camYaw, camPitch, camDist);
#endif
        vec3 tgt = camTarget;
        if (script == "critter" && !game.creatures.list.empty() && stage < 5) {
            // Follow the Scuttlebug, close and low.
            camYaw = 0.35f; camPitch = -0.50f; camDist = 0.20f;
            tgt = game.simToWorld(game.creatures.list[0].p);
        } else if (script == "critter") {
            camYaw = 0; camPitch = -0.62f; camDist = 0.72f;
        }
        bool still = script == "look" || script == "castle" || script == "garden";
        if (script == "garden") {
            // Dig test: depth of each hole right after its plunge, and the seed's progress.
            static float h0[4];
            const float spots[4][2] = {{0.58f, 0.80f}, {0.70f, 0.62f}, {0.25f, 0.82f}, {0.17f, 0.20f}};
            const char* names[4] = {"dirt bed", "lawn", "sand", "snow"};
            auto at = [&](int k) { return game.sim.sandAt(spots[k][0] * Game::kW, spots[k][1] * Game::kD); };
            if (frame == kPlayStart) for (int k = 0; k < 4; ++k) h0[k] = at(k);
            for (int k = 0; k < 4; ++k)
                if (frame == kPlayStart + 20 + 76 * k + 36)
                    LOGI("dig test: %-8s  hole %.1f mm deep after a 0.5 s plunge (scoop bowl held 40 mm down)", names[k], (h0[k] - at(k)) * 1000.f);
            if (frame > kPlayStart && frame % 144 == 0)
                LOGI("garden f%d: %zu seeds lying or buried, %d sprouted, grass at seeded strip %.2f, time %.1f h", frame,
                     game.world.seeds.size(), game.world.sprouted, game.sim.grassAt(0.50f * Game::kW, 0.84f * Game::kD), game.timeOfDay);
            if (frame > kPlayStart && frame % 144 == 0 && !game.world.seeds.empty()) {
                const PlantedSeed& sd = game.world.seeds[0];
                LOGI("  seed: cover %.1f mm, dirt %.2f, snow %.2f, moisture %.2f, water %.1f mm, age %.1f s", (game.sim.sandAt(sd.x, sd.z) - sd.restY) * 1000.f,
                     game.sim.dirtAt(sd.x, sd.z), game.sim.snowAt(sd.x, sd.z), game.sim.moistureAt(sd.x, sd.z), game.sim.waterAt(sd.x, sd.z) * 1000.f, sd.age);
            }
        }
        if (still && frame >= lookAt && frame < lookAt + int(lookCams.size())) {
            const Cam& c = lookCams[frame - lookAt];
            camYaw = c.yaw; camPitch = c.pitch; camDist = c.dist * viewK;
            tgt = game.boxPose.p + c.off;
        }
        if (script == "animals" && !game.visitors.list.empty() && frame >= 6340) {
            // A close look at whoever came first and whoever came last.
            const Visitor& v = frame >= 6350 ? game.visitors.list.back() : game.visitors.list.front();
            camYaw = 0.5f; camPitch = -0.55f; camDist = 0.16f;
            tgt = game.simToWorld(v.p) + vec3(0, 0.01f, 0);
        }
        if (crowdArg > 0 && frame == 1) { game.visitors.crowd = crowdArg; game.visitors.crowdMix = crowdMixArg; game.weatherForce = 1; }
        if (weatherArg >= 0 && frame == 2) game.weatherForce = weatherArg;
        renderer.skinLod = lodArg;
        renderer.skinFast = skinFastArg;
        if (script == "crowd") {
            const int f = frame;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            if (f < 1100) look(game.boxPose.p + vec3(0, 0.02f, 0), 0.0f, -0.62f, 0.80f * viewK);
            else look(game.boxPose.p + vec3(0.02f, 0.02f, 0.03f), 0.5f, -0.38f, 0.30f);
            if (f == 1000) eventShot = "overview";
            if (f == 1900) eventShot = "close";
            if (f % 360 == 0 && f > 0) {
                int st[6] = {0, 0, 0, 0, 0, 0}, spirits = 0;
                for (const Visitor& v : game.visitors.list) { ++st[int(v.state)]; spirits += v.spirit > 0.02f; }
                LOGI("crowd f%d: %zu here (%d spirits) | walking %d, idle %d, eating %d, hiding %d | %d greetings, %d frights | update %.3f ms, skin %.3f ms | LOD 0/1/2: %d/%d/%d",
                     f, game.visitors.list.size(), spirits, st[1] + st[0], st[2], st[3], st[4], game.visitors.greetings, game.visitors.frights,
                     game.visitors.statMs, renderer.statSkinMsLast, renderer.statSkinLod[0], renderer.statSkinLod[1], renderer.statSkinLod[2]);
            }
        }
        if (script == "planting" && frame >= kPlayStart + 20) {
            // Where the camera looks for each still (set here, before this frame's view is worked out).
            const int f = frame - (kPlayStart + 20);
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const float lx = 0.70f * game.sim.width(), lz = 0.60f * game.sim.depth();
            if (f < 120) look(game.simToWorld({lx, game.sim.sandAt(lx, lz), lz + 0.01f}), 2.2f, -0.42f, 0.24f);
            else if (f < 200) look(game.tools[0].pose.p + vec3(0, 0.01f, -0.03f), 0.5f, -0.75f, 0.13f);
            else if (f < 1000) look(game.simToWorld(handsHole), 2.5f, -0.62f, 0.13f);
            else look(game.simToWorld(handsHole), 2.5f, -0.42f, 0.12f);
        }
        if (script == "mood") {
            const int f = frame;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            vec3 lamp = mid;
            for (const Prop& p : game.world.props) if (p.kind == Prop::Torch) { lamp = game.simToWorld(p.p) + vec3(0, 0.03f, 0); break; }
            vec3 one = mid;
            if (!game.visitors.list.empty()) one = game.simToWorld(game.visitors.list.front().p) + vec3(0, 0.02f, 0);
            if (f == 1) { game.timeOfDay = 13.f; game.weatherForce = 1; game.visitors.bloomAfter = 2.f; }
            if (f < 700) look(mid, 0.35f, -0.50f, 0.84f * viewK);
            if (f == 640) eventShot = "1_day_wide";
            if (f >= 700 && f < 760) look(mid + vec3(0.02f, 0.01f, -0.02f), 2.35f, -0.24f, 0.40f);
            if (f == 740) eventShot = "2_day_low";
            if (f >= 760 && f < 820) look(one, 0.6f, -0.30f, 0.17f);
            if (f == 800) eventShot = "3_day_close";
            if (f == 820) game.weatherForce = 3;
            if (f >= 820 && f < 1300) look(mid, 0.35f, -0.50f, 0.84f * viewK);
            if (f == 1280) eventShot = "4_rain_wide";
            if (f == 1300) { game.timeOfDay = 18.9f; game.weatherForce = 1; }
            if (f >= 1300 && f < 1600) look(mid, -0.30f, -0.42f, 0.80f * viewK);
            if (f == 1580) eventShot = "5_dusk_wide";
            if (f == 1600) { game.timeOfDay = 22.5f; game.weatherForce = 0; }
            if (f >= 1600 && f < 1960) look(mid, 0.35f, -0.50f, 0.84f * viewK);
            if (f == 1940) eventShot = "6_night_wide";
            if (f >= 1960 && f < 2100) look(lamp, 0.9f, -0.28f, 0.22f);
            if (f == 2080) eventShot = "7_night_lantern";
            if (f >= 2100) look(mid + vec3(0.02f, 0.01f, -0.02f), 2.35f, -0.22f, 0.40f);
            if (f == 2130) eventShot = "8_night_low";
        }
        if (script == "ring1") {
            const int f = frame - kPlayStart;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            static std::vector<Species> ring1;
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            if (f == 1) { game.weatherForce = 1; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.bloomAfter = 3.f; }
            if (f == 40) {
                std::string s;
                for (int k = 0; k < speciesCount(); ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring != 1) continue;
                    s += d.key + (game.creatureAsset(Species(k)) ? "(model) " : d.legacyMesh >= 0 ? "(stand-in) " : "(none) ");
                    if (d.lure != Lure::Critter) ring1.push_back(Species(k));
                }
                LOGI("ring1: kinds %s", s.c_str());
                const float W = game.sim.width(), D = game.sim.depth();
                for (size_t k = 0; k < ring1.size(); ++k) {
                    float a = float(k) / float(ring1.size()) * 2.f * kPi;
                    vec2 at = {W * 0.5f + std::sin(a) * W * 0.30f, D * 0.5f + std::cos(a) * D * 0.30f};
                    game.visitors.placeResident(ring1[k], game.sim, at, k % 3 == 0 ? 1.f : 0.3f);
                }
                LOGI("ring1: placed %zu residents", game.visitors.list.size());
            }
            if (f == 120) {
                std::string s;
                for (Species sp : ring1) s += speciesDef(sp).key + " lure " + (game.visitors.lureMet[sp] ? "met" : "-") + " home " + (game.visitors.stayMet[sp] ? "met" : "-") + "; ";
                LOGI("ring1: default garden: %s", s.c_str());
                LOGI("ring1: lanterns %d ring %d", game.visitors.lanterns, game.visitors.ring);
            }
            if (f >= 60 && f < 260) look(mid, 0.35f, -0.62f, 0.80f);
            if (f == 240) eventShot = "ring1_all";
            const int close0 = 260, per = 50;
            if (f >= close0 && f < close0 + per * int(ring1.size())) {
                const int k = (f - close0) / per;
                for (const Visitor& v : game.visitors.list)
                    if (v.sp == ring1[size_t(k)]) look(game.simToWorld(v.p) + vec3(0, speciesDef(v.sp).height * 0.5f, 0), 0.6f, -0.38f, 0.20f);
                if ((f - close0) % per == per - 5) eventShot = "ring1_" + speciesDef(ring1[size_t(k)]).key;
            }
            const int jobs0 = close0 + per * 12;
            if (f == jobs0) {
                // A blighted plant for the Ladybird, and everyone's job due now.
                for (Decor& d : game.world.decor)
                    if (d.state == 0 && (d.kind == uint8_t(DecorKind::Sunbell) || d.kind == uint8_t(DecorKind::BerryBush))) { d.health = 1; d.tint = 0.6f; d.grow = 1; LOGI("ring1: blighted a plant at %.2f %.2f", d.x, d.z); break; }
                for (Visitor& v : game.visitors.list) { v.jobIn = 0; v.state = Visitor::Idle; }
            }
            if (f >= jobs0 && f < jobs0 + 700) look(mid, 0.35f, -0.62f, 0.80f);
            if (f == jobs0 + 650) {
                LOGI("ring1: jobs done %d, seeds %zu, blighted left %d", game.visitors.jobsDone, game.world.seeds.size(), game.visitors.reading.sick);
                eventShot = "ring1_after_jobs";
            }
            if (f == jobs0 + 700) game.timeOfDay = 22.5f;
            if (f >= jobs0 + 700 && f < jobs0 + 1000) look(mid, 0.35f, -0.55f, 0.55f);
            if (f == jobs0 + 950) eventShot = "ring1_night";
            // Then an empty garden at dusk: who comes on their own, as wisps, and blooms?
            if (f == jobs0 + 1000) { game.visitors.list.clear(); game.timeOfDay = 17.6f; game.visitors.noLeaving = false; LOGI("ring1: garden emptied at dusk"); }
            if (f == jobs0 + 1150 || f == jobs0 + 1500 || f == jobs0 + 1900) {
                std::string s;
                for (const Visitor& v : game.visitors.list) s += speciesDef(v.sp).key + (v.spirit > 0.5f ? "(wisp) " : "(bloomed) ");
                LOGI("ring1: arrivals so far %d: %s", game.visitors.arrivals, s.c_str());
            }
            if (f >= jobs0 + 1000) look(mid, 0.35f, -0.62f, 0.80f);
            if (f == jobs0 + 1890) eventShot = "ring1_dusk_arrivals";
            if (f % 300 == 0 && f > 0) {
                int st[9] = {};
                for (const Visitor& v : game.visitors.list) ++st[int(v.state)];
                LOGI("ring1 f%d: %zu visitors (idle %d wander %d eat %d work %d), guide: %s", f, game.visitors.list.size(), st[2], st[1], st[3], st[6], game.visitors.guide.c_str());
            }
        }
        if (script == "cast") {
            const int f = frame - kPlayStart;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            static std::vector<Species> all;
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            if (f == 1) {
                game.weatherForce = 1; game.timeOfDay = 11.f; game.visitors.noLeaving = true;
                for (int r = 1; r <= 6; ++r)
                    for (int k = 0; k < speciesCount(); ++k)
                        if (speciesDef(Species(k)).ring == r && speciesDef(Species(k)).model && speciesDef(Species(k)).lure != Lure::Critter) all.push_back(Species(k));
                LOGI("cast: %zu kinds with a model", all.size());
            }
            const int b = (f - 40) / kCastPer, g = (f - 40) % kCastPer;
            const size_t per = 20, first = size_t(b) * per;
            if (f >= 40 && first < all.size()) {
                if (g == 0) {
                    game.visitors.list.clear();
                    game.timeOfDay = 11.f;
                    const float W = game.sim.width(), D = game.sim.depth();
                    const size_t n = std::min(per, all.size() - first);
                    std::string ok, bad;
                    for (size_t k = 0; k < n; ++k) {
                        const Species sp = all[first + k];
                        const int col = int(k % 5), row = int(k / 5);
                        game.visitors.placeResident(sp, game.sim, {W * (0.14f + 0.18f * col), D * (0.18f + 0.21f * row)}, 0.5f);
                        const CreatureAsset* a = game.creatureAsset(sp);
                        (a ? ok : bad) += speciesDef(sp).key + (a ? "(" + std::to_string(a->clips.size()) + ") " : " ");
                    }
                    LOGI("cast batch %d: loaded %s", b + 1, ok.c_str());
                    if (!bad.empty()) LOGW("cast batch %d: NOT LOADED %s", b + 1, bad.c_str());
                }
                look(mid, 0.35f, -0.62f, 0.80f);
                if (g == 300) eventShot = "cast_" + std::to_string(b + 1) + "_day";
                if (g == 320) game.timeOfDay = 23.f;
                if (g == 660) eventShot = "cast_" + std::to_string(b + 1) + "_night";
                if (g == 650) {
                    int st[9] = {};
                    for (const Visitor& v : game.visitors.list) ++st[int(v.state)];
                    LOGI("cast batch %d: %zu on the table (idle %d wander %d eat %d)", b + 1, game.visitors.list.size(), st[2], st[1], st[3]);
                }
            }
        }
        if (script == "ring2") {
            const int f = frame - kPlayStart;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            static std::vector<Species> ring2;
            static std::vector<uint8_t> came, settled;
            if (f == 1) {
                game.weatherForce = 1; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.onlyRing = 2; game.visitors.bloomAfter = 3.f;
                for (int k = 0; k < speciesCount(); ++k) if (speciesDef(Species(k)).ring == 2) ring2.push_back(Species(k));
                came.assign(size_t(speciesCount()), 0); settled.assign(size_t(speciesCount()), 0);
            }
            if (f == 20) {
                // Six Ring I residents round the edge (their lanterns open Ring II).
                const char* r1[] = {"snail", "bee", "rabbit", "mouse", "beetle", "sparrow"};
                for (int k = 0; k < 6; ++k) game.visitors.placeResident(speciesByKey(r1[k]), game.sim, {W * (0.12f + 0.15f * k), D * 0.90f}, 0.5f);
                // Where is the pond? The wettest point on a coarse grid.
                vec2 pond = {W * 0.3f, D * 0.5f};
                float best = 0;
                for (int j = 1; j < 12; ++j)
                    for (int i = 1; i < 18; ++i) {
                        float x = W * i / 18.f, z = D * j / 12.f, w = game.sim.waterAt(x, z);
                        if (w > best) { best = w; pond = {x, z}; }
                    }
                World& w = game.world;
                auto dry = [&](vec2 at) {   // the nearest dry spot to at, stepping away from the pond
                    for (int k = 0; k < 20 && game.sim.waterAt(at.x, at.y) > 0.001f; ++k) { at.x += (at.x - pond.x) * 0.15f + 0.004f; at.y += (at.y - pond.y) * 0.15f; }
                    return vec2{clampf(at.x, 0.03f, W - 0.03f), clampf(at.y, 0.03f, D - 0.03f)};
                };
                vec2 byPond = dry({pond.x + 0.10f, pond.y - 0.04f});
                w.addPlant(game.sim, DecorKind::Oak, byPond.x, byPond.y, 1.f);
                w.addPlant(game.sim, DecorKind::Mulberry, W * 0.62f, D * 0.22f, 1.f);
                w.addPlant(game.sim, DecorKind::Chestnut, W * 0.84f, D * 0.24f, 1.f);
                w.addPlant(game.sim, DecorKind::Oak, W * 0.86f, D * 0.60f, 0.3f);
                w.addPlant(game.sim, DecorKind::Moonflower, W * 0.46f, D * 0.42f, 1.f);
                w.addPlant(game.sim, DecorKind::Moonflower, W * 0.50f, D * 0.44f, 1.f);
                w.addPlant(game.sim, DecorKind::BerryBush, W * 0.55f, D * 0.47f, 1.f);
                w.addPlant(game.sim, DecorKind::Sunbell, W * 0.72f, D * 0.47f, 1.f);
                vec2 ps = dry({pond.x + 0.05f, pond.y + 0.05f});
                w.addProp(game.sim, Prop::PondStones, ps.x, ps.y);
                // The warm stone in the tallest grass there is.
                vec2 tallAt = {W * 0.7f, D * 0.6f};
                float tg = 0;
                for (int j = 1; j < 12; ++j)
                    for (int i = 1; i < 18; ++i) {
                        float x = W * i / 18.f, z = D * j / 12.f, g = game.sim.grassAt(x, z);
                        if (g > tg && game.sim.waterAt(x, z) < 0.001f) { tg = g; tallAt = {x, z}; }
                    }
                w.addProp(game.sim, Prop::Stone, tallAt.x, tallAt.y);
                w.addProp(game.sim, Prop::LeafPile, W * 0.20f, D * 0.70f);
                w.addProp(game.sim, Prop::NestBox, W * 0.40f, D * 0.20f);
                w.addProp(game.sim, Prop::Perch, W * 0.76f, D * 0.42f);
                w.addProp(game.sim, Prop::Trinket, W * 0.30f, D * 0.78f);
                w.addProp(game.sim, Prop::Trinket, W * 0.34f, D * 0.80f);
                LOGI("ring2: pond at %.2f %.2f, tall grass %.2f at %.2f %.2f; %zu props, %zu decor", pond.x, pond.y, tg, tallAt.x, tallAt.y, w.props.size(), w.decor.size());
            }
            auto report = [&](const char* when) {
                std::string s;
                for (Species sp : ring2) {
                    const SpeciesDef& d = speciesDef(sp);
                    s += d.key + "(" + (game.visitors.lureMet[sp] ? "L" : "-") + (game.visitors.stayMet[sp] ? "H" : "-") + ") ";
                }
                LOGI("ring2 %s: lanterns %d ring %d; lure/home met: %s", when, game.visitors.lanterns, game.visitors.ring, s.c_str());
                const GardenReading& r = game.visitors.reading;
                LOGI("ring2 %s: trees %d/%d/%d saplings %d moonflowers %d flowerKinds %d stones %d pondStones %d leafPiles %d nest %d perch %d trinkets %d residents %d treeNearPond %d twoTall %d perchNearFlowers %d stoneNearPond %d tall %.0f cm2 pond %.0f cm2 sand %.0f cm2 drySoil %.0f cm2",
                     when, r.trees[0], r.trees[1], r.trees[2], r.saplings, r.moonflowers, r.flowerKinds, r.stones, r.pondStones, r.leafPiles,
                     r.nestBoxes, r.perches, r.trinkets, r.residents, int(r.treeNearPond), int(r.twoTall), int(r.perchNearFlowers), int(r.stoneNearPond),
                     r.tall * 1e4f, r.pond * 1e4f, r.sand * 1e4f, r.drySoil * 1e4f);
            };
            if (f == 150) report("grey day");
            // Track who comes and who settles.
            for (const Visitor& v : game.visitors.list) {
                if (speciesDef(v.sp).ring != 2) continue;
                if (!came[v.sp]) { came[v.sp] = 1; LOGI("ring2 f%d: the %s comes", f, speciesDef(v.sp).key.c_str()); }
                if (v.resident && !settled[v.sp]) { settled[v.sp] = 1; LOGI("ring2 f%d: the %s settles", f, speciesDef(v.sp).key.c_str()); }
            }
            const int ph = (f - 200) / kRing2Phase, pf = (f - 200) % kRing2Phase;
            const char* phases[4] = {"grey day", "dusk", "night", "rain"};
            if (f >= 200 && ph < 4) {
                if (pf == 0) {
                    if (ph == 0) { game.weatherForce = 1; game.timeOfDay = 11.f; }
                    if (ph == 1) { game.weatherForce = 0; game.timeOfDay = 18.2f; }
                    if (ph == 2) { game.weatherForce = 0; game.timeOfDay = 23.f; }
                    if (ph == 3) { game.weatherForce = 3; game.timeOfDay = 13.f; }
                    if (ph >= 2) {   // the table holds 24 and there is no Lantern House yet: settled Ring II kinds make room
                        size_t before = game.visitors.list.size();
                        game.visitors.list.erase(std::remove_if(game.visitors.list.begin(), game.visitors.list.end(), [](const Visitor& v) {
                            return speciesDef(v.sp).ring == 2 && v.resident; }), game.visitors.list.end());
                        LOGI("ring2: %zu settled Ring II residents step off the table to make room", before - game.visitors.list.size());
                    }
                    LOGI("ring2: %s begins", phases[ph]);
                }
                if (pf == 300) report(phases[ph]);
                look(mid, 0.35f, -0.62f, 0.80f);
                if (pf == kRing2Phase - 10) {
                    eventShot = std::string("ring2_") + (ph == 0 ? "grey" : ph == 1 ? "dusk" : ph == 2 ? "night" : "rain");
                    std::string s;
                    for (const Visitor& v : game.visitors.list)
                        if (speciesDef(v.sp).ring == 2) s += speciesDef(v.sp).key + (v.resident ? "(resident) " : v.spirit > 0.5f ? "(wisp) " : "(visitor) ");
                    LOGI("ring2 end of %s: %zu on the table; Ring II: %s", phases[ph], game.visitors.list.size(), s.c_str());
                }
            }
            if (f == 200 + kRing2Phase * 4 - 2) {
                std::string c, st, no;
                for (Species sp : ring2) {
                    (settled[sp] ? st : came[sp] ? c : no) += speciesDef(sp).key + " ";
                }
                LOGI("ring2 summary: settled: %s| came, not settled: %s| never came: %s", st.c_str(), c.c_str(), no.c_str());
            }
        }
        if (script == "ring3") {
            const int f = frame - kPlayStart;
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            SandSim& sim = game.sim;
            static std::vector<Species> ring3;
            static std::vector<uint8_t> came, settled;
            auto at = [&](float x, float z) { return sim.idx(clampi(int(x / sim.dx), 0, sim.nx - 1), clampi(int(z / sim.dx), 0, sim.nz - 1)); };
            auto disc = [&](float cx, float cz, float r, auto fn) {
                const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
                const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i) {
                        float x = (i + 0.5f) * sim.dx - cx, z = (j + 0.5f) * sim.dx - cz, d = std::sqrt(x * x + z * z);
                        if (d <= r) fn(sim.idx(i, j), d / r);
                    }
                sim.wakeRect(i0, j0, i1, j1);
            };
            if (f == 1) {
                game.weatherForce = 0; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.onlyRing = 3; game.visitors.bloomAfter = 3.f;
                for (int k = 0; k < speciesCount(); ++k) if (speciesDef(Species(k)).ring == 3) ring3.push_back(Species(k));
                came.assign(size_t(speciesCount()), 0); settled.assign(size_t(speciesCount()), 0);
                // Sixteen residents of Rings I and II, then into the Lantern House: 16 lanterns, an empty table.
                int placed = 0;
                for (int k = 0; k < speciesCount() && placed < 16; ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring > 2 || d.lure == Lure::Critter) continue;
                    game.visitors.placeResident(Species(k), sim, {W * (0.1f + 0.05f * placed), D * 0.95f}, 0.6f);
                    ++placed;
                }
                while (!game.visitors.list.empty()) game.visitors.restNow(0);
            }
            if (f == 20) {
                simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
                // Where things are: the pond (wettest point), the dirt bed, the tall grass, the hut.
                vec2 pond = {W * 0.3f, D * 0.5f}, dirtAt = {W * 0.6f, D * 0.8f}, tallAt = {W * 0.7f, D * 0.6f}, lawnAt = {W * 0.5f, D * 0.5f};
                float bw = 0, bd = 0, bt = 0, bl = 0;
                for (int j = 2; j < 22; ++j)
                    for (int i = 2; i < 34; ++i) {
                        float x = W * i / 36.f, z = D * j / 24.f;
                        const int k = at(x, z);
                        if (sim.w[k] > bw) { bw = sim.w[k]; pond = {x, z}; }
                        if (sim.w[k] < 0.001f && sim.dirt[k] > bd && sim.grass[k] < 0.1f) { bd = sim.dirt[k] + 0.001f * i; dirtAt = {x, z}; }
                        if (sim.w[k] < 0.001f && sim.grass[k] > bt) { bt = sim.grass[k]; tallAt = {x, z}; }
                        if (sim.w[k] < 0.001f && sim.grass[k] > 0.3f && sim.grass[k] < 0.5f && std::fabs(x - W * 0.5f) < std::fabs(lawnAt.x - W * 0.5f)) { bl = 1; lawnAt = {x, z}; }
                    }
                vec3 hut = {W * 0.5f, 0, D * 0.3f};
                for (const Prop& q : game.world.props) if (q.kind == Prop::Hut) hut = q.p;
                World& w = game.world;
                // The pond: its bed dug 2.5 cm deeper and 1.2 cm more water: deep, with a steep bank all round.
                disc(pond.x, pond.y, 0.06f, [&](int k, float) { if (sim.w[k] > 0.001f) { sim.h[k] -= 0.025f; sim.w[k] += 0.012f; } });
                // A sandcastle of three wet towers beside it (the moat is the pond).
                for (int t = 0; t < 3; ++t) {
                    const float tx = pond.x + 0.09f + 0.035f * t, tz = pond.y + 0.07f;
                    disc(tx, tz, 0.013f, [&](int k, float u) { sim.h[k] += 0.045f * (1.f - 0.25f * u); sim.m[k] = 1.f; sim.dirt[k] = 0.f; sim.grass[k] = 0.f; });
                }
                // A steep wet bank along the near side of the pond (the kingfisher's).
                for (int k = 0; k < 7; ++k) {
                    float a = -0.9f + 0.3f * k, bx = pond.x + std::sin(a) * 0.075f, bz = pond.y + std::cos(a) * 0.075f;
                    if (sim.w[at(bx, bz)] < 0.001f) disc(bx, bz, 0.012f, [&](int kk, float u) { sim.h[kk] += 0.022f * (1.f - 0.3f * u); sim.m[kk] = 1.f; });
                }
                // A yard: two fences on the dirt bed with grain between them; a fold: two fences by the tall grass.
                w.addProp(sim, Prop::Fence, dirtAt.x - 0.05f, dirtAt.y);
                w.addProp(sim, Prop::Fence, dirtAt.x + 0.05f, dirtAt.y);
                for (int k = 0; k < 4; ++k) w.addSeed(sim, dirtAt.x - 0.02f + 0.013f * k, dirtAt.y + 0.01f, int(SeedKind::Sunbell));
                w.addProp(sim, Prop::Fence, tallAt.x - 0.06f, tallAt.y);
                w.addProp(sim, Prop::Fence, tallAt.x + 0.06f, tallAt.y);
                w.addProp(sim, Prop::Fence, hut.x + 0.10f, hut.z);
                // The coop, a trough by the hut, the rock ledge, a keepsake buried under a little heap.
                w.addProp(sim, Prop::Coop, dirtAt.x, dirtAt.y - 0.08f);
                w.addProp(sim, Prop::Trough, hut.x - 0.08f, hut.z + 0.04f);
                w.addProp(sim, Prop::Ledge, W * 0.88f, D * 0.30f);
                const int ks = w.addProp(sim, Prop::Keepsake, W * 0.16f, D * 0.80f);
                const vec3 kp = w.props[size_t(ks)].p;
                disc(kp.x, kp.z, 0.02f, [&](int k, float u) { sim.h[k] += 0.009f * (1.f - u * u); });
                // Trees: an apple on the lawn, an oak far from it, a sapling, a leaf pile.
                w.addPlant(sim, DecorKind::Apple, lawnAt.x, lawnAt.y, 1.f);
                w.addPlant(sim, DecorKind::Oak, W * 0.86f, D * 0.62f, 1.f);
                w.addPlant(sim, DecorKind::Chestnut, W * 0.10f, D * 0.20f, 0.3f);
                w.addProp(sim, Prop::LeafPile, W * 0.80f, D * 0.70f);
                // A wallow (soaked dirt), damp sand, and a steep earth mound.
                disc(dirtAt.x + 0.10f, dirtAt.y - 0.04f, 0.035f, [&](int k, float) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 0.95f; sim.w[k] = 0.004f; });
                // Reeds at the pond edge (the dig drowned the old ones).
                for (int k = 0; k < 3; ++k) {
                    float a = 3.4f + 0.5f * k, rx = pond.x + std::sin(a) * 0.065f, rz = pond.y + std::cos(a) * 0.065f;   // far side, clear of the bank
                    w.addPlant(sim, DecorKind::Reed, rx, rz, 1.f);
                }
                disc(pond.x - 0.02f, pond.y + 0.11f, 0.06f, [&](int k, float) { if (sim.w[k] < 0.001f && sim.dirt[k] < 0.2f) sim.m[k] = 0.6f; });
                disc(W * 0.72f, D * 0.20f, 0.035f, [&](int k, float u) { sim.h[k] += 0.035f * (1.f - u); sim.dirt[k] = 1.f; sim.grass[k] = 0.f; });
                // A long lawn: grass sown over the middle.
                for (int k = 0; k < 12; ++k) sim.sowGrass(W * (0.30f + 0.035f * k), D * 0.45f, 0.03f);
                LOGI("ring3: pond %.2f %.2f (deepest %.1f mm), dirt %.2f %.2f, tall %.2f %.2f, lawn %.2f %.2f (%d), hut %.2f %.2f; %zu props",
                     pond.x, pond.y, bw * 1000.f, dirtAt.x, dirtAt.y, tallAt.x, tallAt.y, lawnAt.x, lawnAt.y, int(bl), hut.x, hut.z, w.props.size());
            }
            auto report = [&](const char* when) {
                std::string s;
                for (Species sp : ring3) s += speciesDef(sp).key + "(" + (game.visitors.lureMet[sp] ? "L" : "-") + (game.visitors.stayMet[sp] ? "H" : "-") + ") ";
                LOGI("ring3 %s: lanterns %d ring %d; lure/home met: %s", when, game.visitors.lanterns, game.visitors.ring, s.c_str());
                const GardenReading& r = game.visitors.reading;
                LOGI("ring3 %s: fences %d coops %d troughs %d ledges %d keepsakesBuried %d apples %d towers %d yard %d fold %d treeOnLawn %d treesApart %d deepPond %d moat %d bank %d sandByPond %d troughByHut %d hutByFence %d mud %.0f dampSand %.0f steep %.0f lawn %.0f tall %.0f pond %.0f damp %.0f cm2",
                     when, r.fences, r.coops, r.troughs, r.ledges, r.keepsakesBuried, r.apples, r.towers, int(r.yard), int(r.fold), int(r.treeOnLawn), int(r.treesApart),
                     int(r.deepPond), int(r.moat), int(r.bank), int(r.sandByPond), int(r.troughByHut), int(r.hutByFence), r.mud * 1e4f, r.dampSand * 1e4f, r.steep * 1e4f,
                     r.lawn * 1e4f, r.tall * 1e4f, r.pond * 1e4f, r.damp * 1e4f);
            };
            if (f == 150) report("start");
            for (const Visitor& v : game.visitors.list) {
                if (speciesDef(v.sp).ring != 3) continue;
                if (!came[v.sp]) { came[v.sp] = 1; LOGI("ring3 f%d: the %s comes", f, speciesDef(v.sp).key.c_str()); }
                if (v.resident && !settled[v.sp]) { settled[v.sp] = 1; LOGI("ring3 f%d: the %s settles", f, speciesDef(v.sp).key.c_str()); }
            }
            const int ph = (f - 200) / kRing2Phase, pf = (f - 200) % kRing2Phase;
            const char* phases[4] = {"day", "dusk", "night", "rain"};
            if (f >= 200 && ph < 4) {
                if (pf == 0) {
                    if (ph == 0) { game.weatherForce = 0; game.timeOfDay = 11.f; }
                    if (ph == 1) { game.weatherForce = 0; game.timeOfDay = 18.2f; }
                    if (ph == 2) { game.weatherForce = 0; game.timeOfDay = 23.f; }
                    if (ph == 3) { game.weatherForce = 3; game.timeOfDay = 13.f; }
                    // Settled farmyard kinds go to sleep in the Lantern House to make room on the table.
                    for (size_t i = 0; i < game.visitors.list.size();)
                        if (game.visitors.list[i].resident && game.visitors.restNow(i)) continue; else ++i;
                    LOGI("ring3: %s begins (%zu asleep in the Lantern House)", phases[ph], game.visitors.resting.size());
                }
                if (pf == 300) report(phases[ph]);
                camTarget = mid; camYaw = 0.35f; camPitch = -0.62f; camDist = 0.80f;
                if (pf == kRing2Phase - 10) eventShot = std::string("ring3_") + phases[ph];
            }
            if (f == 200 + kRing2Phase * 4 - 2) {
                std::string c, st, no;
                for (Species sp : ring3) (settled[sp] ? st : came[sp] ? c : no) += speciesDef(sp).key + " ";
                LOGI("ring3 summary: settled: %s| came, not settled: %s| never came: %s", st.c_str(), c.c_str(), no.c_str());
            }
        }
        if (script == "ring4") {
            const int f = frame - kPlayStart;
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            SandSim& sim = game.sim;
            static std::vector<Species> ring4;
            static std::vector<uint8_t> came, settled;
            static vec2 pond, spring;
            auto at = [&](float x, float z) { return sim.idx(clampi(int(x / sim.dx), 0, sim.nx - 1), clampi(int(z / sim.dx), 0, sim.nz - 1)); };
            auto disc = [&](float cx, float cz, float r, auto fn) {
                const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
                const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i) {
                        float x = (i + 0.5f) * sim.dx - cx, z = (j + 0.5f) * sim.dx - cz, d = std::sqrt(x * x + z * z);
                        if (d <= r) fn(sim.idx(i, j), d / r);
                    }
                sim.wakeRect(i0, j0, i1, j1);
            };
            if (f == 1) {
                game.weatherForce = 0; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.onlyRing = 4; game.visitors.bloomAfter = 3.f;
                game.visitors.droughtAfter = 20.f;
                for (int k = 0; k < speciesCount(); ++k) if (speciesDef(Species(k)).ring == 4) ring4.push_back(Species(k));
                came.assign(size_t(speciesCount()), 0); settled.assign(size_t(speciesCount()), 0);
                int placed = 0;
                for (int k = 0; k < speciesCount() && placed < 30; ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring > 3 || d.lure == Lure::Critter) continue;
                    game.visitors.placeResident(Species(k), sim, {W * (0.05f + 0.03f * placed), D * 0.95f}, 0.6f);
                    ++placed;
                }
                while (!game.visitors.list.empty()) game.visitors.restNow(0);
            }
            if (f == 20) {
                simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
                pond = {W * 0.3f, D * 0.5f};
                float bw = 0;
                for (int j = 2; j < 22; ++j)
                    for (int i = 2; i < 34; ++i) {
                        float x = W * i / 36.f, z = D * j / 24.f;
                        if (sim.w[at(x, z)] > bw) { bw = sim.w[at(x, z)]; pond = {x, z}; }
                    }
                World& w = game.world;
                // A bigger pond: the ground beside it dug out and flooded; a steep wet bank on its near side.
                disc(pond.x + 0.06f, pond.y, 0.07f, [&](int k, float) { if (sim.w[k] < 0.004f) { sim.h[k] -= 0.008f; sim.w[k] = std::max(sim.w[k], 0.007f); } });
                for (int k = 0; k < 7; ++k) {
                    float a = -0.9f + 0.3f * k, bx = pond.x + 0.03f + std::sin(a) * 0.12f, bz = pond.y + std::cos(a) * 0.10f;
                    if (sim.w[at(bx, bz)] < 0.001f) disc(bx, bz, 0.012f, [&](int kk, float u) { sim.h[kk] += 0.022f * (1.f - 0.3f * u); sim.m[kk] = 1.f; });
                }
                // Shallows: a thin sheet of water on flat ground beside it.
                disc(pond.x - 0.02f, pond.y - 0.10f, 0.04f, [&](int k, float) { if (sim.w[k] < 0.001f) sim.w[k] = 0.0025f; });
                // A spring on a little rise that runs down into the pond (topped up every frame below).
                spring = {pond.x + 0.20f, pond.y - 0.02f};
                disc(spring.x, spring.y, 0.03f, [&](int k, float u) { sim.h[k] += 0.02f * (1.f - u); });
                // A lotus, a trinket lying in the water, seeds left at the edge.
                w.addPlant(sim, DecorKind::Lotus, pond.x + 0.04f, pond.y + 0.01f, 1.f);
                w.addProp(sim, Prop::Trinket, pond.x + 0.06f, pond.y - 0.02f);
                for (int k = 0; k < 3; ++k) w.addSeed(sim, pond.x - 0.06f + 0.012f * k, pond.y + 0.09f, int(SeedKind::Berry));
                // The ledge by the water with a nest beside it; a hollow log by the water.
                w.addProp(sim, Prop::Ledge, pond.x - 0.05f, pond.y + 0.16f);
                w.addProp(sim, Prop::Nest, pond.x + 0.02f, pond.y + 0.14f);
                w.addProp(sim, Prop::HollowLog, pond.x + 0.13f, pond.y + 0.10f);
                // Hard ground: a patch of dry packed dirt with a den on it; another den against the bank.
                disc(W * 0.80f, D * 0.25f, 0.06f, [&](int k, float) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 0.2f; });
                w.addProp(sim, Prop::Den, W * 0.80f, D * 0.25f);
                w.addProp(sim, Prop::Den, pond.x + 0.03f, pond.y + 0.24f);
                // Trees: an apple and an oak by the tall grass (the meadow edge), a sapling, a berry bush in flower.
                w.addPlant(sim, DecorKind::Apple, W * 0.62f, D * 0.30f, 1.f);
                vec2 tallAt = {W * 0.7f, D * 0.6f};
                float tg = 0;
                for (int j = 1; j < 12; ++j)
                    for (int i = 1; i < 18; ++i) {
                        float x = W * i / 18.f, z = D * j / 12.f;
                        if (sim.grassAt(x, z) > tg && sim.waterAt(x, z) < 0.001f) { tg = sim.grassAt(x, z); tallAt = {x, z}; }
                    }
                w.addPlant(sim, DecorKind::Oak, tallAt.x + 0.04f, tallAt.y + 0.03f, 1.f);
                w.addPlant(sim, DecorKind::Chestnut, pond.x + 0.16f, pond.y + 0.18f, 0.3f);
                w.addPlant(sim, DecorKind::BerryBush, W * 0.66f, D * 0.36f, 1.f);
                // A wilted bed: a sunbell gone sick, on dry dirt (thirsty too).
                w.addPlant(sim, DecorKind::Sunbell, W * 0.55f, D * 0.70f, 1.f);
                for (Decor& d : w.decor) if (d.kind == uint8_t(DecorKind::Sunbell) && std::fabs(d.x - W * 0.55f) < 0.002f) { d.health = 1; d.tint = 0.6f; }
                disc(W * 0.55f, D * 0.70f, 0.02f, [&](int k, float) { sim.dirt[k] = 1.f; sim.m[k] = 0.1f; });
                // Long grass along the west edge; a wallow beside the pond.
                for (int j = 2; j < sim.nz - 2; ++j)
                    for (int i = 2; i < int(sim.nx * 0.18f); ++i) {
                        const int k = sim.idx(i, j);
                        if (sim.w[k] < 0.001f && sim.dirt[k] > 0.3f) sim.grass[k] = std::max(sim.grass[k], 0.8f);
                    }
                disc(pond.x - 0.10f, pond.y + 0.02f, 0.03f, [&](int k, float) { if (sim.w[k] < 0.003f) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 0.95f; sim.w[k] = 0.004f; } });
                LOGI("ring4: pond %.2f %.2f, tall %.2f %.2f; %zu props", pond.x, pond.y, tallAt.x, tallAt.y, w.props.size());
            }
            if (f > 20 && f % 8 == 0) { simTask.wait(); sim.addWater(spring.x, spring.y, 0.5e-6f, -0.15f, 0.f, 0.f); }   // the spring keeps running (gently: a flood would drown the hard ground)
            auto report = [&](const char* when) {
                std::string s;
                for (Species sp : ring4) s += speciesDef(sp).key + "(" + (game.visitors.lureMet[sp] ? "L" : "-") + (game.visitors.stayMet[sp] ? "H" : "-") + ") ";
                LOGI("ring4 %s: lanterns %d ring %d; lure/home met: %s", when, game.visitors.lanterns, game.visitors.ring, s.c_str());
                const GardenReading& r = game.visitors.reading;
                LOGI("ring4 %s: hard %.0f shallows %.0f tallWest %.0f pond %.0f cm2; logs %d nests %d dens %d lotus %d thirsty %d sick %d; seedsByWater %d bigResident %d nestByLedge %d nestByWater %d denOnHard %d denByBank %d logByWater %d lostInWater %d wallowByPond %d meadowTrees %d saplingPond %d running %d bank %d deep %d apples %d shrubs %d",
                     when, r.hard * 1e4f, r.shallows * 1e4f, r.tallWest * 1e4f, r.pond * 1e4f, r.logs, r.nests, r.dens, r.lotus, r.thirsty, r.sick,
                     int(r.seedsByWater), int(r.bigResident), int(r.nestByLedge), int(r.nestByWater), int(r.denOnHard), int(r.denByBank), int(r.logByWater),
                     int(r.lostInWater), int(r.wallowByPond), int(r.meadowTrees), int(r.saplingPond), int(r.running), int(r.bank), int(r.deepPond), r.apples, r.shrubBlooms);
            };
            if (f == 150) report("start");
            for (const Visitor& v : game.visitors.list) {
                if (speciesDef(v.sp).ring != 4) continue;
                if (!came[v.sp]) { came[v.sp] = 1; LOGI("ring4 f%d: the %s comes", f, speciesDef(v.sp).key.c_str()); }
                if (v.resident && !settled[v.sp]) { settled[v.sp] = 1; LOGI("ring4 f%d: the %s settles", f, speciesDef(v.sp).key.c_str()); }
            }
            const int ph = (f - 200) / kRing2Phase, pf = (f - 200) % kRing2Phase;
            const char* phases[6] = {"dawn", "day", "sunshower", "dusk", "night", "rain"};
            if (f >= 200 && ph < 6) {
                if (pf == 0) {
                    const float hours[6] = {6.5f, 11.f, 12.f, 18.2f, 23.f, 13.f};
                    const int weathers[6] = {0, 0, 2, 0, 0, 3};
                    game.timeOfDay = hours[ph]; game.weatherForce = weathers[ph];
                    for (size_t i = 0; i < game.visitors.list.size();)
                        if (game.visitors.list[i].resident && speciesDef(game.visitors.list[i].sp).ring == 4 && game.visitors.restNow(i)) continue; else ++i;
                    LOGI("ring4: %s begins (%zu asleep in the Lantern House)", phases[ph], game.visitors.resting.size());
                }
                if (ph == 0 || ph == 1) game.timeOfDay = ph == 0 ? 6.5f : 11.f;   // hold dawn and day
                if (pf == 300) report(phases[ph]);
                camTarget = mid; camYaw = 0.35f; camPitch = -0.62f; camDist = 0.80f;
                if (pf == kRing2Phase - 10) eventShot = std::string("ring4_") + phases[ph];
            }
            if (f == 200 + kRing2Phase * 6 - 2) {
                std::string c, st, no;
                for (Species sp : ring4) (settled[sp] ? st : came[sp] ? c : no) += speciesDef(sp).key + " ";
                LOGI("ring4 summary: settled: %s| came, not settled: %s| never came: %s", st.c_str(), c.c_str(), no.c_str());
            }
        }
        if (script == "ring5") {
            const int f = frame - kPlayStart;
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            SandSim& sim = game.sim;
            static std::vector<Species> ring5;
            static std::vector<uint8_t> came, settled;
            auto at = [&](float x, float z) { return sim.idx(clampi(int(x / sim.dx), 0, sim.nx - 1), clampi(int(z / sim.dx), 0, sim.nz - 1)); };
            auto disc = [&](float cx, float cz, float r, auto fn) {
                const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
                const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i) {
                        float x = (i + 0.5f) * sim.dx - cx, z = (j + 0.5f) * sim.dx - cz, d = std::sqrt(x * x + z * z);
                        if (d <= r) fn(sim.idx(i, j), d / r);
                    }
                sim.wakeRect(i0, j0, i1, j1);
            };
            if (f == 1) {
                game.weatherForce = 0; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.onlyRing = 5; game.visitors.bloomAfter = 3.f;
                game.visitors.droughtAfter = 20.f;
                for (int k = 0; k < speciesCount(); ++k) if (speciesDef(Species(k)).ring == 5) ring5.push_back(Species(k));
                came.assign(size_t(speciesCount()), 0); settled.assign(size_t(speciesCount()), 0);
                int placed = 0;
                for (int k = 0; k < speciesCount() && placed < 44; ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring > 4 || d.lure == Lure::Critter) continue;
                    game.visitors.placeResident(Species(k), sim, {W * (0.03f + 0.021f * placed), D * 0.95f}, 0.6f);
                    ++placed;
                    if (int(game.visitors.list.size()) >= Visitors::kMax) while (!game.visitors.list.empty()) game.visitors.restNow(0);
                }
                while (!game.visitors.list.empty()) game.visitors.restNow(0);
            }
            if (f == 20) {
                simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
                vec2 pond = {W * 0.3f, D * 0.5f};
                float bw = 0;
                for (int j = 2; j < 22; ++j)
                    for (int i = 2; i < 34; ++i) {
                        float x = W * i / 36.f, z = D * j / 24.f;
                        if (sim.w[at(x, z)] > bw) { bw = sim.w[at(x, z)]; pond = {x, z}; }
                    }
                World& w = game.world;
                w.addPlant(sim, DecorKind::Bamboo, W * 0.86f, D * 0.30f, 1.f);
                for (int k = 0; k < 3; ++k) w.addPlant(sim, DecorKind::Oak, W * (0.45f + 0.10f * k), D * 0.18f, 1.f);
                // A paddy: dirt flooded a few millimetres, with rice in it.
                disc(W * 0.70f, D * 0.62f, 0.045f, [&](int k, float) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 1.f; sim.w[k] = 0.004f; });
                for (int k = 0; k < 3; ++k) w.addPlant(sim, DecorKind::Rice, W * 0.69f + 0.015f * k, D * 0.62f, 1.f);
                // A faded bed: five flowers, one gone sick.
                for (int k = 0; k < 5; ++k) w.addPlant(sim, DecorKind::Sunbell, W * (0.50f + 0.025f * k), D * 0.78f, 1.f);
                for (Decor& d : w.decor) if (d.kind == uint8_t(DecorKind::Sunbell) && std::fabs(d.z - D * 0.78f) < 0.002f) { d.health = 1; d.tint = 0.6f; break; }
                // Dry sand by the pond with a flat stone on it and a sprout beside it.
                const vec2 sand = {pond.x + 0.02f, pond.y - 0.10f};
                disc(sand.x, sand.y, 0.07f, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.dirt[k] = 0.f; sim.grass[k] = 0.f; sim.snow[k] = 0.f; sim.m[k] = 0.08f; } });
                w.addProp(sim, Prop::Stone, sand.x, sand.y - 0.02f);
                w.addPlant(sim, DecorKind::Chestnut, sand.x + 0.06f, sand.y - 0.06f, 0.3f);
                // Pond stones standing in the water.
                w.addProp(sim, Prop::PondStones, pond.x, pond.y + 0.01f);
                // Snow down to the water's edge, and a wide snowfield.
                disc(pond.x - 0.08f, pond.y + 0.04f, 0.05f, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.snow[k] = 1.f; sim.grass[k] = 0.f; } });
                disc(W * 0.15f, D * 0.20f, 0.08f, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.snow[k] = 1.f; sim.grass[k] = 0.f; } });
                // A tired lawn, and hard ground with a den.
                disc(W * 0.40f, D * 0.45f, 0.06f, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.grass[k] = std::max(sim.grass[k], 0.35f); sim.m[k] = 0.08f; } });
                disc(W * 0.82f, D * 0.85f, 0.05f, [&](int k, float) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 0.2f; });
                w.addProp(sim, Prop::Den, W * 0.82f, D * 0.85f);
                LOGI("ring5: pond %.2f %.2f; %zu props", pond.x, pond.y, w.props.size());
            }
            auto report = [&](const char* when) {
                std::string s;
                for (Species sp : ring5) s += speciesDef(sp).key + "(" + (game.visitors.lureMet[sp] ? "L" : "-") + (game.visitors.stayMet[sp] ? "H" : "-") + ") ";
                LOGI("ring5 %s: lanterns %d ring %d; lure/home met: %s", when, game.visitors.lanterns, game.visitors.ring, s.c_str());
                const GardenReading& r = game.visitors.reading;
                LOGI("ring5 %s: bamboo %d rice %d young %d treesRow %d rockInWater %d stoneOnSand %d snowByWater %d sandByWaterDry %d hutOrLog %d paddy %.0f dryLawn %.0f drySand %.0f snow %.0f hard %.0f cm2 plants %d sick %d",
                     when, r.bamboo, r.rice, r.young, int(r.treesRow), int(r.rockInWater), int(r.stoneOnSand), int(r.snowByWater), int(r.sandByWaterDry), int(r.hutOrLog),
                     r.paddy * 1e4f, r.dryLawn * 1e4f, r.drySand * 1e4f, r.snow * 1e4f, r.hard * 1e4f, r.plants, r.sick);
            };
            if (f == 150) report("start");
            for (const Visitor& v : game.visitors.list) {
                if (speciesDef(v.sp).ring != 5) continue;
                if (!came[v.sp]) { came[v.sp] = 1; LOGI("ring5 f%d: the %s comes", f, speciesDef(v.sp).key.c_str()); }
                if (v.resident && !settled[v.sp]) { settled[v.sp] = 1; LOGI("ring5 f%d: the %s settles", f, speciesDef(v.sp).key.c_str()); }
            }
            const int ph = (f - 200) / kRing2Phase, pf = (f - 200) % kRing2Phase;
            const char* phases[4] = {"day", "dusk", "night", "rain"};
            if (f >= 200 && ph < 4) {
                if (pf == 0) {
                    const float hours[4] = {11.f, 18.2f, 23.f, 13.f};
                    const int weathers[4] = {0, 0, 0, 3};
                    game.timeOfDay = hours[ph]; game.weatherForce = weathers[ph];
                    for (size_t i = 0; i < game.visitors.list.size();)
                        if (game.visitors.list[i].resident && speciesDef(game.visitors.list[i].sp).ring == 5 && game.visitors.restNow(i)) continue; else ++i;
                    LOGI("ring5: %s begins (%zu asleep in the Lantern House)", phases[ph], game.visitors.resting.size());
                }
                if (pf == 300) report(phases[ph]);
                camTarget = mid; camYaw = 0.35f; camPitch = -0.62f; camDist = 0.80f;
                if (pf == kRing2Phase - 10) eventShot = std::string("ring5_") + phases[ph];
            }
            if (f == 200 + kRing2Phase * 4 - 2) {
                std::string c, st, no;
                for (Species sp : ring5) (settled[sp] ? st : came[sp] ? c : no) += speciesDef(sp).key + " ";
                LOGI("ring5 summary: settled: %s| came, not settled: %s| never came: %s", st.c_str(), c.c_str(), no.c_str());
            }
        }
        if (script == "legends") {
            const int f = frame - kPlayStart;
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            SandSim& sim = game.sim;
            static std::vector<Species> legends;
            static std::vector<uint8_t> came, settled;
            auto at = [&](float x, float z) { return sim.idx(clampi(int(x / sim.dx), 0, sim.nx - 1), clampi(int(z / sim.dx), 0, sim.nz - 1)); };
            auto disc = [&](float cx, float cz, float r, auto fn) {
                const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
                const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i) {
                        float x = (i + 0.5f) * sim.dx - cx, z = (j + 0.5f) * sim.dx - cz, d = std::sqrt(x * x + z * z);
                        if (d <= r) fn(sim.idx(i, j), d / r);
                    }
                sim.wakeRect(i0, j0, i1, j1);
            };
            if (f == 1) {
                game.weatherForce = 0; game.timeOfDay = 11.f; game.visitors.noLeaving = true; game.visitors.onlyRing = 6; game.visitors.bloomAfter = 3.f;
                game.visitors.droughtAfter = 20.f;
                for (int k = 0; k < speciesCount(); ++k) if (speciesDef(Species(k)).ring == 6) legends.push_back(Species(k));
                came.assign(size_t(speciesCount()), 0); settled.assign(size_t(speciesCount()), 0);
                std::vector<Species> who;
                const Species croc = speciesByKey("croc");
                if (croc != kNoSpecies) who.push_back(croc);
                for (int k = 0; k < speciesCount() && who.size() < 32; ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring > 5 || d.lure == Lure::Critter || Species(k) == croc) continue;
                    who.push_back(Species(k));
                }
                for (size_t n = 0; n < who.size(); ++n) {
                    game.visitors.placeResident(who[n], sim, {W * (0.03f + 0.029f * float(n)), D * 0.95f}, n < 22 ? 1.f : 0.6f);
                    if (int(game.visitors.list.size()) >= Visitors::kMax) while (!game.visitors.list.empty()) game.visitors.restNow(0);
                }
                while (!game.visitors.list.empty()) game.visitors.restNow(0);
            }
            if (f == 20) {
                simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
                vec2 pond = {W * 0.3f, D * 0.5f};
                float bw = 0;
                for (int j = 2; j < 22; ++j)
                    for (int i = 2; i < 34; ++i) {
                        float x = W * i / 36.f, z = D * j / 24.f;
                        if (sim.w[at(x, z)] > bw) { bw = sim.w[at(x, z)]; pond = {x, z}; }
                    }
                World& w = game.world;
                // The pond made deep (the dragon's), with a stone bridge at its edge, a cucumber floating and a dish stone in it.
                disc(pond.x, pond.y, 0.06f, [&](int k, float) { if (sim.w[k] > 0.001f) { sim.h[k] -= 0.025f; sim.w[k] += 0.012f; } });
                w.addProp(sim, Prop::Bridge, pond.x + 0.05f, pond.y);
                w.addProp(sim, Prop::Cucumber, pond.x, pond.y);
                w.addProp(sim, Prop::DishStone, pond.x - 0.02f, pond.y + 0.02f);
                // Soil for the trees and beds.
                auto soil = [&](float x, float z, float r) { disc(x, z, r, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 0.5f; } }); };
                soil(W * 0.70f, D * 0.25f, 0.03f);
                w.addPlant(sim, DecorKind::Parasol, W * 0.70f, D * 0.25f, 1.f);
                soil(W * 0.55f, D * 0.70f, 0.04f);
                w.addPlant(sim, DecorKind::Oak, W * 0.53f, D * 0.70f, 0.2f);
                w.addPlant(sim, DecorKind::Mulberry, W * 0.57f, D * 0.70f, 0.2f);
                w.addProp(sim, Prop::ScarredTree, W * 0.88f, D * 0.20f);
                w.addProp(sim, Prop::SteppingStones, W * 0.50f, D * 0.40f);
                w.addProp(sim, Prop::Spring, W * 0.62f, D * 0.50f);
                w.addProp(sim, Prop::Hut, W * 0.80f, D * 0.55f);
                w.addProp(sim, Prop::Torch, W * 0.80f + 0.07f, D * 0.55f);
                w.addProp(sim, Prop::Shrine, W * 0.92f, D * 0.75f);
                // A stone gate with a flower beside it, and two sick flowers in a bed.
                soil(W * 0.40f, D * 0.80f, 0.05f);
                w.addProp(sim, Prop::Gate, W * 0.40f, D * 0.80f);
                w.addPlant(sim, DecorKind::Sunbell, W * 0.40f + 0.05f, D * 0.80f, 1.f);
                for (int k = 0; k < 2; ++k) w.addPlant(sim, DecorKind::Sunbell, W * (0.36f - 0.03f * k), D * 0.82f, 1.f);
                int sick = 0;
                for (Decor& d : w.decor) if (d.kind == uint8_t(DecorKind::Sunbell) && d.x < W * 0.37f && sick < 2) { d.health = 1; d.tint = 0.6f; ++sick; }
                // A big patch of grass left to grow tall.
                disc(W * 0.15f, D * 0.25f, 0.08f, [&](int k, float) { if (sim.w[k] < 0.001f) { sim.grass[k] = 0.85f; sim.dirt[k] = 0.6f; } });
                LOGI("legends: pond %.2f %.2f; %zu props", pond.x, pond.y, w.props.size());
            }
            auto report = [&](const char* when) {
                std::string s;
                for (Species sp : legends) s += speciesDef(sp).key + "(" + (game.visitors.lureMet[sp] ? "L" : "-") + (game.visitors.stayMet[sp] ? "H" : "-") + ") ";
                LOGI("legends %s: lanterns %d open %d; lure/home met: %s", when, game.visitors.lanterns, int(game.visitors.ringOpen(6)), s.c_str());
                const GardenReading& r = game.visitors.reading;
                LOGI("legends %s: parasols %d stepping %d springs %d gates %d shrines %d scarred %d friends %d bridge %d hutLantern %d cucumber %d dish %d flowerByGate %d afterRain %d deep %d sick %d young %d tall %.0f pond %.0f cm2",
                     when, r.parasols, r.stepping, r.springs, r.gates, r.shrines, r.scarredTrees, r.friends, int(r.bridgeOverWater), int(r.hutLantern),
                     int(r.cucumberInWater), int(r.dishInWater), int(r.flowerByGate), int(r.afterRain), int(r.deepPond), r.sick, r.young, r.tall * 1e4f, r.pond * 1e4f);
            };
            if (f == 150) report("start");
            for (const Visitor& v : game.visitors.list) {
                if (speciesDef(v.sp).ring != 6) continue;
                if (!came[v.sp]) { came[v.sp] = 1; LOGI("legends f%d: the %s comes", f, speciesDef(v.sp).key.c_str()); }
                if (v.resident && !settled[v.sp]) { settled[v.sp] = 1; LOGI("legends f%d: the %s settles", f, speciesDef(v.sp).key.c_str()); }
            }
            const int ph = (f - 200) / kRing2Phase, pf = (f - 200) % kRing2Phase;
            const char* phases[6] = {"day", "rain", "dusk", "night", "dawn", "morning"};
            if (f >= 200 && ph < 6) {
                if (pf == 0) {
                    const float hours[6] = {11.f, 13.f, 18.2f, 23.f, 6.5f, 8.8f};
                    const int weathers[6] = {0, 3, 0, 0, 0, 0};
                    game.timeOfDay = hours[ph]; game.weatherForce = weathers[ph];
                    LOGI("legends: %s begins (%zu asleep in the Lantern House, %zu on the table)", phases[ph], game.visitors.resting.size(), game.visitors.list.size());
                }
                // Keep the table clear for the legends: every resident (the other rings come too) goes in to sleep.
                if (pf % 300 == 0)
                    for (size_t i = 0; i < game.visitors.list.size();)
                        if (game.visitors.list[i].resident && game.visitors.restNow(i)) continue; else ++i;
                if (pf == 300) report(phases[ph]);
                camTarget = mid; camYaw = 0.35f; camPitch = -0.62f; camDist = 0.80f;
                if (pf == kRing2Phase - 10) eventShot = std::string("legends_") + phases[ph];
            }
            if (f == 200 + kRing2Phase * 6 - 2) {
                std::string c, st, no;
                for (Species sp : legends) (settled[sp] ? st : came[sp] ? c : no) += speciesDef(sp).key + " ";
                LOGI("legends summary: settled: %s| came, not settled: %s| never came: %s", st.c_str(), c.c_str(), no.c_str());
            }
        }
        if (script == "kit") {
            const int f = frame - kPlayStart;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const float W = game.sim.width(), D = game.sim.depth();
            const vec3 mid = game.boxPose.p + vec3(0, 0.02f, 0);
            if (f == 1) {
                game.weatherForce = 1; game.timeOfDay = 11.f; game.visitors.noLeaving = true;
                World& w = game.world;
                w.addPlant(game.sim, DecorKind::Oak, W * 0.20f, D * 0.30f, 1.f);
                w.addPlant(game.sim, DecorKind::Mulberry, W * 0.42f, D * 0.25f, 1.f);
                w.addPlant(game.sim, DecorKind::Chestnut, W * 0.66f, D * 0.28f, 1.f);
                w.addPlant(game.sim, DecorKind::Oak, W * 0.84f, D * 0.32f, 0.3f);      // still a sapling
                for (int k = 0; k < 3; ++k) w.addPlant(game.sim, DecorKind::Moonflower, W * (0.30f + 0.04f * k), D * 0.62f, 1.f);
                w.addProp(game.sim, Prop::Stone, W * 0.50f, D * 0.55f);
                w.addProp(game.sim, Prop::PondStones, W * 0.60f, D * 0.62f);
                w.addProp(game.sim, Prop::LeafPile, W * 0.15f, D * 0.62f);
                w.addProp(game.sim, Prop::NestBox, W * 0.75f, D * 0.55f);
                w.addProp(game.sim, Prop::Perch, W * 0.88f, D * 0.62f);
                for (int k = 0; k < 4; ++k) w.addProp(game.sim, Prop::Trinket, W * (0.42f + 0.035f * k), D * 0.78f);
                const char* who[] = {"owl", "squirrel", "hedgehog", "crow", "snail"};
                const vec2 at[] = {{W * 0.26f, D * 0.42f}, {W * 0.70f, D * 0.40f}, {W * 0.20f, D * 0.72f}, {W * 0.52f, D * 0.86f}, {W * 0.36f, D * 0.70f}};
                for (int k = 0; k < 5; ++k) game.visitors.placeResident(speciesByKey(who[k]), game.sim, at[k], 0.5f);
                LOGI("kit: %zu props, %zu decor", w.props.size(), w.decor.size());
            }
            if (f < 300) look(mid, 0.25f, -0.62f, 0.80f);
            if (f == 120) eventShot = "kit_day";
            if (f >= 130 && f < 300) look(game.simToWorld({W * 0.42f, 0.f, D * 0.30f}) + vec3(0, 0.06f, 0), 0.15f, -0.25f, 0.42f);
            if (f == 200) eventShot = "kit_trees";
            if (f >= 300 && f < 400) look(game.simToWorld({W * 0.55f, 0.f, D * 0.68f}) + vec3(0, 0.01f, 0), -0.1f, -0.45f, 0.36f);
            if (f == 380) eventShot = "kit_small";
            if (f == 400) game.timeOfDay = 23.f;
            if (f >= 400 && f < 600) look(mid, 0.25f, -0.62f, 0.80f);
            if (f == 560) eventShot = "kit_night";
            if (f == 600) { game.timeOfDay = 11.f; game.propTrayT = 30.f; }
            if (f >= 600) look(game.dock().transform(vec3(0, 0.21f, 0.04f)), 0, -0.45f, 0.42f);
            if (f == 700) eventShot = "kit_tray";
        }
        if (script == "brand") {
            const int f = frame;
            if (f == 1) { game.weatherForce = 1; game.visitors.noLeaving = true; game.visitors.bloomAfter = 7.f; }
            if (f == 70) eventShot = "title";
            Visitor* pv = nullptr;
            for (Visitor& v : game.visitors.list) if (v.sp == speciesByKey("snail")) pv = &v;
            if (f == 320 && !pv) {
                game.visitors.spawnNow(speciesByKey("snail"), game.sim);
                if (!game.visitors.list.empty()) {
                    Visitor& v = game.visitors.list.back();
                    v.p = {Game::kW * 0.48f, 0, Game::kD * 0.62f}; v.p.y = game.sim.sandAt(v.p.x, v.p.z);
                    v.target = {v.p.x + 0.05f, v.p.z + 0.02f}; v.yaw = 1.0f;
                }
            }
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            vec3 bench = game.dock().transform(vec3(0, 0.06f, 0.05f));
            if (f >= 250 && f < 330) look(bench, 0, -0.62f, 0.36f);                       // the bench
            if (f == 300) eventShot = "bench";
            if (f >= 330 && f < 1000 && pv) look(game.simToWorld(pv->p) + vec3(0, 0.02f, 0), 0.7f, -0.32f, 0.20f);   // the spirit, then its bloom
            if (f == 420) eventShot = "spirit";
            if (f == 700) eventShot = "blooming";
            if (f == 980) eventShot = "bloomed";
            if (f >= 1000 && f < 1100) look(game.dock().transform(vec3(0, 0.26f, -0.10f)), 0, -0.35f, 0.75f);          // banners over the plot
            if (f == 340) eventShot = "";
            if (f == 1000) { game.director.showNow(trf("banner.bloomed", {tr("species.pottle")}), "evt_bloomed"); game.weatherForce = 3; }
            if (f == 1790 && !game.director.cardOpen(Card::Guide)) game.director.pressGuide();
            if (f == 1060) eventShot = "banners";
            if (f >= 1100 && f < 1800) look(game.boxPose.p + vec3(0, 0.03f, 0), 0.0f, -0.55f, 0.95f);                  // rain over the whole garden
            if (f == 1700) eventShot = "rain";
            if (f >= 1800 && f < 1900) look(game.guidePose.p, 0.25f, -0.35f, 0.45f);                                    // the cards
            if (f == 1860) eventShot = "cards";
            if (f == 1900) { game.timeOfDay = 21.6f; game.weatherForce = 1; }
            if (f >= 1900) look(game.boxPose.p + vec3(0, 0.03f, 0), 0.0f, -0.50f, 0.95f);
            if (f == 2300) eventShot = "night";
            if (f >= 2400 && pv) look(game.simToWorld(pv->p) + vec3(0, 0.02f, 0), 0.7f, -0.32f, 0.22f);
            if (f == 2600) eventShot = "night_pottle";
            if (f % 240 == 0) LOGI("brand test f%d: weather %d overcast %.2f rain %.2f, visitors %zu, banners %d, particles %zu", f, game.weather.kind,
                                   game.weather.overcast, game.weather.rain, game.visitors.list.size(), game.director.bannersShown, game.particles.list.size());
        }
        if (script == "lang") {
            const int f = frame;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            if (f == 1) { game.weatherForce = 1; game.visitors.noLeaving = true; }
            if (f < 100 && game.titlePoseOk) look(game.titlePose.p + vec3(0, -0.04f, 0), 0, -0.05f, 0.42f);
            if (f == 70) eventShot = "title";
            if (f >= 250 && f < 330) look(game.dock().transform(vec3(0, 0.06f, 0.05f)), 0, -0.62f, 0.36f);
            if (f == 300) eventShot = "bench";
            // Hints, 30 frames each, looked at square on.
            std::string wrapDemo = std::string(tr("hint.start.hands")) + " " + tr("hint.hoe");   // four lines run together: the plaque wraps it
            for (char& ch : wrapDemo) if (ch == '\n') ch = ' ';
            const std::string hints[] = {tr("hint.place.hand.first"), tr("hint.start.hands"), tr("hint.bucket.hands"), tr("hint.hoe"),
                                         trf("hint.pouch.hands", {tr(seedInfo(1).name), tr(seedInfo(1).needs)}), trf("hint.sack", {tr("stuff.soil")}),
                                         trf("tide.first", {"12", "100"}), tr("hint.seed.palm"), wrapDemo};
            static const char* names[] = {"hint_place", "hint_start", "hint_bucket", "hint_hoe", "hint_pouch", "hint_sack", "hint_tide", "hint_palm", "hint_wrap"};
            langHint.clear();
            if (f >= 400 && f < 400 + 30 * 9) {
                int i = (f - 400) / 30;
                langHint = hints[i];
                look(game.hintPose.p, 0, -0.25f, i == 8 ? 0.62f : 0.40f);
                if ((f - 400) % 30 == 20) eventShot = names[i];
            }
            if (f == 680) game.director.showNow(trf("banner.seen", {tr("species.pottle")}), "evt_wanders");
            if (f == 770 && !game.director.cardOpen(Card::Guide)) game.director.pressGuide();
            if (f >= 680 && f < 780) look(game.dock().transform(vec3(0, 0.36f, -0.10f)), 0, -0.30f, 0.62f);
            if (f == 760) eventShot = "banners";
            if (f >= 780 && f < 880) look(game.guidePose.p, 0.30f, -0.30f, 0.40f);
            if (f == 860) eventShot = "guide";
            if (f >= 880) look(game.journalPose.p, -0.30f, -0.30f, 0.40f);
            if (f == 960) eventShot = "journal";
            // Switch language while running (as a bench setting will): the bench and cards must follow.
            if (f == 965) setLanguage(languageIsEnglish() ? "zh-Hans" : "en");
            if (f >= 965) look(game.dock().transform(vec3(0, 0.06f, 0.05f)), 0, -0.62f, 0.36f);
            if (f == 995) eventShot = "switched";
        }
        if (script == "pottle" && frame >= kPottleF0) {
            const int f = frame - kPottleF0;
            if (f == 0) {
                game.visitors.noLeaving = true;
                game.visitors.spawnNow(speciesByKey("snail"), game.sim);
                if (!game.visitors.list.empty()) {
                    Visitor& v = game.visitors.list.back();
                    v.p = {Game::kW * 0.5f, 0, Game::kD * 0.55f}; v.p.y = game.sim.sandAt(v.p.x, v.p.z);
                    v.target = {v.p.x + 0.06f, v.p.z - 0.02f}; v.state = Visitor::Wander; v.t = 0; v.yaw = 1.2f;
                    LOGI("pottle test: spawned (skinned model %s)", game.creatureAsset(speciesByKey("snail")) ? "loaded" : "MISSING");
                }
            }
            Visitor* pv = nullptr;
            for (Visitor& v : game.visitors.list) if (v.sp == speciesByKey("snail")) pv = &v;
            if (pv) {
                Visitor& v = *pv;
                camYaw = 0.75f; camPitch = -0.30f; camDist = 0.19f;
                tgt = game.simToWorld(v.p) + vec3(0, 0.022f, 0);
                auto force = [&](Visitor::State s) { v.state = s; v.t = 0; v.wait = 999; v.target = {v.p.x, v.p.z}; };
                if (f == 300) force(Visitor::Idle);
                if (f == 520) animPlay(v.anim, game.creatureAsset(speciesByKey("snail"))->clip("look_around"), false, 0.3f);
                if (f == 820) force(Visitor::Flee);
                if (f == 1320) force(Visitor::Eat);
                if (f == 1800) { force(Visitor::Idle); v.cheer = 1; }
                if (f == 2150) { v.anim.lidClip = game.creatureAsset(speciesByKey("snail"))->clip("blink"); v.anim.lidT = 0; v.anim.blinkIn = 99; }
                if (f == 2250) game.timeOfDay = 21.5f;
                const std::pair<int, const char*> shots[] = {{150, "crawl"}, {400, "idle"}, {620, "look"}, {885, "tucked"}, {1020, "peek"},
                                                              {1450, "bow"}, {1840, "happy"}, {2160, "blink"}, {2420, "night_sleepy"}};
                for (auto& s : shots) if (f == s.first) eventShot = s.second;
                if (f % 120 == 0) LOGI("pottle test f%d: state %d clip %d t %.2f rate %.2f lid %d", f, int(v.state), v.anim.clip, v.anim.t, v.anim.rate, v.anim.lidClip);
            }
        }
        if (script == "hands") {
            // Look over the hand's shoulder, closer in.
            if (frame <= kPlayStart) handsFocus = game.boxPose.p + vec3(0, 0.03f, 0.1f);
            camYaw = 0; camPitch = -0.80f; camDist = 0.46f;
            tgt = lerp(game.boxPose.p + vec3(0, 0.02f, 0.08f), handsFocus, 0.6f);
        }
        if (script == "director" && frame >= kPlayStart) directorTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "firstten" && frame >= kPlayStart) firstTenTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "turn" && frame >= kPlayStart) turnTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "finale" && frame >= kPlayStart) finaleTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "welcome" && frame >= kPlayStart) welcomeTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "levels" && frame >= kPlayStart) levelsTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "settings" && frame >= kPlayStart) settingsTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (menuScript) menuTestCamera(game, frame, tgt, camYaw, camPitch, camDist);
        if (script == "cnote" && frame >= kPlayStart) cnoteTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "fan" && frame >= kPlayStart) fanTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "room" && frame >= kPlayStart) roomTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "kurotalk" && frame >= kPlayStart) kuroTalkTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "kurobody" && frame >= kPlayStart) kuroBodyTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "grip" && frame >= kPlayStart) gripTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "props" && frame >= kPlayStart) propsTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (script == "seedsee" && frame >= kPlayStart) seedTestCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist);
        if (filmActive() && frame >= kPlayStart) {
            float hour = -1.f;
            int clean = -1;
            filmCamera(game, frame - kPlayStart, tgt, camYaw, camPitch, camDist, filmFov, hour, clean);
            if (hour >= 0.f) game.timeOfDay = hour;
            filmHour = hour;
            renderer.filmClean = clean >= 0 ? clean : (std::getenv("SANDBOX_CLEAN") ? std::atoi(std::getenv("SANDBOX_CLEAN")) : 0);
        }
        vec3 camFwd = {-std::sin(camYaw) * std::cos(camPitch), std::sin(camPitch), -std::cos(camYaw) * std::cos(camPitch)};
        vec3 camPos = tgt - camFwd * camDist;
        quat camQ = lookRotation(camFwd);
        Pose head = {camPos, camQ};

        // Input.
        FrameInput in;
        in.time = frame / 72.0;
        in.dt = dt;
        in.head = head;
        simTask.wait();
#if defined(__APPLE__)
        if (macGarden) {
            macGarden->interact(game, in, renderer, camYaw);
        } else
#endif
        if (!segs.empty()) {
            if (frame >= kPlayStart) demoStep(game, driver, segs, frame - kPlayStart, camYaw);
        } else {
            if (gKeys['1']) toolKey = 1;
            if (gKeys['2']) toolKey = 2;
            if (gKeys['0']) toolKey = 0;
            if (gKeys['3']) toolKey = 3;
            if (gKeys['4']) toolKey = 4;
            if (gKeys['5']) toolKey = 5;
            // Mouse ray onto the sand.
            float ndcX = 2.f * gMouseX / gWidth - 1, ndcY = 1 - 2.f * gMouseY / gHeight;
            // (the room's stills see about as wide as a headset: some 96 degrees across)
        float tanU = std::tan(0.5f * (script == "room" ? 1.25f : 1.0f)), tanR = tanU * gWidth / gHeight;
            vec3 dir = normalize(camQ.rotate(vec3(ndcX * tanR, ndcY * tanU, -1)));
            vec3 o = game.worldToSim(camPos), d = game.boxPose.q.conj().rotate(dir);
            vec3 hit = o + d * (camDist);
            for (float tt = 0; tt < 3.f; tt += 0.002f) {
                vec3 p = o + d * tt;
                if (game.sim.inside(p.x, p.z) && p.y <= game.sim.surfaceAt(p.x, p.z)) { hit = p; break; }
                if (p.y < 0) { hit = p; break; }
            }
            Mode mode = Carry;
#if defined(_WIN32)
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
#else
            bool shift = window && (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
#endif
            if (toolKey == 1) mode = gLmb ? Dig : (gKeys['Q'] ? Pour : Carry);
            if (toolKey == 2) mode = gLmb ? (shift ? Mist : Jet) : Carry;
            if (toolKey == 0) mode = gLmb ? Push : Idle;
            if (toolKey == 3) mode = gLmb ? Dig : (gKeys['Q'] ? Stamp : Carry);
            if (toolKey == 4) mode = gLmb ? Dig : Carry;
            if (toolKey == 5) mode = gLmb ? (shift ? SowGrass : Sow) : Carry;
            if (toolKey == 0 && gLmb && shift) mode = Poke;
            if (game.phase == Phase::Playing) driver.drive(game, toolKey, mode, hit, camYaw);
            driver.hand.primary = gKeys['A'];
            if (gKeys['T']) game.timeOfDay = std::fmod(game.timeOfDay + dt * 3.f, 24.f);
            static bool prevL = false;
            if (gKeys['L'] && !prevL) game.switchLayout(Layout((int(game.layout) + 1) % kLayoutCount), game.mode);
            prevL = gKeys['L'];
            // Z and X turn the garden a notch left and right (the bench arrows).
            static bool prevZ = false, prevX = false;
            if (gKeys['Z'] && !prevZ) game.turnBy(-1);
            if (gKeys['X'] && !prevX) game.turnBy(1);
            prevZ = gKeys['Z']; prevX = gKeys['X'];
            static bool prevP = false;
            if (gKeys['P'] && !prevP) game.resizePlot(game.plot + 1);
            prevP = gKeys['P'];
            static bool prevG = false;   // G: the other language (as the settings panel does, and kept the same way)
            if (gKeys['G'] && !prevG) game.chooseLanguage(languageIsEnglish() ? "zh-Hans" : "en");
            prevG = gKeys['G'];
        }
#if defined(__APPLE__)
        if (!macGarden)
#endif
            in.hands[1] = driver.hand;
        if (script == "look" || ((script == "castle" || script == "garden") && frame >= lookAt - 30)) in.hands[1].valid = false;
        if (script == "resize") {
            // Switch plot size while running, as the SIZE button does: small -> large -> huge -> small.
            in.hands[0] = in.hands[1] = HandInput{};
            if (frame == 400) game.resizePlot(2);
            if (frame == 850) game.resizePlot(3);
            if (frame == 1300) game.resizePlot(0);
            if (frame == 800) eventShot = "large";
            if (frame == 1250) eventShot = "huge";
            if (frame == 1700) eventShot = "small_again";
            // A slab with a sea is capped at medium, and the garden gets its own size back.
            if (frame == 1760) game.resizePlot(3);
            if (frame == 2100) { game.switchLayout(Layout::Beach, game.mode); LOGI("resize test: beach opened on %s", Game::plotInfo(game.plot).name); }
            if (frame == 2400) { game.resizePlot(game.plot + 1); LOGI("resize test: SIZE on the beach -> %s", Game::plotInfo(game.plot).name); }
            if (frame == 2600) { game.switchLayout(Layout::Garden, game.mode); LOGI("resize test: back in the garden on %s", Game::plotInfo(game.plot).name); }
            camDist = 0.72f * Game::kW / 0.72f;
        }
        if (script == "house") {
            const int f = frame - kPlayStart;
            in.hands[0] = in.hands[1] = HandInput{};
            HandInput& H = in.hands[0];
            // The animals feel the palm, a few centimetres from the grip pose: aim so the palm is where we mean.
            static vec3 palmOff{0, 0, 0};
            static vec3 lastGrip{0, 0, 0};
            static bool hadHand = false;
            if (hadHand && game.handSensed(0).valid) palmOff = game.handSensed(0).p - lastGrip;
            hadHand = false;
            auto holdAt = [&](vec3 simP) { H.valid = true; lastGrip = simP - palmOff; H.grip = {game.simToWorld(lastGrip), quat()}; hadHand = true; };
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { camTarget = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const float W = game.sim.width(), D = game.sim.depth();
            static Species carried = kNoSpecies;
            static vec3 start, door, slot0, setDown;
            // The Lantern House stands on the bench only while the basket is open (since 2026-11-26), so keep it open; and
            // the open basket folds while the head is low over the bed, so until the stills the eye sits back from it.
            if (f >= 1 && game.phase == Phase::Playing) { game.basketOpen = true; game.basketIdle = 0; }
            if (f < 650) look(game.boxPose.p + vec3(0, 0.02f, 0), 0.0f, -0.55f, 0.95f);
            if (f == 1) {
                game.weatherForce = 1; game.timeOfDay = 11.f; game.visitors.noLeaving = true;
                // 24 residents: Ring I and II kinds in rows; the one nearest the bench edge is the one we carry.
                int placed = 0;
                for (int k = 0; k < speciesCount() && placed < Visitors::kMax; ++k) {
                    const SpeciesDef& d = speciesDef(Species(k));
                    if (d.ring > 2 || d.lure == Lure::Critter || !d.model) continue;
                    const int col = placed % 6, row = placed / 6;
                    game.visitors.placeResident(Species(k), game.sim, {W * (0.12f + 0.15f * col), D * (0.14f + 0.18f * row)}, 0.6f);
                    ++placed;
                }
                LOGI("house: %zu residents on the table, full %d, lanterns %d", game.visitors.list.size(), int(game.visitors.tableFull()), game.visitors.lanterns);
            }
            if (f == 60) {
                // The one in the front row, middle: it is the one the hand goes to.
                Visitor* best = nullptr;
                for (Visitor& v : game.visitors.list) if (!best || v.p.z > best->p.z || (v.p.z == best->p.z && std::fabs(v.p.x - W * 0.5f) < std::fabs(best->p.x - W * 0.5f))) best = &v;
                carried = best->sp;
                best->state = Visitor::Idle; best->wait = 1e9f;
                start = best->p + vec3(0.03f, 0.012f, 0.0f);
                door = game.worldToSim(game.lanternHouseDoor());
                slot0 = game.worldToSim(game.lanternHouseSlot(0));
                setDown = {W * 0.5f, 0.f, D * 0.5f}; setDown.y = game.sim.sandAt(setDown.x, setDown.z) + 0.008f;
                LOGI("house: carrying the %s; door at %.3f %.3f %.3f (sim)", speciesDef(carried).key.c_str(), door.x, door.y, door.z);
            }
            // 1. A still hand beside it, low: it climbs on (residents oblige when the table is full).
            if (f > 60) { door = game.worldToSim(game.lanternHouseDoor()); slot0 = game.worldToSim(game.lanternHouseSlot(0)); }   // the bench follows the viewer
            if (f >= 60 && f < 400) holdAt(start);
            for (const Visitor& v : game.visitors.list) if (v.state == Visitor::OnHand && v.hand == 0 && f < 400) carried = v.sp;
            const Visitor* cv = nullptr;
            for (const Visitor& v : game.visitors.list) if (v.sp == carried) cv = &v;
            if (f == 399) LOGI("house: the %s is %s", carried != kNoSpecies ? speciesDef(carried).key.c_str() : "?", cv && cv->state == Visitor::OnHand ? "on the hand" : "NOT on the hand");
            // 2. Carried to the door (slowly), then held still there.
            if (f >= 400 && f < 520) { float t = (f - 400) / 119.f; t = t * t * (3 - 2 * t); holdAt(start + (door - start) * t); }
            if (f >= 520 && f < 640) holdAt(door);
            if (f == 640) {
                bool in = false;
                for (const Visitor& v : game.visitors.resting) in |= v.sp == carried;
                LOGI("house: after the door: %s; resting %zu, on the table %zu, lanterns %d", in ? "it went in to sleep" : "it did NOT go in",
                     game.visitors.resting.size(), game.visitors.list.size(), game.visitors.lanterns);
            }
            // 3. Seven more go in (as the game's own call does), to fill two shelves.
            if (f == 650) {
                for (int k = 0; k < 7; ++k) game.visitors.restNow(0);
                LOGI("house: %zu asleep, %zu on the table, lanterns %d; guide:\n%s", game.visitors.resting.size(), game.visitors.list.size(), game.visitors.lanterns, game.visitors.guide.c_str());
            }
            const Pose hp = game.lanternHousePose();
            const vec3 houseLook = hp.p + vec3(0, 0.08f, 0);
            if (f >= 650 && f < 700) look(game.boxPose.p + vec3(0, 0.02f, 0), 0.0f, -0.55f, 0.95f);
            if (f == 690) eventShot = "house_bench";
            if (f == 695) game.dockPinned = true;
            if (f >= 700 && f < 900) look(houseLook, -0.35f, -0.30f, 0.30f);
            if (f == 760) eventShot = "house_day";
            if (f == 780) game.timeOfDay = 22.5f;
            if (f == 880) eventShot = "house_night";
            if (f == 900) { game.timeOfDay = 11.f; game.dockPinned = false; }
            // 4. A still hand at the first window: that sleeper climbs onto it, and steps off in the garden.
            static Species woke = kNoSpecies;
            if (f == 905 && !game.visitors.resting.empty()) woke = game.visitors.resting[0].sp;
            if (f >= 905 && f < 1050) holdAt(slot0);
            if (f == 1049) {
                const Visitor* w = nullptr;
                for (const Visitor& v : game.visitors.list) if (v.sp == woke) w = &v;
                LOGI("house: at the first window: the %s is %s", woke != kNoSpecies ? speciesDef(woke).key.c_str() : "?", w && w->state == Visitor::OnHand ? "on the hand" : "NOT on the hand");
            }
            if (f >= 1050 && f < 1170) { float t = (f - 1050) / 119.f; t = t * t * (3 - 2 * t); holdAt(slot0 + (setDown - slot0) * t); }
            if (f >= 1170 && f < 1400) holdAt(setDown);
            if (f >= 905 && f < 1400) look(game.simToWorld(setDown), 0.4f, -0.55f, 0.60f);
            if (f == 1399) {
                const Visitor* w = nullptr;
                for (const Visitor& v : game.visitors.list) if (v.sp == woke) w = &v;
                LOGI("house: in the garden: the %s is %s; asleep %zu, on the table %zu, lanterns %d", woke != kNoSpecies ? speciesDef(woke).key.c_str() : "?",
                     !w ? "missing" : w->state == Visitor::OnHand ? "still on the hand" : "on the ground", game.visitors.resting.size(), game.visitors.list.size(), game.visitors.lanterns);
                eventShot = "house_woken";
            }
            // 5. Saved and read back.
            if (f == 1450) {
                FILE* tf = std::tmpfile();
                game.visitors.save(tf);
                std::rewind(tf);
                Visitors back;
                back.clear();
                back.load(tf, game.sim);
                std::fclose(tf);
                LOGI("house: save round trip: %zu residents and %zu asleep (were %zu and %zu)", back.list.size(), back.resting.size(),
                     game.visitors.list.size(), game.visitors.resting.size());
            }
            if (f == 1445) game.dockPinned = true;
            if (f >= 1450) look(houseLook, -0.35f, -0.30f, 0.30f);
            if (f == 1600) eventShot = "house_end";
        }
        if (script == "critter") {
            // The trust test: wait for a Scuttlebug to arrive and dig in, feed it from an open hand
            // until it trusts it, carry it, set it down, then frighten it.
            in.hands[0] = in.hands[1] = HandInput{};
            HandInput& H = in.hands[0];
            Critter* k = game.creatures.list.empty() ? nullptr : &game.creatures.list[0];
            auto setStage = [&](int s) { stage = s; stageF = frame; LOGI("critter test: stage %d at frame %d", s, frame); };
            auto holdAt = [&](vec3 simP) { H.valid = true; H.grip = {game.simToWorld(simP), quat()}; };
            static Critter::State last = Critter::Arriving;
            if (k && k->state != last) {
                if (k->state == Critter::Digging) eventShot = "";
                last = k->state;
            }
            if (frame == kPlayStart + 10) game.creatures.nextArrivalIn = 2.f;
            if (k) game.creatures.nextArrivalIn = 1e9f;   // one is enough for the test
            if (k && k->state == Critter::Digging && k->t > 2.6f && k->t < 2.6f + 1.5f / 72) eventShot = "dig";
            switch (stage) {
                case 0:
                    if (k && k->state == Critter::Arriving && k->t > 1.5f && k->t < 1.5f + 1.5f / 72) eventShot = "arrive";
                    if ((k && k->hasHome && k->state == Critter::Wander) || frame > kPlayStart + 4300) { eventShot = "home"; setStage(1); }
                    break;
                case 1: {
                    if (!k) { setStage(5); break; }
                    if (frame == stageF + 1) {
                        // An open hand 7 cm from it, 2 cm above the sand, somewhere it can walk to.
                        offerPos = k->p;
                        for (int n = 0; n < 8; ++n) {
                            float a = 1.2f + n * 0.785f;
                            float x = k->p.x + std::cos(a) * 0.07f, z = k->p.z + std::sin(a) * 0.07f;
                            if (needs::walkable(game.sim, x, z) && needs::walkable(game.sim, k->p.x + std::cos(a) * 0.035f, k->p.z + std::sin(a) * 0.035f)) {
                                offerPos = {x, game.sim.sandAt(x, z) + 0.02f, z};
                                break;
                            }
                        }
                    }
                    holdAt(offerPos);
                    if (frame == stageF + 30 && k->trust < 0.99f) {
                        // A seed dropped onto the palm, as the pouch would.
                        Particle q;
                        q.p = offerPos + vec3(0, 0.025f, 0);
                        q.v = {0, -0.05f, 0};
                        q.vol = 0; q.moist = 0; q.size = 0.0017f; q.life = 3.f;
                        q.kind = PKind::Seed;
                        q.tag = uint8_t(SeedKind::Sunbell);
                        game.particles.spawn(q);
                    }
                    if (k->state == Critter::Eating && k->eatFromHand && k->t > 0.7f && k->t < 0.7f + 1.5f / 72) eventShot = fed == 0 ? "eat" : "";
                    if (k->state == Critter::OnHand) { setStage(3); carryFrom = offerPos; break; }
                    if (frame > stageF + 70 && game.handSeed[0] < 0 && k->state != Critter::Eating && k->trust < 0.99f) {
                        ++fed;
                        LOGI("critter test: feed %d done, trust %.2f", fed, k->trust);
                        setStage(2);
                    } else if (frame > stageF + 1800) setStage(2);
                    break;
                }
                case 2:
                    if (frame > stageF + 110) setStage(fed > 6 ? 5 : 1);
                    break;
                case 3: {
                    // Carry: hold, lift 6 cm, move 8 cm along x, lower, hold until it steps off.
                    int f = frame - stageF;
                    float lift = smoothstep(40.f, 100.f, float(f)) - smoothstep(230.f, 290.f, float(f));
                    float along = smoothstep(100.f, 230.f, float(f));
                    float tx = clampf(carryFrom.x + 0.08f * (carryFrom.x > game.sim.width() * 0.5f ? -1.f : 1.f) * along, 0.03f, game.sim.width() - 0.03f);
                    float ground = game.sim.sandAt(tx, carryFrom.z);
                    holdAt({tx, ground + 0.02f + 0.06f * lift, carryFrom.z});
                    if (f == 165) eventShot = "onhand";
                    if (!k || k->state != Critter::OnHand) { LOGI("critter test: it stepped off after %.1f s on the hand", f / 72.f); setStage(4); }
                    else if (f > 1200) setStage(4);
                    break;
                }
                case 4: {
                    // After a rest, a hand swept past it fast.
                    int f = frame - stageF;
                    if (k && f >= 200 && f < 230) holdAt({k->p.x - 0.12f + 0.009f * (f - 200), k->p.y + 0.02f, k->p.z + 0.01f});
                    if (k && f == 330) eventShot = "hiding";
                    if (f > 700) { eventShot = "journal"; setStage(5); }
                    break;
                }
                default:
                    if (frame > stageF + 3) gQuit = true;
                    break;
            }
        }
        if (script == "hands" && frame >= kPlayStart) {
            vec3 focus;
            if (handsScript(game, frame - kPlayStart, in, focus)) handsFocus = lerp(handsFocus, focus, 0.08f);
            if (frame % 72 == 0 || (frame - kPlayStart >= 930 && frame - kPlayStart <= 1210 && frame % 20 == 0))
                LOGI("hands f%d: phase %d, pinch %.2f grasp %.2f cup %.2f, palm-out y %.2f, load %.1f ml, holding %d (scoop %d bottle %d bucket %d rake %d), rake tines y %.2f lift %.1f mm, bucket up y %.2f, particles %zu, dwell %.2f, box x %.3f", frame - kPlayStart,
                     int(game.phase), game.handPose[1].pinch, game.handPose[1].grasp, game.handPose[1].cup, game.handPose[1].palmOut.y,
                     game.handLoad[1] * 1e6f, game.holding(1) ? 1 : 0, game.tools[0].heldBy, game.tools[1].heldBy, game.tools[2].heldBy, game.tools[3].heldBy,
                     game.tools[3].pose.q.rotate({0, -1, 0}).y, game.tools[3].lift * 1000.f, game.tools[2].pose.q.rotate({0, 1, 0}).y, game.particles.list.size(),
                     game.placeDwell, game.boxPose.p.x);
        }
        if (std::getenv("SANDBOX_COLUMN") && frame >= 380 && frame % 20 == 0 && frame < 640) {
            std::string line;
            char buf[48];
            int i = game.sim.nx / 2;
            for (int j = 0; j < game.sim.nz; j += 8) {
                int c = game.sim.idx(i, j);
                std::snprintf(buf, sizeof(buf), "%.0f%s ", (game.sim.h[c] + game.sim.w[c]) * 1000.f, game.sim.seaMask[c] ? "s" : (game.sim.w[c] > 0 ? "w" : ""));
                line += buf;
            }
            LOGI("f%d surface: %s", frame, line.c_str());
        }
        if (script == "planting" && frame >= kPlayStart + 20) {
            const int f = frame - (kPlayStart + 20);
            SandSim& sim = game.sim;
            auto look = [&](vec3 at, float yaw, float pitch, float dist) { tgt = at; camYaw = yaw; camPitch = pitch; camDist = dist; };
            const float W = sim.width(), D = sim.depth();
            const vec2 lawn = {0.70f * W, 0.60f * D}, bed = {0.58f * W, 0.80f * D};
            if (f == 0 || f == 460) simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
            if (f == 0) {
                game.weatherForce = 1; game.timeOfDay = 13.f;
                // Three furrows with the hoe, drawn toward the player across the lawn, the blade pushed 9 mm in.
                for (int row = 0; row < 3; ++row)
                    for (int pass = 0; pass < 3; ++pass)
                        for (int k = 0; k < 90; ++k) {
                            float x = lawn.x + (row - 1) * 0.062f, z = lawn.y - 0.055f + 0.0012f * k;
                            float y = sim.sandAt(x, z) - 0.009f;
                            sim.till({x - 0.03f, y, z}, {x + 0.03f, y, z}, sim.dx * 1.6f, kHoeRules, 1.f / 72);
                        }
                LOGI("planting: hoe: furrow floor %.1f mm below its ridge, turf %.2f (lawn beside it %.2f), loose %.1f mm",
                     (sim.sandAt(lawn.x + 0.028f, lawn.y) - sim.sandAt(lawn.x, lawn.y)) * 1000.f, sim.grassAt(lawn.x, lawn.y),
                     sim.grassAt(lawn.x + 0.16f, lawn.y), sim.looseAt(lawn.x, lawn.y) * 1000.f);
                // The rake, drawn across the near half of them.
                SandSim::Carry carry;
                for (int pass = 0; pass < 4; ++pass)
                    for (int k = 0; k < 110; ++k) {
                        float x = lawn.x - 0.075f + 0.0014f * k, z = lawn.y + 0.030f;
                        float lvl = 0;
                        for (int q = 0; q < 7; ++q) lvl += sim.sandAt(x, z + (q - 3) * 0.013f) / 7.f;
                        sim.grade({x, lvl + 0.0012f, z - 0.039f}, {x, lvl + 0.0012f, z + 0.039f}, sim.dx * 1.2f, kRakeGradeRules, 1.f / 72, carry, 0.012f);
                        sim.comb({x, lvl - 0.003f, z}, {0, 1}, 0.043f, 0.0065f, 0.024f, 0.013f, kRakeRules, 1.f / 72);
                    }
                LOGI("planting: rake: the raked end stands %.1f mm between ridge and floor (it was a furrow)",
                     (sim.sandAt(lawn.x + 0.028f, lawn.y + 0.030f) - sim.sandAt(lawn.x, lawn.y + 0.030f)) * 1000.f);
                // A heap in the scoop, to look at.
                game.tools[0].load = 0.7f * 1.7e-4f; game.tools[0].loadDirt = 1.f; game.tools[0].loadMoist = 0.3f;
                // A hole poked in the soil bed with a fingertip: 7 mm across the bottom, 9 mm deep.
                for (int j = -5; j <= 5; ++j)
                    for (int i = -5; i <= 5; ++i) {
                        float r = std::sqrt(float(i * i + j * j)) * sim.dx;
                        int c = sim.idx(int(bed.x / sim.dx) + i, int(bed.y / sim.dx) + j);
                        sim.h[c] -= 0.009f * (1.f - smoothstep(0.0035f, 0.0095f, r));
                    }
                sim.wakeAll();
                handsHole = {bed.x, sim.sandAt(bed.x, bed.y), bed.y};
                handsSeeds0 = int(game.world.seeds.size()); handsSprouted0 = game.world.sprouted;
                game.tools[4].species = 1;
            }
            if (f == 100) eventShot = "1_furrows";
            if (f == 190) eventShot = "2_heap";
            // Left hand: holds the pouch out to the left of the hole.
            in.hands[0] = HandInput{};
            in.hands[0].valid = in.hands[0].aimValid = true;
            in.hands[0].grip = {game.simToWorld(handsHole + vec3(-0.09f, 0.10f, 0.02f)), quat()};
            in.hands[0].aim = in.hands[0].grip;
            in.hands[0].grab = 1;
            if (f == 200) { game.tools[4].heldBy = 0; game.tools[4].pose = in.hands[0].grip; }
            if (f >= 200) {
                const vec3 mouth = game.tools[4].pose.transform({0, 0.05f, 0});
                const vec3 over = game.simToWorld(handsHole + vec3(0.004f, 0.022f, 0.003f));
                // Right hand: to the pouch's mouth, pinch, carry over the hole, let go.
                in.hands[1] = HandInput{};
                in.hands[1].valid = in.hands[1].aimValid = true;
                float carry = clampf((f - 280) / 80.f, 0.f, 1.f);
                vec3 p = f < 280 ? mouth : lerp(mouth, over, smoothstep(0.f, 1.f, carry));
                in.hands[1].aim = in.hands[1].grip = {p, quat()};
                in.hands[1].use = (f >= 250 && f < 420) ? 1.f : 0.f;
                if (f > 432) in.hands[1] = HandInput{};   // the hand goes away once the seed is down
                if (f == 270) LOGI("planting: pinch at the pouch: holding seed kind %d (%s)", game.pinchSeed[1], game.pinchSeed[1] >= 0 ? "ok" : "FAILED");
                if (f == 400) {
                    LOGI("planting: over the hole: aim valid %d, in hole %d, ground suits %d, %.1f mm from the hole (%s)", int(game.seedAim[1].valid),
                         int(game.seedAim[1].inHole), int(game.seedAim[1].suits), length(game.seedAim[1].p - handsHole) * 1000.f,
                         game.seedAim[1].inHole ? "ok" : "FAILED");
                    eventShot = "3_seed_over_hole";
                }
                if (f == 430) {
                    bool in1 = int(game.world.seeds.size()) == handsSeeds0 + 1 && game.world.seeds.back().inHole;
                    LOGI("planting: let go: %d seed(s) in the ground, in the hole %d, %.1f mm from its middle (%s)", int(game.world.seeds.size()) - handsSeeds0,
                         int(in1), in1 ? std::hypot(game.world.seeds.back().x - handsHole.x, game.world.seeds.back().z - handsHole.z) * 1000.f : -1.f, in1 ? "ok" : "FAILED");
                    eventShot = "4_seed_in_hole";
                }
                if (f == 460) {
                    // Soil pushed back over it, and a splash of water.
                    for (int j = -5; j <= 5; ++j)
                        for (int i = -5; i <= 5; ++i) {
                            float r = std::sqrt(float(i * i + j * j)) * sim.dx;
                            int c = sim.idx(int(handsHole.x / sim.dx) + i, int(handsHole.z / sim.dx) + j);
                            sim.h[c] += 0.0085f * (1.f - smoothstep(0.0035f, 0.0095f, r));
                        }
                    sim.addWater(handsHole.x, handsHole.z, 4e-8f, 0, 0, 0.2f);
                    sim.wakeAll();
                }
                if (f == 459 || f == 461 || f == 520)
                    LOGI("planting:   f%d: ground at the hole %.1f mm (rim %.1f mm), water %.2f mm", f, sim.sandAt(handsHole.x, handsHole.z) * 1000.f,
                         sim.sandAt(handsHole.x + 0.014f, handsHole.z) * 1000.f, sim.waterAt(handsHole.x, handsHole.z) * 1000.f);
                if (f == 470) eventShot = "5_covered";
                if (f == 520)
                    for (const PlantedSeed& ps : game.world.seeds)
                        LOGI("planting:   seed kind %d at (%.3f, %.3f): cover %.1f mm, buried %d, in hole %d, age %.2f, suits %d, dirt %.2f moist %.2f", ps.kind, ps.x, ps.z,
                             (sim.sandAt(ps.x, ps.z) - ps.restY) * 1000.f, int(ps.buried), int(ps.inHole), ps.age, int(game.world.seedSuits(sim, ps.kind, ps.x, ps.z)),
                             sim.dirtAt(ps.x, ps.z), sim.moistureAt(ps.x, ps.z));
                if (f > 460 && game.world.sprouted > handsSprouted0) {
                    LOGI("planting: it came up %.1f s after it was covered (a seed in a hole takes in half the time) (ok)", (f - 460) / 72.f);
                    handsSprouted0 = 1 << 30;
                }
                if (f == 1100) eventShot = "6_sprout";
                if (f == 1100 && handsSprouted0 != 1 << 30) LOGI("planting: the seed has not come up after %.0f s (FAILED)", (f - 460) / 72.f);
            }
        }
        if (script == "director" && frame >= kPlayStart) directorTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "firstten" && frame >= kPlayStart) firstTenTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "turn" && frame >= kPlayStart) turnTestStep(game, frame - kPlayStart, in, eventShot, outDir);
        if (script == "finale" && frame >= kPlayStart) finaleTestStep(game, frame - kPlayStart, in, eventShot, outDir);
        if (script == "welcome" && frame >= kPlayStart) welcomeTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "levels" && frame >= kPlayStart) levelsTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "settings" && frame >= kPlayStart) settingsTestStep(game, frame - kPlayStart, in, eventShot, langArg);
        if (menuScript) menuTestStep(game, frame, in, eventShot);
        if (script == "cnote" && frame >= kPlayStart) cnoteTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "fan" && frame >= kPlayStart) fanTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "room" && frame >= kPlayStart) roomTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "kurotalk" && frame >= kPlayStart) kuroTalkTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "kurobody" && frame >= kPlayStart) kuroBodyTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "grip" && frame >= kPlayStart) gripTestStep(game, frame - kPlayStart, in, eventShot);
        if (script == "props" && frame >= kPlayStart) propsTestStep(game, frame - kPlayStart, in, eventShot, [&] { simTask.wait(); });
        if (script == "seedsee" && frame >= kPlayStart) {
            if (seedTestWritesGround(frame - kPlayStart)) simTask.wait();   // the script writes to the ground itself: not while the sim is stepping
            seedTestStep(game, frame - kPlayStart, in, eventShot);
        }
        if (script == "menu") {
            // Poke GUIDE at frame 400 and SETTINGS at 520 (fingertip pushed through the button face).
            in.hands[1] = HandInput{};
            int which = frame >= 400 && frame < 410 ? 0 : (frame >= 520 && frame < 530 ? 3 : -1);
            if (which >= 0 && which < int(game.menu.size())) {
                Pose bp = game.menuWorld(game.menu[which]);
                in.hands[1].valid = in.hands[1].aimValid = true;
                in.hands[1].aim = {bp.transform({0, 0, 0.002f - 0.0015f * (frame % 10)}), bp.q};
                in.hands[1].grip = in.hands[1].aim;
            }
        }

        if (filmHour >= 0.f) game.timeOfDay = filmHour;
        if (frame == kPlayStart + 1) { filmCast(game); filmSet(game); }
        filmPin(game);
        filmLife(game);
        if (frame >= kPlayStart) filmSay(game, frame - kPlayStart);
        Haptics hap;
        double tU0 = nowSeconds();
        static std::vector<float> hA, hB;
        bool probe = std::getenv("SANDBOX_PROBE") && frame >= 1100 && frame <= 1130 && frame % 6 == 0;
        auto top = [&](const std::vector<float>& a, const std::vector<float>& b, const char* label) {
            float best = 0; int bi = 0, bj = 0; int n = 0;
            for (int j = 0; j < game.sim.nz; ++j)
                for (int i = 0; i < game.sim.nx; ++i) {
                    float d = std::fabs(a[game.sim.idx(i, j)] - b[game.sim.idx(i, j)]);
                    if (d > 1e-5f) ++n;
                    if (d > best) { best = d; bi = i; bj = j; }
                }
            LOGI("  probe f%d %s: %d cells > 1e-5, max %.2e at (%d,%d) m %.2f", frame, label, n, best, bi, bj,
                 game.sim.m[game.sim.idx(bi, bj)]);
        };
        if (probe && !hB.empty()) top(hB, game.sim.h, "sim ");
        if (probe) hA = game.sim.h;
        if (std::getenv("SANDBOX_TRAY")) game.propTrayT = 5.f;   // keep the prop tray up, to look at it
        Pose walkHead{};
        if (script == "walklook" && frame >= kPlayStart) {
            // A seated player at the table's near edge, eyes 1.15 m over the floor, looking a little down.
            const int f = frame - kPlayStart;
            const float floorY = game.boxPose.p.y - 0.75f;
            walkHead = {game.tablePose.transform({0.f, 0.f, 0.40f}) + vec3(0, 0, 0), quat()};
            walkHead.p.y = floorY + 1.15f;
            walkHead.q = lookRotation(normalize(game.tablePose.q.rotate({0.f, -0.35f, -1.f})));
            if (f >= 6 && f < 16 && game.shopOpen) walkHead.q = lookRotation(normalize(game.propShelfPose.p - walkHead.p));   // turned to the shop
            static Progress plaqueKeep;
            static bool plaqueLevelsWere = false;
            if (f == 5) { game.progress = plaqueKeep; game.levelsOn = plaqueLevelsWere; game.xrRestedInput = game.seatedLayout = false; game.buildMenu(); }
            if (f >= 1 && f <= 4) {
                // The near edge as a seated player sees it (f 2), then the level dial looked at with its card open (f 4);
                // levels on and the seated layout for these stills alone.
                Progress& keep = plaqueKeep;
                bool& levelsWere = plaqueLevelsWere;
                if (f == 1) {
                    keep = game.progress;
                    levelsWere = game.levelsOn;
                    game.levelsOn = true;
                    game.xrRestedInput = game.seatedLayout = true;
                    game.buildMenu();
                    game.progress.level = 5;
                    game.progress.xp = 940;
                    game.progress.sized(speciesCount());
                    for (int k = 0; k < 5 && k < int(game.progress.noticed.size()); ++k) game.progress.noticed[size_t(k)] = 1;
                    for (int k = 0; k < 2 && k < int(game.progress.settled.size()); ++k) game.progress.settled[size_t(k)] = 1;
                    game.progress.surfacesLaid = 0b00101;
                    game.progress.waterMarks = 1;
                    game.progress.propKinds = 0b111;
                    game.progress.decorSeeded = true;
                    game.lanternPoints = 114;
                }
                walkHead.p = game.dock().transform({0.f, 0.27f, 0.30f});
                walkHead.q = lookRotation(normalize(game.dock().transform({0.f, 0.02f, -0.10f}) - walkHead.p));
                if (f >= 3) {
                    walkHead.q = lookRotation(normalize((game.levelDialWorld().p + game.levelCardWorld().p) * 0.5f - walkHead.p));
                    game.levelDialDwell_ = 1.f;
                    game.levelDialLook = 0.99f;
                }
                if (f == 2) eventShot = "nearedge";
                if (f == 4) eventShot = "dialcard";
            }
            in.head = walkHead;
            in.hasTrackedFloor = true;
            in.trackingFloorY = floorY;
            in.hands[0] = in.hands[1] = HandInput{};
            static int clickId = -1, clickAt = -1;
            auto click = [&](int id) { clickId = id; clickAt = f; };   // a controller trigger from the lap, aimed at a label
            if (clickId >= 0 && f - clickAt < 4) {
                HandInput& c = in.hands[0];
                c.valid = c.aimValid = true;
                c.grip.p = walkHead.p + vec3(-0.15f, -0.38f, -0.10f);
                c.aim = {c.grip.p, lookRotation(normalize(walkLook.marker(clickId).p - c.grip.p))};
                c.use = f - clickAt >= 2 ? 1.f : 0.f;   // released first, then pulled
            }
            if (f == 6) { game.openShop(true); game.lanternPoints = 14; }
            if (f == 14) eventShot = "shop";
            if (f == 16) game.openShop(false);
            if (f == 20) game.walkAsk = Game::WalkAsk::Map;
            if (f == 24) eventShot = "map";
            if (f == 30) click(GardenWalk::Bed);
            if (f == 90) eventShot = "coach";
            if (f == 100) walkLook.openMenu(walkHead);
            if (f == 110) eventShot = "menu";
            if (f == 120) click(GardenWalk::Kit);
            if (f == 135) click(GardenWalk::Tools);
            for (int k = 0; k < 2; ++k) if (f == 150 + 12 * k) click(GardenWalk::NextItem);
            if (f == 180) eventShot = "tools";
            if (f == 190) click(GardenWalk::ChooseItem);
            if (f >= 230 && f < 330) {
                // Aim the controller at the bed's soil and hold the trigger.
                const vec3 soil = game.simToWorld({walkLook.bed.x, game.sim.surfaceAt(walkLook.bed.x, walkLook.bed.y), walkLook.bed.y});
                const vec3 phys = walkHead.p + walkLook.view({}).q.conj().rotate(soil - walkLook.view(walkHead).p) * walkLook.scale();
                HandInput& c = in.hands[0];
                c.valid = c.aimValid = true;
                c.grip.p = walkHead.p + vec3(-0.15f, -0.38f, -0.10f);
                c.aim = {c.grip.p, lookRotation(normalize(phys - c.grip.p))};
                c.use = f >= 270 ? 1.f : 0.f;
            }
            if (f == 300) eventShot = "spray";
            if (f == 360) { walkLook.openMenu(walkHead); walkLook.coachOn = false; }
            if (f == 370) click(GardenWalk::Map);
            if (f == 380) eventShot = "trailmap";
            in = walkLook.update(game, in, true);
        }
        game.update(in, hap);
        if (!langHint.empty()) { game.hint = langHint; game.hintAlpha = 1; }
        if (probe) { top(hA, game.sim.h, "game"); hB = game.sim.h; }
#if defined(__APPLE__)
        if (liveSound) {
            // An XR gesture recording would contradict its rewritten mouse instruction. Other lines play normally.
            if (game.sound.voiceSerial != lastCaptionVoice) {
                lastCaptionVoice = game.sound.voiceSerial;
                desktopCaptionOnly = macGarden && !game.kuro.key.empty() &&
                    macGardenCaption(game.kuro.key, game.kuro.text) != game.kuro.text;
            }
            if (desktopCaptionOnly) {
                SoundCues cues = game.sound;
                cues.voicePath[0] = '\0';
                audio.setCues(cues);
            } else {
                audio.setCues(game.sound);
            }
            if (game.musicLevel != musicSeen || game.soundLevel != soundSeen) {   // the journal's MUSIC and SOUNDS
                musicSeen = game.musicLevel;
                soundSeen = game.soundLevel;
                audio.setVolume(SoundBus::Music, noMusic ? 0.f : Game::levelGain(game.musicLevel));
                audio.setVolume(SoundBus::Effects, Game::levelGain(game.soundLevel));
            }
        }
#endif
        if (!wavPath.empty()) {
            // One frame's worth of sound, as the headset would play it.
            audio.setCues(game.sound);
            int nfr = Audio::kRate / 72;
            wavBuf.resize(size_t(nfr) * 2);
            audio.render(wavBuf.data(), nfr);
            for (int k = 0; k < nfr * 2; ++k) wavOut.push_back(int16_t(clampf(wavBuf[size_t(k)], -1.f, 1.f) * 32767.f));
        }
        renderer.uploadSim(game.sim);
        simAcc += game.sim.statStepMs;
        simMax = std::max(simMax, game.sim.statStepMs);
        upAcc += renderer.lastUploadMs;
        ++statFrames;
        simDt = dt;
        simTask.kick();

        const bool scheduledShot = std::find(shots.begin(), shots.end(), frame) != shots.end();
        const bool captureFrame = !capPath.empty() && frame - kPlayStart >= capFrom && (capTo < 0 || frame - kPlayStart <= capTo);
        // Keep every simulation step and terrain upload. A windowless capture only needs its requested frames.
        if (renderOnDemand && !captureFrame && !scheduledShot && eventShot.empty()) {
            simTask.wait();
            ++frame;
            continue;
        }

        // Render.
        FrameViews v;
        float tanU = std::tan(0.5f * (filmFov > 0.f ? filmFov * 3.14159265f / 180.f : script == "room" ? 1.25f : 1.0f)), tanR = tanU * gWidth / gHeight;   // (the room: headset-wide)
        mat4 proj = mat4::projectionFov(-tanR, tanR, tanU, -tanU, 0.02f, 20.f);
        if (script == "walklook" && frame >= kPlayStart) {
            // The headset's own view: the seated eyes, through the visit (shrunk to a Nuvlet's size in the garden).
            proj = mat4::projectionFov(-tanR, tanR, tanU, -tanU, 0.02f / walkLook.scale(), 20.f);
            head = walkLook.view(walkHead);
            camPos = head.p;
        }
        mat4 view = mat4::viewFromPose(head);
        for (int e = 0; e < 2; ++e) { v.viewProj[e] = proj * view; v.view[e] = view; v.camPos[e] = camPos; }
        double tR0 = nowSeconds();
        renderer.prepare(game, v, game.boxPose.p.y - 0.75f);
        glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
        glViewport(0, 0, fbW, fbH);
        renderer.drawScene(game, 0);
        if (script == "crowd" && ((frame >= 600 && frame < 1100) || frame >= 1200)) {
            // The frame's CPU time (update, upload, prepare, submitting the draws; not the GPU), and the crowd's counters.
            const double cpu = (nowSeconds() - tU0) * 1000.0;
            CrowdSum& c = crowdSum[frame < 1100 ? 0 : 1];
            c.cpu += cpu; c.cpuMax = std::max(c.cpuMax, cpu); c.upd += game.visitors.statMs; c.skin += renderer.statSkinMs;
            c.draws += renderer.statSkinDraws; c.eyeTris += renderer.statSkinEyeTris; c.shTris += renderer.statSkinShadowTris;
            c.poses += renderer.statSkinPoses; c.rows += renderer.statSkinRows; c.culled += renderer.statSkinCulled; c.blobs += renderer.statSkinBlobs;
            c.demoted += renderer.statSkinDemoted; c.poseMs += renderer.statSkinPoseMs;
            for (int l = 0; l < 3; ++l) c.lod[l] += renderer.statSkinLod[l];
            ++c.n; ++crowdN;
        }
        if (!renderOnDemand && !script.empty() && frame > kPlayStart + 80) {
            // Cost per frame at this plot size (the GPU figure is this PC's, for comparing sizes).
            glFinish();
            benchRender += (nowSeconds() - tR0) * 1000.0;
            benchSim += game.sim.statStepMs;
            benchWater += game.sim.statWaterMs; benchTalus += game.sim.statTalusMs;
            for (int k = 0; k < 3; ++k) benchPass[k] += game.sim.statPassMs[k];
            benchWT += game.sim.statWaterTiles; benchST += game.sim.statActiveTiles; benchIters += game.sim.statTalusIters;
            benchSimMax = std::max(benchSimMax, game.sim.statStepMs);
            benchUpload += renderer.lastUploadMs;
            double up = (tR0 - tU0) * 1000.0 - renderer.lastUploadMs;
            benchUpdate += up;
            benchUpdateMax = std::max(benchUpdateMax, up);
            ++benchN;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rsFbo);
        glBlitFramebuffer(0, 0, fbW, fbH, 0, 0, fbW, fbH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (!offscreen) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rsFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, fbW, fbH, 0, 0, fbW, fbH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }

        if (const char* fl = std::getenv("SANDBOX_FILMLOG"); fl && frame - kPlayStart == std::atoi(fl)) filmLogVisitors(game);
        if (captureFrame) {
            static bool opened = false;
            if (!opened) { opened = filmOpen(capPath, fbW, fbH); LOGI("film: first frame %d = %.3f s into the --wav", frame, frame / 72.0); filmLogVisitors(game); }
            pixels.resize(size_t(fbW) * fbH * 4);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rsFbo);
            glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            filmFrame(pixels.data(), fbW, fbH);
            if (capTo >= 0 && frame - kPlayStart == capTo) { filmClose(); break; }
        }
        if (!eventShot.empty()) {
            simTask.wait();
            pixels.resize(size_t(fbW) * fbH * 4);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rsFbo);
            glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            std::string name = outDir + "/" + script + "_" + eventShot + ".png";
            writePNG(name, fbW, fbH, pixels);
            LOGI("frame %d: saved %s", frame, name.c_str());
            if (abShots && script == "crowd") {
                // The same frame again with every crowd saving off: what the renderer drew before them.
                Renderer::CrowdSwitches keep = renderer.crowdSwitches();
                renderer.setCrowdSwitches({0, 0.f, 0, 0, 0});
                renderer.prepare(game, v, game.boxPose.p.y - 0.75f);
                glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
                glViewport(0, 0, fbW, fbH);
                renderer.drawScene(game, 0);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rsFbo);
                glBlitFramebuffer(0, 0, fbW, fbH, 0, 0, fbW, fbH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, rsFbo);
                glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                name = outDir + "/" + script + "_" + eventShot + "_before.png";
                writePNG(name, fbW, fbH, pixels);
                LOGI("frame %d: saved %s (every crowd saving off)", frame, name.c_str());
                renderer.setCrowdSwitches(keep);
            }
            eventShot.clear();
        }
        if (scheduledShot) {
            simTask.wait();
            pixels.resize(size_t(fbW) * fbH * 4);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rsFbo);
            glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            char name[512];
            if (still && frame >= lookAt)
                std::snprintf(name, sizeof(name), "%s/%s_%s_%d.png", outDir.c_str(), script.c_str(), layoutName(game.layout), frame - lookAt);
            else
                std::snprintf(name, sizeof(name), "%s/shot_%04d.png", outDir.c_str(), frame);
            writePNG(name, fbW, fbH, pixels);
            LOGI("frame %d: saved %s | active tiles %d, water tiles %d, particles %zu, water %.1f ml, scoop load %.1f ml | "
                 "sim %.2f ms = water %.2f (x%d) + talus %.2f (x%d) + shade %.2f",
                 frame, name, game.sim.statActiveTiles, game.sim.statWaterTiles, game.particles.list.size(),
                 game.sim.totalWater() * 1e6f, game.tools[0].load * 1e6f, game.sim.statStepMs, game.sim.statWaterMs,
                 game.sim.statSubsteps, game.sim.statTalusMs, game.sim.statTalusIters, game.sim.statShadeMs);
            if (still && frame == lookAt) LOGI("  awake: %s", game.sim.debugAwake().c_str());
            if (game.mode == GameMode::Tide)
                LOGI("  tide: wave %d, survived %d, castle %.0f%%%s", game.waveNumber, game.wavesSurvived,
                     game.castleHealth * 100.f, game.gameOver ? " -- LOST" : "");
            if (game.mode == GameMode::Tide) {
                LOGI("    keep  %s", game.sim.debugRing(game.castle.x, game.castle.y, 0.f, 0.030f).c_str());
                LOGI("    face  %s", game.sim.debugRing(game.castle.x, game.castle.y, 0.030f, 0.045f).c_str());
                LOGI("    mound %s", game.sim.debugRing(game.castle.x, game.castle.y, 0.045f, 0.08f).c_str());
            }
        }
#if defined(_WIN32)
        SwapBuffers(dc);
#else
        if (window) glfwSwapBuffers(window);
#endif
        ++frames;
        ++frame;
        if (!renderOnDemand && (tNow - statT > 1.0 || (!script.empty() && frame % 72 == 0))) {
            char title[256];
            std::snprintf(title, sizeof(title), "Sandbox preview | %d fps | sim %.2f ms (max %.2f) | upload %.2f ms | tiles %d | water %d | particles %zu",
                          int(frames / std::max(1e-3, tNow - statT)), simAcc / std::max(1, statFrames), simMax,
                          upAcc / std::max(1, statFrames), game.sim.statActiveTiles, game.sim.statWaterTiles,
                          game.particles.list.size());
#if defined(_WIN32)
            SetWindowTextA(hwnd, title);
#else
            if (window && (!macGarden || bench)) glfwSetWindowTitle(window, title);
#endif
            if (bench || !script.empty()) LOGI("%s", title);
            frames = 0; statT = tNow; simAcc = 0; simMax = 0; upAcc = 0; statFrames = 0;
        }
    }
    filmClose();
    simTask.wait();
    if (!wavPath.empty() && !wavOut.empty()) {
        if (FILE* f = std::fopen(wavPath.c_str(), "wb")) {
            uint32_t bytes = uint32_t(wavOut.size() * 2), rate = Audio::kRate, u32;
            uint16_t u16;
            std::fwrite("RIFF", 1, 4, f); u32 = 36 + bytes; std::fwrite(&u32, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
            u32 = 16; std::fwrite(&u32, 4, 1, f); u16 = 1; std::fwrite(&u16, 2, 1, f); u16 = 2; std::fwrite(&u16, 2, 1, f);   // PCM, stereo
            std::fwrite(&rate, 4, 1, f); u32 = rate * 4; std::fwrite(&u32, 4, 1, f); u16 = 4; std::fwrite(&u16, 2, 1, f); u16 = 16; std::fwrite(&u16, 2, 1, f);
            std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f); std::fwrite(wavOut.data(), 2, wavOut.size(), f);
            std::fclose(f);
            LOGI("sound: wrote %s (%.1f s)", wavPath.c_str(), wavOut.size() / 2.0 / Audio::kRate);
        }
    }
    if (std::getenv("SANDBOX_COLUMN")) {
        // Water surface down three columns (far edge first), every 8 cells: mm of sand + mm of water.
        for (int i : {game.sim.nx / 6, game.sim.nx / 2, game.sim.nx * 5 / 6}) {
            std::string line;
            char buf[48];
            for (int j = 0; j < game.sim.nz; j += 8) {
                int c = game.sim.idx(i, j);
                std::snprintf(buf, sizeof(buf), "%.0f+%.1f ", game.sim.h[c] * 1000.f, game.sim.w[c] * 1000.f);
                line += buf;
            }
            LOGI("column %d: %s", i, line.c_str());
        }
    }
    if (std::getenv("SANDBOX_TILEMAP")) LOGI("tile map (far edge first):\n%s", game.sim.debugTileMap().c_str());
    if (benchN > 0)
        LOGI("bench sim: water %.2f ms over %.0f tiles (flux %.2f, depth+erosion %.2f, wick+advect %.2f), sand %.2f ms over %.0f tiles x %.1f passes",
             benchWater / benchN, benchWT / benchN, benchPass[0] / benchN, benchPass[1] / benchN, benchPass[2] / benchN,
             benchTalus / benchN, benchST / benchN, benchIters / benchN);
    if (benchN > 0)
        LOGI("bench: %s plot %.0f x %.0f cm, %d cells | sim %.2f ms (max %.2f) | game update %.2f ms (max %.2f) | upload %.2f ms | "
             "render %.2f ms | %d k triangles (sand %d k), %d tufts, %zu plants, %zu creatures, shadow map reused %d of %d frames",
             Game::plotInfo(game.plot).name, Game::kW * 100, Game::kD * 100, game.sim.nx * game.sim.nz, benchSim / benchN, benchSimMax,
             benchUpdate / benchN, benchUpdateMax, benchUpload / benchN, benchRender / benchN, renderer.statTris / 1000,
             renderer.statSandTris / 1000, renderer.statTufts, game.world.decor.size(), game.creatures.list.size(),
             renderer.statShadowSkips, frame);
    if (crowdN > 0) {
        std::vector<int> kinds;
        for (const Visitor& v : game.visitors.list) if (std::find(kinds.begin(), kinds.end(), int(v.sp)) == kinds.end()) kinds.push_back(int(v.sp));
        for (int seat = 0; seat < 2; ++seat) {
            const CrowdSum& c = crowdSum[seat];
            if (!c.n) continue;
            const double n = c.n;
            LOGI("crowd bench [%s]: %zu creatures, %zu kinds | cpu frame %.3f ms (max %.2f) | behaviour %.3f ms | posing + submitting %.3f ms (posing %.3f) | "
                 "%.1f draws | skinned k tris: eyes %.1f, shadow %.1f | poses %.1f, palette rows %.1f | culled %.1f, blob shadows %.1f, demoted %.1f | LOD 0/1/2 %.1f/%.1f/%.1f",
                 seat ? "close" : "wide", game.visitors.list.size(), kinds.size(), c.cpu / n, c.cpuMax, c.upd / n, c.skin / n, c.poseMs / n, c.draws / n,
                 c.eyeTris / n / 1000.0, c.shTris / n / 1000.0, c.poses / n, c.rows / n, c.culled / n, c.blobs / n, c.demoted / n, c.lod[0] / n, c.lod[1] / n, c.lod[2] / n);
        }
    }
    if (script != "crowd" && script != "mood" && script != "planting" && script != "turn" && script != "finale" && script != "welcome" && script != "levels" && script != "settings") game.saveGarden();
    simTask.stop();
    pool.stop();
#if !defined(_WIN32)
    audio.stop();
    macGarden.reset();
    if (window) {
        glfwDestroyWindow(window);
        glfwTerminate();
    } else {
        stopMacOffscreenGL();
    }
#endif
    return 0;
}
