// Bare-hand navigation uses fresh, observed joints in metres. Never feed coasting poses here.
#pragma once
#include "game/hands.h"

class ThumbGesture {
  public:
    // A tap may be slow: a player who brings the fingertips together carefully and holds them for most of a second
    // still selects, as long as the hand stays where it was (2026-11-27, Justin: "someone doesn't need to be quick").
    static constexpr float kTapMax = 1.20f;
    // Pinch and push (2026-11-27): held fingertips that travel this far from where they met become a drag, a
    // joystick in the air. A drag never taps.
    static constexpr float kDragStart = .022f;
    struct Result {
        int slide = 0;        // signed direction while held, zero on lift
        bool started = false; // one edge per side stroke
        bool tipDown = false; // capture the selection target here
        bool tapped = false;  // commit that target on a clean release
        bool holding = false; // fingertips together right now
        float heldFor = 0;    // seconds they have been together
        bool dragging = false;// the pinch has moved past kDragStart: a push, not a tap
        vec3 drag{};          // where the pinch is from where it began (tracking space, metres)
    };
    Result update(const HandSkeleton &hand, float dt);
    void reset() { *this = {}; }
    bool inContact() const { return phase == Side || phase == Tip; }
    bool pinching() const { return phase == Tip; }

  private:
    enum Phase { NeedOpen, Ready, Side, Tip } phase = NeedOpen;
    float elapsed = 0, openTime = 0, anchor = 0, along = 0, previous = 0;
    vec3 thumbStart, initialTangent;
    vec3 pinchStart{}, pinchNow{};
    bool dragged = false;
    int direction = 0;
};
