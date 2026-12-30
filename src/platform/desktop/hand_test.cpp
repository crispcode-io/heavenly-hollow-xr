// "--script handtest": bare hands under bad tracking (game/hand_filter.h). Headless: no window.
//
// One scripted right hand digs furrows with its fingers, scoops a handful of sand and carries it
// before pouring it out, closes its fist on the scoop and digs with it (in a loose fist), drags the
// rake lightly pinched between finger and thumb, carries a Scuttlebug and a resident Nuvlet on its
// relaxed open palm and sets them down, then takes the scoop again just before the tracker loses it
// for a whole second. The loose fist, the light pinch and the relaxed palm each sit just on the safe
// side of the threshold that would let go, as real hands do.
//
// The game is given that hand with the tracker's faults put in: short drop-outs (10-400 ms; half of
// them leave a stale "controller" grip pose behind, as a hand-interaction profile can) and joint
// tremble (1.5 mm at the knuckles, 2.5 mm at the fingertips, 1 mm of the whole hand, plus a slow
// 1 mm wander). It is run with the filters off (bare hands as they were) and on, and with each filter on
// alone, over a few noise seeds. The log compares what was let go that should not have been, how
// often each gesture changed its mind, how far the hand jumped, and how much tremble and lag the
// filters leave. The joint radii are PICO's (15 mm everywhere) on even seeds, Galaxy XR's (10 mm)
// on odd ones.
//   SANDBOX_SEEDS=n       noise seeds (default 3)
//   SANDBOX_QUICK=1       only the runs with the filters on (for trying settings)
//   SANDBOX_HANDTUNE=...  other One Euro settings: "rootMin,rootBeta,rotMin,rotBeta,fingerMin,fingerBeta,dCut"
//   SANDBOX_STILLONLY=1   only the smoothing check on a still hand
//   SANDBOX_JUMPS=1       log each frame where a still hand's fingertip jumps more than 4 mm
//   SANDBOX_CALIB=1       print the gesture values of the scripted hand shapes (for writing new keys)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include "core/jobs.h"
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/species.h"

