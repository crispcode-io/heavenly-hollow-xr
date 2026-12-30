// "--script handacts" (2026-11-17): the three hand fixes from docs/GAMEPLAY_LOOP.md section 7, each run as it was
// (Game::acts switched off) and as it is now. Headless: no window. Every check logs an ok or FAILED line; the
// "before" runs log what they measure without being judged. Returns 1 if anything failed.
//
//  1. The scoop. A bare hand (right, then left) pinches the scoop off the rack, carries it over the plot with a
//     flat hand, and the test measures which way the blade points in the hand and how level it sits. Then, with
//     the forearm level and the wrist in one place: a full scoop is carried with a wobble (nothing may spill),
//     the wrist is turned slowly (at what angle does sand start to fall, and when is the scoop empty), turned a
//     comfortable 60 degrees and held, and bent down 60 degrees and held (is it empty within 3 s?). Last, a
//     controller digs with the scoop nose down 40 degrees: does it still come up full?
//  2. The hold. The spray bottle is pinched off the rack, the middle and ring fingers curl round it, the index
//     finger goes to the trigger and curls fully ten times: how many sprays, was the bottle dropped, and did it
//     spray before the index was asked to? The same pinched with the fingertips, with the fingers curling as the
//     index leaves (or after it has left), with tracking tremble, with a loose fist from the start, and with the
//     left hand. Then: opening the whole hand puts it down; a tool only pinched is still dropped by parting finger
//     and thumb.
//  3. Buttons. The press reader on its own (game/press.h): 400 presses at 2 mm/s to 3 m/s, 72 and 90 Hz, shallow
//     and deep, brief and held, with tremble: how many fired exactly once? A hand from behind, from the side, a
//     finger bobbing at the bottom, a finger pulled back 10 mm and 16 mm, a button held down. Then in the game: a
//     fingertip presses SUN on the bench 20 times, 6 mm/s to 1.6 m/s; the tracker loses the hand mid-press; and a
//     held button (GARDEN) is tapped, held, and held long. The buttons are found by their words (the settings gear
//     if SUN has gone, no held button if GARDEN has), so the test runs on whatever bench there is.
//   SANDBOX_CALIB=1   print the gesture values of the scripted hand shapes and stop
//   SANDBOX_ONLY=n    only part n (1 scoop, 2 hold, 3 buttons)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "core/jobs.h"
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/text.h"

namespace {
constexpr float kDt = 1.f / 90;
constexpr float kDeg = kPi / 180.f;

int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("handacts: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0, double e = 0, double g = 0) {
    char buf[400];
    std::snprintf(buf, sizeof(buf), f, a, b, c, d, e, g);
    return buf;
}
float gauss(Rng& r) {
    float u1 = std::max(r.uniform(), 1e-7f), u2 = r.uniform();
    return std::sqrt(-2.f * std::log(u1)) * std::cos(2.f * kPi * u2);
}

// ---- a scripted bare hand ----
struct Shape { float curl[5]; float spread; };
const Shape kFlat = {{0, 0, 0, 0, 0}, 0.2f};
const Shape kFist = {{0.8f, 1, 1, 1, 1}, 0};
const Shape kNearPinch = {{0.4f, 0.35f, 0.25f, 0.25f, 0.25f}, 0.1f};
const Shape kPinch = {{0.85f, 0.62f, 0.25f, 0.25f, 0.25f}, 0.1f};          // finger and thumb together, the rest relaxed
const Shape kPinchWrapped = {{0.85f, 0.62f, 1, 1, 1}, 0.1f};               // still pinching, the other fingers curled round it
// The same pinch made with the pads of finger and thumb, the index finger nearly straight (its curl reads 0.32, not 0.63).
const Shape kPadPinch = {{0.95f, 0.425f, 0.25f, 0.25f, 0.25f}, 0.1f};
const Shape kPadPinchWrapped = {{0.95f, 0.425f, 1, 1, 1}, 0.1f};
const Shape kTriggerOut = {{0.5f, 0.1f, 1, 1, 1}, 0};                      // held by the curled fingers, index out on the trigger
const Shape kTriggerIn = {{0.5f, 1.0f, 1, 1, 1}, 0};                       // a full curl of the index finger
const Shape kLooseOut = {{0.5f, 0.1f, 0.55f, 0.55f, 0.55f}, 0};            // the same in a loose fist
const Shape kLooseIn = {{0.5f, 1.0f, 0.60f, 0.60f, 0.60f}, 0};
const Shape kPoint = {{0.7f, 0, 1, 1, 1}, 0.1f};

struct HandAt {
    vec3 at;       // where `joint` is (world)
    int joint;
    quat q;        // the palm's turn: -Z toward the fingers, +Y out of the back of the hand
    Shape s;
};
HandSkeleton build(bool right, const HandAt& a) {
    Pose palm = {vec3(0, 0, 0), a.q};
    HandSkeleton sk = makeHand(palm, right, a.s.curl, a.s.spread);
    palm.p = a.at - sk.p[a.joint];
    return makeHand(palm, right, a.s.curl, a.s.spread);
}
HandSkeleton mix(bool right, const HandAt& a, const HandAt& b, float u) {
    Shape s;
    for (int f = 0; f < 5; ++f) s.curl[f] = lerpf(a.s.curl[f], b.s.curl[f], u);
    s.spread = lerpf(a.s.spread, b.s.spread, u);
    Pose palm = {vec3(0, 0, 0), normalize(slerp(a.q, b.q, u))};
    HandSkeleton sk = makeHand(palm, right, s.curl, s.spread);
    palm.p = lerp(a.at, b.at, u) - lerp(sk.p[a.joint], sk.p[b.joint], u);
    return makeHand(palm, right, s.curl, s.spread);
}

// One game and the hands that play it.
struct Rig {
    JobPool pool;
    std::unique_ptr<Game> gp;
    float t = 0;
    bool have[2] = {false, false};
    HandSkeleton sk[2];
    HandAt last[2];
    // A controller in a hand, in place of joints: its grip pose and squeeze.
    bool ctl[2] = {false, false};
    Pose ctlGrip[2];
    float ctlGrab[2] = {0, 0};
    bool tremble = false;       // the tracker's tremble: 1.5 mm at the knuckles, 2.5 mm at the fingertips, 1 mm of the whole hand
    Rng noise{17};
    std::function<void()> watch;   // called after every frame

