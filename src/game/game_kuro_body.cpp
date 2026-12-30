// Kuro's body: his skinned model on his perch (2026-11-22; Game::KuroBody in game.h). The clips come from
// art/creatures/anim/kuro (build_kuro.sh): lie_idle, lie_to_sit, sit_idle, sit_talk, sit_to_lie and groom for his body;
// jaw_open, laid over any of them as loud as his voice is; blink, blink_slow and lids_sleepy for his eyes. A file with
// only some of them still works: without the lying clips he sits, without sit_talk he talks from sit_idle, without
// groom he never washes.
#include <algorithm>
#include <cmath>
#include "core/assets.h"
#include "core/log.h"
#include "game/game.h"

namespace {
constexpr float kCornerScale = 0.085f;   // on the corner stone: some 9 cm to his ear tips sitting, as his picture was
constexpr float kRoomScale = 0.26f;      // on the sill in the cozy room: a real cat
constexpr float kQuietToLie = 7.f;       // seconds with nothing to say (and nobody looking) before he lies back down
constexpr float kNeckShare = 0.35f;      // of a head turn, the part the neck takes (the head the rest)

float hash01(double t) {   // a steady pseudo-random number from a time
    const double s = std::sin(t * 12.9898 + 78.233) * 43758.5453;
    return float(s - std::floor(s));
}
float hashTime01(double t) { const double s = std::sin(t * 78.233 + 12.9898) * 43758.5453; return float(s - std::floor(s)); }
float wrapPi(float a) {
    while (a > kPi) a -= 2.f * kPi;
    while (a < -kPi) a += 2.f * kPi;
    return a;
}
// Straight ahead (+Z in the model's frame) turned to (yaw, pitch): yaw about up, toward +X; pitch up.
quat aimQ(float yaw, float pitch) { return quat::axisAngle({0, 1, 0}, yaw) * quat::axisAngle({1, 0, 0}, -pitch); }
void yawPitch(const vec3& d, float& yaw, float& pitch) {
    yaw = std::atan2(d.x, d.z);
    pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
}
// A vertex's height in the model's frame, skinned by the palette.
float skinnedY(const SkinVertex& v, const mat4* pal) {
    float y = 0, w = 0;
    for (int j = 0; j < 4 && v.weights[j]; ++j) {
        const mat4& m = pal[v.joints[j]];
        const float k = float(v.weights[j]);
        y += k * (m.m[1] * v.px + m.m[5] * v.py + m.m[9] * v.pz + m.m[13]);
        w += k;
    }
    return w > 0 ? y / w : v.py;
}
const std::vector<SkinVertex>& lowVerts(const CreatureAsset& a) { return a.lods.empty() ? a.verts : a.lods.back().verts; }
}  // namespace

bool Game::uiReading() const {
    // (Not Kuro's card: it comes often in play, and at its size and distance it sits in the sharp middle when looked at,
    // so easing the foveation for it would only cost the GPU mid-play.)
    return settingsOpen || notesOpen || placesOpen || director.cardOpen(Card::Guide) || director.cardOpen(Card::Journal) ||
           cnote.sp != kNoSpecies || levelCardShow > 0.05f;
}

Game::KuroPlank Game::kuroPlank() const {
    const float side = basketLeft ? 1.f : -1.f;
    KuroPlank p;
    p.len = clampf(kD * 0.55f, 0.24f, 0.36f);
    p.yaw = side * 0.05f;   // laid down a little askew
    // Its inner edge clear of the ring of stones (they reach some 3.5 cm out), its far end at the plot's far edge.
    p.mid = {side * (kW * 0.5f + 0.088f), -kFloorT, -kD * 0.5f + p.len * 0.5f - 0.012f};
    p.seat = p.mid + quat::axisAngle({0, 1, 0}, p.yaw).rotate({0.f, 0.016f, -p.len * 0.5f + 0.068f});
    return p;
}

