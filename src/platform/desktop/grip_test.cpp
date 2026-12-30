// "--script grip": how the scoop sits in a bare hand (2026-11-22, Justin: "when you pick up a shovel it doesn't fit
// correctly in the hand"). A hand reaches into the basket (the fan rises), comes down on the scoop's handle palm down
// with its fingers across it, closes into a fist, and lifts it in front of the eyes. Checks that it is held, that its
// handle lies in the fist (between the palm and the curled fingers, not out along them) and its blade comes out on
// the thumb's side; stills from the player's eyes and from the side.
#include <algorithm>
#include <cmath>
#include <string>
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/hands.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("grip test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
Pose gPalm;          // the hand's palm pose this frame (the camera follows it)
vec3 gHandleDir;     // where the scoop's handle pointed when the hand came down on it
}  // namespace

extern const int kGripTestFrames = 420;

void gripTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const vec3 fz = g.dock().q.rotate({0, 0, 1});
    yaw = std::atan2(fz.x, fz.z);
    tgt = f < 60 ? g.basketWorld().transform({0, 0.12f, 0}) : gPalm.p;
    pitch = -0.45f;
    dist = 0.45f;
    if (f >= 330) { yaw += 1.35f; pitch = -0.10f; dist = 0.32f; }   // from the side
    else if (f >= 230) { pitch = -0.55f; dist = 0.36f; }            // from the player's eyes
}

void gripTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    in.hands[0] = HandInput{};
    in.hands[1] = HandInput{};
    Tool& sc = g.tools[Tool::Scoop];
    float curl[5] = {0, 0, 0, 0, 0};
    // 1. Into the basket (the fan rises with the scoop in it).
    if (f < 60) {
        gPalm = {g.basketWorld().transform({0, 0.05f, 0}), g.dock().q};
        HandSkeleton sk = makeHand(gPalm, true, curl, 0.2f);
        in.hands[1].valid = true; in.hands[1].bare = true; in.hands[1].skel = sk;
        for (float& r : in.hands[1].skel.r) r = 0.015f;
        return;
    }
    // 2. Down on the handle, palm down, fingers across it; 3. the fist closes; 4. up in front of the eyes.
    if (f == 60) gHandleDir = sc.pose.q.rotate({0, 0, 1});
    vec3 hd = gHandleDir; hd.y = 0;
    hd = length(hd) > 1e-3f ? normalize(hd) : vec3(1, 0, 0);
    // The right hand's +X (toward the little finger, palm down) along the handle, toward its knob.
    const quat palmQ = quatFromBasis(hd, vec3(0, 1, 0), cross(hd, vec3(0, 1, 0)));
    const float close = clampf(float(f - 100) / 25.f, 0.f, 1.f);
    for (float& c : curl) c = close * 0.95f;
    curl[0] = close * 0.6f;   // the thumb wraps less
    vec3 at = sc.heldBy < 0 ? sc.pose.transform({0, 0.010f, -0.045f}) + vec3(0, 0.030f, 0) : gPalm.p;
    if (f >= 140) {   // lifted up in front of the eyes, the wrist relaxed (the hand turned a little thumb up)
        const vec3 eyesFront = g.dock().transform({0.10f, 0.32f, 0.20f});
        at = lerp(gPalm.p, eyesFront, std::min(1.f, float(f - 140) / 60.f) * 0.08f + (f > 200 ? 0.f : 0.f));
        if (f > 200) at = eyesFront;
    }
    Pose palm = {vec3(0, 0, 0), f >= 140 ? palmQ * quat::axisAngle({0, 0, 1}, -0.5f * std::min(1.f, float(f - 140) / 60.f)) : palmQ};
    HandSkeleton sk = makeHand(palm, true, curl, 0.15f);
    palm.p = at - sk.p[HJ_Palm] + (f < 140 ? vec3(0, 0, 0) : vec3(0, 0, 0));
    sk = makeHand(palm, true, curl, 0.15f);
    gPalm = {sk.p[HJ_Palm], palm.q};
    HandInput& hi = in.hands[1];
    hi.valid = true;
    hi.bare = true;
    hi.skel = sk;
    for (float& r : hi.skel.r) r = 0.015f;
    if (f == 135) check(sc.heldBy == 1, "the fist closed on the scoop's handle takes it", std::to_string(sc.heldBy));
    if (f == 228) {
        const HandPose& hp = g.handPose[1];
        // Where the handle runs and where the blade points, against the hand's own directions.
        const vec3 blade = sc.pose.q.rotate({0, 0, -1});
        const vec3 handle = sc.pose.transform({0, 0, -0.015f});   // the middle of the painted scoop's handle
        const vec3 bowl = sc.pose.transform({0, 0.02f, -0.135f});  // and of its bowl
        const float alongFingers = dot(blade, hp.fingers), towardThumb = dot(blade, hp.across * -1.f);
        const float inFist = length(handle - hp.palm), bowlFrom = length(bowl - hp.palm);
        // (2026-11-27, the fit grip) Out ahead of the fist, turned toward the thumb: the handle lies diagonally in the palm
        // and leaves it between the thumb and the index finger. (The trowel hold, fit grip off: mostly to the thumb.)
        const bool fit = ActTuning{}.fitGrip;
        check(fit ? alongFingers > 0.6f && towardThumb > 0.4f : towardThumb > 0.55f,
              fit ? "the blade comes out ahead of the fist, turned toward the thumb" : "the blade comes out on the thumb's side of the fist",
              "fingers " + std::to_string(alongFingers) + ", thumb " + std::to_string(towardThumb));
        check(inFist + 0.04f < bowlFrom, "and it is the handle that is in the hand, not the bowl",
              "handle " + std::to_string(inFist * 100.f) + " cm from the palm, bowl " + std::to_string(bowlFrom * 100.f) + " cm");
        shot = "eyes";
    }
    if (f == 300) shot = "eyes2";
    if (f == 380) shot = "side";
    if (f == kGripTestFrames - 2) LOGI("grip test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