    Rig(const ActTuning& acts, Layout lay, int out = -1) {
        pool.start(3);
        gp = std::make_unique<Game>();
        Game& g = *gp;
        g.freshGarden = true;
        g.setPlot(0);
        g.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, GameMode::Sandbox, lay, 7);
        g.acts = acts;
        g.daySpeed = 0;
        g.timeOfDay = 11.f;
        g.weatherForce = 0;
        g.visitors.noLeaving = true;
        g.dockPinned = true;
        for (int f = 0; f < 3000 && g.phase != Phase::Playing; ++f) frame();
        g.creatures.clear();
        g.creatures.nextArrivalIn = 1e9f;
        // (2026-11-18) Tools wait in the basket until called: the one this test uses stands out in it.
        if (out >= 0) g.toolRecent[out] = 1e9f;
        g.toolsFullSize = true;   // these tests are about the tool in the hand, at its full size
        // (2026-11-28: 120 frames, was 30) the basket now stands beside the plot, and a tool grown to full size there takes
        // a little longer to settle in its place before a hand reaches for it.
        for (int f = 0; f < 120; ++f) frame();
        t = 0;
    }
    ~Rig() { pool.stop(); }
    Game& g() { return *gp; }
    void frame() {
        Game& game = *gp;
        FrameInput in;
        in.dt = kDt;
        vec3 eye = game.boxPose.p + vec3(0, 0.45f, 0.55f);
        in.head = {eye, lookRotation(game.boxPose.p - eye)};
        for (int h = 0; h < 2; ++h) {
            if (ctl[h]) {
                in.hands[h].valid = true;
                in.hands[h].grip = ctlGrip[h];
                in.hands[h].grab = ctlGrab[h];
                continue;
            }
            if (!have[h]) continue;
            HandInput& hi = in.hands[h];
            hi.bare = true;
            hi.skel = sk[h];
            for (float& r : hi.skel.r) r = 0.015f;   // what the PICO runtime reports for every joint
            if (tremble) {
                vec3 whole = vec3(gauss(noise), gauss(noise), gauss(noise)) * 0.001f;
                for (int j = 0; j < kHandJoints; ++j) {
                    const bool tip = j == HJ_ThumbTip || j == HJ_IndexTip || j == HJ_MiddleTip || j == HJ_RingTip || j == HJ_LittleTip ||
                                     j == HJ_ThumbDist || j == HJ_IndexDist || j == HJ_MiddleDist || j == HJ_RingDist || j == HJ_LittleDist;
                    hi.skel.p[j] += vec3(gauss(noise), gauss(noise), gauss(noise)) * (tip ? 0.0025f : 0.0015f) + whole;
                }
            }
        }
        Haptics hap;
        game.update(in, hap);
        game.stepSim(kDt);
        t += kDt;
        if (watch) watch();
    }
    void set(int h, const HandAt& a) { sk[h] = build(h == 1, a); have[h] = true; last[h] = a; }
    void hold(int h, float secs) {
        const int n = std::max(1, int(secs / kDt + 0.5f));
        for (int i = 0; i < n; ++i) frame();
        (void)h;
    }
    // From where the hand is to `b`, over `secs` (eased unless told not to).
    void move(int h, const HandAt& b, float secs, bool ease = true) {
        if (!have[h]) set(h, b);
        const HandAt a = last[h];
        const int n = std::max(1, int(secs / kDt + 0.5f));
        for (int i = 1; i <= n; ++i) {
            float u = float(i) / n;
            if (ease) u = u * u * (3 - 2 * u);
            sk[h] = mix(h == 1, a, b, u);
            frame();
        }
        last[h] = b;
    }
    int heldTool(int h) const {
        for (int k = 0; k < Game::kTools; ++k) if (gp->tools[k].heldBy == h) return k;
        return -1;
    }
};

quat palmTurn(const Game& g, float pitch, float roll) {
    return g.boxPose.q * quat::axisAngle({1, 0, 0}, -pitch) * quat::axisAngle({0, 0, 1}, roll);
}

// ---------------------------------------------------------------------------------------------
// 1. The scoop
// ---------------------------------------------------------------------------------------------
struct ScoopResult {
    bool grabbed = false;
    float bladeDeg = 0;      // the blade's direction in the palm's plane, from the fingers toward the thumb
    float restTilt = 0;      // how far from level it sits in a flat hand
    float spiltCarry = 0;    // ml lost carrying it with a wobble
    float startDeg = -1, emptyDeg = -1;   // turning the wrist slowly: where it starts to pour, where it is empty
    float turnSec = -1, turnLeft = 0;     // a 60 degree turn of the wrist, held: seconds to empty, or ml left after 3 s
    float flexSec = -1, flexLeft = 0;     // the wrist bent down 60 degrees, held
    int drops = 0;
};

ScoopResult runScoop(const ActTuning& acts, int h) {
    using namespace ToolGeo;
    ScoopResult R;
    Rig rig(acts, Layout::Beach, 0);
    Game& g = rig.g();
    Tool& scoop = g.tools[0];
    const float sgn = h == 1 ? -1.f : 1.f;   // the way this hand turns thumb-up
    // Pinch the handle, reaching down a little, as from the rack.
    const vec3 handle = scoop.pose.transform({0, 0, -0.03f});
    const quat reach = palmTurn(g, 0.2f, 0);
    rig.set(h, {handle + vec3(0, 0.07f, 0), HJ_ThumbTip, reach, kNearPinch});
    rig.hold(h, 0.2f);
    rig.move(h, {handle + vec3(0, 0.004f, 0), HJ_ThumbTip, reach, kNearPinch}, 0.35f);
    rig.move(h, {handle + vec3(0, 0.004f, 0), HJ_ThumbTip, reach, kPinch}, 0.15f);
    rig.hold(h, 0.2f);
    R.grabbed = rig.heldTool(h) == 0;
    // Over the plot: the wrist 30 cm above the sand (so a hand bent right down does not reach it), forearm level, hand flat.
    const vec3 wrist = g.simToWorld({g.sim.width() * 0.5f, g.sim.sandAt(g.sim.width() * 0.5f, g.sim.depth() * 0.6f) + 0.30f, g.sim.depth() * 0.6f});
    auto over = [&](float pitchDeg, float rollDeg, vec3 off = vec3(0, 0, 0)) {
        return HandAt{wrist + off, HJ_Wrist, palmTurn(g, pitchDeg * kDeg, sgn * rollDeg * kDeg), kPinch};
    };
    rig.move(h, over(0, 0), 0.7f);
    rig.hold(h, 0.5f);
    {
        const HandPose& hp = g.handPose[h];
        const vec3 blade = scoop.pose.q.rotate({0, 0, -1});
        R.bladeDeg = std::atan2(dot(blade, hp.across * -1.f), dot(blade, hp.fingers)) / kDeg;
        R.restTilt = std::acos(clampf(scoop.pose.q.rotate({0, 1, 0}).y, -1.f, 1.f)) / kDeg;
    }
    auto fill = [&] {
        scoop.load = kScoopCapacity;
        scoop.loadMoist = 0.05f;
        scoop.loadDirt = scoop.loadSnow = 0;
    };
    // Carried: 15 cm to one side and back, the hand rocking 8 degrees either way.
    fill();
    rig.move(h, over(0, 8, g.boxPose.q.rotate({0.15f, 0, 0})), 0.6f);
    rig.move(h, over(0, -8, g.boxPose.q.rotate({-0.10f, 0, 0})), 0.7f);
    rig.move(h, over(0, 0), 0.5f);
    R.spiltCarry = (kScoopCapacity - scoop.load) * 1e6f;
    // The wrist turned slowly, 15 degrees a second: where does it start, where is it empty?
    fill();
    {
        const float rate = 15.f, end = 125.f;
        const int n = int(end / rate / kDt);
        for (int i = 1; i <= n; ++i) {
            const float deg = end * i / n;
            rig.sk[h] = build(h == 1, over(0, deg));
            rig.frame();
            if (R.startDeg < 0 && scoop.load < kScoopCapacity * 0.9995f) R.startDeg = deg;   // the first tenth of a millilitre
            if (R.emptyDeg < 0 && scoop.load <= 0) R.emptyDeg = deg;
        }
        rig.last[h] = over(0, end);
    }
    rig.move(h, over(0, 0), 0.5f);
    // Turned 60 degrees and held.
    auto timed = [&](const HandAt& to, float& secs, float& left) {
        fill();
        const float t0 = rig.t;
        secs = -1;
        rig.watch = [&] { if (secs < 0 && scoop.load <= 0) secs = rig.t - t0; };
        rig.move(h, to, 0.35f);
        for (int i = 0; i < int(2.65f / kDt) && secs < 0; ++i) rig.frame();
        rig.watch = nullptr;
        left = scoop.load * 1e6f;
        rig.move(h, over(0, 0), 0.4f);
    };
    timed(over(0, 60), R.turnSec, R.turnLeft);
    // The wrist bent down 60 degrees (the forearm still level) and held.
    timed(over(60, 0), R.flexSec, R.flexLeft);
    R.drops = g.handStats[h].toolDrops;
    return R;
}

