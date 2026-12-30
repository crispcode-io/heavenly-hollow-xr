// Synthetic hand trajectories in physical space, feeding the same recognizer and visit as the Pico.
#include "core/log.h"
#include "game/demo.h"
#include "game/garden_walk.h"
#include <cmath>
#include <limits>

namespace {
HandSkeleton sample(int h, float arc, float lift, float scale, const Pose &wrist, float curl = .28f) {
    const float curls[5] = {0, curl, .30f, .36f, .41f};
    auto sk = makeHand({}, h == 1, curls, 0);
    const vec3 radial = normalize(sk.p[HJ_IndexProx] - sk.p[HJ_MiddleProx]);
    float len = 0;
    for (int j = HJ_IndexProx; j < HJ_IndexTip; ++j)
        len += length(sk.p[j + 1] - sk.p[j]);
    float d = arc * len;
    for (int j = HJ_IndexProx; j < HJ_IndexTip; ++j) {
        const vec3 bone = sk.p[j + 1] - sk.p[j];
        const float size = length(bone);
        if (d <= size || j + 1 == HJ_IndexTip) {
            sk.p[HJ_ThumbTip] = sk.p[j] + bone * clampf(d / size, 0, 1) + radial * (.014f + lift);
            break;
        }
        d -= size;
    }
    for (int j = 0; j < kHandJoints; ++j) {
        sk.p[j] = wrist.transform(sk.p[j] * scale);
        sk.r[j] *= scale;
    }
    return sk;
}
} // namespace

