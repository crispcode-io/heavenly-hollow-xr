#include "game/thumb_gesture.h"
#include "game/hand_filter.h"

namespace {
struct Contact {
    float arc = 0, gap = 0, tipGap = 0;
    vec3 thumb, tangent;
    bool thumbSide = false;
};

// Project onto the three phalanges, preserving arc length around both finger joints.
// Distances are fractions of this index finger's length. A signed gap of zero means
// the two pads touch. Corrected joint radii come from fitHandRadii at the input boundary.
bool measure(const HandSkeleton &hand, Contact &contact) {
    Pose palm;
    if (!hand.valid || !handFrame(hand, palm))
        return false;
    const vec3 thumb = hand.p[HJ_ThumbTip];
    float total = 0, nearest = 1.f;
    for (int j = HJ_IndexProx; j < HJ_IndexTip; ++j) {
        const vec3 bone = hand.p[j + 1] - hand.p[j];
        const float len = length(bone);
        if (len < .007f || len > .065f)
            return false;
        const vec3 tangent = bone / len;
        const float d = clampf(dot(thumb - hand.p[j], tangent), 0, len);
        const float separation = length(thumb - (hand.p[j] + tangent * d));
        if (separation < nearest) {
            nearest = separation;
            contact.arc = total + d;
            contact.gap = separation - hand.r[HJ_ThumbTip] - lerpf(hand.r[j], hand.r[j + 1], d / len);
            contact.tangent = palm.q.conj().rotate(tangent);
            const vec3 across = hand.p[HJ_IndexProx] - hand.p[HJ_MiddleProx];
            const vec3 radial = normalize(across - tangent * dot(across, tangent));
            contact.thumbSide = dot(thumb - hand.p[j] - tangent * d, radial) >= -.0015f;
        }
        total += len;
    }
    if (total < .043f || total > .135f)
        return false;
    contact.thumb = palm.inverseTransform(thumb) / total;
    contact.arc /= total;
    contact.gap /= total;
    contact.tipGap = (length(thumb - hand.p[HJ_IndexTip]) - hand.r[HJ_IndexTip] - hand.r[HJ_ThumbTip]) / total;
    return std::isfinite(contact.gap) && std::isfinite(contact.tipGap);
}
} // namespace

ThumbGesture::Result ThumbGesture::update(const HandSkeleton &hand, float dt) {
    Result result;
    Contact c;
    if (!(dt > 0 && dt <= .08f) || !measure(hand, c)) {
        reset();
        return result;
    }
    constexpr float touch = .050f, release = .125f;
    const bool lifted = c.gap > release;
    if (phase == NeedOpen) {
        openTime = lifted ? openTime + dt : 0;
        if (openTime >= .035f)
            phase = Ready;
        return result;
    }
    const vec3 pinchAt = (hand.p[HJ_ThumbTip] + hand.p[HJ_IndexTip]) * .5f;
    if (phase == Ready) {
        if (c.gap > touch)
            return result;
        elapsed = dt;
        if (c.arc >= .88f && c.tipGap <= touch) {
            phase = Tip;
            result.tipDown = true;
            result.holding = true;
            pinchStart = pinchNow = pinchAt;
            dragged = false;
        } else if (c.thumbSide && c.arc >= .12f && c.arc <= .80f) {
            phase = Side;
            previous = anchor = along = c.arc;
            thumbStart = c.thumb;
            initialTangent = c.tangent;
        } else
            reset(); // ambiguous glancing contact must separate before trying again
        return result;
    }
    if (phase == Tip) {
        if (lifted) {
            // A slow, careful pinch is still a tap; a pinch that travelled was a push.
            result.tapped = !dragged && elapsed >= .023f && elapsed <= kTapMax;
            reset();
            return result;
        }
        // The fingertips may roll a little while held: only a thumb that has clearly slid down the finger ends it.
        if (c.arc < .70f) {
            reset();
            return result;
        }
        elapsed += dt;
        // Follow the pinch point gently (the tracked tips tremble a millimetre or two).
        pinchNow = lerp(pinchNow, pinchAt, -std::expm1(-dt / .030f));
        const vec3 d = pinchNow - pinchStart;
        if (!dragged && length(d) >= kDragStart) dragged = true;
        result.holding = true;
        result.heldFor = elapsed;
        result.dragging = dragged;
        result.drag = d;
        return result;
    }
    if (lifted || !c.thumbSide || std::fabs(c.arc - previous) > .095f + dt * 5.5f) {
        reset();
        return result;
    }
    previous = c.arc;
    elapsed += dt;
    // Low-pass one scalar in finger space. Wrist translation/rotation cancels out.
    along = lerpf(along, c.arc, -std::expm1(-dt / .026f));
    const float displacement = along - anchor;
    const float thumbTravel = dot(c.thumb - thumbStart, initialTangent);
    // A thumb can rest on the finger for minutes. Let its baseline follow sub-threshold
    // drift, slowly enough that an intentional stroke still separates from that baseline.
    if (!direction && std::fabs(displacement) < .075f) {
        const float follow = -std::expm1(-dt / .38f);
        anchor = lerpf(anchor, along, follow);
        thumbStart = lerp(thumbStart, c.thumb, follow);
        initialTangent = normalize(lerp(initialTangent, c.tangent, follow));
    }
    if (!direction && elapsed >= .055f && std::fabs(displacement) >= .145f && displacement * thumbTravel > 0 &&
        std::fabs(thumbTravel) >= .078f) {
        direction = displacement > 0 ? 1 : -1;
        result.started = true;
    }
    result.slide = direction;
    return result;
}