// Digging steeply: the scoop goes in nose down 40 degrees (past where it now starts to pour), is dragged 12 cm through
// the sand, levelled and lifted. Held by a controller, so the hold is the same before and after. Returns the ml it holds.
float runDig(const ActTuning& acts) {
    using namespace ToolGeo;
    Rig rig(acts, Layout::Beach, 0);
    Game& g = rig.g();
    Tool& scoop = g.tools[0];
    const int h = 1;
    const quat inHand = quat::axisAngle({1, 0, 0}, 0.6f);   // the controller's grip from the scoop's frame (Game::toolTarget)
    rig.ctl[h] = true;
    rig.ctlGrip[h] = scoop.pose * Pose{vec3(0, 0, 0), inHand};
    rig.hold(h, 0.1f);
    rig.ctlGrab[h] = 1;
    rig.hold(h, 0.3f);
    const float x = g.sim.width() * 0.40f, z0 = g.sim.depth() * 0.70f, surf = g.sim.sandAt(x, z0);
    const vec3 bowl = {0, kBowlYc - kBowlR * 0.5f, 0.5f * (kBowlBack + kBowlFront)};
    // The scoop's bowl at (z, height over the sand), nose down by `pitch` degrees.
    auto put = [&](float z, float y, float pitch) {
        const quat q = quat::axisAngle({1, 0, 0}, -pitch * kDeg);
        const vec3 at = g.simToWorld({x, surf + y, z});
        const Pose tool = {at - g.boxPose.q.rotate(q.rotate(bowl)), g.boxPose.q * q};
        rig.ctlGrip[h] = tool * Pose{vec3(0, 0, 0), inHand};
    };
    auto glide = [&](float za, float ya, float pa, float zb, float yb, float pb, float secs) {
        const int n = std::max(1, int(secs / kDt));
        for (int i = 1; i <= n; ++i) {
            float u = float(i) / n;
            put(lerpf(za, zb, u), lerpf(ya, yb, u), lerpf(pa, pb, u));
            rig.frame();
        }
    };
    put(z0, 0.08f, 0);
    rig.hold(h, 0.5f);
    glide(z0, 0.08f, 0, z0, -0.016f, 40, 0.4f);
    glide(z0, -0.016f, 40, z0 - 0.12f, -0.016f, 40, 1.3f);
    glide(z0 - 0.12f, -0.016f, 40, z0 - 0.13f, -0.010f, 0, 0.3f);
    glide(z0 - 0.13f, -0.010f, 0, z0 - 0.13f, 0.08f, 0, 0.4f);
    rig.hold(h, 0.5f);
    return rig.heldTool(h) == 0 ? scoop.load * 1e6f : -1.f;
}

