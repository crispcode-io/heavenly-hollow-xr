#include "game/plant_rig.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
float hashf(float x) { const float s = std::sin(x * 127.1f + 3.7f) * 43758.5453f; return s - std::floor(s); }
// 0 .. 1 with a little overshoot before it settles: a part that pops open rather than fading in.
float backOut(float t) {
    t = saturate(t);
    const float c = 1.70158f, u = t - 1.f;
    return 1.f + (c + 1.f) * u * u * u + c * u * u;
}
int tailNumber(const std::string& name, size_t prefix) { return std::atoi(name.c_str() + prefix); }
}  // namespace

PlantRig plantRigOf(const CreatureAsset& a) {
    PlantRig r;
    const int nb = int(a.bones.size());
    if (nb < 2 || nb > kMaxCreatureBones) return r;
    for (int b = 0; b < nb; ++b) {
        const std::string& n = a.bones[size_t(b)].name;
        if (n.rfind("stem", 0) == 0) { const int k = tailNumber(n, 4) - 1; if (k >= 0 && k < kPlantStem) { r.stem[k] = b; r.nStem = std::max(r.nStem, k + 1); } }
        else if (n.rfind("leaf", 0) == 0) { const int k = tailNumber(n, 4) - 1; if (k >= 0 && k < kPlantLeaf) { r.leaf[k] = b; r.nLeaf = std::max(r.nLeaf, k + 1); } }
        else if (n.rfind("bloom", 0) == 0) { const int k = tailNumber(n, 5) - 1; if (k >= 0 && k < kPlantFruit) { r.bloom[k] = b; r.nBloom = std::max(r.nBloom, k + 1); } }
        else {
            static const struct { const char* name; size_t len; PlantPart kind; } kinds[] = {
                {"fruit", 5, PlantPart::Fruit}, {"sit", 3, PlantPart::Sit}, {"ear", 3, PlantPart::Ear}, {"charm", 5, PlantPart::Charm}};
            for (const auto& kd : kinds) {
                if (n.rfind(kd.name, 0) != 0) continue;
                const int k = tailNumber(n, kd.len) - 1;
                if (k >= 0 && k < kPlantFruit) { r.fruit[k] = b; r.kind[k] = kd.kind; r.nFruit = std::max(r.nFruit, k + 1); }
                break;
            }
        }
    }
    r.ok = r.nStem > 0 || r.nLeaf > 0;
    if (!r.ok) return r;
    // The joints at rest (the inverse bind's inverse is the bone's place: here only its translation is wanted).
    auto jointOf = [&](int b) {
        Pose g = a.bones[size_t(b)].rest;
        for (int p = a.bones[size_t(b)].parent; p >= 0; p = a.bones[size_t(p)].parent) g = a.bones[size_t(p)].rest * g;
        return g.p;
    };
    r.foot = r.nStem ? jointOf(r.stem[0]) : vec3(0, a.minY, 0);
    // Each fruit's box, and the ground piece's shape, from the vertices that hang on those bones.
    vec3 lo[kPlantFruit], hi[kPlantFruit];
    for (int k = 0; k < kPlantFruit; ++k) { lo[k] = vec3(1e9f, 1e9f, 1e9f); hi[k] = vec3(-1e9f, -1e9f, -1e9f); }
    int fruitOf[kMaxCreatureBones];
    for (int b = 0; b < kMaxCreatureBones; ++b) fruitOf[b] = -1;
    for (int k = 0; k < r.nFruit; ++k) fruitOf[r.fruit[k]] = k;
    for (const SkinVertex& v : a.verts) {
        const int b = v.joints[0];
        if (b == 0 && v.weights[0] > 200) r.moundR = std::max(r.moundR, std::hypot(v.px - r.foot.x, v.pz - r.foot.z));
        const int k = b < kMaxCreatureBones ? fruitOf[b] : -1;
        if (k < 0) continue;
        lo[k] = {std::min(lo[k].x, v.px), std::min(lo[k].y, v.py), std::min(lo[k].z, v.pz)};
        hi[k] = {std::max(hi[k].x, v.px), std::max(hi[k].y, v.py), std::max(hi[k].z, v.pz)};
    }
    for (int k = 0; k < r.nFruit; ++k) {
        if (lo[k].x > hi[k].x) { r.fruitC[k] = jointOf(r.fruit[k]); r.fruitR[k] = 0.02f; continue; }
        r.fruitC[k] = (lo[k] + hi[k]) * 0.5f;
        const vec3 e = hi[k] - lo[k];
        r.fruitR[k] = (e.x + e.y + e.z) / 6.f;
    }
    if (r.moundR > 1e-4f)
        for (const SkinVertex& v : a.verts) {
            if (v.joints[0] != 0 || v.weights[0] <= 200) continue;
            const int ring = std::min(7, int(std::hypot(v.px - r.foot.x, v.pz - r.foot.z) / r.moundR * 8.f));
            r.moundY[ring] = std::max(r.moundY[ring], v.py - a.minY);
        }
    return r;
}

