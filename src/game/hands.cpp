#include "game/hands.h"
#include <algorithm>
#include <cmath>
#include "game/demo.h"   // quatFromBasis

const HandBone kHandBoneList[kHandBones] = {
    {HJ_ThumbMeta, HJ_ThumbProx, 0, false}, {HJ_ThumbProx, HJ_ThumbDist, 0, false}, {HJ_ThumbDist, HJ_ThumbTip, 0, false},
    {HJ_IndexMeta, HJ_IndexProx, 1, true}, {HJ_IndexProx, HJ_IndexInter, 1, false}, {HJ_IndexInter, HJ_IndexDist, 1, false}, {HJ_IndexDist, HJ_IndexTip, 1, false},
    {HJ_MiddleMeta, HJ_MiddleProx, 2, true}, {HJ_MiddleProx, HJ_MiddleInter, 2, false}, {HJ_MiddleInter, HJ_MiddleDist, 2, false}, {HJ_MiddleDist, HJ_MiddleTip, 2, false},
    {HJ_RingMeta, HJ_RingProx, 3, true}, {HJ_RingProx, HJ_RingInter, 3, false}, {HJ_RingInter, HJ_RingDist, 3, false}, {HJ_RingDist, HJ_RingTip, 3, false},
    {HJ_LittleMeta, HJ_LittleProx, 4, true}, {HJ_LittleProx, HJ_LittleInter, 4, false}, {HJ_LittleInter, HJ_LittleDist, 4, false}, {HJ_LittleDist, HJ_LittleTip, 4, false},
};

namespace {
// The palm's own axes from joint positions alone (runtimes differ on joint orientations, and
// positions are what the tracker actually measures): z back toward the wrist, x toward the little
// finger on a right hand and toward the index on a left (as OpenXR's palm joint has it), y out
// of the back of the hand.
void palmAxes(const HandSkeleton& s, bool right, vec3& x, vec3& y, vec3& z) {
    vec3 fwd = normalize(s.p[HJ_MiddleProx] - s.p[HJ_Wrist]);
    vec3 side = s.p[HJ_LittleProx] - s.p[HJ_IndexProx];
    if (!right) side = side * -1.f;
    z = fwd * -1.f;
    y = normalize(cross(z, side));
    x = normalize(cross(y, z));
}

float fingerCurl(const HandSkeleton& s, int meta, int prox, int tip) {
    vec3 a = normalize(s.p[prox] - s.p[meta]);
    vec3 b = normalize(s.p[tip] - s.p[prox]);
    return clampf((0.95f - dot(a, b)) / 1.5f, 0.f, 1.f);
}
}  // namespace

bool radiiLookReal(const HandSkeleton& s) {
    // A hand tapers: the fingertip is clearly thinner than the palm, and under a centimetre.
    if (!(s.r[HJ_IndexTip] > 0.003f && s.r[HJ_IndexTip] < 0.0105f && s.r[HJ_Palm] > 0.006f && s.r[HJ_Palm] < 0.03f)) return false;
    // One radius for every joint is a placeholder, whatever its size (Galaxy XR's 10 mm passes the
    // ranges above). A real hand's fingertip is thinner than its knuckle.
    float lo = s.r[0], hi = s.r[0];
    for (int j = 1; j < kHandJoints; ++j) { lo = std::min(lo, s.r[j]); hi = std::max(hi, s.r[j]); }
    if (hi - lo < 0.0015f) return false;
    return s.r[HJ_IndexTip] < 0.92f * s.r[HJ_IndexProx];
}