void scoopTest() {
    ActTuning old;
    old.allOff();
    ActTuning now;
    const ScoopResult a = runScoop(old, 1), b = runScoop(now, 1), c = runScoop(now, 0);
    auto show = [](const char* name, const ScoopResult& r) {
        LOGI("handacts scoop %-18s | taken %d | blade %.0f deg from the fingers toward the thumb, %.0f deg off level in a flat hand | carried with a wobble: %.1f ml spilt | "
             "wrist turned slowly, 15 deg a second: pours from %.0f deg, empty at %.0f | turned 60 deg and held: %s | bent down 60 deg and held: %s | dropped %d",
             name, int(r.grabbed), r.bladeDeg, r.restTilt, r.spiltCarry, r.startDeg, r.emptyDeg,
             (r.turnSec >= 0 ? fmt("empty in %.1f s", r.turnSec) : fmt("%.0f of 170 ml still in it after 3 s", r.turnLeft)).c_str(),
             (r.flexSec >= 0 ? fmt("empty in %.1f s", r.flexSec) : fmt("%.0f of 170 ml still in it after 3 s", r.flexLeft)).c_str(), r.drops);
    };
    show("before, right hand", a);
    show("now, right hand", b);
    show("now, left hand", c);
    // What the old pour asked of an arm that tips the scoop forward: the wrist bends about 60 degrees, the forearm
    // has to make up the rest, and the elbow rises by the forearm's length (26 cm) times the sine of that.
    auto elbow = [](float deg) { return deg > 60.f ? 26.f * std::sin((deg - 60.f) * kDeg) : 0.f; };
    LOGI("handacts scoop: tipping it forward with a wrist that bends 60 deg, the elbow has to rise %.0f cm above the wrist to empty it before, %.0f cm now (arithmetic from the angles above)",
         elbow(a.emptyDeg), elbow(b.emptyDeg));
    check(b.grabbed && c.grabbed, "the scoop is picked up by a pinch, right hand and left");
    // (2026-11-27) The fit grip lies the handle fitThumbDeg (38) from the fingers toward the thumb; the trowel hold (fit grip
    // off) trowelDeg (62).
    const float wantBlade = ActTuning{}.fitGrip ? ActTuning{}.fitThumbDeg : ActTuning{}.trowelDeg;
    check(std::fabs(b.bladeDeg - wantBlade) < 4.f && std::fabs(c.bladeDeg - wantBlade) < 4.f, "the blade lies out ahead of the hand, turned toward the thumb, mirrored for the left hand",
          fmt("right %.1f, left %.1f (before: %.1f)", b.bladeDeg, c.bladeDeg, a.bladeDeg));
    check(b.restTilt < 4.f && c.restTilt < 4.f, "a flat hand holds it level", fmt("right %.1f deg off, left %.1f (before: %.1f)", b.restTilt, c.restTilt, a.restTilt));
    check(b.spiltCarry < 0.5f && c.spiltCarry < 0.5f, "a full scoop carried with an 8 degree wobble spills nothing", fmt("%.1f and %.1f ml", b.spiltCarry, c.spiltCarry));
    check(b.startDeg > 28.f && b.startDeg < 36.f, "it starts to pour at about a third of a quarter turn of the wrist", fmt("%.0f deg (before: %.0f)", b.startDeg, a.startDeg));
    check(b.turnSec >= 0 && b.turnSec < 3.f && c.turnSec >= 0, "a full scoop empties with the forearm level and the wrist turned 60 degrees",
          fmt("right %.1f s, left %.1f s (before: %.0f ml of 170 left after 3 s)", b.turnSec, c.turnSec, a.turnLeft));
    check(b.flexSec >= 0 && b.flexSec < 3.f && c.flexSec >= 0, "and with the wrist bent down 60 degrees",
          fmt("right %.1f s, left %.1f s (before: %.0f ml of 170 left after 3 s)", b.flexSec, c.flexSec, a.flexLeft));
    check(b.drops == 0 && c.drops == 0, "the scoop is not dropped on the way");
    const float d0 = runDig(old), d1 = runDig(now);
    check(d1 > 30.f && d1 >= 0.9f * d0, "dug in nose down 40 degrees, the scoop still comes up as full", fmt("%.0f ml (before: %.0f)", d1, d0));
}

// ---------------------------------------------------------------------------------------------
// 2. The hold
// ---------------------------------------------------------------------------------------------
struct HoldResult {
    bool grabbed = false;
    int sprays = 0, sprayFrames = 0;
    float triggerGap = 0;  // largest distance from the animated lever to the index at the start of a squeeze
    int contactChecks = 0;
    int strayFrames = 0;      // frames it sprayed before the index finger was asked to (as it was picked up, as the fingers curled)
    int drops = 0;            // while it was meant to be held
    float droppedAt = -1;     // seconds after the pick-up
    int handOvers = 0;
    float slid = 0;           // how far the bottle moved in the hand as it was passed to the curled fingers (mm)
    float letGoMs = -1;       // opening the whole hand: how long until it is put down
};
enum HoldCase { WrapThenIndex, WrapWithIndex, IndexLeads, FistFromStart, IndexOutFromStart };