namespace {
constexpr float kDt = 1.f / 90;   // both headsets run at 90 Hz

// ---- the script ----
enum Where { Sand, ScoopHandle, RakeHandle, OverPlot };
struct Key {
    float t;          // seconds
    Where where;      // Sand: (x, z) as fractions of the plot
    int joint;        // the joint put on the target
    float x, z, y;    // target, and height above it (m)
    float pitch, roll;
    float curl[5];
    float spread;
};
#define CLAW {0.3f, 0.35f, 0.35f, 0.35f, 0.35f}
#define FLAT {0, 0, 0, 0, 0}
#define CUP {0.2f, 0.3f, 0.3f, 0.3f, 0.3f}
#define FIST {0.8f, 1, 1, 1, 1}
#define PINCH {0.85f, 0.62f, 0.25f, 0.25f, 0.25f}
#define NEARPINCH {0.4f, 0.35f, 0.25f, 0.25f, 0.25f}
// Relaxed holds, the way people really hold things, each just on the safe side of a threshold: a loose
// fist (grasp about 0.26; it lets go under 0.2), a light pinch (about 0.45; under 0.35), and a palm
// held out relaxed (about 0.44 closed; a hand counts as closed, and a rider steps off, at 0.5).
#define LOOSE {0.8f, 1, 0.485f, 0.485f, 0.485f}
#define LIGHTPINCH {0.665f, 0.509f, 0.25f, 0.25f, 0.25f}
#define RELAXED {0.38f, 0.545f, 0.545f, 0.545f, 0.545f}
const Key kKeys[] = {
    // A. Two furrows dug with clawed fingers.
    {0.0f, Sand, HJ_MiddleTip, 0.45f, 0.62f, 0.05f, 0.5f, 0, CLAW, 0.9f},
    {0.4f, Sand, HJ_MiddleTip, 0.45f, 0.62f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {1.9f, Sand, HJ_MiddleTip, 0.45f, 0.90f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {2.2f, Sand, HJ_MiddleTip, 0.45f, 0.90f, 0.06f, 0.5f, 0, CLAW, 0.9f},
    {2.5f, Sand, HJ_MiddleTip, 0.55f, 0.62f, 0.05f, 0.5f, 0, CLAW, 0.9f},
    {2.8f, Sand, HJ_MiddleTip, 0.55f, 0.62f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {4.0f, Sand, HJ_MiddleTip, 0.55f, 0.90f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {4.3f, Sand, HJ_MiddleTip, 0.55f, 0.90f, 0.06f, 0.5f, 0, CLAW, 0.9f},
    // B. A handful scooped palm up, carried there and back, held, then poured by turning the hand over.
    {4.7f, Sand, HJ_Palm, 0.72f, 0.92f, 0.04f, 0.45f, kPi, CUP, 0},
    {5.0f, Sand, HJ_Palm, 0.72f, 0.90f, -0.015f, 0.45f, kPi, CUP, 0},
    {5.8f, Sand, HJ_Palm, 0.72f, 0.74f, -0.015f, 0.45f, kPi, CUP, 0},
    {6.2f, Sand, HJ_Palm, 0.72f, 0.74f, 0.10f, 0.1f, kPi, CUP, 0},
    {7.4f, Sand, HJ_Palm, 0.86f, 0.55f, 0.10f, 0.1f, kPi, CUP, 0},
    {8.4f, Sand, HJ_Palm, 0.86f, 0.55f, 0.10f, 0.1f, kPi, CUP, 0},
    {9.4f, Sand, HJ_Palm, 0.60f, 0.62f, 0.12f, 0.1f, kPi, CUP, 0},
    {10.4f, Sand, HJ_Palm, 0.60f, 0.62f, 0.12f, 0.1f, kPi, CUP, 0},
    {11.1f, Sand, HJ_Palm, 0.60f, 0.62f, 0.12f, 0.1f, 0, CUP, 0},
    {11.6f, Sand, HJ_Palm, 0.60f, 0.62f, 0.12f, 0.1f, 0, FLAT, 0.2f},
    // C. The scoop taken in the fist, turned thumb-up, dragged through the sand, tipped, put down.
    {12.3f, ScoopHandle, HJ_Palm, 0, 0, 0.10f, 0, 0, FLAT, 0.2f},
    {12.7f, ScoopHandle, HJ_Palm, 0, 0, 0.030f, 0, 0, FLAT, 0.2f},
    {12.85f, ScoopHandle, HJ_Palm, 0, 0, 0.030f, 0, 0, FIST, 0},
    {13.4f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0, FIST, 0},
    {13.8f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {14.3f, Sand, HJ_Palm, 0.30f, 0.35f, 0.08f, 0, -1.4f, FIST, 0},
    {14.6f, Sand, HJ_Palm, 0.30f, 0.35f, 0.025f, 0, -1.4f, LOOSE, 0},
    {16.0f, Sand, HJ_Palm, 0.65f, 0.35f, 0.025f, 0, -1.4f, LOOSE, 0},
    {16.3f, Sand, HJ_Palm, 0.65f, 0.35f, 0.12f, 0, -1.4f, FIST, 0},
    {17.0f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {17.6f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0.6f, FIST, 0},
    {18.2f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0.6f, FIST, 0},
    {18.4f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0.6f, FLAT, 0.2f},
    {18.8f, OverPlot, HJ_Palm, 0, 0, 0.30f, 0, 0, FLAT, 0.2f},
    // D. The rake pinched, palm down, dragged through the sand, let go.
    {19.0f, RakeHandle, HJ_ThumbTip, 0, 0, 0.06f, 0.5f, 0, NEARPINCH, 0.1f},
    {19.35f, RakeHandle, HJ_ThumbTip, 0, 0, 0.004f, 0.5f, 0, NEARPINCH, 0.1f},
    {19.5f, RakeHandle, HJ_ThumbTip, 0, 0, 0.004f, 0.5f, 0, PINCH, 0.1f},
    {19.9f, Sand, HJ_ThumbTip, 0.40f, 0.45f, 0.045f, 0.5f, 0, PINCH, 0.1f},
    {20.1f, Sand, HJ_ThumbTip, 0.40f, 0.45f, 0.020f, 0.5f, 0, LIGHTPINCH, 0.1f},
    {21.5f, Sand, HJ_ThumbTip, 0.40f, 0.80f, 0.020f, 0.5f, 0, LIGHTPINCH, 0.1f},
    {21.7f, Sand, HJ_ThumbTip, 0.40f, 0.80f, 0.08f, 0.5f, 0, PINCH, 0.1f},
    {21.85f, Sand, HJ_ThumbTip, 0.40f, 0.80f, 0.08f, 0.5f, 0, NEARPINCH, 0.1f},
    {22.2f, OverPlot, HJ_Palm, 0, 0, 0.12f, 0, 0, FLAT, 0.2f},
    // E. An open palm held low and still: a Scuttlebug and a Nuvlet ride it about, and step off where it rests.
    {22.6f, Sand, HJ_Palm, 0.50f, 0.50f, 0.02f, 0, kPi, FLAT, 0.2f},
    {23.4f, Sand, HJ_Palm, 0.50f, 0.50f, 0.02f, 0, kPi, FLAT, 0.2f},
    {24.2f, Sand, HJ_Palm, 0.50f, 0.50f, 0.10f, 0, kPi, RELAXED, 0.1f},
    {25.8f, Sand, HJ_Palm, 0.78f, 0.60f, 0.10f, 0, kPi, RELAXED, 0.1f},
    {26.6f, Sand, HJ_Palm, 0.78f, 0.60f, 0.10f, 0, kPi, RELAXED, 0.1f},
    {28.0f, Sand, HJ_Palm, 0.28f, 0.55f, 0.12f, 0, kPi, RELAXED, 0.1f},
    {28.8f, Sand, HJ_Palm, 0.28f, 0.55f, 0.12f, 0, kPi, RELAXED, 0.1f},
    {29.6f, Sand, HJ_Palm, 0.28f, 0.55f, 0.004f, 0, kPi, FLAT, 0.2f},
    {32.0f, Sand, HJ_Palm, 0.28f, 0.55f, 0.004f, 0, kPi, FLAT, 0.2f},
    {32.4f, Sand, HJ_Palm, 0.28f, 0.55f, 0.10f, 0, kPi, FLAT, 0.2f},
    // F. The scoop again, lifted over the plot, and then the tracker loses the hand for a second (34.3-35.3 s).
    {32.8f, ScoopHandle, HJ_Palm, 0, 0, 0.10f, 0, 0, FLAT, 0.2f},
    {33.2f, ScoopHandle, HJ_Palm, 0, 0, 0.030f, 0, 0, FLAT, 0.2f},
    {33.35f, ScoopHandle, HJ_Palm, 0, 0, 0.030f, 0, 0, FIST, 0},
    {33.9f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0, FIST, 0},
    {35.8f, OverPlot, HJ_Palm, 0, 0, 0.20f, 0, 0, FIST, 0},
    {36.2f, OverPlot, HJ_Palm, 0, 0, 0.25f, 0, 0, FLAT, 0.2f},
    {36.6f, OverPlot, HJ_Palm, 0, 0, 0.25f, 0, 0, FLAT, 0.2f},
};
constexpr int kKeyN = int(sizeof(kKeys) / sizeof(kKeys[0]));
constexpr float kEnd = 36.6f;
constexpr float kLoss0 = 34.3f, kLoss1 = 35.3f;     // the deliberate long loss
constexpr float kCreatureOn = 23.0f;                // the riders are put on the palm
constexpr float kSetDown0 = 29.5f, kSetDown1 = 32.5f;  // and are meant to step off while it rests low
// When letting go is meant: the scoop put down, the rake let go, the long loss. Grabs: the three takes.
const float kReleases[][2] = {{18.3f, 19.0f}, {21.7f, 22.4f}, {kLoss0, kLoss1 + 0.3f}};
const float kGrabs[][2] = {{12.6f, 13.3f}, {19.3f, 19.9f}, {33.1f, 33.8f}};
// No drop-outs are put in here: the riders being put on, and the long loss.
const float kQuiet[][2] = {{kCreatureOn - 0.15f, kCreatureOn + 0.15f}, {kLoss0 - 0.5f, kLoss1 + 0.4f}};
bool within(float t, const float (*w)[2], int n) {
    for (int k = 0; k < n; ++k) if (t >= w[k][0] && t <= w[k][1]) return true;
    return false;
}

float gauss(Rng& r) {
    float u1 = std::max(r.uniform(), 1e-7f), u2 = r.uniform();
    return std::sqrt(-2.f * std::log(u1)) * std::cos(2.f * kPi * u2);
}

struct Script {
    float surf[kKeyN];
    vec3 at[kKeyN];
    bool ok[kKeyN] = {};
    // Where a key wants its joint (world), and the palm's turn there. Each key's target is read once,
    // the first time it is needed: a real hand goes to a place and stops, it does not chase the sand
    // down as it gives way, or the tool it has just picked up.
    void target(Game& g, int k, vec3& p, quat& q) {
        const Key& key = kKeys[k];
        q = g.boxPose.q * quat::axisAngle({1, 0, 0}, -key.pitch) * quat::axisAngle({0, 0, 1}, key.roll);
        if (!ok[k]) {
            ok[k] = true;
            if (key.where == Sand) {
                float x = key.x * g.sim.width(), z = key.z * g.sim.depth();
                bool same = k > 0 && kKeys[k - 1].where == Sand && kKeys[k - 1].x == key.x && kKeys[k - 1].z == key.z && this->ok[k - 1];
                surf[k] = same ? surf[k - 1] : g.sim.sandAt(x, z);
                at[k] = g.simToWorld({x, surf[k] + key.y, z});
            } else if (key.where == ScoopHandle) {
                at[k] = g.tools[0].pose.p + vec3(0, key.y, 0);
            } else if (key.where == RakeHandle) {
                at[k] = g.tools[3].pose.transform({0, 0, -0.03f}) + vec3(0, key.y, 0);
            } else {
                at[k] = g.boxPose.transform({0, key.y, 0.05f});
            }
        }
        p = at[k];
    }
    // The clean hand at time t.
    HandSkeleton hand(Game& g, float t) {
        int k = 0;
        while (k + 2 < kKeyN && t >= kKeys[k + 1].t) ++k;
        const Key& a = kKeys[k];
        const Key& b = kKeys[k + 1];
        float u = clampf((t - a.t) / std::max(1e-3f, b.t - a.t), 0.f, 1.f);
        u = u * u * (3 - 2 * u);
        vec3 pa, pb;
        quat qa, qb;
        target(g, k, pa, qa);
        target(g, k + 1, pb, qb);
        float curl[5];
        for (int f = 0; f < 5; ++f) curl[f] = lerpf(a.curl[f], b.curl[f], u);
        Pose palm = {vec3(0, 0, 0), slerp(qa, qb, u)};
        float spread = lerpf(a.spread, b.spread, u);
        HandSkeleton sk = makeHand(palm, true, curl, spread);
        palm.p = lerp(pa, pb, u) - lerp(sk.p[a.joint], sk.p[b.joint], u);
        return makeHand(palm, true, curl, spread);
    }
};

struct Faults {
    bool on = false;
    float radius = 0.015f;
    Rng noise{1}, drops{2};
    vec3 wander{0, 0, 0};
    float nextDrop = 0.6f, dropEnd = -1;
    int dropKind = 0;
    int drops_ = 0;
    std::string log;
    float dropTotal = 0;
    explicit Faults(uint32_t seed) : noise(seed * 7919u + 1), drops(seed * 104729u + 3) {}
};

struct Result {
    std::string name;
    int grabs = 0, strayGrabs = 0, drops = 0, strayDrops = 0, riderFalls = 0, ridersSetDown = 0;
    float spilt = 0, carried = 0;   // ml of the handful lost while carrying it, and what it held when lifted
    int flips[10] = {};
    int stillRestarts = 0;           // the hand's stillness count started again while the clean hand was still
    int rodeOut = 0, lost = 0;
    float jump = 0, toolJump = 0;   // fastest the hand / a held tool moved in a frame (m/s)
    float snap = 0;                  // fastest the shown hand outran the real one in a frame (m/s): a snap on its return
    // While seen (not within 0.3 s of a drop-out, so the come-back blend is left out):
    double tremble = 0;              // rms frame-to-frame wobble of the index tip that the clean hand has not got, while it is still (mm)
    double lagFast = 0;              // mean distance of the palm from the clean one while moving faster than 15 cm/s (mm)
    double errStill = 0;             // rms distance of the index tip from the clean one while still (mm)
    int nTremble = 0, nFast = 0, nStill = 0;
    float letGoAt = -1;              // the long loss: when the scoop was let go (s after it began)
    float rideOutMax = 0;
    int dropsPut = 0;
    float dropsTime = 0;
    float load0 = 0, load1 = 0;
    std::string events;
};

const char* kFlipNames[10] = {"grab", "rim", "fistHold", "fist", "closed", "pinch", "palmUp", "palmOver", "point", "offer"};

Result run(const std::string& name, const HandTuning& tune, bool faults, uint32_t seed) {
    Result R;
    R.name = name;
    JobPool pool;
    pool.start(3);
    auto gp = std::make_unique<Game>();
    Game& g = *gp;
    g.freshGarden = true;
    g.setPlot(0);
    g.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, GameMode::Sandbox, Layout::Beach, 7);
    g.handsDig = true;
    g.handTuning = tune;
    g.daySpeed = 0;
    g.timeOfDay = 11.f;
    g.weatherForce = 0;
    g.visitors.noLeaving = true;
    FrameInput in;
    in.dt = kDt;
    {
        vec3 eye = g.boxPose.p + vec3(0, 0.45f, 0.55f);
        in.head = {eye, lookRotation(g.boxPose.p - eye)};
    }
    for (int f = 0; f < 3000 && g.phase != Phase::Playing; ++f) {
        Haptics hp;
        g.update(in, hp);
        g.stepSim(kDt);
    }
    g.creatures.clear();
    g.creatures.nextArrivalIn = 1e9f;
    Species riderSp = speciesByKey("snail");
    for (int k = 0; riderSp == kNoSpecies && k < speciesCount(); ++k)
        if (speciesDef(Species(k)).model && speciesDef(Species(k)).lure != Lure::Critter) riderSp = Species(k);

    Script S;
    Faults F(seed);
    F.on = faults;
    F.radius = (seed & 1) ? 0.010f : 0.015f;
    const int frames = int(kEnd / kDt);
    int heldPrev = -1;
    bool visOn = false, critOn = false;
    vec3 prevPalm, prevTip, prevTruthPalm, prevTruthTip, prevTool;
    bool prevOk = false, prevToolOk = false;
    float lastGone = -9;   // the last time the tracker did not see the hand
    float truthStill = 0, prevStill = 0;
    int prevPhase = int(g.phase);
    for (int f = 0; f < frames; ++f) {
        const float t = f * kDt;
        const HandSkeleton truth = S.hand(g, t);
        // The input the game gets.
        in = FrameInput{};
        in.dt = kDt;
        {
            vec3 eye = g.boxPose.p + vec3(0, 0.45f, 0.55f);
            in.head = {eye, lookRotation(g.boxPose.p - eye)};
        }
        HandInput& hi = in.hands[1];
        HandSkeleton raw = truth;
        for (float& r : raw.r) r = F.radius;   // what the runtime reports for every joint
        // Tremble: the same draws every frame whether or not faults are on, so runs line up.
        vec3 jn[kHandJoints];
        for (int j = 0; j < kHandJoints; ++j) {
            const bool tip = j == HJ_ThumbTip || j == HJ_IndexTip || j == HJ_MiddleTip || j == HJ_RingTip || j == HJ_LittleTip ||
                             j == HJ_ThumbDist || j == HJ_IndexDist || j == HJ_MiddleDist || j == HJ_RingDist || j == HJ_LittleDist;
            const float s = tip ? 0.0025f : 0.0015f;
            jn[j] = vec3(gauss(F.noise), gauss(F.noise), gauss(F.noise)) * s;
        }
        vec3 whole = vec3(gauss(F.noise), gauss(F.noise), gauss(F.noise)) * 0.001f;
        vec3 kick = vec3(gauss(F.noise), gauss(F.noise), gauss(F.noise));
        F.wander = F.wander * std::exp(-kDt / 0.5f) + kick * (0.001f * std::sqrt(2.f * kDt / 0.5f));
        // Drop-outs: one every 1.2-3 s, 10-400 ms long.
        const float dropLen = F.drops.range(0.010f, 0.400f);
        const float dropGap = F.drops.range(1.2f, 3.0f);
        bool dropped = false;
        if (F.on) {
            for (int j = 0; j < kHandJoints; ++j) raw.p[j] += jn[j] + whole + F.wander;
            if (t >= F.nextDrop && F.dropEnd < 0 && !within(t, kQuiet, 2) && !within(t + dropLen, kQuiet, 2)) {
                F.dropEnd = t + std::max(dropLen, kDt * 0.9f);
                F.nextDrop = F.dropEnd + dropGap;
                F.dropKind ^= 1;
                ++F.drops_;
                F.dropTotal += F.dropEnd - t;
                char b[48];
                std::snprintf(b, sizeof(b), " ~%.2f(%.0f%s)", t, (F.dropEnd - t) * 1000.f, F.dropKind ? "g" : "");
                F.log += b;
            }
            if (F.dropEnd >= 0) {
                if (t < F.dropEnd) dropped = true;
                else F.dropEnd = -1;
            }
        }
        const bool longLoss = t >= kLoss0 && t < kLoss1;
        if (longLoss || dropped) {
            if (!longLoss && F.dropKind) {
                // Joints gone, but the runtime still gives a grip pose (stale) with its own grab of 0.
                hi.valid = true;
                hi.grip = holdFromHand(raw, true);
                hi.grab = 0;
            }
            hi.bare = false;
            hi.skel.valid = false;
        } else {
            hi.bare = true;
            hi.skel = raw;
        }
        // The riders: put on the palm once it is held out low and still.
        if (std::fabs(t - kCreatureOn) < kDt * 0.5f) {
            const vec3 palm = g.handSensed(1).p;
            Critter k;
            k.p = palm + vec3(0, 0.012f, 0);
            k.state = Critter::OnHand;
            k.trust = 1;
            k.hunger = 0;
            k.hand = 1;
            g.creatures.list.push_back(k);
            if (riderSp != kNoSpecies) {
                Visitor* v = g.visitors.placeResident(riderSp, g.sim, {palm.x, palm.z}, 1.f);
                v->state = Visitor::OnHand;
                v->hand = 1;
                v->pickedAt = palm;
                v->p = palm + vec3(0, 0.004f, 0);
            }
            visOn = critOn = true;
        }

        Haptics hap;
        g.update(in, hap);
        g.stepSim(kDt);

        // ---- what happened ----
        if (int(g.phase) != prevPhase) {
            char b[96];
            std::snprintf(b, sizeof(b), " phase->%d@%.2f", int(g.phase), t);
            R.events += b;
            prevPhase = int(g.phase);
        }
        int held = -1;
        for (int k = 0; k < Game::kTools; ++k) if (g.tools[k].heldBy == 1) held = k;
        if (held != heldPrev) {
            char b[64];
            if (heldPrev >= 0) {
                ++R.drops;
                const bool meant = within(t, kReleases, 3);
                if (!meant) ++R.strayDrops;
                if (t >= kLoss0 && t <= kLoss1 + 0.3f && R.letGoAt < 0) R.letGoAt = t - kLoss0;
                std::snprintf(b, sizeof(b), " drop%d@%.2f%s", heldPrev, t, meant ? "" : "!");
                R.events += b;
            }
            if (held >= 0) {
                ++R.grabs;
                const bool meant = within(t, kGrabs, 3);
                if (!meant) ++R.strayGrabs;
                std::snprintf(b, sizeof(b), " grab%d@%.2f%s", held, t, meant ? "" : "!");
                R.events += b;
            }
            heldPrev = held;
        }
        if (visOn) {
            const Visitor* v = nullptr;
            for (const Visitor& o : g.visitors.list) if (o.sp == riderSp && o.resident) v = &o;
            if (!v || v->state != Visitor::OnHand) {
                visOn = false;
                char b[64];
                const bool meant = t > kSetDown0 && t < kSetDown1;
                if (meant) ++R.ridersSetDown; else ++R.riderFalls;
                std::snprintf(b, sizeof(b), " nuvletOff@%.2f%s", t, meant ? "" : "!");
                R.events += b;
            }
        }
        if (critOn) {
            if (g.creatures.list.empty() || g.creatures.list[0].state != Critter::OnHand) {
                critOn = false;
                char b[64];
                const bool meant = t > kSetDown0 && t < kSetDown1;
                if (meant) ++R.ridersSetDown; else ++R.riderFalls;
                std::snprintf(b, sizeof(b), " bugOff@%.2f%s", t, meant ? "" : "!");
                R.events += b;
            }
        }
        truthStill = length(truth.p[HJ_Palm] - prevTruthPalm) / kDt < 0.01f ? truthStill + kDt : 0.f;
        if (truthStill > 0.3f && g.handSensed(1).still < prevStill && t > 0.5f) ++R.stillRestarts;
        prevStill = g.handSensed(1).still;
        if (std::fabs(t - 6.3f) < kDt * 0.5f) R.load0 = g.handLoad[1];
        if (std::fabs(t - 10.4f) < kDt * 0.5f) R.load1 = g.handLoad[1];
        // How the hand moved, against the clean one.
        const bool ok = g.handBare[1] && g.handSkel[1].valid;
        if (dropped || longLoss) lastGone = t;
        const bool seen = ok && t - lastGone > 0.3f;
        const vec3 palm = g.handSkel[1].p[HJ_Palm], tip = g.handSkel[1].p[HJ_IndexTip];
        const vec3 truthV = (truth.p[HJ_Palm] - prevTruthPalm) / kDt;
        if (ok && prevOk && f > 1) {
            R.jump = std::max(R.jump, length(palm - prevPalm) / kDt);
            R.snap = std::max(R.snap, length(palm - prevPalm) / kDt - length(truthV));
        }
        if (seen && prevOk && f > 1) {
            if (length(truthV) > 0.15f) { R.lagFast += double(length(palm - truth.p[HJ_Palm])) * 1e3; ++R.nFast; }
            if (length(truthV) < 0.01f && length(truth.p[HJ_IndexTip] - prevTruthTip) / kDt < 0.01f) {
                vec3 d = (tip - prevTip) - (truth.p[HJ_IndexTip] - prevTruthTip);
                if (std::getenv("SANDBOX_JUMPS") && length(d) > 0.004f)
                    LOGI("handtest jump %.1f mm at %.3f s (track %.2f, truth tip moved %.1f mm, palm out %.1f mm)", length(d) * 1e3f, t, g.handTrack[1],
                         length(truth.p[HJ_IndexTip] - prevTruthTip) * 1e3f, length(palm - prevPalm) * 1e3f);
                R.tremble += double(dot(d, d)) * 1e6;
                ++R.nTremble;
                const float e = length(tip - truth.p[HJ_IndexTip]);
                R.errStill += double(e * e) * 1e6;
                ++R.nStill;
            }
        }
        if (held >= 0) {
            const vec3 tp = g.tools[held].pose.p;
            if (prevToolOk) R.toolJump = std::max(R.toolJump, length(tp - prevTool) / kDt);
            prevTool = tp;
            prevToolOk = true;
        } else {
            prevToolOk = false;
        }
        prevPalm = palm;
        prevTip = tip;
        prevOk = ok;
        prevTruthPalm = truth.p[HJ_Palm];
        prevTruthTip = truth.p[HJ_IndexTip];
    }
    if (visOn) R.events += " nuvletStillOn";
    if (critOn) R.events += " bugStillOn";
    R.carried = R.load0 * 1e6f;
    R.spilt = (R.load0 - R.load1) * 1e6f;
    const Game::HandLatches& L = g.handLatch[1];
    const GestureLatch* ls[10] = {&L.grab, &L.rim, &L.fistHold, &L.fist, &L.closed, &L.pinch, &L.palmUp, &L.palmOver, &L.point, &L.offer};
    for (int k = 0; k < 10; ++k) R.flips[k] = ls[k]->flips;
    R.rodeOut = g.handStats[1].rodeOut;
    R.lost = g.handStats[1].lost;
    R.rideOutMax = g.handStats[1].longestRideOut;
    R.tremble = R.nTremble ? std::sqrt(R.tremble / R.nTremble) : 0;
    R.lagFast = R.nFast ? R.lagFast / R.nFast : 0;
    R.errStill = R.nStill ? std::sqrt(R.errStill / R.nStill) : 0;
    R.dropsPut = F.drops_;
    R.events = " drop-outs:" + F.log + " |" + R.events;
    R.dropsTime = F.dropTotal;
    pool.stop();
    return R;
}

int totalFlips(const Result& r) {
    int n = 0;
    for (int k = 0; k < 10; ++k) n += r.flips[k];
    return n;
}

void report(const Result& r) {
    std::string fl;
    char b[48];
    for (int k = 0; k < 10; ++k) if (r.flips[k]) { std::snprintf(b, sizeof(b), " %s %d", kFlipNames[k], r.flips[k]); fl += b; }
    LOGI("handtest %-22s | grabs %d (stray %d) drops %d (stray %d) | riders fell %d, set down %d | handful %.1f ml, spilt carrying %.1f | "
         "flips %d:%s, still restarts %d | drop-outs put in %d (%.1f s), held through %d (longest %.0f ms), let go %d; long loss let go after %.0f ms | "
         "fastest hand %.2f m/s, held tool %.2f m/s, outran the real hand by %.2f m/s | still: tremble %.2f mm/frame, error %.1f mm | moving: lag %.1f mm",
         r.name.c_str(), r.grabs, r.strayGrabs, r.drops, r.strayDrops, r.riderFalls, r.ridersSetDown, r.carried, r.spilt, totalFlips(r), fl.c_str(), r.stillRestarts,
         r.dropsPut, r.dropsTime, r.rodeOut, r.rideOutMax * 1000.f, r.lost, r.letGoAt * 1000.f, r.jump, r.toolJump, r.snap, r.tremble, r.errStill, r.lagFast);
    LOGI("handtest %-22s | events:%s", r.name.c_str(), r.events.c_str());
}
}  // namespace

int runHandTest(int seeds) {
    if (std::getenv("SANDBOX_CALIB")) {
        auto show = [](const char* n, float c0, float c1, float c2, float sp) {
            float curl[5] = {c0, c1, c2, c2, c2};
            HandSkeleton s = makeHand({vec3(0, 0, 0), quat()}, true, curl, sp);
            fitHandRadii(s);
            HandPose h = readHand(s, true);
            float fist = std::min(h.grasp, smoothstep(0.30f, 0.60f, h.curl[1]));
            LOGI("%s curl %.2f %.2f %.2f: pinch %.2f grasp %.2f fist %.2f cup %.2f grab %.2f", n, c0, c1, c2, h.pinch, h.grasp, fist, h.cup, std::max(fist, h.pinch));
        };
        for (float c = 0.30f; c <= 0.71f; c += 0.05f) show("loosefist", 0.8f, 1.0f, c, 0);
        for (float t = 0.4f; t <= 0.86f; t += 0.05f) show("pinch", t, 0.35f + (t - 0.4f) * 0.6f, 0.25f, 0.1f);
        for (float c = 0.0f; c <= 0.61f; c += 0.05f) show("relaxed", c * 0.7f, c, c, 0.2f);
        return 0;
    }
    // The radii: placeholders (all the same) are never trusted; a hand's are.
    {
        const float open[5] = {0, 0, 0, 0, 0};
        HandSkeleton s = makeHand({vec3(0, 0, 0), quat()}, true, open, 0.15f);
        LOGI("handtest radii: a hand's radii look real: %d (want 1)", int(radiiLookReal(s)));
        for (float r : {0.015f, 0.010f}) {
            HandSkeleton u = s;
            for (float& x : u.r) x = r;
            HandSkeleton a = u, b = u;
            bool strict = fitHandRadii(a, true), old = fitHandRadii(b, false);
            LOGI("handtest radii: all %.0f mm: look real %d (want 0); replaced: %d now (want 1), %d by the old sizes test; index tip now %.1f mm, palm %.1f mm",
                 r * 1000.f, int(radiiLookReal(u)), int(strict), int(old), a.r[HJ_IndexTip] * 1000.f, a.r[HJ_Palm] * 1000.f);
        }
    }
    HandTuning on, off, graceOnly, smoothOnly, steadyOnly;
    // The smoothing alone, on a still hand with the same tremble: how much is left, joint by joint.
    auto stillCheck = [&](const HandTuning& tune, const char* label) {
        const float curl[5] = {0.2f, 0.3f, 0.3f, 0.3f, 0.3f};
        const HandSkeleton clean = makeHand({vec3(0.1f, 0.9f, -0.2f), quat::axisAngle({1, 0, 0}, 0.4f)}, true, curl, 0.1f);
        HandFilter hf;
        Rng r(99);
        double in2[3] = {0, 0, 0}, out2[3] = {0, 0, 0};
        const int js[3] = {HJ_Palm, HJ_IndexTip, HJ_ThumbTip};
        vec3 prevIn[3], prevOut[3];
        int n = 0;
        for (int f = 0; f < 900; ++f) {
            HandSkeleton s = clean;
            vec3 whole = vec3(gauss(r), gauss(r), gauss(r)) * 0.001f;
            for (int j = 0; j < kHandJoints; ++j) {
                const bool tip = j == HJ_ThumbTip || j == HJ_IndexTip || j == HJ_MiddleTip || j == HJ_RingTip || j == HJ_LittleTip ||
                                 j == HJ_ThumbDist || j == HJ_IndexDist || j == HJ_MiddleDist || j == HJ_RingDist || j == HJ_LittleDist;
                s.p[j] += vec3(gauss(r), gauss(r), gauss(r)) * (tip ? 0.0025f : 0.0015f) + whole;
            }
            const HandSkeleton& o = hf.step(&s, kDt, tune);
            for (int k = 0; k < 3; ++k) {
                if (f > 90) {
                    vec3 di = s.p[js[k]] - prevIn[k], d = o.p[js[k]] - prevOut[k];
                    in2[k] += dot(di, di);
                    out2[k] += dot(d, d);
                }
                prevIn[k] = s.p[js[k]];
                prevOut[k] = o.p[js[k]];
            }
            if (f > 90) ++n;
        }
        LOGI("handtest still hand, %s: frame-to-frame tremble palm %.2f -> %.2f, index tip %.2f -> %.2f, thumb tip %.2f -> %.2f mm", label,
             std::sqrt(in2[0] / n) * 1e3, std::sqrt(out2[0] / n) * 1e3, std::sqrt(in2[1] / n) * 1e3, std::sqrt(out2[1] / n) * 1e3,
             std::sqrt(in2[2] / n) * 1e3, std::sqrt(out2[2] / n) * 1e3);
    };
    // SANDBOX_HANDTUNE="rootMin,rootBeta,rotMin,rotBeta,fingerMin,fingerBeta,dCut": try other One Euro settings.
    if (const char* e = std::getenv("SANDBOX_HANDTUNE")) {
        std::sscanf(e, "%f,%f,%f,%f,%f,%f,%f", &on.rootMinCut, &on.rootBeta, &on.rotMinCut, &on.rotBeta, &on.fingerMinCut, &on.fingerBeta, &on.dCut);
        LOGI("handtest: One Euro root %.2f Hz + %.1f, turn %.2f Hz + %.2f, fingers %.2f Hz + %.1f, speed %.2f Hz", on.rootMinCut, on.rootBeta,
             on.rotMinCut, on.rotBeta, on.fingerMinCut, on.fingerBeta, on.dCut);
    }
    const bool quick = std::getenv("SANDBOX_QUICK") != nullptr;   // just the faulty runs with the filters on
    stillCheck(on, "One Euro");
    if (std::getenv("SANDBOX_STILLONLY")) return 0;
    off.allOff();
    graceOnly.allOff(); graceOnly.graceSec = on.graceSec; graceOnly.radii = true;
    smoothOnly.allOff(); smoothOnly.smooth = true; smoothOnly.radii = true;
    steadyOnly.allOff(); steadyOnly.steady = true; steadyOnly.radii = true;
    std::vector<Result> all;
    auto go = [&](const std::string& n, const HandTuning& t, bool faults, uint32_t seed) {
        all.push_back(run(n, t, faults, seed));
        report(all.back());
    };
    if (!quick) go("clean, filters off", off, false, 0);
    go("clean, filters on", on, false, 0);
    for (int s = 1; s <= seeds; ++s) {
        char n[32];
        if (!quick) { std::snprintf(n, sizeof(n), "faulty %d, filters off", s); go(n, off, true, uint32_t(s)); }
        std::snprintf(n, sizeof(n), "faulty %d, filters on", s); go(n, on, true, uint32_t(s));
    }
    if (!quick) {
        go("faulty 1, grace only", graceOnly, true, 1);
        go("faulty 1, smooth only", smoothOnly, true, 1);
        go("faulty 1, steady only", steadyOnly, true, 1);
    }
    // Totals over the faulty runs, before and after.
    Result before, after;
    for (const Result& r : all) {
        Result* t = r.name.rfind("faulty", 0) == 0 && r.name.find("filters off") != std::string::npos ? &before
                    : r.name.rfind("faulty", 0) == 0 && r.name.find("filters on") != std::string::npos   ? &after
                                                                                                         : nullptr;
        if (!t) continue;
        t->strayDrops += r.strayDrops; t->strayGrabs += r.strayGrabs; t->riderFalls += r.riderFalls; t->ridersSetDown += r.ridersSetDown;
        t->spilt += r.spilt; t->carried += r.carried; t->dropsPut += r.dropsPut; t->stillRestarts += r.stillRestarts;
        for (int k = 0; k < 10; ++k) t->flips[k] += r.flips[k];
        t->jump = std::max(t->jump, r.jump); t->toolJump = std::max(t->toolJump, r.toolJump); t->snap = std::max(t->snap, r.snap);
        t->tremble += r.tremble / seeds; t->lagFast += r.lagFast / seeds;
    }
    LOGI("handtest TOTAL over %d faulty runs (%d drop-outs put in): stray drops %d -> %d, stray grabs %d -> %d, riders fell %d -> %d (set down where meant %d -> %d), "
         "handful spilt while carried %.1f of %.1f ml -> %.1f of %.1f ml, gesture flips %d -> %d, still restarts %d -> %d, hand outran the real one by %.2f -> %.2f m/s, "
         "fastest held tool %.2f -> %.2f m/s, tremble at rest %.2f -> %.2f mm/frame, lag moving %.1f -> %.1f mm",
         seeds, before.dropsPut, before.strayDrops, after.strayDrops, before.strayGrabs, after.strayGrabs, before.riderFalls, after.riderFalls,
         before.ridersSetDown, after.ridersSetDown, before.spilt, before.carried, after.spilt, after.carried, totalFlips(before), totalFlips(after), before.stillRestarts, after.stillRestarts,
         before.snap, after.snap, before.toolJump, after.toolJump, before.tremble, after.tremble, before.lagFast, after.lagFast);
    return 0;
}