mat4 Game::kuroMatrix() const {
    const KuroBody& k = kuroBody;
    const float s = k.scale;
    return mat4::translation(k.pose.p) * mat4::fromPose({vec3(0, 0, 0), k.pose.q}) * mat4::scaling({s, s, s}) *
           mat4::translation({0, -k.floor, 0});
}

void Game::updateKuroBody(const FrameInput& in, float dt) {
    KuroBody& k = kuroBody;
    if (!k.tried) {
        k.tried = true;
        std::vector<uint8_t> bytes;
        if (loadAsset("creatures/kuro.nuv", bytes) && k.asset.load(bytes)) {
            const CreatureAsset& a = k.asset;
            k.lie = a.clip("lie_idle"); k.lieToSit = a.clip("lie_to_sit"); k.sit = a.clip("sit_idle");
            k.talk = a.clip("sit_talk"); k.sitToLie = a.clip("sit_to_lie"); k.groom = a.clip("groom");
            k.jawOpen = a.clip("jaw_open"); k.blink = a.clip("blink"); k.blinkSlow = a.clip("blink_slow");
            k.sleepy = a.clip("lids_sleepy");
            for (int b = 0; b < int(a.bones.size()); ++b) {
                if (a.bones[size_t(b)].name == "neck") k.neck = b;
                if (a.bones[size_t(b)].name == "head") k.head = b;
                if (a.bones[size_t(b)].name == "jaw") k.jaw = b;
            }
            if (k.sit < 0) k.sit = k.talk >= 0 ? k.talk : k.lie;
            // The vertices that touch what he sits on: the lowest few at the start, middle and end of each body clip.
            const std::vector<SkinVertex>& V = lowVerts(a);
            std::vector<std::pair<float, int>> lows;
            for (int c : {k.lie, k.sit, k.talk, k.groom, k.lieToSit, k.sitToLie}) {
                if (c < 0) continue;
                for (float u : {0.f, 0.5f, 1.f}) {
                    AnimState st;
                    st.clip = c; st.t = u * a.duration(c); st.loop = false;
                    mat4 pal[kMaxCreatureBones];
                    animPalette(st, a, pal);
                    lows.clear();
                    for (int i = 0; i < int(V.size()); ++i) lows.push_back({skinnedY(V[size_t(i)], pal), i});
                    const size_t n = std::min<size_t>(6, lows.size());
                    std::partial_sort(lows.begin(), lows.begin() + long(n), lows.end());
                    for (size_t q = 0; q < n && k.skinCount < 96; ++q) {
                        bool have = false;
                        for (int j = 0; j < k.skinCount; ++j) have |= k.skinVerts[j] == lows[q].second;
                        if (!have) k.skinVerts[k.skinCount++] = lows[q].second;
                    }
                }
            }
            const bool canLie = k.lie >= 0 && k.lieToSit >= 0 && k.sitToLie >= 0;
            k.state = canLie ? KuroBody::Lying : KuroBody::Sitting;
            animPlay(k.anim, canLie ? k.lie : k.sit, true, 0.f);
            k.anim.seed = 7;
            LOGI("Kuro: his model is in (%zu bones, %zu clips; lying %s, talking clip %s, groom %s, jaw %s, %d contact vertices)",
                 a.bones.size(), a.clips.size(), canLie ? "yes" : "no", k.talk >= 0 ? "yes" : "no", k.groom >= 0 ? "yes" : "no",
                 k.jaw >= 0 && k.jawOpen >= 0 ? "yes" : "no", k.skinCount);
        } else {
            LOGI("Kuro: no creatures/kuro.nuv yet (his pictures and the sill stand-in are drawn)");
        }
    }
    k.scale = 0;
    if (!k.asset.ok()) return;
    const CreatureAsset& a = k.asset;

    // ---- Where he is: on the sill in the cozy room, or on the far corner stone once the garden is in play ----
    const bool room = roomShown() && roomAppear > 0.01f;
    const bool corner = phase == Phase::Playing && kuro.cornerAppear > 0.01f && !roomShown();
    if (!room && !corner) { k.placed = false; return; }
    vec3 at;
    float scale;
    if (room) {
        at = tablePose.transform(roomLayout().kuro);
        scale = kRoomScale;
    } else {
        at = kuro.catPose.p;
        scale = kCornerScale * (0.55f + 0.45f * smoothstep(0.f, 1.f, kuro.cornerAppear));   // he pops up as the garden opens
    }
    vec3 toEye = in.head.p - at;
    toEye.y = 0;
    const bool fresh = !k.placed || k.inRoom != room;
    if (fresh) {   // new to his perch: facing the player, sitting or lying as he was
        k.placed = true;
        k.inRoom = room;
        k.bodyYaw = length(toEye) > 0.05f ? std::atan2(toEye.x, toEye.z) : 0.f;
        k.turning = false;
    }
    const bool talking = kuro.active();
    const bool wantUp = talking || levelCardShow > 0.2f;

    // ---- What he is doing: lying, sitting up to talk, washing, lying back down ----
    // After a line, half the time a quick wash before he settles; otherwise one some 40 to 70 s on (lying unwatched, he
    // sits up for it, then lies down again).
    if (k.wantUpPrev && !wantUp) k.nextWash = hash01(time * 2.1) < 0.5f ? 2.5f : 40.f + 30.f * hash01(time * 0.7);
    k.wantUpPrev = wantUp;
    k.quietFor = wantUp ? 0.f : k.quietFor + dt;
    k.stateT += dt;
    const bool canLie = k.lie >= 0 && k.lieToSit >= 0 && k.sitToLie >= 0;
    if (!wantUp && k.look < 0.15f && !k.turning && (k.state == KuroBody::Sitting || k.state == KuroBody::Lying)) k.nextWash -= dt;
    auto become = [&](KuroBody::State s) { k.state = s; k.stateT = 0; };
    switch (k.state) {
        case KuroBody::Lying:
            if (wantUp || !canLie || (k.groom >= 0 && k.nextWash <= 0)) {
                k.washNext = !wantUp && canLie;   // up only to wash
                become(KuroBody::Rising);
                animPlay(k.anim, canLie ? k.lieToSit : k.sit, !canLie, 0.3f);
            } else {
                animPlay(k.anim, k.lie, true, 0.5f);
            }
            break;
        case KuroBody::Rising:
            if (!canLie || animDone(k.anim, a)) become(KuroBody::Sitting);
            break;
        case KuroBody::Sitting:
            animPlay(k.anim, talking && k.talk >= 0 ? k.talk : k.sit, true, 0.4f);
            if (!wantUp && k.groom >= 0 && (k.washNext || k.nextWash <= 0) && k.stateT > 0.4f) {
                k.washNext = false;
                become(KuroBody::Washing);
                animPlay(k.anim, k.groom, false, 0.35f);
            } else if (!wantUp && canLie && k.quietFor > kQuietToLie && k.look < 0.2f && !k.turning) {
                become(KuroBody::Lowering);
                animPlay(k.anim, k.sitToLie, false, 0.3f);
            }
            break;
        case KuroBody::Washing:
            if (wantUp || animDone(k.anim, a)) {
                k.nextWash = 40.f + 30.f * hash01(time * 1.3);
                become(KuroBody::Sitting);
            }
            break;
        case KuroBody::Lowering:
            if (wantUp) { become(KuroBody::Rising); animPlay(k.anim, k.lieToSit, false, 0.3f); }
            else if (animDone(k.anim, a)) { become(KuroBody::Lying); animPlay(k.anim, k.lie, true, 0.3f); }
            break;
    }

    // ---- Sitting, he shifts round to face the player once they have gone well off to one side ----
    if (length(toEye) > 0.05f && (k.state == KuroBody::Sitting || k.turning)) {
        const float err = wrapPi(std::atan2(toEye.x, toEye.z) - k.bodyYaw);
        if (std::fabs(err) > 0.95f) k.turning = true;
        if (k.turning) {
            k.bodyYaw = wrapPi(k.bodyYaw + clampf(err, -1.1f * dt, 1.1f * dt));
            if (std::fabs(err) < 0.12f) k.turning = false;
        }
    }
    k.pose = {at, quat::axisAngle({0, 1, 0}, k.bodyYaw)};
    k.scale = scale;

    // ---- His eyes: sleepy while he lies unwatched or purrs under a hand, blinks of his own, and a slow blink back ----
    k.anim.lidHold = ((k.state == KuroBody::Lying && k.look < 0.3f) || kuroPet.purr > 0.35f) && k.sleepy >= 0 ? k.sleepy : -1;
    animAdvance(k.anim, a, dt, k.blink);
    // His jaw, as loud as his voice is.
    k.anim.mixBone = k.jaw;
    k.anim.mixClip = k.jawOpen;
    k.anim.mixAmt = clampf(kuro.mouth * 1.25f, 0.f, 1.f);

    // ---- What he sits on: his lowest point in this pose, eased so a flick of the tail does not bob him ----
    if (k.skinCount > 0) {
        mat4 pal[kMaxCreatureBones];
        animPalette(k.anim, a, pal);
        const std::vector<SkinVertex>& V = lowVerts(a);
        float lo = 1e9f;
        for (int j = 0; j < k.skinCount; ++j)
            if (size_t(k.skinVerts[j]) < V.size()) lo = std::min(lo, skinnedY(V[size_t(k.skinVerts[j])], pal));
        if (lo < 1e8f) k.floor = fresh ? lo : k.floor + (lo - k.floor) * std::min(1.f, dt * 6.f);
    } else {
        k.floor = a.minY;
    }

    // ---- His head: turned to the player while he talks, or once they have looked at him for half a second ----
    if (k.head < 0) return;
    AnimState plain = k.anim;
    plain.turnBone[0] = plain.turnBone[1] = -1;
    const Pose hd = animBoneGlobal(plain, a, k.head);   // his head as the clip has it (the model's frame)
    const mat4 M = kuroMatrix();
    const vec3 headW = M.transformPoint(hd.p);
    kuroPet.head = headW;
    kuroPet.body = lerp(k.pose.p, headW, 0.42f) + (k.pose.q.rotate({0, 0, -1}) * (0.25f * k.scale));   // the middle of his back, behind the head
    const vec3 seen = headW - in.head.p;
    const float d = length(seen);
    const bool looking = d > 0.05f && dot(seen * (1.f / d), in.head.q.rotate({0, 0, -1})) > 0.976f;   // within some 12 degrees
    // (Capped: a long look must not keep him watching for many seconds after the player has looked away.)
    k.gazeT = looking ? std::min(1.f, k.gazeT + dt) : std::max(0.f, k.gazeT - dt * 2.f);
    const bool want = (k.gazeT > 0.5f || k.slow > 0 || talking || kuroPet.purr > 0.15f) && k.state != KuroBody::Washing && k.state != KuroBody::Lowering;
    k.look += ((want ? 1.f : 0.f) - k.look) * std::min(1.f, dt * (want ? 3.f : 1.2f));
    if (k.look > 0.85f && !k.lookedBack && k.gazeT > 0.5f) {
        k.lookedBack = true;
        k.slow = 1.6f;
        if (k.blinkSlow >= 0) {
            k.anim.lidClip = k.blinkSlow;
            k.anim.lidT = 0;
            k.anim.blinkIn = std::max(k.anim.blinkIn, a.duration(k.blinkSlow) + 0.6f);
        }
        LOGI("Kuro: looked at, he looks back and blinks slowly");
    }
    if (k.gazeT <= 0 && k.look < 0.2f) k.lookedBack = false;
    k.slow = std::max(0.f, k.slow - dt);
    // The player's eyes from his head, in his model's frame; and where the clip has his face (straight ahead in the
    // rest pose, turned as his head is turned from it). The face is followed slowly, so the clip's own nods and tilts
    // still show on top of the turn.
    // While he is being stroked he turns his head into the hand rather than to the eyes.
    const vec3 lookAt = kuroPet.purr > 0.15f && kuroPet.hand >= 0 ? kuroPet.handAt : in.head.p;
    const vec3 eyeM = k.pose.inverseTransform(lookAt) * (1.f / std::max(k.scale, 1e-4f)) + vec3(0, k.floor, 0);
    float yawT, pitchT, yawN, pitchN;
    yawPitch(eyeM - hd.p, yawT, pitchT);
    static const AnimState kRest;
    const quat headRest = animBoneGlobal(kRest, a, k.head).q;
    yawPitch((hd.q * headRest.conj()).rotate({0, 0, 1}), yawN, pitchN);
    if (fresh) { k.faceYaw = yawN; k.facePitch = pitchN; }
    k.faceYaw = wrapPi(k.faceYaw + wrapPi(yawN - k.faceYaw) * std::min(1.f, dt * 1.5f));
    k.facePitch += (pitchN - k.facePitch) * std::min(1.f, dt * 1.5f);
    const float wantYaw = clampf(wrapPi(yawT - k.faceYaw), -1.25f, 1.25f);
    const float wantPitch = clampf(pitchT, -0.5f, 0.6f);
    k.lookYaw += (wantYaw - k.lookYaw) * std::min(1.f, dt * 6.f);
    k.lookPitch += (wantPitch - k.lookPitch) * std::min(1.f, dt * 6.f);
    const quat full = aimQ(k.faceYaw + k.lookYaw, k.lookPitch) * aimQ(k.faceYaw, k.facePitch).conj();
    const quat turn = slerp(quat(), full, smoothstep(0.f, 1.f, k.look));
    const quat neckQ = slerp(quat(), turn, kNeckShare);
    k.anim.turnBone[0] = k.neck;
    k.anim.turnQ[0] = neckQ;
    k.anim.turnBone[1] = k.head;
    k.anim.turnQ[1] = turn * neckQ.conj();
}