HoldResult runHold(const ActTuning& acts, int h, HoldCase kind, bool tremble, bool pads = true) {
    const Shape& kPinch = pads ? kPadPinch : ::kPinch;
    const Shape& kPinchWrapped = pads ? kPadPinchWrapped : ::kPinchWrapped;
    HoldResult R;
    Rig rig(acts, Layout::Beach, 1);
    Game& g = rig.g();
    Tool& bottle = g.tools[1];
    const float sgn = h == 1 ? -1.f : 1.f;
    const vec3 neck = bottle.pose.transform({0, 0.005f, 0});
    // What happens, from before it is picked up.
    float t0 = 0;
    bool trigPrev = false, taken = false, curling = false;
    bool meantToHold = true;
    rig.watch = [&] {
        const bool held = bottle.heldBy == h;
        if (held && !taken) { taken = true; t0 = rig.t; }
        if (!held && taken && R.droppedAt < 0 && meantToHold) { R.droppedAt = rig.t - t0; ++R.drops; }
        const bool trig = held && bottle.trigger > 0.5f;
        if (curling && trig && !trigPrev) {
            ++R.sprays;
            const auto& model = g.worldAssets[size_t(WorldModel::ToolBottle)];
            if (model.bones.size() == 2 && model.clip("Squeeze") >= 0) {
                AnimState squeeze;
                squeeze.clip = model.clip("Squeeze");
                squeeze.loop = false;
                squeeze.t = bottle.trigger * model.duration(squeeze.clip);
                mat4 palette[kMaxCreatureBones];
                animPalette(squeeze,model,palette);
                const vec3 lever = bottle.pose.transform(palette[1].transformPoint(ToolGeo::kBottleTriggerPad) * bottle.size);
                const auto& joints = g.handSkel[h];
                float gap = 1.f;
                for (int j = HJ_IndexProx; j < HJ_IndexTip; ++j) {
                    const vec3 bone = joints.p[j+1] - joints.p[j];
                    const float along = saturate(dot(lever-joints.p[j],bone) / std::max(dot(bone,bone),1e-8f));
                    gap = std::min(gap,length(lever-(joints.p[j]+bone*along)));
                }
                R.triggerGap = std::max(R.triggerGap,gap);
                ++R.contactChecks;
            }
        }
        trigPrev = trig;
        if (held && bottle.trigger > 0.05f) ++(curling ? R.sprayFrames : R.strayFrames);
    };
    if (kind == FistFromStart || kind == IndexOutFromStart) {
        const quat q = palmTurn(g, 0, 0);
        rig.set(h, {neck + vec3(0, 0.10f, 0), HJ_Palm, q, kFlat});
        rig.hold(h, 0.2f);
        rig.move(h, {neck + vec3(0, 0.02f, 0), HJ_Palm, q, kFlat}, 0.35f);
        rig.move(h, {neck + vec3(0, 0.02f, 0), HJ_Palm, q, kind == IndexOutFromStart ? kTriggerOut : kFist}, 0.15f);
    } else {
        const quat q = palmTurn(g, 0.5f, 0);
        rig.set(h, {neck + vec3(0, 0.07f, 0), HJ_ThumbTip, q, kNearPinch});
        rig.hold(h, 0.2f);
        rig.move(h, {neck + vec3(0, 0.004f, 0), HJ_ThumbTip, q, kNearPinch}, 0.35f);
        rig.move(h, {neck + vec3(0, 0.004f, 0), HJ_ThumbTip, q, kPinch}, 0.15f);
    }
    rig.hold(h, 0.2f);
    R.grabbed = rig.heldTool(h) == 1;
    rig.tremble = tremble;
    // Where the bottle is in the hand's own frame (to see whether it slides when the hold changes).
    auto inHand = [&] {
        Pose f;
        handFrame(g.handSkel[h], f);
        return f.inverseTransform(bottle.pose.p);
    };
    const vec3 lift = g.boxPose.transform({0, 0.25f, 0.05f});
    const quat up = palmTurn(g, 0, sgn * 1.4f);   // thumb up, as a spray bottle is held
    const Shape& out = kind == FistFromStart ? kLooseOut : kTriggerOut;
    const Shape& in = kind == FistFromStart ? kLooseIn : kTriggerIn;
    if (kind == WrapThenIndex) {
        // The other fingers curl round it while finger and thumb still hold it; then the index goes to the trigger.
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kPinch}, 0.3f);
        rig.hold(h, 0.1f);
        const vec3 before = inHand();
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kPinchWrapped}, 0.25f);
        rig.hold(h, 0.2f);
        if (bottle.heldBy == h) R.slid = length(inHand() - before) * 1000.f;
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kTriggerOut}, 0.2f);
    } else if (kind == WrapWithIndex) {
        // The index leaves for the trigger as the others curl round it, all in a quarter of a second.
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kPinch}, 0.3f);
        rig.hold(h, 0.1f);
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kTriggerOut}, 0.25f);
    }
    else if (kind == IndexLeads) {
        // Finger and thumb part quickly (0.12 s) while the others take 0.3 s to curl round it: for a moment nothing holds it.
        rig.move(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kPinch}, 0.3f);
        rig.hold(h, 0.1f);
        const int n = int(0.3f / kDt);
        for (int i = 1; i <= n; ++i) {
            const float t = i * kDt, u1 = std::min(1.f, t / 0.12f), u2 = float(i) / n;
            Shape s = kPinch;
            for (int f = 0; f < 2; ++f) s.curl[f] = lerpf(kPinch.curl[f], kTriggerOut.curl[f], u1);
            for (int f = 2; f < 5; ++f) s.curl[f] = lerpf(kPinch.curl[f], kTriggerOut.curl[f], u2);
            rig.set(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), s});
            rig.frame();
        }
        rig.set(h, {neck + vec3(0, 0.08f, 0), HJ_ThumbTip, palmTurn(g, 0.5f, 0), kTriggerOut});
    }
    rig.move(h, {lift, HJ_Palm, up, out}, 0.6f);
    rig.hold(h, 0.2f);
    // Ten full curls of the index finger, two a second.
    curling = true;
    for (int k = 0; k < 10 && bottle.heldBy == h; ++k) {
        rig.move(h, {lift, HJ_Palm, up, in}, 0.18f);
        rig.hold(h, 0.10f);
        rig.move(h, {lift, HJ_Palm, up, out}, 0.18f);
        rig.hold(h, 0.04f);
    }
    R.handOvers = g.handStats[h].handOvers;
    // Open the whole hand: it is put down.
    if (bottle.heldBy == h) {
        meantToHold = false;
        const float t1 = rig.t;
        rig.watch = [&] { if (R.letGoMs < 0 && bottle.heldBy != h) R.letGoMs = (rig.t - t1) * 1000.f; };
        rig.move(h, {lift, HJ_Palm, up, kFlat}, 0.25f);
        rig.hold(h, 0.5f);
    }
    rig.watch = nullptr;
    return R;
}

// Only pinched (the other fingers relaxed): parting finger and thumb still puts it down.
float runPinchRelease(const ActTuning& acts) {
    Rig rig(acts, Layout::Beach, 1);
    Game& g = rig.g();
    const int h = 1;
    Tool& bottle = g.tools[1];
    const vec3 neck = bottle.pose.transform({0, 0.005f, 0});
    const quat q = palmTurn(g, 0.5f, 0);
    rig.set(h, {neck + vec3(0, 0.07f, 0), HJ_ThumbTip, q, kNearPinch});
    rig.hold(h, 0.2f);
    rig.move(h, {neck + vec3(0, 0.004f, 0), HJ_ThumbTip, q, kNearPinch}, 0.35f);
    rig.move(h, {neck + vec3(0, 0.004f, 0), HJ_ThumbTip, q, kPinch}, 0.15f);
    rig.move(h, {neck + vec3(0, 0.10f, 0), HJ_ThumbTip, q, kPinch}, 0.4f);
    rig.hold(h, 0.6f);
    if (bottle.heldBy != h) return -2;   // not held that long
    const float t1 = rig.t;
    float ms = -1;
    rig.watch = [&] { if (ms < 0 && bottle.heldBy != h) ms = (rig.t - t1) * 1000.f; };
    rig.move(h, {neck + vec3(0, 0.10f, 0), HJ_ThumbTip, q, kNearPinch}, 0.15f);
    rig.hold(h, 0.5f);
    rig.watch = nullptr;
    return ms;
}

