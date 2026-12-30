// Film tools for the desktop preview (2026-11-24, the store trailer): a keyed camera that overrides a script's own,
// and a frame pipe into ffmpeg.
//
//   sandbox_desktop --script finale --size 2560 1440 --cam shot.cam --capture shot.mp4 --capfrom 300 --capto 900
//
// A .cam file has one key per line ('#' starts a comment):
//   frame  anchor  x y z  yaw pitch dist  fov  [hour [clean]]
// frame is the script's frame (72 a second, from the script's start). The camera looks at anchor + (x y z) from
// `dist` metres away, turned by yaw and pitched by pitch (radians; yaw is from the table's own facing). fov is the
// vertical field of view in degrees. hour, when given and >= 0, sets the time of day. clean, when given and >= 0, is
// Renderer::filmClean from this key on (what UI not to draw).
// Anchors: table (x y z in the table's frame), world, guide (the guide card), kuro (Kuro's pose), v:<species key>
// (a Nuvlet on the table, e.g. v:snail; x y z are added in world space), v#<n> (the n-th visitor on the table),
// spot / outline (the First Lantern's ring and its home outline), dock (the basket's frame), script (the script's own
// camera target).
// Between keys every value follows a Catmull-Rom curve (slowing to rest at the first and last key). Two keys one frame
// apart make a cut.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#if defined(__APPLE__)
#include <fcntl.h>
#endif
#include "core/assets.h"
#include "core/log.h"
#include "game/game.h"
#include "game/species.h"
#include "game/tutorial.h"

struct FilmKey {
    int f = 0;
    std::string anchor = "table";
    vec3 off{0, 0, 0};
    float yaw = 0, pitch = -0.4f, dist = 1.f, fov = 50.f, hour = -1.f;
    int clean = -1;
};
static vec3 gScriptTgt{0, 0, 0};

static std::vector<FilmKey> gFilmKeys;

bool filmLoad(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) { LOGE("film: can't read %s", path.c_str()); return false; }
    char line[512];
    while (std::fgets(line, sizeof line, fp)) {
        if (char* h = std::strchr(line, '#')) *h = 0;
        FilmKey k;
        char anchor[128] = {};
        float hour = -1.f;
        int clean = -1;
        int n = std::sscanf(line, "%d %127s %f %f %f %f %f %f %f %f %d", &k.f, anchor, &k.off.x, &k.off.y, &k.off.z, &k.yaw, &k.pitch,
                            &k.dist, &k.fov, &hour, &clean);
        if (n < 9) continue;
        k.anchor = anchor;
        k.hour = n >= 10 ? hour : -1.f;
        k.clean = n >= 11 ? clean : -1;
        gFilmKeys.push_back(k);
    }
    std::fclose(fp);
    LOGI("film: %zu camera keys from %s", gFilmKeys.size(), path.c_str());
    return !gFilmKeys.empty();
}

bool filmActive() { return !gFilmKeys.empty(); }

// A key on a SANDBOX_FILMSET model (m:<n>) gives its distance in radii of that model.
static float keyDist(const Game& g, const std::string& a, float d) {
    if (a.rfind("m:", 0) != 0) return d;
    const int n = std::atoi(a.c_str() + 2);
    return n >= 0 && n < int(g.filmModels.size()) ? d * g.filmModels[size_t(n)].r : d;
}

static vec3 anchorAt(const Game& g, const FilmKey& k) {
    const std::string& a = k.anchor;
    if (a == "world") return k.off;
    if (a == "guide") return g.guidePose.p + k.off;
    if (a == "kuro") return g.kuro.catPose.p + k.off;
    if (a == "script") return gScriptTgt + k.off;
    if (a == "dock") return g.dock().transform(k.off);
    if (a.rfind("m:", 0) == 0) {   // the n-th SANDBOX_FILMSET model, at its foot
        const int n = std::atoi(a.c_str() + 2);
        if (n >= 0 && n < int(g.filmModels.size())) {
            const Game::FilmModel& fm = g.filmModels[size_t(n)];
            return g.simToWorld({fm.x, g.sim.sandAt(fm.x, fm.z) + fm.cy, fm.z}) + k.off * fm.r;   // (offsets in radii)
        }
        return g.tablePose.transform({0, 0.1f, 0});
    }
    if (a == "spot" || a == "outline") {
        const vec2 s = a == "spot" ? g.lesson.spot : g.lesson.outline;
        return g.simToWorld({s.x, g.sim.sandAt(s.x, s.y), s.y}) + k.off;
    }
    if (a.rfind("v:", 0) == 0 || a.rfind("v#", 0) == 0 || a.rfind("vf:", 0) == 0) {
        const Visitor* hit = nullptr;
        if (a[1] == ':' || a[1] == 'f') {
            const Species sp = speciesByKey(a.substr(a[1] == 'f' ? 3 : 2).c_str());
            for (const Visitor& v : g.visitors.list)
                if (v.sp == sp) { hit = &v; break; }
        } else {
            const int n = std::atoi(a.c_str() + 2);
            if (n >= 0 && n < int(g.visitors.list.size())) hit = &g.visitors.list[size_t(n)];
        }
        if (hit) return g.simToWorld(hit->p) + k.off;
        return g.tablePose.transform({0, 0.1f, 0});
    }
    return g.tablePose.transform(k.off);   // "table"
}

