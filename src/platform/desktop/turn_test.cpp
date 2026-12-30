// "--script turn": the turning test (roadmap track 3, R5). The garden is turned by every way a
// player has, while sand pours, water jets and animals walk, and the log says whether each check
// held: no sand or water lost off the plot, nothing jumping, the animals staying on the plot, the
// bench staying put, a tool left on the sand going round with it, the seed aim staying under the
// hand, and the turn settling into a notch and being saved. Stills before, during and after.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"

namespace {
constexpr float kDeg = 180.f / kPi;

struct Check {
    const char* name;
    bool ok = true;
    char note[200] = "";
};

struct TurnTest {
    // Sand: what is on the plot (ground plus sand carried in water) plus grains in the air plus what was lost.
    double sandAt340 = 0, lostSand0 = 0, lostWater0 = 0;
    float turn0 = 0, gripTurn0 = 0, gripPhi0 = 0, gripR = 0, gripY = 0;
    float maxGripErr = 0, maxStep = 0, maxCritterStep = 0, maxCritterStepTurning = 0;
    float maxBenchSide = 0, maxBenchBack = 0, maxBenchYaw = 0, maxAimOff = 0, minGlowHeld = 1;
    float rimGlowHover = 0;
    int critterOff = 0, aimFrames = 0;
    vec3 rake0;
    Pose dock0;
    float prevTurn = 0;
    std::vector<vec3> prevAirP, prevAirV;   // grains and drops in the air last frame, in the room
    std::vector<float> prevAirDrag;
    double airErr = 0;
    int airN = 0;
    float airErrMax = 0;
    std::vector<vec3> prevCritter;
    float liftHeld = 0, tiltHeld = 0, liftTurn0 = 0, liftTurnHeld = 0, liftAfter = 1;
    int lifts0 = 0, lifts = 0;
    float afterGrip = 0, afterStick = 0, afterArrow = 0, afterSeed = 0;
    int ticksAtGrip = 0;
};
TurnTest T;

double sandOnPlot(const Game& g) {
    const SandSim& s = g.sim;
    double sum = 0;
    for (int j = 0; j < s.nz; ++j)
        for (int i = 0; i < s.nx; ++i) {
            int c = s.idx(i, j);
            sum += double(s.h[c]) + double(s.s[c]);
        }
    return sum * double(s.dx) * double(s.dx);
}
double sandInAir(const Game& g) {
    double v = 0;
    for (const Particle& q : g.particles.list) if (q.kind == PKind::Sand) v += q.vol;
    return v;
}
float yawOfQ(const quat& q) {
    vec3 f = q.rotate({0, 0, -1});
    return std::atan2(-f.x, -f.z);
}
bool settledAtNotch(const Game& g) {
    return std::fabs(std::remainder(g.turn, Game::kNotch)) < 1e-3f && g.turnVel == 0.f;
}
}  // namespace

extern const int kTurnTestFrames = 1140;

// Where the camera looks, frame f after the build. Returns false to leave it alone.
bool turnTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const float viewK = Game::kW / 0.72f;
    tgt = g.tablePose.p + vec3(0, 0.02f, -0.03f);
    yaw = 0; pitch = -0.66f; dist = 0.78f * viewK;
    if (f == 301) {   // close on the hand holding the rim, and the rim's light
        const float r = T.gripR;
        tgt = g.tablePose.transform({r * std::sin(T.gripPhi0 + 0.6f), T.gripY, r * std::cos(T.gripPhi0 + 0.6f)});
        yaw = 0.9f; pitch = -0.55f; dist = 0.30f;
    }
    if (f == 640) {   // the bench and its two arrows
        tgt = g.dock().transform(vec3(0, 0.06f, 0.05f));
        yaw = 0; pitch = -0.62f; dist = 0.36f;
    }
    return true;
}