void holdTest() {
    ActTuning old;
    old.allOff();
    ActTuning now;
    auto show = [](const char* name, const HoldResult& r) {
        LOGI("handacts hold %-44s | taken %d | sprayed %d frames before the index was asked to | sprays %d of 10 (%d frames of spray) | dropped %d%s | passed to the curled fingers %d (slid %.1f mm in the hand) | whole hand opened: %s",
             name, int(r.grabbed), r.strayFrames, r.sprays, r.sprayFrames, r.drops, r.droppedAt >= 0 ? fmt(" (%.2f s after it was picked up)", r.droppedAt).c_str() : "", r.handOvers, r.slid,
             r.letGoMs >= 0 ? fmt("put down after %.0f ms", r.letGoMs).c_str() : "not put down");
    };
    const HoldResult a0 = runHold(old, 1, WrapThenIndex, false), a1 = runHold(now, 1, WrapThenIndex, false);
    show("before: pinched, fingers curl, then the index", a0);
    show("now:    pinched, fingers curl, then the index", a1);
    // The same with a pinch made by the fingertips, the index well curled: the old hand-over (a whole fist, index
    // included, for 0.18 s) happens to be met by that pinch, so it worked before too.
    const HoldResult t0 = runHold(old, 1, WrapThenIndex, false, false), t1 = runHold(now, 1, WrapThenIndex, false, false);
    show("before: the same, pinched with a curled index", t0);
    show("now:    the same, pinched with a curled index", t1);
    const HoldResult b0 = runHold(old, 1, WrapWithIndex, false), b1 = runHold(now, 1, WrapWithIndex, false);
    show("before: pinched, fingers curl as the index goes", b0);
    show("now:    pinched, fingers curl as the index goes", b1);
    const HoldResult l0 = runHold(old, 1, IndexLeads, false), l1 = runHold(now, 1, IndexLeads, false);
    show("before: pinched, the index leaves first", l0);
    show("now:    pinched, the index leaves first", l1);
    const HoldResult c1 = runHold(now, 1, WrapThenIndex, true);
    show("now:    the same as the first, with tremble", c1);
    const HoldResult d0 = runHold(old, 1, FistFromStart, false), d1 = runHold(now, 1, FistFromStart, false);
    show("before: taken in the fist, held loosely", d0);
    show("now:    taken in the fist, held loosely", d1);
    const HoldResult e1 = runHold(now, 0, WrapThenIndex, false);
    show("now:    left hand, pinched, fingers curl", e1);
    const float p0 = runPinchRelease(old), p1 = runPinchRelease(now);
    LOGI("handacts hold: only pinched, then finger and thumb parted: put down after %.0f ms before, %.0f ms now", p0, p1);

    auto good = [](const HoldResult& r) { return r.grabbed && r.sprays == 10 && r.drops == 0; };
    const HoldResult ready = runHold(now, 1, IndexOutFromStart, false);
    show("now:    taken with the index extended", ready);
    check(good(ready) && ready.strayFrames == 0, "wrapping the sprayer with an extended index picks it up and leaves the trigger ready");
    check(good(a1), "ten sprays with full index curls, bottle taken by a pinch: none dropped", fmt("%.0f sprays, %.0f drops (before: %.0f sprays, %.0f drops)", a1.sprays, a1.drops, a0.sprays, a0.drops));
    check(good(t1), "the same pinched with the fingertips, the index well curled", fmt("%.0f sprays, %.0f drops (before: %.0f sprays, %.0f drops)", t1.sprays, t1.drops, t0.sprays, t0.drops));
    check(good(b1), "the same with the index leaving as the fingers curl", fmt("%.0f sprays, %.0f drops (before: %.0f sprays, %.0f drops)", b1.sprays, b1.drops, b0.sprays, b0.drops));
    check(good(l1), "the same with the index gone 0.1 s before the fingers have closed", fmt("%.0f sprays, %.0f drops (before: %.0f sprays, %.0f drops)", l1.sprays, l1.drops, l0.sprays, l0.drops));
    check(good(c1), "the same with tracking tremble", fmt("%.0f sprays, %.0f drops", c1.sprays, c1.drops));
    check(good(d1), "the same taken in the fist and held loosely", fmt("%.0f sprays, %.0f drops (before: %.0f sprays, %.0f drops)", d1.sprays, d1.drops, d0.sprays, d0.drops));
    check(good(e1), "the same with the left hand", fmt("%.0f sprays, %.0f drops", e1.sprays, e1.drops));
    const int stray = a1.strayFrames + t1.strayFrames + b1.strayFrames + l1.strayFrames + c1.strayFrames + d1.strayFrames + e1.strayFrames;
    check(stray == 0, "picking the bottle up and curling the fingers round it never sprays",
          fmt("%.0f frames in seven runs (before: %.0f, %.0f, %.0f, %.0f and %.0f frames in five)", stray, a0.strayFrames, t0.strayFrames, b0.strayFrames, l0.strayFrames, d0.strayFrames));
    check(a1.contactChecks == 10 && e1.contactChecks == 10 && a1.triggerGap < .012f && e1.triggerGap < .012f,
          "the animated trigger meets the tracked index on every squeeze in either hand",
          fmt("maximum distance to the index centreline: right %.1f mm, left %.1f mm", a1.triggerGap*1000.f, e1.triggerGap*1000.f));
    check(a1.slid < 3.f && e1.slid < 3.f, "the bottle does not slide in the hand as the fingers take it over", fmt("%.1f mm, left %.1f mm", a1.slid, e1.slid));
    check(a1.letGoMs >= 0 && a1.letGoMs < 350.f && d1.letGoMs >= 0 && d1.letGoMs < 350.f, "opening the whole hand puts it down",
          fmt("after %.0f ms (pinched) and %.0f ms (fist), from the hand starting to open", a1.letGoMs, d1.letGoMs));
    check(p1 >= 0 && p1 < 350.f, "a tool only pinched is still put down by parting finger and thumb", fmt("after %.0f ms (before: %.0f)", p1, p0));
}

// ---------------------------------------------------------------------------------------------
// 3. Buttons
// ---------------------------------------------------------------------------------------------
// The press reader alone, fed a fingertip moving along the button's axis the way Game::pokeButton feeds it.
struct Finger {
    Press press;
    float hover = 0;
    float hz = 90;
    bool sinking = true;
    Rng r{5};
    float tremble = 0.0004f;
    vec2 half{0.031f, 0.015f};
    int fires = 0;
    float maxSink = 0;
    void at(vec3 l, bool valid = true) {
        const float dt = 1.f / hz;
        PressTip tips[2];
        float near = 0;
        if (valid) {
            l += vec3(gauss(r), gauss(r), gauss(r)) * tremble;
            const bool over = std::fabs(l.x) < half.x && std::fabs(l.y) < half.y;
            if (over && l.z < 0.03f && l.z > -0.02f) near = std::max(near, 1.f - std::max(0.f, l.z) / 0.03f);
            tips[1] = {true, l, 0.009f, true};
        }
        if (press.update(tips, half, hover, dt, sinking)) ++fires;
        hover += (near - hover) * std::min(1.f, dt * 12.f);
        maxSink = std::max(maxSink, press.sink);
    }
    // From a to b at `speed` (m/s).
    void go(vec3 a, vec3 b, float speed) {
        const int n = std::max(1, int(std::ceil(length(b - a) / speed * hz)));
        for (int i = 1; i <= n; ++i) at(lerp(a, b, float(i) / n));
    }
    void wait(vec3 a, float secs) {
        for (int i = 0; i < int(secs * hz); ++i) at(a);
    }
};