bool fitHandRadii(HandSkeleton& s, bool strict, bool force) {
    if (!s.valid) return false;
    bool plausible = strict ? radiiLookReal(s)
                            : s.r[HJ_IndexTip] > 0.003f && s.r[HJ_IndexTip] < 0.0105f && s.r[HJ_Palm] > 0.006f && s.r[HJ_Palm] < 0.03f;
    if (plausible && !force) return false;
    // Wrist to middle fingertip along the bones (the same however the finger is curled); 190 mm
    // on the hand the radii below belong to.
    float len = length(s.p[HJ_MiddleMeta] - s.p[HJ_Wrist]) + length(s.p[HJ_MiddleProx] - s.p[HJ_MiddleMeta]) +
                length(s.p[HJ_MiddleInter] - s.p[HJ_MiddleProx]) + length(s.p[HJ_MiddleDist] - s.p[HJ_MiddleInter]) +
                length(s.p[HJ_MiddleTip] - s.p[HJ_MiddleDist]);
    float k = clampf(len / 0.190f, 0.75f, 1.30f);
    s.r[HJ_Palm] = 0.012f * k;
    s.r[HJ_Wrist] = 0.018f * k;
    const float thumb[4] = {0.0120f, 0.0105f, 0.0092f, 0.0082f};
    for (int j = 0; j < 4; ++j) s.r[HJ_ThumbMeta + j] = thumb[j] * k;
    const float finger[5] = {0.0110f, 0.0095f, 0.0085f, 0.0078f, 0.0070f};
    for (int f = 0; f < 4; ++f)
        for (int j = 0; j < 5; ++j) s.r[HJ_IndexMeta + f * 5 + j] = finger[j] * k * (f == 3 ? 0.88f : 1.f);
    return true;
}

HandPose readHand(const HandSkeleton& s, bool right) {
    HandPose h;
    vec3 x, y, z;
    palmAxes(s, right, x, y, z);
    h.palmOut = y * -1.f;
    h.fingers = z * -1.f;
    h.across = right ? x : x * -1.f;
    float thick = s.r[HJ_Palm] > 0.004f ? s.r[HJ_Palm] : 0.012f;
    h.palm = s.p[HJ_Palm] + h.palmOut * thick;
    // The thumb has one bone fewer: its curl is how far the tip has folded in toward the palm.
    h.curl[0] = fingerCurl(s, HJ_ThumbMeta, HJ_ThumbProx, HJ_ThumbTip);
    h.curl[1] = fingerCurl(s, HJ_IndexMeta, HJ_IndexProx, HJ_IndexTip);
    h.curl[2] = fingerCurl(s, HJ_MiddleMeta, HJ_MiddleProx, HJ_MiddleTip);
    h.curl[3] = fingerCurl(s, HJ_RingMeta, HJ_RingProx, HJ_RingTip);
    h.curl[4] = fingerCurl(s, HJ_LittleMeta, HJ_LittleProx, HJ_LittleTip);
    float d = length(s.p[HJ_ThumbTip] - s.p[HJ_IndexTip]);
    h.pinch = 1.f - smoothstep(0.018f, 0.050f, d);
    h.pinchPoint = (s.p[HJ_ThumbTip] + s.p[HJ_IndexTip]) * 0.5f;
    // A relaxed hand rests about a third curled; a grasp is clearly past that.
    float three = (h.curl[2] + h.curl[3] + h.curl[4]) / 3.f;
    h.grasp = clampf((three - 0.30f) / 0.50f, 0.f, 1.f);
    // Cupped: the four fingers gently curved and side by side.
    float four = (h.curl[1] + h.curl[2] + h.curl[3] + h.curl[4]) * 0.25f;
    float gap = length(s.p[HJ_IndexTip] - s.p[HJ_LittleTip]);
    h.cup = smoothstep(0.05f, 0.22f, four) * (1.f - smoothstep(0.45f, 0.75f, four)) * (1.f - smoothstep(0.075f, 0.105f, gap));
    return h;
}

Pose gripFromHand(const HandSkeleton& s, bool right) {
    vec3 x, y, z;
    palmAxes(s, right, x, y, z);
    // OpenXR grip: +X is the palm normal (into the right palm, out of the left), -Z runs from the
    // little finger to the thumb, +Y back toward the wrist.
    vec3 gx = right ? y : y * -1.f;
    vec3 gz = right ? x : x * -1.f;
    vec3 gy = cross(gz, gx);
    float thick = s.r[HJ_Palm] > 0.004f ? s.r[HJ_Palm] : 0.012f;
    return {s.p[HJ_Palm] - y * thick, normalize(quatFromBasis(gx, gy, gz))};
}

Pose holdFromHand(const HandSkeleton& s, bool right) {
    Pose g = gripFromHand(s, right);
    vec3 x, y, z;
    palmAxes(s, right, x, y, z);
    g.p = g.p - y * 0.014f - z * 0.012f;   // out of the palm by a handle's radius, toward the knuckles
    return g;
}

