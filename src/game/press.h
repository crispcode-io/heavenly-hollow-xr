// A push button pressed by a fingertip (or a controller's tip): the bench, the settings panel.
//
// It sinks with the finger, fires once when the finger has pushed it through half its travel, and can
// fire again only when the finger has pulled back out by 15 mm. The firing is the crossing itself (the
// tip's path from the last frame to this one passing the half-travel plane, going in, inside the
// button's outline), so how fast the finger moves does not matter: a poke that goes from in front of
// the button to behind the board in one frame fires, and a finger that creeps in, rests there and
// trembles fires once. A hand that arrives from the side or from behind never crosses that plane
// going in, so it presses nothing.
//
// Before 2026-11-17 a press was "the tip is inside a 21 mm slab at the face, and the button has been
// glowing a while", read every frame, with a third of a second before it could fire again: a fast poke
// was through the slab before the glow came up (no press), and a slow finger was still in it when the
// third of a second ran out (two presses). That reading is kept, behind `sinking = false`
// (debug.sandbox.buttonsink 0), to compare on a headset.
#pragma once
#include <algorithm>
#include <cmath>
#include "core/math.h"

// Project a head or controller ray onto the same labelled face used for near touch.
inline bool pointsAtButton(const Pose& ray, const Pose& face, vec2 half) {
    const vec3 origin = face.inverseTransform(ray.p);
    const vec3 dir = face.q.conj().rotate(ray.q.rotate({0, 0, -1}));
    if (origin.z <= 0 || dir.z >= -.01f) return false;
    const vec3 hit = origin - dir * (origin.z / dir.z);
    return std::fabs(hit.x) <= half.x && std::fabs(hit.y) <= half.y;
}

// A fingertip in the button's own frame: +Z out of its face toward the player, the face at z = 0.
struct PressTip {
    bool valid = false;
    vec3 l;
    float pad = 0;       // the touching surface is this far in front of the tracked point (a fingertip joint sits inside the finger)
    bool bare = false;
};

struct Press {
    static constexpr float kTravel = 0.006f;           // how far a button sinks (m)
    static constexpr float kFireAt = 0.5f * kTravel;   // it fires here
    static constexpr float kRearm = 0.015f;            // and again only after the finger is this far back out from there
    static constexpr float kMaxStep = 0.08f;           // a tip that moved further than this in a frame was not a finger moving (tracking jumped)

    float sink = 0;      // metres the face is pushed in right now (drawn)
    bool down = false;   // pressed and still held in (buttons that have to be held read this)
    bool armed = true;   // may fire
    int by = -1;         // the hand that fired it last
    int fires = 0;       // how often it has fired (tests)
    vec3 prev[2];
    bool prevOk[2] = {false, false};
    float cool = 0;      // the old reading's third of a second

    // One frame. half: the button's half size. hover: how lit it is (the old reading waits for 0.3).
    // Returns true on the frame it fires.
    bool update(const PressTip tips[2], vec2 half, float hover, float dt, bool sinking) {
        cool = std::max(0.f, cool - dt);
        if (!sinking) return updateOld(tips, half, hover);
        bool fired = false;
        float deepest = 0;
        bool held = false;
        for (int h = 0; h < 2; ++h) {
            const PressTip& t = tips[h];
            if (!t.valid) {
                prevOk[h] = false;
                if (by == h) armed = true;   // that hand has gone (or has picked something up)
                continue;
            }
            const float d = t.pad - t.l.z;   // how far the finger's pad is past the face at rest
            const bool over = std::fabs(t.l.x) < half.x && std::fabs(t.l.y) < half.y;
            if (armed && prevOk[h]) {
                const float d0 = t.pad - prev[h].z;
                const vec3 step = t.l - prev[h];
                if (d0 < kFireAt && d >= kFireAt && dot(step, step) < kMaxStep * kMaxStep) {
                    // Where the path passed the half-travel plane: inside the outline?
                    const float u = (kFireAt - d0) / std::max(d - d0, 1e-6f);
                    const float x = prev[h].x + step.x * u, y = prev[h].y + step.y * u;
                    if (std::fabs(x) < half.x && std::fabs(y) < half.y) {
                        fired = true;
                        armed = false;
                        down = true;
                        by = h;
                        ++fires;
                    }
                }
            }
            if (by == h && !armed) {
                // Back out by 15 mm, or right off the button to one side: it can be pressed again.
                const bool away = std::fabs(t.l.x) > half.x + kRearm || std::fabs(t.l.y) > half.y + kRearm;
                if (d <= kFireAt - kRearm || away) armed = true;
                if (over && d >= kFireAt - 0.002f) held = true;
            }
            if (over && d > 0 && d < 0.05f) deepest = std::max(deepest, d);
            prev[h] = t.l;
            prevOk[h] = true;
        }
        if (!held) down = false;
        // The face goes in with the finger and comes back out behind it (a little slower than a finger can leave).
        const float want = std::min(deepest, kTravel);
        sink = want > sink ? want : std::max(want, sink - dt * 0.06f);
        return fired;
    }

private:
    bool updateOld(const PressTip tips[2], vec2 half, float hover) {
        bool level = false;
        for (int h = 0; h < 2; ++h) {
            const PressTip& t = tips[h];
            prevOk[h] = false;
            if (!t.valid) continue;
            const bool over = std::fabs(t.l.x) < half.x && std::fabs(t.l.y) < half.y;
            // A fingertip presses with its pad and has to have been near a moment (the glow); a controller's tip just has to be there.
            if (t.bare) { if (over && t.l.z < 0.009f && t.l.z > -0.012f && hover > 0.3f) level = true; }
            else if (over && t.l.z < 0.004f && t.l.z > -0.02f) level = true;
        }
        sink = 0;
        armed = true;
        down = level;
        if (!level || cool > 0) return false;
        cool = 1.f / 3.f;
        ++fires;
        return true;
    }
};