int checkThumbNavigation(Game &g, GardenWalk walk, FrameInput input, int &passed) {
    int failed = 0;
    auto check = [&](bool success, const char *desc) {
        if (success)
            ++passed;
        else
            ++failed;
        LOGI("gardenwalk: %s %s", success ? "PASS" : "FAIL", desc);
    };
    // Try the same gesture with small and large hands, moving and rolling the wrist, on different trackers.
    for (int hz : {30, 72, 90, 120})
        for (int h : {0, 1})
            for (float scale : {.78f, 1.23f}) {
                const float dt = 1.f / hz;
                for (int sign : {-1, 1}) {
                    ThumbGesture thumb;
                    int starts = 0, taps = 0, held = 0;
                    for (int n = 0; n < hz; ++n) {
                        const float t = n * dt;
                        Pose wrist{{.19f * t, .058f * std::sin(t), -.17f * t}, quat::axisAngle({.6f, .4f, .3f}, t * 1.65f)};
                        const float arc = .47f + sign * .24f * saturate((t - .22f) / .16f) + .012f * std::sin(n * 1.66f);
                        auto r = thumb.update(sample(h, arc, (t < .15f || t > .80f) ? .04f : 0.f, scale, wrist), dt);
                        starts += r.started;
                        taps += r.tapped;
                        if (t > .50f && t < .74f && r.slide == sign)
                            ++held;
                        if (t > .81f && r.slide)
                            ++taps;
                    }
                    check(starts == 1 && taps == 0 && held > hz * .18f,
                          "one signed slide and clean release across frame rates, wrist rotations and hand sizes");
                }
            }
    ThumbGesture thumb;
    bool phantom = false;
    for (int n = 0; n < 120; ++n) {
        const Pose wrist{{.006f * n, .002f * n, -.002f * n}, quat::axisAngle({.4f, 1, .2f}, .012f * n)};
        auto r = thumb.update(sample(1, .48f + .018f * std::sin(n), n < 10 ? .04f : 0.f, 1, wrist), 1.f / 90);
        phantom |= r.started || r.tapped;
    }
    check(!phantom, "moving the entire hand and millimetre-scale tremor never start a walk");
    for (int n = 0; n < 650; ++n) {
        const float arc = .48f + .21f * n / 650;
        phantom |= thumb.update(sample(1, arc, 0, 1, {}), 1.f / 90).started;
    }
    check(!phantom, "slow baseline drift during a long thumb rest cannot start travel");
    auto invalid = sample(1, .48f, 0, 1, {});
    invalid.p[HJ_IndexDist].x = std::numeric_limits<float>::quiet_NaN();
    thumb.update(invalid, 1.f / 72);
    for (int n = 0; n < 30; ++n)
        phantom |= thumb.update(sample(1, .45f + .26f * n / 30, 0, 1, {}), 1.f / 72).slide != 0;
    check(!phantom, "an invalid joint cancels input and a reacquired closed hand must open first");

    thumb.reset();
    const vec3 fixed = sample(1, .47f, 0, 1, {}, .15f).p[HJ_ThumbTip];
    bool foldedSlide = false;
    for (int n = 0; n < 80; ++n) {
        auto joints = sample(1, .47f, n < 6 ? .04f : 0, 1, {}, .15f + .34f * saturate((n - 10) / 42.f));
        if (n >= 6)
            joints.p[HJ_ThumbTip] = fixed;
        foldedSlide |= thumb.update(joints, 1.f / 90).started;
    }
    check(!foldedSlide, "curling the index under a stationary thumb cannot start locomotion");
    for (int h : {0, 1}) {
        Rng noise(650 + h);
        ThumbGesture noisy;
        int starts = 0, taps = 0;
        for (int n = 0; n < 720; ++n) {
            const int phase = n % 180;
            const float arc = .42f + .26f * saturate((phase - 60) / 25.f);
            auto joints = sample(h, arc, phase < 20 || phase > 155 ? .045f : 0.f, 1, {}, .38f);
            for (auto &p : joints.p)
                p += vec3{noise.range(-.0017f, .0017f), noise.range(-.0017f, .0017f), noise.range(-.0017f, .0017f)};
            if (phase == 120)
                joints.valid = false;
            auto response = noisy.update(joints, 1.f / 90);
            starts += response.started;
            taps += response.tapped;
        }
        check(starts == 4 && taps == 0,
              "independent noise on every joint and mid-hold dropouts preserve four deliberate strokes");
    }
    const vec3 resting = input.head.p + vec3{0, -.30f, -.13f};
    input.hands[0] = input.hands[1] = {};
    auto hand = [&](int h, float arc, float gap) {
        auto &hi = input.hands[h];
        hi.valid = hi.bare = true;
        hi.skel = sample(h, arc, gap, 1, {resting + vec3{h ? .13f : -.13f, 0, 0}, {}});
    };
    auto step = [&](int n) {
        while (n-- > 0)
            walk.update(g, input, true);
    };
    auto stroke = [&](int h, int sign) {
        hand(h, .48f, .04f);
        step(5);
        hand(h, .48f, 0);
        step(5);
        for (int i = 1; i <= 12; ++i) {
            hand(h, .48f + sign * .25f * i / 12, 0);
            step(1);
        }
    };
    // Picking nearby turf uses a world-space eye ray. Selecting it never relocates either eye.
    const Pose eyeBefore = walk.view(input.head);
    const vec2 patch{walk.bed.x + .011f, walk.bed.y};
    const vec3 soil = g.simToWorld({patch.x, g.sim.surfaceAt(patch.x, patch.y), patch.y});
    input.eyeAimValid = true;
    input.eyeAim = {input.head.p, lookRotation(normalize(walk.view({}).q.conj().rotate(soil - eyeBefore.p)))};
    hand(0, 1, .04f);
    step(6);
    const bool sawSoil = walk.aimedSoil;
    hand(0, 1, 0);
    step(4);
    hand(0, 1, .04f);
    step(8);
    check(sawSoil && std::hypot(walk.bed.x - patch.x, walk.bed.y - patch.y) < .005f &&
              length(walk.view(input.head).p - eyeBefore.p) < .00001f,
          "tapping a nearby patch selects the work site without moving");
    // A pinch held still is a tool held down (dig deeper, keep spraying), never a walk.
    hand(1, 1, .04f);
    step(6);
    hand(1, 1, 0);
    step(40);
    hand(1, 1, .04f);
    step(4);
    check(length(walk.view(input.head).p - eyeBefore.p) < .00001f,
          "a pinch held still does not move the player");
    hand(1, .70f, .04f);
    step(8);
    const vec3 forward = eyeBefore.q.rotate({0, 0, -1});
    const vec3 body = normalize(vec3{forward.x, 0, forward.z});
    const vec3 before = walk.view(input.head).p;
    input.head.q = quat::axisAngle({0, 1, 0}, kPi * .46f) * input.head.q;
    input.eyeAimValid = true;
    input.eyeAim = {input.head.p, lookRotation(normalize(walk.marker(GardenWalk::Table).p - input.head.p))};
    stroke(1, 1);
    step(32);
    const vec3 at = walk.view(input.head).p;
    const vec3 delta{at.x - before.x, 0, at.z - before.z};
    check(length(delta) > .005f && dot(normalize(delta), body) > .995f,
          "walking follows the original body heading while head and eyes look elsewhere");
    hand(1, .73f, .04f);
    step(30);
    check(length(walk.view(input.head).p - at) < .00001f && walk.stop != GardenWalk::Table,
          "lifting stops immediately and looking at Home during a stroke never travels");
    input.head.p += vec3{.045f, .022f, .014f}; // lean before turning
    const Pose preTurn = walk.view(input.head);
    stroke(0, 1);
    step(40);
    const Pose postTurn = walk.view(input.head);
    const quat expected = quat::axisAngle({0, 1, 0}, 20 * kPi / 180.f);
    check(length(preTurn.p - postTurn.p) < .00001f &&
              length(postTurn.q.rotate({0, 0, -1}) - expected.rotate(preTurn.q.rotate({0, 0, -1}))) < .0001f,
          "one held left stroke turns exactly twenty degrees about the eyes");
    const Pose rightEye = {input.head.transform({.032f, 0, 0}), input.head.q};
    check(length(walk.view(rightEye).p - postTurn.transform({.032f / walk.scale(), 0, 0})) < .00001f,
          "snap turn rotates the stereo eye baseline around the leaned head");
    auto shifted = walk;
    const Pose change = {{.12f, .01f, -.05f}, quat::axisAngle({0, 1, 0}, .48f)};
    shifted.recenter(change);
    const Pose afterRecenter = shifted.view(change * input.head);
    check(length(afterRecenter.p - change.transform(postTurn.p)) < .00001f &&
              length(afterRecenter.q.rotate({0, 0, -1}) - (change.q * postTurn.q).rotate({0, 0, -1})) < .00001f,
          "runtime origin changes preserve both the turned viewpoint and its orientation");
    hand(0, .73f, .04f);
    step(8);
    stroke(1, -1);
    step(28);
    const vec3 backwards = walk.view(input.head).p - postTurn.p;
    check(dot(backwards, expected.rotate(body)) < -.005f, "backward slide follows the deliberately turned heading");
    input.hands[1] = {};
    step(1);
    const vec3 lost = walk.view(input.head).p;
    hand(1, .32f, 0);
    step(18);
    check(length(lost - walk.view(input.head).p) < .00001f,
          "lost tracking stops travel and a still-touching thumb cannot resume it");

    // Pinch and push: the walking hand's pinch, pushed the way to go, walks there: forward, sideways and back.
    {
        auto pushWalk = walk;
        auto in = input;
        in.hands[0] = in.hands[1] = {};
        in.eyeAimValid = false;
        const vec3 rest = in.head.p + vec3{.13f, -.30f, -.13f};
        auto put = [&](int h, vec3 at, bool pinch) {
            auto& hi = in.hands[h];
            hi.valid = hi.bare = true;
            hi.skel = sample(h, 1.f, pinch ? 0.f : .04f, 1, {at, {}});
        };
        auto go = [&](int h, vec3 push, int hold) {
            put(h, rest, false);
            for (int n = 0; n < 6; ++n) pushWalk.update(g, in, true);
            put(h, rest, true);
            for (int n = 0; n < 2; ++n) pushWalk.update(g, in, true);
            for (int n = 1; n <= 8; ++n) { put(h, rest + push * (n / 8.f), true); pushWalk.update(g, in, true); }
            const vec3 from = pushWalk.view(in.head).p;
            for (int n = 0; n < hold; ++n) pushWalk.update(g, in, true);
            const vec3 to = pushWalk.view(in.head).p;
            put(h, rest + push, false);
            pushWalk.update(g, in, true);
            const vec3 stopped = pushWalk.view(in.head).p;
            for (int n = 0; n < 10; ++n) pushWalk.update(g, in, true);
            put(h, rest, false);
            for (int n = 0; n < 4; ++n) pushWalk.update(g, in, true);
            return std::make_pair(to - from, length(pushWalk.view(in.head).p - stopped));
        };
        auto expect = [&](vec3 physical) {   // the garden direction a physical push means, on the ground
            vec3 d = pushWalk.view({in.head.p + physical, in.head.q}).p - pushWalk.view(in.head).p;
            const vec3 up = g.boxPose.q.rotate({0, 1, 0});
            d -= up * dot(d, up);
            return normalize(d);
        };
        // Relative to where the player faces now (the head was turned by the checks above).
        vec3 face = in.head.q.rotate({0, 0, -1});
        face.y = 0;
        face = normalize(face);
        const vec3 ahead = face * .06f, aside = cross(face, vec3{0, 1, 0}) * .06f, toward = face * -.06f;
        auto [fwdMove, fwdDrift] = go(1, ahead, 40);
        check(length(fwdMove) > .004f && dot(normalize(fwdMove), expect(ahead)) > .97f && fwdDrift < 1e-5f,
              "pinching and pushing forward walks forward, and letting go stops at once");
        auto [sideMove, sideDrift] = go(1, aside, 40);
        check(length(sideMove) > .004f && dot(normalize(sideMove), expect(aside)) > .97f && sideDrift < 1e-5f,
              "pushing the pinch to the side steps sideways");
        auto [backMove, backDrift] = go(1, toward, 40);
        check(length(backMove) > .004f && dot(normalize(backMove), expect(toward)) > .97f && backDrift < 1e-5f,
              "pulling the pinch back toward the body backs up");
        const int turnsBefore = pushWalk.snapTurns;
        const Pose beforeTurn = pushWalk.view(in.head);
        go(0, aside * .7f, 10);
        const Pose afterTurn = pushWalk.view(in.head);
        check(pushWalk.snapTurns == turnsBefore + 1 && length(afterTurn.p - beforeTurn.p) < .00001f,
              "the other hand's pinch nudged to the side turns once, about the eyes");
        check((g.walkTaught & Game::kWalkAll) == Game::kWalkAll, "the coach marks forward, back, sideways and turning as learned");
        // Controllers: the left stick walks and steps sideways; the right stick turns.
        auto pad = pushWalk;
        auto pin = in;
        pin.hands[0] = pin.hands[1] = {};
        for (int h = 0; h < 2; ++h) {
            pin.hands[h].valid = pin.hands[h].aimValid = true;
            pin.hands[h].grip = pin.hands[h].aim = {in.head.p + vec3{h ? .15f : -.15f, -.35f, -.12f}, quat()};
        }
        pad.update(g, pin, true);
        const vec3 p0 = pad.view(pin.head).p;
        pin.hands[0].stick = {0, 1};
        for (int n = 0; n < 40; ++n) pad.update(g, pin, true);
        pin.hands[0].stick = {};
        pad.update(g, pin, true);
        const vec3 p1 = pad.view(pin.head).p;
        pin.hands[0].stick = {1, 0};
        for (int n = 0; n < 40; ++n) pad.update(g, pin, true);
        const vec3 p2 = pad.view(pin.head).p;
        pin.hands[0].stick = {};
        pad.update(g, pin, true);
        const vec3 fwdStep = p1 - p0, sideStep = p2 - p1;
        check(length(fwdStep) > .004f && length(sideStep) > .004f && std::fabs(dot(normalize(fwdStep), normalize(sideStep))) < .1f,
              "the left stick walks forward and steps sideways at right angles");
        const int padTurns = pad.snapTurns;
        pin.hands[1].stick = {.9f, 0};
        for (int n = 0; n < 20; ++n) pad.update(g, pin, true);
        pin.hands[1].stick = {};
        pad.update(g, pin, true);
        check(pad.snapTurns == padTurns + 1, "the right stick turns once per push");
    }
    // Eye and head aim at different labels. The target is captured at the tap's contact edge.
    hand(0, 1, .04f);
    step(6);
    walk.openMenu(input.head);
    auto look = [&](int id) { input.eyeAim = {input.head.p, lookRotation(normalize(walk.marker(id).p - input.head.p))}; };
    look(GardenWalk::Map);
    hand(0, 1, 0);
    step(4);
    look(GardenWalk::Table);
    hand(0, 1, .04f);
    step(22);
    check(walk.open && walk.stop != GardenWalk::Table,
          "a fingertip tap opens the label seen at contact even after the eyes shift to Home");
    return failed;
}