HandSkeleton makeHand(const Pose& palm, bool right, const float curl[5], float spread) {
    HandSkeleton s;
    s.valid = true;
    const float sx = right ? 1.f : -1.f;   // local +X is toward the little finger on a right hand
    auto put = [&](int j, vec3 l, float r) {
        s.p[j] = palm.transform({l.x * sx, l.y, l.z});
        s.r[j] = r;
    };
    put(HJ_Palm, {0, 0, 0}, 0.012f);
    put(HJ_Wrist, {0, 0, 0.058f}, 0.018f);
    // Fingers: metacarpal base, knuckle, then three bones that flex toward the palm (-Y).
    struct F { int meta; vec3 base, knuckle; float len[3]; float fan; };
    const F fs[4] = {
        {HJ_IndexMeta, {-0.016f, 0, 0.030f}, {-0.024f, 0, -0.032f}, {0.042f, 0.025f, 0.020f}, -1.0f},
        {HJ_MiddleMeta, {-0.004f, 0, 0.034f}, {-0.003f, 0, -0.036f}, {0.046f, 0.029f, 0.021f}, -0.25f},
        {HJ_RingMeta, {0.007f, 0, 0.034f}, {0.016f, 0, -0.031f}, {0.042f, 0.027f, 0.021f}, 0.45f},
        {HJ_LittleMeta, {0.017f, 0, 0.032f}, {0.033f, 0, -0.022f}, {0.032f, 0.019f, 0.019f}, 1.2f},
    };
    const float rad[4] = {0.0095f, 0.0085f, 0.0078f, 0.0070f};
    for (int f = 0; f < 4; ++f) {
        float c = clampf(curl[f + 1], 0.f, 1.f);
        put(fs[f].meta, fs[f].base, 0.012f);
        put(fs[f].meta + 1, fs[f].knuckle, rad[0]);
        const float flex[3] = {1.40f * c, 1.75f * c, 1.05f * c};
        float yaw = fs[f].fan * spread * (1.f - 0.8f * c);
        vec3 at = fs[f].knuckle;
        float bend = 0;
        for (int k = 0; k < 3; ++k) {
            bend += flex[k];
            vec3 dir = {std::sin(yaw) * std::cos(bend), -std::sin(bend), -std::cos(yaw) * std::cos(bend)};
            at = at + dir * fs[f].len[k];
            put(fs[f].meta + 2 + k, at, rad[k + 1]);
        }
    }
    // Thumb: out to the index side and a little below the palm; it folds across the palm as it curls.
    float c = clampf(curl[0], 0.f, 1.f);
    vec3 base = {-0.022f, -0.006f, 0.030f};
    vec3 open = normalize(vec3(-0.80f, -0.20f, -0.56f)), shut = normalize(vec3(0.05f, -0.55f, -0.83f));
    vec3 d0 = normalize(lerp(open, normalize(vec3(-0.45f, -0.45f, -0.77f)), c));
    vec3 d1 = normalize(lerp(open, shut, c));
    vec3 d2 = normalize(lerp(open, normalize(vec3(0.45f, -0.45f, -0.77f)), c));
    put(HJ_ThumbMeta, base, 0.012f);
    put(HJ_ThumbProx, base + d0 * 0.040f, 0.0105f);
    put(HJ_ThumbDist, base + d0 * 0.040f + d1 * 0.032f, 0.0092f);
    put(HJ_ThumbTip, base + d0 * 0.040f + d1 * 0.032f + d2 * 0.026f, 0.0082f);
    return s;
}