// ---------------------------------------------------------------------------------------------------------------
// Petting him (Game::KuroPet in game.h).

bool Game::kuroUnder(const vec3& o, const vec3& d, float& t) const {
    if (!kuroModelShown() || kuroPet.reach <= 0) return false;
    // A capsule from the middle of his back to his head, a little fatter than he is.
    const vec3 a = kuroPet.body, b = kuroPet.head;
    const float r = kuroPet.reach * 0.75f;
    float best = 1e9f;
    for (int i = 0; i <= 8; ++i) {
        const vec3 c = lerp(a, b, float(i) / 8.f);
        const vec3 oc = c - o;
        const float along = dot(oc, d);
        const float miss2 = dot(oc, oc) - along * along;
        if (along > 0 && miss2 < r * r) best = std::min(best, along - std::sqrt(r * r - miss2));
    }
    if (best > 1e8f) return false;
    t = best;
    return true;
}

void Game::updateKuroPet(const FrameInput& in, Haptics& out, float dt) {
    KuroPet& p = kuroPet;
    p.meowCool = std::max(0.f, p.meowCool - dt);
    p.boopCool = std::max(0.f, p.boopCool - dt);
    sound.purr = 0;
    if (!kuroModelShown() || kuroBody.scale <= 0) { p.stroke = 0; p.purr = 0; p.hand = -1; p.reach = 0; return; }
    const bool room = kuroBody.inRoom;
    p.reach = room ? 0.11f : 0.045f;   // a real cat on the sill; the little one on his plank
    // His back as a short line from its middle to his head.
    auto nearBody = [&](const vec3& q) {
        const vec3 ab = p.head - p.body;
        const float u = clampf(dot(q - p.body, ab) / std::max(dot(ab, ab), 1e-8f), 0.f, 1.f);
        return length(q - (p.body + ab * u));
    };
    int stroking = -1;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        if (!hi.valid || holding(h)) { p.prevOk[h] = false; continue; }
        const bool bare = handBare[h] && handSkel[h].valid;
        // A bare hand strokes with its palm and fingers, open; a controller with the grip (the hand round it).
        const vec3 at = bare ? (handPose[h].palm * 0.5f + handSkel[h].p[HJ_MiddleInter] * 0.5f) : hi.grip.p;
        const bool open = !bare || (handPose[h].grasp < 0.55f && handPose[h].pinch < 0.70f);
        const float speed = p.prevOk[h] ? length(at - p.prev[h]) / std::max(dt, 1e-3f) : 0.f;
        p.prev[h] = at;
        p.prevOk[h] = true;
        const float d = nearBody(at);
        if (open && d < p.reach + (bare ? 0.015f : 0.010f) && speed > 0.012f && speed < 0.60f) { stroking = h; p.handAt = at; }
        // A pointed fingertip brought slowly to his nose: a little "mrrp".
        const vec3 tip = bare ? handSkel[h].p[HJ_IndexTip] : at;
        const float tipSpeed = p.tipOk[h] ? length(tip - p.tipPrev[h]) / std::max(dt, 1e-3f) : 9.f;
        p.tipPrev[h] = tip;
        p.tipOk[h] = true;
        const bool pointing = bare && handPose[h].curl[1] < 0.45f && handPose[h].curl[2] > 0.5f && handPose[h].curl[3] > 0.5f;
        if (pointing && tipSpeed < 0.30f && p.boopCool <= 0 && !kuro.active()) {
            const vec3 nose = p.head + kuroBody.pose.q.rotate({0, 0, 1}) * (room ? 0.045f : 0.014f);
            if (length(tip - nose) < (room ? 0.040f : 0.020f)) {
                p.boopCool = 3.f;
                ++p.boops;
                sound.meowPitch = 1.35f;
                sound.hit(SoundEv::Meow, p.head);
                ++p.meows;
                out.amplitude[h] = std::max(out.amplitude[h], 0.25f);
                out.seconds[h] = std::max(out.seconds[h], 0.03f);
                LOGI("Kuro: booped on the nose (mrrp)");
            }
        }
    }
    const bool was = p.stroke > 0.3f;
    if (stroking >= 0) {
        if (p.stroke <= 0.f && p.since > 15.f && p.meowCool <= 0 && !kuro.active()) {
            // The first touch in a while: a meow hello.
            sound.meowPitch = 1.1f;
            sound.hit(SoundEv::Meow, p.head);
            ++p.meows;
            p.meowCool = 6.f;
            LOGI("Kuro: meows hello as he is stroked");
        }
        p.stroke += dt;
        p.since = 0;
        p.hand = stroking;
        if (p.stroke > 4.f) p.long_ = true;
    } else {
        p.since += dt;
        // A pause between strokes is part of petting; a few seconds without one ends it.
        if (p.since > 1.2f) {
            if (p.long_ && p.meowCool <= 0 && !kuro.active() && hashTime01(time) < 0.6f) {
                sound.meowPitch = 0.85f;   // low and content
                sound.hit(SoundEv::Meow, p.head);
                ++p.meows;
                p.meowCool = 8.f;
                LOGI("Kuro: a contented meow as the petting ends");
            }
            p.long_ = false;
            p.stroke = 0;
            p.hand = -1;
        }
    }
    if (!was && p.stroke > 0.3f) { ++p.pets; LOGI("Kuro: purrs under the hand (%d)", p.pets); }
    // He purrs a moment after the stroking starts, fuller as it goes on, and on for a couple of seconds after.
    if (p.stroke > 0.3f) {
        const float want = 0.55f + 0.45f * smoothstep(0.3f, 3.f, p.stroke);
        p.purr += (want - p.purr) * std::min(1.f, dt * 2.5f);
    } else if (p.since > 1.5f) {
        p.purr = std::max(0.f, p.purr - dt * 0.8f);   // then it trails away over a second or so
    }
    if (p.purr > 0.01f) {
        sound.purr = p.purr;
        sound.place(SoundEv::Purr, p.head);
        // The petting hand feels it: a soft buzz every quarter second.
        p.buzzT -= dt;
        if (p.hand >= 0 && p.buzzT <= 0) {
            out.amplitude[p.hand] = std::max(out.amplitude[p.hand], 0.06f + 0.10f * p.purr);
            out.seconds[p.hand] = std::max(out.seconds[p.hand], 0.09f);
            p.buzzT = 0.25f;
        }
    }
}