void pressSweep(bool sinking, int hist[4], float& worstSlow, float& worstFast) {
    Rng r(11);
    for (int k = 0; k < 4; ++k) hist[k] = 0;
    worstSlow = worstFast = -1;
    for (int n = 0; n < 400; ++n) {
        Finger f;
        f.sinking = sinking;
        f.hz = (n & 1) ? 90.f : 72.f;
        f.r = Rng(100 + n);
        const float speed = 0.002f * std::pow(1500.f, r.uniform());        // 2 mm/s .. 3 m/s
        const float depth = r.range(0.005f, 0.040f);                       // how far the pad goes past the face
        const float dwell = r.uniform() < 0.3f ? 0.f : 0.02f * std::pow(75.f, r.uniform());   // none, or 20 ms .. 1.5 s
        const vec3 a = {r.range(-0.6f, 0.6f) * f.half.x, r.range(-0.6f, 0.6f) * f.half.y, 0.05f};
        const vec3 b = {a.x + r.range(-0.003f, 0.003f), a.y + r.range(-0.003f, 0.003f), 0.009f - depth};
        f.at(a);
        f.go(a, b, speed);
        f.wait(b, dwell);
        f.go(b, a, speed);
        f.wait(a, 0.4f);
        ++hist[std::min(f.fires, 3)];
        if (f.fires != 1) {
            if (speed < 0.05f) worstSlow = speed;
            else worstFast = speed;
        }
    }
}

struct GameButtons {
    int presses = 0, actions = 0, others = 0;
    std::string perPress;      // how many times each of the 20 fired
    float deepest = 0;         // how far the button was seen pushed in (mm)
    int tap = 0, held = 0, heldLong = 0;   // the held button: actions for a tap, a hold, a long hold
    bool heldFound = false;
    int vanish = 0;            // firings for one press during which the tracker loses the hand for a second
    bool found = false;
    std::string name, heldName;
};

GameButtons runButtons(const ActTuning& acts, bool tremble) {
    GameButtons R;
    Rig rig(acts, Layout::Garden);
    Game& g = rig.g();
    const int h = 1;
    // Buttons are looked up by their words, not by action: which buttons the bench has is another branch's business
    // (2026-11-17: SUN and GARDEN are on their way to a PLACES board). The settings gear is the fallback.
    auto find = [&](const char* key) -> int {
        const std::string want = tr(key);
        for (size_t k = 0; k < g.menu.size(); ++k) if (g.menu[k].label && want == g.menu[k].label) return int(k);
        return -1;
    };
    int bi = find("bench.sun");
    if (bi < 0)
        for (size_t k = 0; k < g.menu.size(); ++k) if (g.menu[k].action == MenuButton::Basket) bi = int(k);   // (no bench since 2026-11-18)
    if (bi < 0) return R;
    R.found = true;
    R.name = g.menu[size_t(bi)].label ? g.menu[size_t(bi)].label : "?";
    rig.tremble = tremble;
    // The fingertip's joint at (x, y, z) in the button's frame, the finger pointing into it.
    auto tipAt = [&](int b, vec3 l) {
        const Pose bp = g.menuWorld(g.menu[size_t(b)]);
        return HandAt{bp.transform(l), HJ_IndexTip, bp.q, kPoint};
    };
    auto travel = [&](int b, vec3 from, vec3 to, float speed) {
        const int n = std::max(1, int(std::ceil(length(to - from) / speed / kDt)));
        for (int i = 1; i <= n; ++i) {
            rig.set(h, tipAt(b, lerp(from, to, float(i) / n)));
            rig.frame();
        }
    };
    float prevFlash = 0;
    int actions = 0;
    int watched = bi;
    rig.watch = [&] {
        const MenuButton& b = g.menu[size_t(watched)];
        if (b.flash > prevFlash + 0.5f) ++actions;
        prevFlash = b.flash;
        R.deepest = std::max(R.deepest, b.press.sink * 1000.f);
    };
    Rng r(23);
    rig.set(h, tipAt(bi, {0, 0, 0.06f}));
    rig.hold(h, 0.3f);
    for (int k = 0; k < 20; ++k) {
        const float speed = 0.006f * std::pow(1.6f / 0.006f, k / 19.f);   // 6 mm/s .. 1.6 m/s
        const float depth = speed < 0.03f ? r.range(0.005f, 0.009f) : r.range(0.006f, 0.035f);
        const float dwell = (k % 3 == 0) ? 0.f : r.range(0.05f, 0.9f);
        const vec3 a = {r.range(-0.4f, 0.4f) * Game::kButtonW * 0.5f, r.range(-0.4f, 0.4f) * Game::kButtonH * 0.5f, 0.06f};
        const vec3 near = {a.x, a.y, 0.025f}, in = {a.x, a.y, 0.009f - depth};
        const int before = actions;
        travel(bi, a, near, std::max(speed, 0.3f));
        travel(bi, near, in, speed);
        rig.hold(h, dwell);
        travel(bi, in, near, speed);
        travel(bi, near, a, std::max(speed, 0.3f));
        rig.hold(h, 0.25f);
        ++R.presses;
        R.perPress += char('0' + std::min(actions - before, 9));
    }
    R.actions = actions;
    for (size_t k = 0; k < g.menu.size(); ++k) if (int(k) != bi) R.others += g.menu[k].press.fires;
    // The tracker loses the hand for a second while the finger is on the button (the game holds a lost hand's pose
    // for a while, then lets it go), and finds it again 6 cm back.
    {
        const int before = actions;
        const vec3 a = {0, 0, 0.06f}, in = {0, 0, 0.003f};
        travel(bi, a, in, 0.2f);
        rig.hold(h, 0.05f);
        rig.have[h] = false;
        rig.hold(h, 1.0f);
        rig.set(h, tipAt(bi, a));
        rig.hold(h, 0.5f);
        R.vanish = actions - before;
    }
    // A button that has to be held (GARDEN, in the garden: holding it changes nothing).
    const int hb = find("bench.garden");
    if (hb >= 0 && hb != bi) {
        R.heldFound = true;
        R.heldName = g.menu[size_t(hb)].label;
        watched = hb;
        prevFlash = 0;
        auto pressFor = [&](float secs) {
            const int before = actions;
            const vec3 a = {0, 0, 0.06f}, in = {0, 0, 0.002f};
            travel(hb, a, in, 0.25f);
            rig.hold(h, secs);
            travel(hb, in, a, 0.25f);
            rig.hold(h, 0.4f);
            return actions - before;
        };
        rig.set(h, tipAt(hb, {0, 0, 0.06f}));
        rig.hold(h, 0.3f);
        R.tap = pressFor(0.15f);
        R.held = pressFor(0.8f);
        R.heldLong = pressFor(3.0f);
    }
    rig.watch = nullptr;
    return R;
}