// For a vf: anchor, the yaw that puts the camera in front of that Nuvlet's face (in the same terms as a key's yaw, which
// is from the table's facing); 0 for any other anchor.
static std::vector<float> gFaceHeld;   // per key: the facing when its segment began (held, so turns don't swing the camera)
static float faceYaw(const Game& g, const FilmKey& k, float tableYaw) {
    if (k.anchor.rfind("vf:", 0) != 0) return 0.f;
    const size_t idx = size_t(&k - gFilmKeys.data());
    if (gFaceHeld.size() != gFilmKeys.size()) gFaceHeld.assign(gFilmKeys.size(), 1e9f);
    if (gFaceHeld[idx] < 1e8f) return gFaceHeld[idx];
    const Species sp = speciesByKey(k.anchor.c_str() + 3);
    for (const Visitor& v : g.visitors.list)
        if (v.sp == sp) {
            const vec3 fw = g.simFrame().q.rotate({std::sin(v.yaw), 0.f, std::cos(v.yaw)});
            return gFaceHeld[idx] = std::atan2(fw.x, fw.z) - tableYaw;
        }
    return 0.f;
}

// Catmull-Rom through p1..p2 at s, with the neighbours p0 and p3 (clamped at the ends, so it comes to rest there).
static float cr(float p0, float p1, float p2, float p3, float t0, float t1, float t2, float t3, float s, bool first, bool last) {
    const float d1 = first ? 0.f : (p2 - p0) / std::max(1e-3f, t2 - t0) * (t2 - t1);
    const float d2 = last ? 0.f : (p3 - p1) / std::max(1e-3f, t3 - t1) * (t2 - t1);
    const float s2 = s * s, s3 = s2 * s;
    return (2 * s3 - 3 * s2 + 1) * p1 + (s3 - 2 * s2 + s) * d1 + (-2 * s3 + 3 * s2) * p2 + (s3 - s2) * d2;
}

bool filmCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist, float& fovDeg, float& hour, int& clean) {
    if (gFilmKeys.empty()) return false;
    gScriptTgt = tgt;
    clean = -1;
    for (const FilmKey& k : gFilmKeys)
        if (k.f <= f && k.clean >= 0) clean = k.clean;
    const vec3 fz = g.tablePose.q.rotate({0, 0, 1});
    const float tableYaw = std::atan2(fz.x, fz.z);
    const int n = int(gFilmKeys.size());
    int i = 0;
    while (i + 1 < n && gFilmKeys[size_t(i + 1)].f <= f) ++i;
    if (f <= gFilmKeys[0].f || i + 1 >= n) {
        const FilmKey& k = f <= gFilmKeys[0].f ? gFilmKeys[0] : gFilmKeys[size_t(n - 1)];
        tgt = anchorAt(g, k); yaw = tableYaw + k.yaw + faceYaw(g, k, tableYaw); pitch = k.pitch; dist = keyDist(g, k.anchor, k.dist); fovDeg = k.fov; hour = k.hour;
        return true;
    }
    const FilmKey& k1 = gFilmKeys[size_t(i)];
    const FilmKey& k2 = gFilmKeys[size_t(i + 1)];
    const FilmKey& k0 = gFilmKeys[size_t(std::max(0, i - 1))];
    const FilmKey& k3 = gFilmKeys[size_t(std::min(n - 1, i + 2))];
    // Keys one frame apart are a cut: the curve does not reach across one.
    const bool first = i == 0 || k1.f - k0.f <= 1, last = i + 2 >= n || k3.f - k2.f <= 1;
    const float s = float(f - k1.f) / float(std::max(1, k2.f - k1.f));
    const float t0 = float(k0.f), t1 = float(k1.f), t2 = float(k2.f), t3 = float(k3.f);
    auto C = [&](float a, float b, float c, float d) { return cr(a, b, c, d, t0, t1, t2, t3, s, first, last); };
    const vec3 a0 = anchorAt(g, k0), a1 = anchorAt(g, k1), a2 = anchorAt(g, k2), a3 = anchorAt(g, k3);
    tgt = {C(a0.x, a1.x, a2.x, a3.x), C(a0.y, a1.y, a2.y, a3.y), C(a0.z, a1.z, a2.z, a3.z)};
    // (A Nuvlet's facing is held from the segment's first key: the camera does not swing each time it turns its head.)
    yaw = tableYaw + C(k0.yaw, k1.yaw, k2.yaw, k3.yaw) + faceYaw(g, k1, tableYaw);
    pitch = C(k0.pitch, k1.pitch, k2.pitch, k3.pitch);
    dist = keyDist(g, k1.anchor, C(k0.dist, k1.dist, k2.dist, k3.dist));
    fovDeg = C(k0.fov, k1.fov, k2.fov, k3.fov);
    hour = (k1.hour >= 0 && k2.hour >= 0) ? k1.hour + (k2.hour - k1.hour) * s : k1.hour;
    return true;
}

