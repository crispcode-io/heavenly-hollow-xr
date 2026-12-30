// "welcome": the welcome rules (docs/PLAYER_PATH_PLAN.md step 8). Run with short times (the rules, not the tuning):
// a want must hold before its wisp is invited, one guest at a time, a gap between arrivals, and a guest settles only
// after it has eaten.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/game.h"

namespace {
constexpr int kHz = 72;
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    ok ? ++gOk : ++gFailed;
    LOGI("welcome test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
}
bool at(int f, double sec) { return f == int(sec * kHz); }
int gArr0 = 0, gMaxGuests = 0, gArrivalsA = 0;
float gFirstArrival = -1;
bool gAte = false;
}  // namespace

extern const int kWelcomeTestFrames = 205 * kHz;

void welcomeTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    (void)f;
    tgt = g.tablePose.transform({0, 0.05f, 0});
    yaw = 0; pitch = -0.6f; dist = 0.95f;
}

void welcomeTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    in.hands[0] = in.hands[1] = HandInput{};
    Visitors& V = g.visitors;
    if (f == 0) {
        g.weatherForce = 0;
        g.timeOfDay = 11.f;
        g.daySpeed = 0;
        g.creatures.nextArrivalIn = 1e9f;
        V.list.clear();
        V.resting.clear();
        V.onlyRing = 1;
        V.noLeaving = true;
        V.lureHold = 12.f; V.arrivalGap = 30.f; V.bloomAfter = 10.f; V.settleAfter = 15.f; V.fastStart = false;
        V.nextArrival = 0;
        gArr0 = V.arrivals;
        LOGI("welcome test: rules at test scale: want held %.0f s, gap %.0f s, bloom %.0f s, settle %.0f s", V.lureHold, V.arrivalGap, V.bloomAfter,
             V.settleAfter);
    }
    // Part A (0-100 s): the garden as it is, Ring I open. Guests never eat here, so one stays a guest.
    if (f < 100 * kHz) {
        int guests = 0;
        for (const Visitor& v : V.list) guests += !v.resident && v.state != Visitor::Leaving ? 1 : 0;
        gMaxGuests = std::max(gMaxGuests, guests);
        if (gFirstArrival < 0 && V.arrivals > gArr0) gFirstArrival = float(f) / kHz;
    }
    if (at(f, 30.0)) shot = "1_first_guest";
    if (at(f, 99.0)) {
        gArrivalsA = V.arrivals - gArr0;
        check(gFirstArrival >= 12.f, "no wisp before its want has held a while", gFirstArrival < 0 ? "none came" : std::to_string(gFirstArrival) + " s");
        check(gArrivalsA == 1 && gMaxGuests == 1, "one guest at a time: an unsettled guest keeps the next away",
              std::to_string(gArrivalsA) + " arrivals, at most " + std::to_string(gMaxGuests) + " guests at once");
        bool settled = false;
        for (const Visitor& v : V.list) settled |= v.resident;
        check(!settled, "no guest settled without eating");
    }
    // Part B (100 s on): Pottle, bloomed, its shade there (the garden's umbrella): it settles only after eating.
    if (at(f, 100.0)) {
        V.list.clear();
        V.spawnNow(speciesByKey("snail"), g.sim);
        if (!V.list.empty()) { V.list.back().content = 1e3f; }
    }
    Visitor* pottle = nullptr;
    for (Visitor& v : V.list) if (v.sp == speciesByKey("snail")) pottle = &v;
    if (at(f, 150.0)) {
        check(pottle && pottle->spirit < 0.01f && !pottle->resident && !pottle->fed, "Pottle bloomed, has its shade, has not eaten: still a guest",
              pottle ? "settle " + std::to_string(pottle->settle) : "no Pottle");
        if (pottle) {
            const float x = std::min(pottle->p.x + 0.06f, g.sim.width() - 0.02f), z = pottle->p.z;
            g.world.addProp(g.sim, Prop::Cucumber, x, z);
        }
        shot = "2_slice_down";
    }
    if (pottle && pottle->fed && !gAte) { gAte = true; LOGI("welcome test: Pottle ate at %.1f s", float(f) / kHz); }
    if (at(f, 185.0)) {   // Pottle is slow, and may go round something on the way
        int slices = 0;
        for (const Prop& p : g.world.props) slices += p.kind == Prop::Cucumber ? 1 : 0;
        check(gAte && slices == 0, "it walks to the slice and eats it, and the slice is gone", std::to_string(slices) + " slices left");
    }
    if (at(f, 200.0)) {
        check(pottle && pottle->resident, "fed, with its home there, it settles");
        shot = "3_settled";
    }
    if (f == kWelcomeTestFrames - 2) LOGI("welcome test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
