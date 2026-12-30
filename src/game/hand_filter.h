// Steady bare hands: what is done to the tracked joints before the game reads a gesture from them.
//
// Hand tracking drops out for a few frames at a time, its joints tremble by a few millimetres, and a gesture value sitting at its threshold
// flickers. Each of those used to let go of whatever the hand held. So, per hand:
//  - a short loss is ridden out: the last good hand is held (carried on a little by its speed, then
//    slowing to a stop) for a grace period; only a loss longer than that lets go;
//  - when the hand comes back it is blended from where it was held to where it really is, so
//    nothing it holds snaps or is flung;
//  - the joints are smoothed by One Euro filters (Casiez et al., CHI 2012): a low-pass whose cutoff
//    rises with speed, so a still hand is steady and a fast one keeps up. The hand's own frame (palm
//    position and orientation) and each joint's place in that frame are filtered separately: moving
//    the whole hand fast adds no lag to the fingers, and finger tremble is smoothed even then;
//  - gesture decisions (grab, pinch, the fist, a free hand, palm up) are held with hysteresis and a
//    short debounce: GestureLatch.
// Every part can be switched off (HandTuning; debug.sandbox.hand* on the headset), to compare.
#pragma once
#include "game/hands.h"

struct HandTuning {
    float graceSec = 0.40f;   // a lost hand is held this long before it lets go; 0: the old 0.25 s freeze, nothing bridged
    bool smooth = true;       // One Euro smoothing of the joints
    bool steady = true;       // hysteresis and debounce on gesture decisions
    bool radii = true;        // never trust runtime radii that are all the same (or don't taper like a hand's)
    // One Euro parameters: cutoff (Hz) = minCut + beta * speed (m/s, or rad/s for the orientation).
    // Chosen with --script handtest (2026-11-16): on a still hand with 1.5-2.5 mm of tremble a fingertip
    // wobbles 0.7 mm a frame instead of 6.6, and a hand moving faster than 15 cm/s lags 3.3 mm.
    float rootMinCut = 1.6f, rootBeta = 30.f;     // the hand's frame: position
    float rotMinCut = 1.6f, rotBeta = 2.5f;       // the hand's frame: orientation
    float fingerMinCut = 1.5f, fingerBeta = 12.f; // each joint's place in that frame
    float dCut = 1.5f;                            // how fast the speed estimate follows
    // Coming back: blend from the held hand to the real one at this speed (m/s), in this range of time.
    float reacquireSpeed = 0.5f, reacquireMin = 0.06f, reacquireMax = 0.35f;
    // While held, the hand carries on at its last speed, slowing with this time constant, at most this far.
    float carryTau = 0.06f, carryMax = 0.025f;
    void allOff() { graceSec = 0; smooth = steady = radii = false; }
};

// A first-order low-pass whose cutoff rises with speed.
struct OneEuro3 {
    vec3 x, dx;
    bool ok = false;
    vec3 step(const vec3& v, float dt, float minCut, float beta, float dCut);
};
struct OneEuroQ {
    quat q;
    vec3 w;   // angular velocity (rad/s), filtered as a vector so tremble averages out
    bool ok = false;
    quat step(quat v, float dt, float minCut, float beta, float dCut);
};

// A yes/no read from a hand, held steady. on/off are the conditions to switch (with hysteresis
// between them); holdOn/holdOff how long each must persist first (debounce).
struct GestureLatch {
    bool state = false;
    float t = 0;      // how long the condition to switch has held
    int flips = 0;    // switches while the hand was tracked (for tests)
    bool update(bool on, bool off, float holdOn, float holdOff, float dt) {
        bool want = state ? !off : on;
        if (want == state) { t = 0; return state; }
        t += dt;
        if (t >= (state ? holdOff : holdOn) - 1e-6f) { state = want; t = 0; ++flips; }
        return state;
    }
    // Thresholds on a value: on above `on`, off below `off`.
    bool above(float v, float on, float off, float holdOn, float holdOff, float dt) { return update(v > on, v <= off, holdOn, holdOff, dt); }
    bool below(float v, float on, float off, float holdOn, float holdOff, float dt) { return update(v < on, v >= off, holdOn, holdOff, dt); }
    // No steadying: take the raw decision (still counted, so before and after compare).
    bool set(bool v) { if (v != state) ++flips; state = v; t = 0; return state; }
    // Not a read of the hand (it is out of sight, or busy): follow without counting.
    bool quiet(bool v) { state = v; t = 0; return state; }
    void reset() { state = false; t = 0; }
};

class HandFilter {
public:
    enum class State : uint8_t { None, Tracked, Coasting };
    // One frame. raw: the bare hand the runtime saw this frame, or null if it saw none. Returns the
    // hand to use: valid while tracked and through the grace period after a loss.
    const HandSkeleton& step(const HandSkeleton* raw, float dt, const HandTuning& tune);
    void reset();
    State state() const { return state_; }
    bool active() const { return state_ != State::None; }
    float lostFor() const { return lostFor_; }     // seconds since the runtime last saw it
    float track() const { return track_; }         // 1 seen .. fading to 0 through the grace period
    float blending() const { return blendT_; }     // seconds of the come-back blend left
    // What happened last step (for logs and tests).
    bool rodeOut = false;    // a loss ended within the grace period
    bool letGo = false;      // a loss outlasted it
    float lastGap = 0;       // how long that loss was (s)
    float lastJump = 0;      // how far the held hand was from the real one on its return (m)

private:
    State state_ = State::None;
    HandSkeleton out_;
    // The hand as a frame (palm position, orientation) plus each joint's place in it.
    OneEuro3 root_;
    OneEuroQ rot_;
    OneEuro3 local_[kHandJoints];
    Pose frame_;              // the frame last output
    vec3 shownLocal_[kHandJoints];
    // The come-back blend: offsets from the real hand to the held one, faded out over blendLen_.
    vec3 offP_, offL_[kHandJoints];
    quat offQ_;
    float blendT_ = 0, blendLen_ = 0;
    // Riding out a loss.
    Pose coastFrame_;
    vec3 coastVel_, vel_, prevP_;
    bool prevOk_ = false;
    float lostFor_ = 0, track_ = 0;
    vec3 realP_;              // the palm where the tracker last put it (unsmoothed, unblended)
    HandSkeleton build(const Pose& f, const vec3* local, const float* r) const;
};

// The hand's own frame from its joints alone: origin at the middle of the palm's joints (palm, wrist,
// metacarpals, knuckles), -Z toward the fingers, +Y out of one side of the palm (the same on either
// hand: only consistency matters here). Returns false if the joints are degenerate (not finite, all
// in one place, or not the size of a hand): such a frame is treated as a drop-out.
bool handFrame(const HandSkeleton& s, Pose& out);