void buildHandMesh(const HandSkeleton& s, float inflate, Rgba body, MeshData& out, float cuffLen, Rgba cuffCol) {
    out.v.clear();
    out.i.clear();
    if (!s.valid) return;
    Rgba col = body;
    auto vert = [&](vec3 p, vec3 n) {
        Vertex v;
        v.px = p.x; v.py = p.y; v.pz = p.z;
        v.nx = n.x; v.ny = n.y; v.nz = n.z;
        v.r = col.r; v.g = col.g; v.b = col.b; v.a = col.a;
        out.v.push_back(v);
    };
    auto rad = [&](int j, bool palm) {
        float r = s.r[j] > 0.003f && s.r[j] < 0.04f ? s.r[j] : 0.009f;
        if (palm) r = std::max(r, 0.011f);
        return r * inflate;
    };
    const int seg = 10, rings = 6;
    bool done[kHandJoints] = {};
    // A tapered tube from a (radius ra) to c (radius rb); su, sw squash it across its two axes.
    auto tube = [&](vec3 a, vec3 c, float ra, float rb, vec3 u, vec3 w, float su, float sw) {
        uint32_t base = uint32_t(out.v.size());
        for (int k = 0; k <= seg; ++k) {
            float th = 2 * kPi * k / seg;
            vec3 n = u * (std::cos(th) * su) + w * (std::sin(th) * sw);
            vec3 nn = normalize(u * (std::cos(th) * sw) + w * (std::sin(th) * su));
            vert(a + n * ra, nn);
            vert(c + n * rb, nn);
        }
        for (int k = 0; k < seg; ++k) {
            uint32_t q = base + k * 2;
            out.i.insert(out.i.end(), {q, q + 2, q + 1, q + 2, q + 3, q + 1});
        }
    };
    if (cuffLen > 0) {
        // The cuff: a flattened sleeve from the heel of the hand back along the forearm, wider at its open end.
        col = cuffCol;
        vec3 back = normalize(s.p[HJ_Wrist] - s.p[HJ_MiddleProx]);
        vec3 side = s.p[HJ_LittleProx] - s.p[HJ_IndexProx];
        vec3 up = normalize(cross(back, side));
        vec3 across = normalize(cross(up, back));
        float half = std::max(0.5f * length(s.p[HJ_LittleMeta] - s.p[HJ_IndexMeta]) + rad(HJ_IndexMeta, true), 0.026f * inflate);
        vec3 a = s.p[HJ_Wrist] - back * 0.012f, c = s.p[HJ_Wrist] + back * cuffLen;
        tube(a, c, half * 0.98f, half * 1.06f, across, up, 1.f, 0.66f);
        // Closed at the open end, so nobody looks down an empty sleeve.
        uint32_t cb = uint32_t(out.v.size());
        vert(c, back);
        for (int k = 0; k <= seg; ++k) {
            float th = 2 * kPi * k / seg;
            vert(c + (across * std::cos(th) + up * (std::sin(th) * 0.66f)) * (half * 1.06f), back);
        }
        for (int k = 0; k < seg; ++k) out.i.insert(out.i.end(), {cb, cb + 1 + k, cb + 2 + k});
        col = body;
    }
    for (const HandBone& b : kHandBoneList) {
        float ra = rad(b.a, b.palm), rb = rad(b.b, false);
        vec3 a = s.p[b.a], c = s.p[b.b];
        vec3 ax = c - a;
        float len = length(ax);
        if (len < 1e-5f) continue;
        ax = ax / len;
        vec3 u = normalize(cross(ax, std::fabs(ax.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
        vec3 w = cross(ax, u);
        tube(a, c, ra, rb, u, w, 1.f, 1.f);
        // A ball at each end, once per joint.
        for (int e = 0; e < 2; ++e) {
            int j = e ? b.b : b.a;
            if (done[j]) continue;
            done[j] = true;
            float r = e ? rb : ra;
            vec3 o = s.p[j];
            uint32_t sb = uint32_t(out.v.size());
            for (int ri = 0; ri <= rings; ++ri) {
                float ph = kPi * ri / rings;
                for (int k = 0; k <= seg; ++k) {
                    float th = 2 * kPi * k / seg;
                    vec3 n = {std::sin(ph) * std::cos(th), std::cos(ph), std::sin(ph) * std::sin(th)};
                    vert(o + n * r, n);
                }
            }
            for (int ri = 0; ri < rings; ++ri)
                for (int k = 0; k < seg; ++k) {
                    uint32_t q = sb + ri * (seg + 1) + k;
                    out.i.insert(out.i.end(), {q, q + 1, q + seg + 1, q + 1, q + seg + 2, q + seg + 1});
                }
        }
    }
}
