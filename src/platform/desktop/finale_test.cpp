// "finale": Lantern Night (docs/PLAYER_PATH_PLAN.md step 7). A garden with 60 lanterns, a resident from every ring and
// a settled legend, a little before dusk: at dusk every lantern rises and the credits come, once; the garden plays on.
#include <cstdio>
#include <string>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {
constexpr int kHz = 72;
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    ok ? ++gOk : ++gFailed;
    LOGI("finale test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
}
bool at(int f, double sec) { return f == int(sec * kHz); }
int gBanners = 0;
std::string gLastBanner;
}  // namespace

extern const int kFinaleTestFrames = 62 * kHz;

void finaleTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    tgt = g.tablePose.transform({0, 0.10f, 0});
    yaw = 0; pitch = -0.32f; dist = 1.05f;
    if (f > 33 * kHz && f < 38 * kHz) { tgt = g.guidePose.p; pitch = -0.2f; dist = 0.45f; }
}

void finaleTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& outDir) {
    in.hands[0] = in.hands[1] = HandInput{};
    if (f == 0) {
        g.savePath = outDir + "/finale_test";
        g.lanternNightDone = false;
        g.weatherForce = 0;
        g.creatures.nextArrivalIn = 1e9f;
        g.visitors.noLeaving = true;
        g.visitors.onlyRing = 9;
        // A resident of each ring, a legend, then the table filled to its 24 and the rest asleep in the Lantern House.
        int perRing[7] = {};
        int placed = 0;
        for (int pass = 0; pass < 2 && placed < 24; ++pass)
            for (int s = 0; s < speciesCount() && placed < 24; ++s) {
                const SpeciesDef& d = speciesDef(Species(s));
                if (!d.model || d.ring < 1 || d.ring > 6) continue;
                if (pass == 0 && perRing[d.ring] > 0) continue;
                bool here = false;
                for (const Visitor& v : g.visitors.list) here = here || v.sp == Species(s);
                if (here) continue;
                const float x = Game::kW * (0.12f + 0.76f * float(placed % 6) / 5.f), z = Game::kD * (0.15f + 0.70f * float(placed / 6) / 3.f);
                if (g.visitors.placeResident(Species(s), g.sim, {x, z}, 0.4f)) { ++perRing[d.ring]; ++placed; }
            }
        for (int s = 0, n = 0; s < speciesCount() && placed + n < 60; ++s) {
            bool here = false;
            for (const Visitor& v : g.visitors.list) here = here || v.sp == Species(s);
            if (here || speciesDef(Species(s)).ring > 5) continue;
            Visitor v;
            v.sp = Species(s);
            v.resident = true;
            v.spirit = 0;
            g.visitors.resting.push_back(v);
            ++n;
        }
        g.timeOfDay = 18.25f;   // before dusk (18.5); the script moves it on at 6 s
        LOGI("finale test: %zu residents on the table, %zu resting; rings %d %d %d %d %d, legends %d", g.visitors.list.size(), g.visitors.resting.size(),
             perRing[1], perRing[2], perRing[3], perRing[4], perRing[5], perRing[6]);
    }
    if (const Director::Banner* b = g.director.banner(); b && b->text != gLastBanner) { gLastBanner = b->text; ++gBanners; }
    if (at(f, 2.0)) {
        std::string why;
        const bool ready = g.lanternNightReady(&why);
        check(ready && g.finaleT < 0, "everything is there, and it waits for dusk", why);
        shot = "1_before";
    }
    if (at(f, 9.0)) {
        check(g.finaleT >= 0 && g.lanternNightDone, "at dusk Lantern Night begins", "t " + std::to_string(g.finaleT) + ", " + std::to_string(g.timeOfDay) + " h");
        check(gLastBanner.find(tr("banner.lanternnight")) == 0 || gLastBanner == tr("banner.lanternnight"), "its banner says so", gLastBanner);
        std::string kit;
        if (FILE* fp = std::fopen((g.savePath + ".kit").c_str(), "rb")) { char buf[512] = {}; std::fread(buf, 1, sizeof(buf) - 1, fp); kit = buf; std::fclose(fp); }
        check(kit.find("lanternnight 1") != std::string::npos, "it is recorded beside the garden at once (it happens once)");
    }
    if (at(f, 6.0)) g.timeOfDay = 18.55f;   // (the script's clock stands still) dusk
    if (at(f, 16.0)) shot = "2_rim_lights";
    if (at(f, 26.0)) shot = "3_lanterns_rise";
    if (at(f, 36.0)) shot = "4_credits";
    if (at(f, 59.0)) {
        check(g.finaleT < 0 && g.phase == Phase::Playing, "it ends and the garden plays on");
    }
    // Dusk again: it does not come twice.
    if (at(f, 50.0)) g.timeOfDay = 18.4f;
    if (at(f, 60.5)) check(g.finaleT < 0, "the next dusk is an ordinary dusk");
    if (f == kFinaleTestFrames - 2) {
        std::remove((g.savePath + ".kit").c_str());
        LOGI("finale test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
    }
}