void buttonTest() {
    // The reader alone.
    int h0[4], h1[4];
    float s0, f0, s1, f1;
    pressSweep(false, h0, s0, f0);
    pressSweep(true, h1, s1, f1);
    LOGI("handacts buttons, the reader alone, 400 presses (2 mm/s to 3 m/s, 72 and 90 Hz, 5 to 40 mm deep, held 0 to 1.5 s, 0.4 mm of tremble): "
         "before: %d never fired, %d fired once, %d twice, %d three times or more | now: %d never, %d once, %d twice, %d more",
         h0[0], h0[1], h0[2], h0[3], h1[0], h1[1], h1[2], h1[3]);
    check(h1[1] == 400, "400 presses at every speed: each fires exactly once", fmt("%.0f of 400 (before: %.0f of 400)", h1[1], h0[1]));
    {
        // From behind, from the side, bobbing at the bottom, pulled back 10 mm and then 16 mm.
        Finger behind;
        behind.go({0, 0, -0.06f}, {0, 0, 0.06f}, 0.3f);
        Finger side;
        side.go({0.09f, 0, -0.004f}, {-0.09f, 0, -0.004f}, 0.3f);
        Finger bob;
        bob.go({0, 0, 0.05f}, {0, 0, 0.002f}, 0.2f);
        for (int k = 0; k < 6; ++k) { bob.go({0, 0, 0.002f}, {0, 0, 0.008f}, 0.05f); bob.go({0, 0, 0.008f}, {0, 0, -0.002f}, 0.05f); }
        Finger back;
        back.go({0, 0, 0.05f}, {0, 0, 0.004f}, 0.2f);          // pressed: the pad 5 mm past the face
        back.go({0, 0, 0.004f}, {0, 0, 0.016f}, 0.1f);         // back 10 mm from where it fired
        back.go({0, 0, 0.016f}, {0, 0, 0.004f}, 0.1f);
        const int after10 = back.fires;
        back.go({0, 0, 0.004f}, {0, 0, 0.022f}, 0.1f);         // back 16 mm
        back.go({0, 0, 0.022f}, {0, 0, 0.004f}, 0.1f);
        check(behind.fires == 0 && side.fires == 0, "a hand passing through from behind or from the side presses nothing", fmt("%.0f and %.0f", behind.fires, side.fires));
        check(bob.fires == 1, "a finger bobbing 5 mm either way on a pressed button fires once", fmt("%.0f", bob.fires));
        check(after10 == 1 && back.fires == 2, "pulled back 10 mm it does not fire again; pulled back 16 mm it does", fmt("%.0f, then %.0f", after10, back.fires));
        check(bob.maxSink > 0.0055f && bob.maxSink <= Press::kTravel + 1e-6f, "the face sinks with the finger, 6 mm at most", fmt("%.1f mm", bob.maxSink * 1000.f));
        // Held down: `down` is true from the firing until the finger lets the button up, however long that is.
        Finger hold;
        int downFrames = 0;
        hold.go({0, 0, 0.05f}, {0, 0, 0.003f}, 0.2f);
        for (int k = 0; k < 180; ++k) { hold.at({0, 0, 0.003f}); downFrames += hold.press.down ? 1 : 0; }
        hold.go({0, 0, 0.003f}, {0, 0, 0.05f}, 0.2f);
        check(hold.fires == 1 && downFrames == 180 && !hold.press.down, "held down for 2 s it reads as held throughout, and fires once", fmt("%.0f of 180 frames, %.0f firing", downFrames, hold.fires));
    }
    // In the game.
    ActTuning old;
    old.allOff();
    ActTuning now;
    const GameButtons a = runButtons(old, true), b = runButtons(now, true);
    if (!b.found) { check(false, "a bench button to press was found"); return; }
    LOGI("handacts buttons, on the bench, 20 presses of %s 6 mm/s to 1.6 m/s with tremble (firings for each, slowest first): before %s = %d | now %s = %d | other buttons fired: %d before, %d now | "
         "seen pushed in %.1f mm | hand lost for a second mid-press: fired %d before, %d now | held button %s (tap, 0.8 s, 3 s): before %d %d %d, now %d %d %d",
         b.name.c_str(), a.perPress.c_str(), a.actions, b.perPress.c_str(), b.actions, a.others, b.others, b.deepest, a.vanish, b.vanish,
         b.heldFound ? b.heldName.c_str() : "(none on this bench)", a.tap, a.held, a.heldLong, b.tap, b.held, b.heldLong);
    check(b.actions == 20 && b.perPress == std::string(20, '1'), "20 presses on the bench, very slow to fast: exactly 20 firings, one each",
          fmt("%.0f (before: %.0f)", b.actions, a.actions));
    check(b.others == 0, "no other button fired");
    check(b.vanish == 1, "a hand the tracker loses for a second mid-press has pressed once", fmt("%.0f (before: %.0f)", b.vanish, a.vanish));
    if (b.heldFound)
        check(b.tap == 0 && b.held == 1 && b.heldLong == 1, "a button that has to be held: a tap does nothing, a hold fires once, a long hold fires once",
              fmt("%.0f, %.0f, %.0f (before: %.0f, %.0f, %.0f)", b.tap, b.held, b.heldLong, a.tap, a.held, a.heldLong));
    else
        LOGI("handacts: (no held button on this bench: the hold is checked on the reader alone)");
}

void calib() {
    auto show = [](const char* n, const Shape& s) {
        HandSkeleton sk = makeHand({vec3(0, 0, 0), quat()}, true, s.curl, s.spread);
        fitHandRadii(sk);
        HandPose h = readHand(sk, true);
        const float fist = std::min(h.grasp, smoothstep(0.30f, 0.60f, h.curl[1]));
        const float wrap = clampf(((h.curl[2] + h.curl[3]) * 0.5f - 0.30f) / 0.50f, 0.f, 1.f);
        LOGI("handacts shape %-14s: curls %.2f %.2f %.2f %.2f %.2f | pinch %.2f grasp %.2f fist %.2f wrap %.2f", n, h.curl[0], h.curl[1], h.curl[2], h.curl[3], h.curl[4],
             h.pinch, h.grasp, fist, wrap);
    };
    show("flat", kFlat); show("fist", kFist); show("near pinch", kNearPinch); show("pinch", kPinch); show("pinch wrapped", kPinchWrapped);
    show("pad pinch", kPadPinch); show("pad pinch wrapped", kPadPinchWrapped);
    show("trigger out", kTriggerOut); show("trigger in", kTriggerIn); show("loose out", kLooseOut); show("loose in", kLooseIn); show("point", kPoint);
}
}  // namespace

int runActsTest() {
    calib();
    if (std::getenv("SANDBOX_CALIB")) return 0;
    const int only = std::getenv("SANDBOX_ONLY") ? std::atoi(std::getenv("SANDBOX_ONLY")) : 0;
    if (!only || only == 1) scoopTest();
    if (!only || only == 2) holdTest();
    if (!only || only == 3) buttonTest();
    LOGI("handacts: %d ok, %d FAILED", gOk, gFailed);
    return gFailed ? 1 : 0;
}