// The frame pipe: raw RGBA frames (bottom row first, as glReadPixels gives them) at 72 a second into ffmpeg.
static FILE* gPipe = nullptr;

static std::string filmPipeArg(const std::string& value) {
#if defined(_WIN32)
    return "\"" + value + "\"";
#else
    std::string quoted = "'";
    for (char ch : value) {
        if (ch == '\'') quoted += "'\\''";
        else quoted += ch;
    }
    return quoted + "'";
#endif
}

bool filmOpen(const std::string& out, int w, int h) {
    const char* vf = std::getenv("SANDBOX_CAPVF");
    std::string filters = vf ? vf : "vflip,tmix=frames=2,fps=24,scale=1920:1080:flags=lanczos";
    std::string cmd = "ffmpeg -y -loglevel error -f rawvideo -pix_fmt rgba -s " + std::to_string(w) + "x" + std::to_string(h)
                    + " -r 72 -i - -vf " + filmPipeArg(filters) + " -c:v libx264 -preset slow -crf 12 "
                      "-pix_fmt yuv420p -color_primaries bt709 -color_trc bt709 -colorspace bt709 " + filmPipeArg(out);
#if defined(_WIN32)
    gPipe = _popen(cmd.c_str(), "wb");
#else
    gPipe = popen(cmd.c_str(), "w");
#if defined(__APPLE__)
    // Losing the encoder should stop capture without terminating the game with SIGPIPE.
    if (gPipe && fcntl(fileno(gPipe), F_SETNOSIGPIPE, 1) == -1) {
        pclose(gPipe);
        gPipe = nullptr;
    }
#endif
#endif
    if (!gPipe) { LOGE("film: can't start ffmpeg"); return false; }
    LOGI("film: capturing to %s (%dx%d, %s)", out.c_str(), w, h, filters.c_str());
    return true;
}

void filmClose() {
    if (!gPipe) return;
#if defined(_WIN32)
    int status = _pclose(gPipe);
#else
    int status = pclose(gPipe);
#endif
    gPipe = nullptr;
    if (status != 0) LOGE("film: ffmpeg capture failed");
    else LOGI("film: capture closed");
}

void filmFrame(const uint8_t* rgba, int w, int h) {
    size_t bytes = size_t(w) * h * 4;
    if (gPipe && std::fwrite(rgba, 1, bytes, gPipe) != bytes) {
        LOGE("film: can't write frame to ffmpeg");
        filmClose();
    }
}

// Who is on the table, and where (the table's frame), for writing a .cam: logged when a capture starts.
void filmLogVisitors(const Game& g) {
    const Pose inv = g.tablePose.inverse();
    for (size_t i = 0; i < g.visitors.list.size(); ++i) {
        const Visitor& v = g.visitors.list[i];
        const vec3 p = inv.transform(g.simToWorld(v.p));
        LOGI("film: v#%zu %s at (%.3f %.3f %.3f), height %.3f", i, speciesDef(v.sp).key.c_str(), p.x, p.y, p.z, speciesDef(v.sp).height);
    }
}

