#include "game/hand_filter.h"
#include <cmath>
#include "game/demo.h"   // quatFromBasis

namespace {
// The share of the way a first-order low-pass with this cutoff moves toward its input in dt.
float alphaFor(float dt, float cut) {
    float tau = 1.f / (2.f * kPi * std::max(cut, 1e-3f));
    return 1.f / (1.f + tau / std::max(dt, 1e-5f));
}
bool finite(const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
}  // namespace

vec3 OneEuro3::step(const vec3& v, float dt, float minCut, float beta, float dCut) {
    if (!ok) { x = v; dx = {0, 0, 0}; ok = true; return x; }
    dx = lerp(dx, (v - x) / std::max(dt, 1e-5f), alphaFor(dt, dCut));
    x = lerp(x, v, alphaFor(dt, minCut + beta * length(dx)));
    return x;
}

quat OneEuroQ::step(quat v, float dt, float minCut, float beta, float dCut) {
    if (!ok) { q = v; w = {0, 0, 0}; ok = true; return q; }
    if (q.x * v.x + q.y * v.y + q.z * v.z + q.w * v.w < 0) v = {-v.x, -v.y, -v.z, -v.w};
    quat d = v * q.conj();   // the turn from where it was to where it is
    float s = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    vec3 axis = s > 1e-9f ? vec3(d.x, d.y, d.z) / s : vec3(0, 0, 0);
    vec3 wv = axis * (2.f * std::atan2(s, std::fabs(d.w)) / std::max(dt, 1e-5f));
    w = lerp(w, wv, alphaFor(dt, dCut));
    q = normalize(slerp(q, v, alphaFor(dt, minCut + beta * length(w))));
    return q;
}

bool handFrame(const HandSkeleton& s, Pose& out) {
    for (int j = 0; j < kHandJoints; ++j)
        if (!finite(s.p[j])) return false;
    // From the joints that move together (the palm, the wrist, the metacarpals and the knuckles),
    // averaged where it can be, so the frame trembles less than any one joint does.
    const vec3 knuckles = (s.p[HJ_IndexProx] + s.p[HJ_MiddleProx] + s.p[HJ_RingProx] + s.p[HJ_LittleProx]) * 0.25f;
    vec3 back = s.p[HJ_Wrist] - knuckles;
    float len = length(back);
    if (len < 0.04f || len > 0.16f) return false;   // wrist to knuckles: 7-10 cm on a real hand
    vec3 z = back / len;
    const vec3 side = (s.p[HJ_LittleProx] + s.p[HJ_LittleMeta]) - (s.p[HJ_IndexProx] + s.p[HJ_IndexMeta]);
    vec3 y = cross(z, side * 0.5f);
    float ly = length(y);
    if (ly < 0.012f) return false;                    // the knuckles have collapsed into a line
    y = y / ly;
    const int rigid[] = {HJ_Palm, HJ_Wrist, HJ_IndexMeta, HJ_MiddleMeta, HJ_RingMeta, HJ_LittleMeta, HJ_IndexProx, HJ_MiddleProx, HJ_RingProx, HJ_LittleProx};
    vec3 c(0, 0, 0);
    for (int j : rigid) c += s.p[j];
    out = {c * 0.1f, normalize(quatFromBasis(cross(y, z), y, z))};
    return true;
}

void HandFilter::reset() {
    state_ = State::None;
    out_.valid = false;
    root_.ok = rot_.ok = false;
    for (OneEuro3& l : local_) l.ok = false;
    blendT_ = 0;
    prevOk_ = false;
    vel_ = {0, 0, 0};
    lostFor_ = 0;
    track_ = 0;
}

HandSkeleton HandFilter::build(const Pose& f, const vec3* local, const float* r) const {
    HandSkeleton s;
    s.valid = true;
    for (int j = 0; j < kHandJoints; ++j) {
        s.p[j] = f.transform(local[j]);
        s.r[j] = r[j];
    }
    return s;
}

const HandSkeleton& HandFilter::step(const HandSkeleton* raw, float dt, const HandTuning& tune) {
    rodeOut = letGo = false;
    Pose f;
    bool seen = raw && raw->valid && handFrame(*raw, f);
    // A jump no hand could make in one frame (15 cm: 13 m/s at 90 Hz) from where it really was (not
    // where it is shown, which lags on purpose while it blends back) is a glitch: ridden out like a
    // loss. If the hand is still there next frame it is taken, blended to like any return.
    if (seen && state_ == State::Tracked && length(f.p - realP_) > 0.15f) seen = false;

    if (seen) {
        vec3 local[kHandJoints];
        for (int j = 0; j < kHandJoints; ++j) local[j] = f.inverseTransform(raw->p[j]);
        const bool back = state_ == State::Coasting;
        if (state_ != State::Tracked) {
            // Start the filters on the real hand (a filter dragged from an old pose would smear it).
            root_.ok = rot_.ok = false;
            for (OneEuro3& l : local_) l.ok = false;
            prevOk_ = false;
        }
        Pose ff = f;
        vec3 fl[kHandJoints];
        for (int j = 0; j < kHandJoints; ++j) fl[j] = local[j];
        if (tune.smooth) {
            ff.p = root_.step(f.p, dt, tune.rootMinCut, tune.rootBeta, tune.dCut);
            ff.q = rot_.step(f.q, dt, tune.rotMinCut, tune.rotBeta, tune.dCut);
            for (int j = 0; j < kHandJoints; ++j) fl[j] = local_[j].step(local[j], dt, tune.fingerMinCut, tune.fingerBeta, tune.dCut);
        }
        if (back) {
            // Back after a short loss: start from the hand as it was held and blend to the real one,
            // at no more than a brisk hand's speed, so what it holds is carried there, not thrown.
            offP_ = frame_.p - ff.p;
            offQ_ = normalize(frame_.q * ff.q.conj());
            for (int j = 0; j < kHandJoints; ++j) offL_[j] = shownLocal_[j] - fl[j];
            lastJump = length(out_.p[HJ_Palm] - ff.transform(fl[HJ_Palm]));
            blendLen_ = clampf(lastJump / std::max(tune.reacquireSpeed, 0.05f), tune.reacquireMin, tune.reacquireMax);
            blendT_ = blendLen_;
            rodeOut = true;
            lastGap = lostFor_;
        }
        Pose shown = ff;
        vec3 sl[kHandJoints];
        for (int j = 0; j < kHandJoints; ++j) sl[j] = fl[j];
        if (blendT_ > 0) {
            float w = clampf(blendT_ / std::max(blendLen_, 1e-4f), 0.f, 1.f);
            w = w * w * (3.f - 2.f * w);
            shown.p = ff.p + offP_ * w;
            shown.q = normalize(slerp(quat(), offQ_, w) * ff.q);
            for (int j = 0; j < kHandJoints; ++j) sl[j] = fl[j] + offL_[j] * w;
            blendT_ = std::max(0.f, blendT_ - dt);
        }
        frame_ = shown;
        realP_ = f.p;
        for (int j = 0; j < kHandJoints; ++j) shownLocal_[j] = sl[j];
        out_ = build(shown, sl, raw->r);
        // How fast the hand is going, for riding out the next loss.
        if (prevOk_) vel_ = lerp(vel_, (shown.p - prevP_) / std::max(dt, 1e-5f), 1.f - std::exp(-dt / 0.05f));
        else vel_ = {0, 0, 0};
        prevP_ = shown.p;
        prevOk_ = true;
        state_ = State::Tracked;
        lostFor_ = 0;
        track_ = 1;
        return out_;
    }

    if (state_ == State::None) {
        out_.valid = false;
        return out_;
    }
    if (state_ == State::Tracked) {
        // A loss begins: hold the hand where it was last seen, going the way it was going.
        coastFrame_ = frame_;
        float sp = length(vel_);
        coastVel_ = sp > 1.5f ? vel_ * (1.5f / sp) : vel_;
        lostFor_ = 0;
        state_ = State::Coasting;
    }
    lostFor_ += dt;
    if (tune.graceSec <= 0 || lostFor_ > tune.graceSec) {
        // A real loss: let go.
        letGo = true;
        lastGap = lostFor_;
        reset();
        return out_;
    }
    const float tau = std::max(tune.carryTau, 1e-3f);
    vec3 d = coastVel_ * (tau * (1.f - std::exp(-lostFor_ / tau)));
    float dl = length(d);
    if (dl > tune.carryMax) d = d * (tune.carryMax / dl);
    frame_ = {coastFrame_.p + d, coastFrame_.q};
    out_ = build(frame_, shownLocal_, out_.r);
    track_ = 1.f - lostFor_ / tune.graceSec;
    prevOk_ = false;
    return out_;
}