void plantPose(const CreatureAsset& a, const PlantRig& r, const PlantLife& L, mat4* pal, float* tint) {
    const int nb = int(a.bones.size());
    quat dq[kMaxCreatureBones];
    vec3 scl[kMaxCreatureBones];
    for (int b = 0; b < nb; ++b) { scl[b] = vec3(1, 1, 1); tint[b * 4] = tint[b * 4 + 1] = tint[b * 4 + 2] = 1.f; tint[b * 4 + 3] = 0.f; }
    const float t = L.time, sd = L.seed, wilt = saturate(L.wilt);
    // The wind: a steady breeze with a slow swell and a quicker flutter on top. A wilted plant hangs heavier and moves less.
    const float gust = 0.65f + 0.35f * std::sin(t * 0.43f + sd * 6.1f) + 0.22f * std::sin(t * 1.13f + sd * 11.3f);
    const float w = L.wind * gust * (1.f - 0.45f * wilt);
    const float g = saturate(L.grow);
    // The trunk: it rises from a shoot, leans with the wind a little more at each joint, and nods at the top when wilted.
    const float size = L.small + (1.f - L.small) * (g * g * (3.f - 2.f * g));
    const float nodDir = 6.2832f * hashf(sd + 0.31f);
    for (int k = 0; k < r.nStem; ++k) {
        const float ph = t * 1.25f + sd * 9.f - 0.55f * float(k);
        const float lean = w * 0.030f * std::sin(ph) + w * 0.012f;                 // (a little set into the wind, not only to and fro)
        const float across = w * 0.016f * std::sin(ph * 0.77f + 1.7f);
        const float nod = wilt * (k == r.nStem - 1 ? 0.20f : k == r.nStem - 2 ? 0.07f : 0.f);
        dq[r.stem[k]] = quat::axisAngle({0, 0, 1}, lean + nod * std::cos(nodDir)) * quat::axisAngle({1, 0, 0}, across + nod * std::sin(nodDir));
    }
    // The ground piece grows with it (a shoot stands on a small mound), and the trunk on top of that.
    const float ground = 0.45f + 0.55f * (g * g * (3.f - 2.f * g)), up = size / ground;
    scl[0] = vec3(ground, ground, ground);
    if (r.nStem) scl[r.stem[0]] = vec3(up * (1.f - 0.5f * L.pop), up * (1.f + L.pop), up * (1.f - 0.5f * L.pop));
    // The foliage: each clump opens in its turn as the plant grows, bobs and swings on its branch out of step with the
    // others, and when the plant wilts hangs down, shrinks a little and dries.
    for (int k = 0; k < r.nLeaf; ++k) {
        const int b = r.leaf[k];
        const float h1 = hashf(float(k) * 3.1f + sd), h2 = hashf(float(k) * 7.7f + sd + 2.f);
        const float order = float(k) * 0.618f - std::floor(float(k) * 0.618f);     // scattered, so they do not open bottom to top
        // (The top tuft is full from the start. The others swell from a third, not from nothing: the foliage is one skin,
        // and a clump shut to a point would drag its neighbours' edges in with it.)
        const float open = k == 0 ? 1.f : 0.36f + 0.64f * backOut((g - (0.10f + 0.56f * order)) / 0.26f);
        const float droop = wilt * (0.50f + 0.35f * h1);
        const float bob = w * (0.075f + 0.050f * h2) * std::sin(t * (1.6f + 0.6f * h1) + 6.2832f * h2 + sd * 5.f);
        const float side = w * 0.070f * std::sin(t * (1.1f + 0.5f * h2) + 6.2832f * h1);
        const float twist = w * 0.085f * std::sin(t * (2.3f + 0.7f * h1) + 6.2832f * h2);
        dq[b] = quat::axisAngle({1, 0, 0}, droop + bob) * quat::axisAngle({0, 0, 1}, side) * quat::axisAngle({0, 1, 0}, twist);
        const float s = std::max(open * (1.f - 0.20f * wilt), 0.001f);
        scl[b] = vec3(s, s, s);
        tint[b * 4 + 3] = 0.85f * wilt;
    }
    // The fruit: each sets in its turn, swells, turns from green to ripe, and swings on its stalk.
    float fruitSize[kPlantFruit];
    for (int k = 0; k < r.nFruit; ++k) {
        const int b = r.fruit[k];
        const PlantPart kind = r.kind[k];
        const float h1 = hashf(float(k) * 5.3f + sd + 4.f);
        const float swing1 = std::sin(t * (2.0f + 0.5f * h1) + 6.2832f * h1), swing2 = std::sin(t * (1.7f + 0.4f * h1) + 4.f * h1);
        if (kind == PlantPart::Charm) {   // (a made thing: it neither grows nor ripens nor dries, it only swings)
            fruitSize[k] = 1.f;
            dq[b] = quat::axisAngle({1, 0, 0}, w * 0.16f * swing1) * quat::axisAngle({0, 0, 1}, w * 0.12f * swing2);
            continue;
        }
        const float turn = r.nFruit > 1 ? float(k) / float(r.nFruit - 1) : 0.f;
        // (One that sits on the ground is the body of its plant, with the stalk and leaves on top of it: it is there from
        // the start and grows with the plant. The others set later and swell.)
        const bool sets = kind != PlantPart::Sit;
        const float swell = sets ? backOut((saturate(L.fruit) - 0.45f * turn) / 0.55f) : 1.f;
        const float ripe = smoothstep(0.f, 1.f, (saturate(L.ripe) - 0.35f * turn) / 0.65f);
        const float s = std::max(swell * (sets ? (0.55f + 0.45f * ripe) * L.part : 1.f) * (1.f - 0.18f * wilt), 0.001f);
        fruitSize[k] = s;
        scl[b] = vec3(s, s, s);
        if (kind == PlantPart::Fruit)
            dq[b] = quat::axisAngle({1, 0, 0}, w * 0.14f * swing1) * quat::axisAngle({0, 0, 1}, w * 0.11f * swing2);
        const float u = 1.f - ripe;
        tint[b * 4] = 1.f - 0.40f * u; tint[b * 4 + 1] = 1.f + 0.05f * u; tint[b * 4 + 2] = 1.f - 0.50f * u;
        tint[b * 4 + 3] = 0.45f * wilt;
    }
    // The flower heads: each opens from a bud in its turn, nods on its stalk, and hangs and dries when wilted.
    for (int k = 0; k < r.nBloom; ++k) {
        const int b = r.bloom[k];
        const float h1 = hashf(float(k) * 4.7f + sd + 8.f);
        const float turn = r.nBloom > 1 ? float(k) / float(r.nBloom - 1) : 0.f;
        const float open = backOut((saturate(L.bloom) - 0.45f * turn) / 0.55f);
        const float s = (0.30f + 0.70f * open) * (1.f - 0.18f * wilt) * L.part;
        scl[b] = vec3(s, s, s);
        dq[b] = quat::axisAngle({1, 0, 0}, 1.0f * wilt + w * 0.07f * std::sin(t * (1.5f + 0.5f * h1) + 6.2832f * h1)) *
                quat::axisAngle({0, 0, 1}, w * 0.06f * std::sin(t * (1.2f + 0.4f * h1) + 3.f * h1));
        tint[b * 4 + 3] = 0.65f * wilt;
    }
    // Rest pose times what it is doing, parents first.
    mat4 G[kMaxCreatureBones];
    for (int b = 0; b < nb; ++b) {
        const CreatureAsset::Bone& bn = a.bones[size_t(b)];
        const mat4 local = mat4::fromPose({bn.rest.p, bn.rest.q * dq[b]}, scl[b]);
        G[b] = bn.parent >= 0 ? G[bn.parent] * local : local;
        pal[b] = G[b] * bn.invBind;
    }
    // A fruit that has let go: it drops from where it hung to the ground piece (or the ground), bounces, and rolls off
    // the mound to rest beside it. Worked out in the model's own space, so it lies still while the tree moves.
    auto groundAt = [&](float rad) {
        const float mr = r.moundR * ground;
        if (mr < 1e-4f || rad >= mr) return a.minY;
        const float f = rad / mr * 8.f - 0.5f;
        const int i0 = std::max(0, std::min(7, int(std::floor(f)))), i1 = std::min(7, i0 + 1);
        const float u = saturate(f - float(i0));
        return a.minY + (r.moundY[i0] * (1.f - u) + r.moundY[i1] * u) * ground;
    };
    for (int k = 0; k < r.nFruit; ++k) {
        const float tf = L.fall[k];
        if (tf < 0.f || !r.hangs(k)) continue;
        const int b = r.fruit[k];
        const vec3 c0 = pal[b].transformPoint(r.fruitC[k]);
        const float sc = size * fruitSize[k], rr = r.fruitR[k] * sc;
        vec3 out(c0.x - r.foot.x, 0, c0.z - r.foot.z);
        const float rad = length(out);
        out = rad > 1e-4f ? out / rad : vec3(1, 0, 0);
        const float y0 = c0.y, yl = groundAt(rad) + rr;
        const float T1 = 0.30f + 0.25f * std::sqrt(std::max(y0 - yl, 0.f));     // seconds to fall (a slow, readable drop)
        const float restRad = std::max(rad + 0.4f * rr, r.moundR * ground + 0.8f * rr);
        vec3 p = c0;
        float spin = 0;
        if (tf < T1) {
            const float u = tf / T1;
            p.y = y0 + (yl - y0) * u * u;
            spin = 1.2f * u;
        } else {
            const float tb = tf - T1;
            const float roll = smoothstep(0.f, 1.1f, tb);
            const float rd = rad + (restRad - rad) * roll;
            const float bounce = 0.16f * std::max(y0 - yl, 0.f) * std::exp(-3.2f * tb) * std::fabs(std::sin(tb * 8.5f));
            p = r.foot + out * rd;
            p.y = groundAt(rd) + rr + bounce;
            spin = 1.2f + (restRad - rad) / std::max(rr, 1e-3f) * roll;
        }
        const quat tumble = quat::axisAngle(cross(vec3(0, 1, 0), out), spin);
        pal[b] = mat4::translation(p) * mat4::fromPose({vec3(0, 0, 0), tumble}, vec3(sc, sc, sc)) * mat4::translation(r.fruitC[k] * -1.f);
    }
}