// SANDBOX_FILMCAST="key@x,z[,yaw];...": at the script's frame 1 (after its own set-up) the table holds only these
// residents, at x, z as fractions of the plot; nobody rests in the Lantern House. For close-ups of a few at a time.
// With a yaw (degrees; 0 faces the player's side), that one is pinned there, idling and facing that way, every frame.
struct FilmPin { Species sp; float x, z, yaw; };
static std::vector<FilmPin> gPins;
void filmPin(Game& g) {
    for (const FilmPin& pin : gPins)
        for (Visitor& v : g.visitors.list)
            if (v.sp == pin.sp) {
                v.p.x = pin.x; v.p.z = pin.z;
                v.yaw = pin.yaw; v.faceYaw = pin.yaw;
                v.target = {pin.x, pin.z};
                v.state = Visitor::Idle;
                v.wait = 30.f; v.moving = 0.f;
            }
}
void filmCast(Game& g) {
    const char* spec = std::getenv("SANDBOX_FILMCAST");
    if (!spec) return;
    g.visitors.list.clear();
    g.visitors.resting.clear();
    std::string all = spec;
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(';', at);
        if (end == std::string::npos) end = all.size();
        const std::string one = all.substr(at, end - at);
        at = end + 1;
        char key[64] = {};
        float x = 0.5f, z = 0.5f, yaw = 1e9f;
        if (std::sscanf(one.c_str(), "%63[^@]@%f,%f,%f", key, &x, &z, &yaw) < 1) continue;
        const Species sp = speciesByKey(key);
        if (sp == kNoSpecies) { LOGE("film: no species %s", key); continue; }
        Visitor* v = g.visitors.placeResident(sp, g.sim, {x * g.sim.width(), z * g.sim.depth()}, 0.6f);
        if (yaw < 1e8f) gPins.push_back({sp, x * g.sim.width(), z * g.sim.depth(), yaw * 3.14159265f / 180.f});
        LOGI("film: cast %s at %.2f, %.2f%s", key, x, z, v ? "" : " (could not place)");
    }
}

// SANDBOX_FILMSET="file@x,z[,yawDeg[,heightCm]];...": world models (assets/world/<file>.nuv) stood on the ground at
// x, z as fractions of the plot, for close review; the garden's own props and plants are cleared with a leading "!".
// A file that is not one of the game's world models (a catalog piece, assets/world/catalog.tsv) is loaded for the film.
// The camera anchor m:<n> is the n-th one's foot.
void filmSet(Game& g) {
    const char* spec = std::getenv("SANDBOX_FILMSET");
    if (!spec) return;
    std::string all = spec;
    if (!all.empty() && all[0] == '!') { g.world.props.clear(); g.world.decor.clear(); all.erase(0, 1); }
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(';', at);
        if (end == std::string::npos) end = all.size();
        const std::string one = all.substr(at, end - at);
        at = end + 1;
        char file[64] = {};
        float x = 0.5f, z = 0.5f, yaw = 0.f, cm = 0.f, from = -1.f, to = 1e9f, small = 0.f, part = 0.f;
        int script = 0;
        if (std::sscanf(one.c_str(), "%63[^@]@%f,%f,%f,%f,%d,%f,%f,%f,%f", file, &x, &z, &yaw, &cm, &script, &from, &to, &small, &part) < 1) continue;
        int m = -1;
        for (int i = 0; i < kWorldModels; ++i)
            if (std::string(worldModelFile(i)) == file) m = i;
        if (m < 0) {   // not one of the game's own: a catalog piece on its way in (world/<file>.nuv, SANDBOX_ASSET_DIR first)
            std::vector<uint8_t> bytes;
            CreatureAsset extra;
            if (loadAsset((std::string("world/") + file + ".nuv").c_str(), bytes) && extra.load(bytes)) {
                g.worldAssets.push_back(std::move(extra));
                m = int(g.worldAssets.size()) - 1;
            }
        }
        if (m < 0) { LOGE("film: no world model %s", file); continue; }
        const float h = cm > 0 ? cm / 100.f : worldModelHeight(m) > 0 ? worldModelHeight(m) : 0.10f;
        Game::FilmModel fm{m, x * g.sim.width(), z * g.sim.depth(), yaw * 3.14159265f / 180.f, h};
        if (size_t(m) < g.worldAssets.size() && g.worldAssets[size_t(m)].ok()) {   // its size as it stands: centre height and radius
            const CreatureAsset& a = g.worldAssets[size_t(m)];
            const float sc = h / std::max(a.height, 1e-4f);
            vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            for (const SkinVertex& v : a.verts) {
                if (v.py < a.minY - 0.02f * a.height) continue;   // (what is sunk under the ground does not count)
                lo = {std::min(lo.x, v.px), std::min(lo.y, v.py), std::min(lo.z, v.pz)};
                hi = {std::max(hi.x, v.px), std::max(hi.y, v.py), std::max(hi.z, v.pz)};
            }
            fm.cy = 0.5f * (hi.y - lo.y) * sc;
            fm.r = 0.5f * length(hi - lo) * sc;
        }
        fm.script = script; fm.t0 = g.time; fm.from = from; fm.to = to; fm.life.seed = x * 7.f + z * 13.f;
        if (small > 0.f) fm.life.small = small;
        if (part > 0.f) fm.life.part = part;
        g.filmModels.push_back(fm);
        LOGI("film: set %s at %.2f, %.2f, %.1f cm tall, radius %.1f cm", file, x, z, h * 100.f, fm.r * 100.f);
    }
}