// Drives the hands and runs the checks. `shot` names a still to save this frame.
void turnTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& outDir) {
    in.hands[0] = in.hands[1] = HandInput{};
    {
        // The player sits still at the near edge whatever camera a still is taken from (the bench follows the head).
        const float viewK = Game::kW / 0.72f, pitch = -0.66f;
        vec3 fwd = {0, std::sin(pitch), -std::cos(pitch)};
        in.head = {g.tablePose.p + vec3(0, 0.02f, -0.03f) - fwd * (0.78f * viewK), lookRotation(fwd)};
    }
    SandSim& sim = g.sim;
    const float W = sim.width(), D = sim.depth();
    HandInput& L = in.hands[0];
    HandInput& R = in.hands[1];
    auto ctl = [](HandInput& h, vec3 p, quat q) { h.valid = h.aimValid = true; h.grip = h.aim = {p, q}; };

    if (f == 0) {
        g.weatherForce = 0;            // clear: no rain adding water or drops
        g.timeOfDay = 13.f;
        g.creatures.nextArrivalIn = 1e9f;   // no Scuttlebugs digging burrows (the sand count has to hold still)
        g.visitors.noLeaving = true;
        g.savePath = outDir + "/turn_test";   // to see the turn saved (the garden itself is not saved by this script)
        const float spots[3][4] = {{0.30f, 0.30f, 0.62f, 0.40f}, {0.70f, 0.70f, 0.40f, 0.62f}, {0.55f, 0.25f, 0.30f, 0.70f}};
        for (auto& sp : spots) {
            g.visitors.spawnNow(speciesByKey("snail"), sim);
            if (g.visitors.list.empty()) break;
            Visitor& v = g.visitors.list.back();
            v.p = {sp[0] * W, 0, sp[1] * D};
            v.p.y = sim.sandAt(v.p.x, v.p.z);
            v.target = {sp[2] * W, sp[3] * D};
            v.state = Visitor::Wander; v.t = 0; v.wait = 999;
        }
        // The rake, left lying on the sand.
        Tool& rake = g.tools[3];
        rake.heldBy = -1;
        rake.homeT = 1e6f;
        rake.pose = {g.simToWorld({0.20f * W, sim.sandAt(0.20f * W, 0.42f * D) + 0.02f, 0.42f * D}), g.boxPose.q * quat::axisAngle({0, 1, 0}, 0.5f)};
        LOGI("turn test: %zu visitors walking, rake on the sand, plot %.0f x %.0f cm", g.visitors.list.size(), W * 100, D * 100);
    }
    if (f == 200) shot = "1_before";

    // The sack, tipped over the plot (right hand), f 160..360. The pour stops at 340.
    if (f >= 160 && f < 360) {
        const vec3 at = g.tablePose.transform({-0.08f, 0.17f, -0.02f});
        ctl(R, at, g.tablePose.q * quat::axisAngle({1, 0, 0}, f < 340 ? -1.9f : 0.f));   // a controller holds it tipped 1.25 rad already
        R.grab = 1;
        if (f == 160) { g.tools[7].heldBy = 1; g.tools[7].holdBlend = 1; g.tools[7].pose = R.grip; g.tools[7].species = 0; }
    }
    // A jet of water from a fixed nozzle in the room, f 230..360.
    if (f >= 230 && f < 360) {
        const vec3 nozzle = g.tablePose.transform({0.10f, 0.16f, -0.05f});
        for (int k = 0; k < 6; ++k) {
            Particle q;
            float a = k * 1.047f + f * 0.37f;
            q.p = g.worldToSim(nozzle + vec3(0.002f * std::cos(a), 0, 0.002f * std::sin(a)));
            vec3 vw = g.tablePose.q.rotate(vec3(0.20f + 0.02f * std::cos(a), -0.15f, 0.08f + 0.02f * std::sin(a)));
            q.v = g.boxPose.q.conj().rotate(vw);
            q.vol = 3e-7f; q.moist = 1; q.size = 0.0022f; q.life = 3.f;
            q.kind = PKind::Water;
            g.particles.spawn(q);
        }
    }

    // The rim, taken in the left hand (a controller) and dragged round like a turntable, f 205..390.
    if (f == 204) {
        const vec3 l0 = {Game::kW * 0.5f + 0.012f, g.rimTop() + 0.012f, 0.06f};
        const vec3 lt = g.tablePose.inverseTransform(g.boxPose.transform(l0));
        T.gripR = std::sqrt(lt.x * lt.x + lt.z * lt.z);
        T.gripPhi0 = std::atan2(lt.x, lt.z);
        T.gripY = lt.y;
        T.turn0 = g.turn;
        T.lostSand0 = g.particles.lostSand;
        T.lostWater0 = g.particles.lostWater;
        T.dock0 = g.dock();
        T.rake0 = g.worldToSim(g.tools[3].pose.p);
        T.prevTurn = g.turn;
    }
    const float kDrag = 75.f / kDeg;
    auto dragAngle = [&](int ff) { float u = std::fmin(std::fmax((ff - 220) / 160.f, 0.f), 1.f); return kDrag * u * u; };
    if (f >= 205 && f < 390) {
        float phi = T.gripPhi0 + dragAngle(f);
        vec3 p = g.tablePose.transform({T.gripR * std::sin(phi), T.gripY + (f < 220 ? 0.02f : 0.f), T.gripR * std::cos(phi)});
        ctl(L, p, g.tablePose.q);
        L.grab = (f >= 220 && f < 380) ? 1.f : 0.f;
        if (f == 219) T.rimGlowHover = g.rimGlow;
        if (f == 221) {
            T.gripTurn0 = g.turn;
            T.ticksAtGrip = g.turnTicks;
            if (g.rimGrip != 0) LOGI("turn test: the left hand did NOT take hold of the rim (FAILED)");
        }
        if (f > 221 && f < 380 && g.rimGrip == 0) {
            T.maxGripErr = std::fmax(T.maxGripErr, std::fabs(g.turn - (T.gripTurn0 + dragAngle(f) - dragAngle(221))));
            T.minGlowHeld = std::fmin(T.minGlowHeld, f > 240 ? g.rimGlow : 1.f);
        }
    }
    if (f == 300) shot = "2_during";
    if (f == 301) shot = "3_rim";
    if (f == 545) {
        T.afterGrip = g.turn;
        LOGI("turn test: rim grip: dragged %.0f deg, let go moving, settled at %.1f deg (%s), notch ticks %d, glow hovering %.2f / held >= %.2f",
             kDrag * kDeg, (g.turn - T.turn0) * kDeg, settledAtNotch(g) ? "in a notch" : "NOT in a notch", g.turnTicks - T.ticksAtGrip, T.rimGlowHover, T.minGlowHeld);
        shot = "4_after";
    }
    // The thumbstick, pushed right (left controller), f 560..566.
    if (f >= 555 && f < 600) {
        ctl(L, g.tablePose.transform({-0.25f, 0.20f, 0.40f}), g.tablePose.q);
        if (f >= 560 && f < 566) L.stick = {1.f, 0.f};
    }
    if (f == 640) { T.afterStick = g.turn; shot = "5_bench"; }
    // (2026-11-28: the rim's turn arrows are gone) The thumbstick again, pushed left, f 650..656.
    if (f >= 650 && f < 680) {
        ctl(L, g.tablePose.transform({-0.25f, 0.20f, 0.40f}), g.tablePose.q);
        if (f < 656) L.stick = {-1.f, 0.f};
    }
    if (f == 740) T.afterArrow = g.turn;
    // A seed held over the ground while the garden steps round under it, f 760..900.
    if (f >= 760 && f < 900) {
        const vec3 at = g.tablePose.transform({0.07f, 0.035f + sim.sandAt(W * 0.5f, D * 0.5f), 0.05f});
        ctl(R, at, g.tablePose.q);
        R.use = f < 880 ? 1.f : 0.f;
        if (f == 760) g.pinchSeed[1] = 1;
        if (f == 780) g.turnBy(1);
        if (f > 760 && f < 878 && g.seedAim[1].valid) {
            vec3 aw = g.simToWorld(g.seedAim[1].p);
            T.maxAimOff = std::fmax(T.maxAimOff, std::hypot(aw.x - at.x, aw.z - at.z));
            ++T.aimFrames;
        }
    }
    if (f == 900) T.afterSeed = g.turn;
    if (f == 902 || f == 930 || f == 958) g.turnBy(-1);   // back to straight, a notch at a time, for the lift below
    // Both hands on the near rim (2026-11-18): lifted 8 cm, the garden rises and tips toward the player; let go, it
    // settles back. f 1000..1090 (after the turning checks' last frame).
    if (f >= 1010 && f < 1095) {
        const float up = clampf((float(f) - 1030.f) / 30.f, 0.f, 1.f) * 0.08f;
        for (int h = 0; h < 2; ++h) {
            const vec3 b = {(h ? 1.f : -1.f) * 0.22f, g.rimTop() + 0.012f, Game::kD * 0.5f + 0.012f};
            vec3 lt = quat::axisAngle({0, 1, 0}, g.turn).rotate({b.x, 0, b.z});
            lt.y = b.y + up;
            const vec3 w = g.tablePose.transform(lt);
            ctl(h ? R : L, w, g.tablePose.q);
            (h ? R : L).grab = (f >= (h ? 1024 : 1020) && f < 1072) ? 1.f : 0.f;
        }
        if (f == 1010) {   // what the earlier parts left in the hands and about the basket, cleared
            g.handSeed[0] = g.handSeed[1] = -1;
            for (int k = 0; k < Game::kTools; ++k) { g.toolRecent[k] = 0; if (k != 3) g.tools[k].homeT = 0; }
        }
        if (f == 1010) { T.liftTurn0 = g.turn; T.lifts0 = g.lifts; }
        if (f == 1068) { T.liftHeld = g.lift; T.tiltHeld = g.tilt; T.liftTurnHeld = g.turn; T.lifts = g.lifts - T.lifts0; shot = "7_lifted"; }
    }
    if (f == 1115) T.liftAfter = g.lift;

    // Every frame: nothing jumps, the animals stay on the plot, the bench stays where it is.
    if (f > 204) {
        const float step = std::fabs(g.turn - T.prevTurn);
        T.maxStep = std::fmax(T.maxStep, step);
        const bool turning = step > 1e-5f;
        T.prevTurn = g.turn;
        if (g.visitors.list.size() != T.prevCritter.size()) T.prevCritter.clear();
        for (size_t k = 0; k < g.visitors.list.size(); ++k) {
            const Visitor& v = g.visitors.list[k];
            if (v.p.x < 0 || v.p.z < 0 || v.p.x > W || v.p.z > D) ++T.critterOff;
            if (k < T.prevCritter.size()) {
                float d = std::hypot(v.p.x - T.prevCritter[k].x, v.p.z - T.prevCritter[k].z);
                T.maxCritterStep = std::fmax(T.maxCritterStep, d);
                if (turning) T.maxCritterStepTurning = std::fmax(T.maxCritterStepTurning, d);
            }
        }
        T.prevCritter.clear();
        for (const Visitor& v : g.visitors.list) T.prevCritter.push_back(v.p);
        // Grains and drops in the air, seen from the room, must keep their course while the garden turns under
        // them: each is found again next frame where its own flight takes it.
        std::vector<vec3> airP, airV;
        std::vector<float> airDrag;
        for (const Particle& q : g.particles.list)
            if (q.kind == PKind::Sand || q.kind == PKind::Water) {
                airP.push_back(g.simToWorld(q.p)); airV.push_back(g.boxPose.q.rotate(q.v)); airDrag.push_back(q.kind == PKind::Water ? 0.35f : 0.05f);
            }
        if (turning) {
            const float dt = 1.f / 72;
            for (size_t a = 0; a < T.prevAirP.size(); ++a) {
                // The same steps Particles::update takes (gravity, drag, move; in substeps of 5 mm at most).
                vec3 pred = T.prevAirP[a], v = T.prevAirV[a];
                int n = std::min(8, 1 + int(length(v) * dt / 0.005f));
                float sdt = dt / n;
                for (int k = 0; k < n; ++k) { v.y -= 9.81f * sdt; v *= (1.f - T.prevAirDrag[a] * sdt); pred += v * sdt; }
                float best = 1e9f;
                for (const vec3& p : airP) best = std::fmin(best, length(p - pred));
                if (best < 0.006f) { T.airErr += best; ++T.airN; T.airErrMax = std::fmax(T.airErrMax, best); }
            }
        }
        T.prevAirP = airP;
        T.prevAirV = airV;
        T.prevAirDrag = airDrag;
        const Pose d = g.dock();
        const vec3 dl = T.dock0.inverseTransform(d.p);
        T.maxBenchSide = std::fmax(T.maxBenchSide, std::fabs(dl.x));
        T.maxBenchBack = std::fmax(T.maxBenchBack, dl.z);
        T.maxBenchYaw = std::fmax(T.maxBenchYaw, std::fabs(std::remainder(yawOfQ(d.q) - yawOfQ(T.dock0.q), 2 * kPi)));
    }
    if (f == 341) T.sandAt340 = sandOnPlot(g) + sandInAir(g) + g.particles.lostSand;
    if (f == 990) shot = "6_end";

    if (f == kTurnTestFrames - 2) {
        Check c[12] = {{"sand kept (on the plot + in the air + lost, from the end of the pour)"}, {"no sand lost off the plot while turning"},
                       {"no water lost off the plot while turning"}, {"the garden followed the hand on the rim"},
                       {"each way settled in a notch: grip +90, stick +45, stick back -45, seed +45"}, {"no jump in the turn (per frame)"},
                       {"animals stayed on the plot"}, {"animals did not jump in the garden's frame"},
                       {"grains and drops in the air kept their course in the room"}, {"the bench stayed put"},
                       {"the rake on the sand went round with it"}, {"the seed aim stayed under the hand"}};
        double sandEnd = sandOnPlot(g) + sandInAir(g) + g.particles.lostSand;
        double rel = std::fabs(sandEnd - T.sandAt340) / std::fmax(T.sandAt340, 1e-9);
        c[0].ok = rel < 0.002;
        std::snprintf(c[0].note, sizeof(c[0].note), "%.3f -> %.3f litres (%.3f%%)", T.sandAt340 * 1e3, sandEnd * 1e3, rel * 100);
        double ls = g.particles.lostSand - T.lostSand0, lw = g.particles.lostWater - T.lostWater0;
        c[1].ok = ls < 1e-9; std::snprintf(c[1].note, sizeof(c[1].note), "%.2f ml lost", ls * 1e6);
        c[2].ok = lw < 1e-9; std::snprintf(c[2].note, sizeof(c[2].note), "%.2f ml lost", lw * 1e6);
        c[3].ok = T.maxGripErr < 6.f / kDeg; std::snprintf(c[3].note, sizeof(c[3].note), "within %.1f deg of the hand", T.maxGripErr * kDeg);
        auto near = [](float a, float b) { return std::fabs(a - b) < 0.2f / kDeg; };
        float dg = T.afterGrip - T.turn0, ds = T.afterStick - T.afterGrip, da = T.afterArrow - T.afterStick, dd = T.afterSeed - T.afterArrow;
        c[4].ok = near(dg, kPi / 2) && near(ds, kPi / 4) && near(da, -kPi / 4) && near(dd, kPi / 4) && settledAtNotch(g);
        std::snprintf(c[4].note, sizeof(c[4].note), "%+.1f, %+.1f, %+.1f, %+.1f deg; ends at %.1f deg, %d ticks", dg * kDeg, ds * kDeg, da * kDeg, dd * kDeg,
                      std::remainder(g.turn, 2 * kPi) * kDeg, g.turnTicks);
        c[5].ok = T.maxStep < 4.f / kDeg; std::snprintf(c[5].note, sizeof(c[5].note), "largest step %.2f deg in a frame", T.maxStep * kDeg);
        c[6].ok = T.critterOff == 0; std::snprintf(c[6].note, sizeof(c[6].note), "%d frames off it, %zu animals", T.critterOff, g.visitors.list.size());
        c[7].ok = T.maxCritterStepTurning < 0.006f;
        std::snprintf(c[7].note, sizeof(c[7].note), "largest step %.1f mm while turning (%.1f mm overall)", T.maxCritterStepTurning * 1e3, T.maxCritterStep * 1e3);
        const double airMean = T.airErr / std::max(T.airN, 1);
        c[8].ok = T.airN > 200 && airMean < 0.0005;
        std::snprintf(c[8].note, sizeof(c[8].note), "%d grain-frames while turning: %.2f mm off their own flight on average (worst %.2f mm)", T.airN, airMean * 1e3,
                      T.airErrMax * 1e3);
        c[9].ok = T.maxBenchSide < 0.002f && T.maxBenchYaw < 0.002f;
        std::snprintf(c[9].note, sizeof(c[9].note), "sideways %.1f mm, turned %.2f deg; drew back at most %.0f mm as a corner came round", T.maxBenchSide * 1e3,
                      T.maxBenchYaw * kDeg, T.maxBenchBack * 1e3);
        vec3 rk = g.worldToSim(g.tools[3].pose.p);
        float rd = std::hypot(rk.x - T.rake0.x, rk.z - T.rake0.z);
        c[10].ok = rd < 0.006f; std::snprintf(c[10].note, sizeof(c[10].note), "moved %.1f mm on the sand", rd * 1e3);
        c[11].ok = T.aimFrames > 60 && T.maxAimOff < 0.022f;
        std::snprintf(c[11].note, sizeof(c[11].note), "at most %.1f mm from under it over %d frames", T.maxAimOff * 1e3, T.aimFrames);
        int fails = 0;
        for (const Check& k : c) {
            LOGI("turn test: %-4s %s: %s", k.ok ? "ok" : "FAIL", k.name, k.note);
            fails += !k.ok;
        }
        // The settled turn was saved beside the garden.
        float saved = -99;
        if (FILE* fp = std::fopen((g.savePath + ".turn").c_str(), "rb")) {
            if (std::fscanf(fp, "%f", &saved) != 1) saved = -99;
            std::fclose(fp);
        }
        bool savedOk = std::fabs(saved - std::remainder(g.turn, 2 * kPi)) < 1e-3f;
        LOGI("turn test: %-4s the settled turn was saved: %.1f deg", savedOk ? "ok" : "FAIL", saved * kDeg);
        fails += !savedOk;
        const bool liftOk = T.lifts == 1 && T.liftHeld > 0.06f && T.tiltHeld > 0.12f && std::fabs(T.liftTurnHeld - T.liftTurn0) < 1.f / kDeg;
        LOGI("turn test: %-4s both hands on the rim raise and tip it toward the player without turning it: lifted %.0f mm, tipped %.0f deg, turned %.1f deg",
             liftOk ? "ok" : "FAIL", T.liftHeld * 1000.f, T.tiltHeld * kDeg, (T.liftTurnHeld - T.liftTurn0) * kDeg);
        fails += !liftOk;
        const bool backOk = T.liftAfter < 0.002f;
        LOGI("turn test: %-4s let go, it settles back down: %.1f mm up after 0.5 s", backOk ? "ok" : "FAIL", T.liftAfter * 1000.f);
        fails += !backOk;
        std::remove((g.savePath + ".turn").c_str());
        std::remove((g.savePath + ".size").c_str());
        LOGI("turn test: %s (%d failed)", fails ? "FAILED" : "all passed", fails);
    }
}