// The models set with a script live through it (file@x,z,yaw,cm,script[,from,to] in SANDBOX_FILMSET; times in seconds
// from when they were set). Script 1 is a plant's whole life in about half a minute, starting at 8 s: it rises from a
// shoot and its leaves open, fruit sets, swells and ripens, a gust shakes it and the fruit falls one by one, a dry
// spell wilts it, and water brings it back. Script 2 is the same with nothing falling (a flower, a fruit that sits
// on the ground). Script 3 is a plant full grown in a breeze, in flower and in fruit. An eighth value sets how big the
// shoot is as a share of full grown, a ninth the size of its fruit and flower heads beside the rest of it. Script 0 with from/to is a still model that is only there for a while (the
// seed and the sprout before the plant).
void filmLife(Game& g) {
    auto ramp = [](float t, float a, float b) { return smoothstep(a, b, t); };
    auto ring = [](float t, float at, float amp) { const float u = t - at; return u < 0.f ? 0.f : amp * std::exp(-5.f * u) * std::sin(17.f * u); };
    for (Game::FilmModel& fm : g.filmModels) {
        const float T = g.time - fm.t0;
        // there between from and to, popping in and shrinking out
        const float in = fm.from < 0.f ? 1.f : saturate((T - fm.from) / 0.35f), out = saturate((fm.to - T) / 0.25f);
        const float u = in - 1.f;
        fm.vis = (fm.from < 0.f ? 1.f : 1.f + 2.70158f * u * u * u + 1.70158f * u * u) * out;
        if (fm.script < 1) continue;
        PlantLife& L = fm.life;
        if (fm.script == 3) { L.time = g.time; L.grow = L.bloom = L.fruit = L.ripe = 1.f; continue; }   // full grown, in a breeze
        const float S = 8.f, t = T - S;
        L.time = g.time;
        L.grow = ramp(t, 0.6f, 9.f);
        L.bloom = ramp(t, 9.5f, 12.5f);                                   // (it flowers first, then the fruit sets)
        L.fruit = ramp(t, 11.5f, 14.5f) * (fm.script == 1 ? 1.f - ramp(t, 29.5f, 31.f) : 1.f);
        L.ripe = ramp(t, 14.f, 17.f);
        L.wind = 1.f + 1.8f * ramp(t, 17.5f, 18.6f) * (1.f - ramp(t, 20.5f, 22.5f));
        L.wilt = ramp(t, 23.5f, 27.5f) * (1.f - ramp(t, 29.5f, 32.f));
        L.pop = ring(t, 0.5f, 0.30f) + ring(t, 9.0f, 0.10f) + ring(t, 29.5f, 0.12f);
        for (int k = 0; k < kPlantFruit && fm.script == 1; ++k) {   // (script 2: nothing falls)
            const float let = 19.3f + 0.9f * float(k);
            L.fall[k] = t >= let ? t - let : -1.f;
            L.pop += ring(t, let, -0.05f);   // the branch springs back as each one lets go
        }
    }
}

// SANDBOX_FILMSAY="frame:key,frame:key": Kuro says that line at that script frame (as the director would), and
// SANDBOX_FILMHUSH=frame: he stops there.
void filmSay(Game& g, int f) {
    if (const char* h = std::getenv("SANDBOX_FILMHUSH"); h && f == std::atoi(h)) g.kuroDismiss(false);
    const char* spec = std::getenv("SANDBOX_FILMSAY");
    if (!spec) return;
    std::string all = spec;
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(',', at);
        if (end == std::string::npos) end = all.size();
        const std::string one = all.substr(at, end - at);
        at = end + 1;
        const size_t c = one.find(':');
        if (c == std::string::npos) continue;
        if (std::atoi(one.substr(0, c).c_str()) == f) {
            g.kuroSpeak(one.substr(c + 1).c_str(), 20, 20.f, kNoSpecies, true);
            LOGI("film: Kuro says %s at %d", one.substr(c + 1).c_str(), f);
        }
    }
}
