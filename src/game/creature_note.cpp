// Notes on a creature (game.h, CreatureNote; docs/ux/2026-11-22_creature_notes, option B: a page from the journal).
//
// Hover: a fingertip (a controller's tip) held still near a Nuvlet for a moment lights its name over it, and it looks
// up at the finger. Pinch and hold beside it for half a second (a controller: hold the trigger, its tip at it) and its
// page opens beside it; so does a tap (2026-11-28): a pointing fingertip on it, away again within 0.7 s, or a
// controller's trigger tapped at it. The same again closes it; so do its close button, the Nuvlet leaving, and the
// player looking well away for a few seconds. SEE ALL NOTES opens NOTES with only this Nuvlet's notes. A quick pinch is untouched:
// it still takes a seed, befriends, lifts what it always lifted.
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include "game/game.h"
#include "game/garden_lanterns.h"
#include "game/text.h"

namespace {
constexpr float kReach = 0.060f;     // how near a fingertip has to be to a Nuvlet's middle (more for a big one)
constexpr float kHoverFor = 0.40f;   // seconds a fingertip lingers before the name lights
constexpr float kHoldFor = 0.50f;    // seconds a pinch is held beside it before its page opens
quat yawQuat(float a) { return quat::axisAngle({0, 1, 0}, a); }
}  // namespace

int Game::cnoteVisitor() const {
    if (cnote.sp == kNoSpecies) return -1;
    int best = -1;
    float bd = 1e9f;
    for (int k = 0; k < int(visitors.list.size()); ++k) {
        const Visitor& v = visitors.list[size_t(k)];
        if (v.gone || v.sp != cnote.sp) continue;
        const float d = length(v.p - cnote.at);
        if (d < bd) { bd = d; best = k; }
    }
    return best;
}

void Game::inspectGarden(const FrameInput& in) {
    gardenHover.clear();
    gardenHoverThirsty = false;
    if (pointerGardenTools || layout != Layout::Garden || lesson.active() || notesOpen || settingsOpen || placesOpen) return;
    std::vector<BorderLantern> lamps;
    gardenBorderLanterns(*this,lamps);
    float best = 1.e9f;
    int seedKind = -1, lampIndex = -1, hand = -1;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        if (!hi.valid || heldProp[h] >= 0 || pinchSeed[h] >= 0) continue;
        const bool bare = handBare[h] && handSkel[h].valid;
        const vec3 origin = worldToSim(bare ? handSkel[h].p[HJ_IndexTip] : hi.aimValid ? hi.aim.p : hi.grip.p);
        const vec3 dir = worldToSimRot(hi.aim.q).rotate({0,0,-1});
        auto candidate = [&](vec3 pos, float radius, int seed, int lamp) {
            const vec3 delta = pos-origin;
            const float along = dot(delta,dir);
            const bool point = !bare && hi.aimValid && along >= 0 && along < .85f && length(delta-dir*along) < radius;
            const float near = length(delta);
            if (near > radius+.020f && !point) return;
            if (near >= best) return;
            best = near; seedKind = seed; lampIndex = lamp; hand = h; gardenHoverAt = pos;
        };
        for (const auto& s : world.seeds) if (s.inHole || s.buried)
            candidate({s.x,sim.surfaceAt(s.x,s.z)+.005f,s.z},.016f,s.kind,-1);
        for (const Decor& d : world.decor) {
            if (d.state != 0 || !isGardenPlant(DecorKind(d.kind))) continue;
            float height = 0;
            decorModel(d,false,height);
            for (int k = 1; k < kSeedKinds; ++k) if (seedInfo(k).plant == DecorKind(d.kind)) {
                candidate({d.x,world.decorBaseY(sim,d)+.010f,d.z},.019f,k,-1);
                if (height > .02f) candidate({d.x,world.decorBaseY(sim,d)+height*.65f,d.z},std::min(.06f,height*.45f),k,-1);
                break;
            }
        }
        if (!holding(h)) for (size_t i=0; i<lamps.size(); ++i) if (lamps[i].scale > .1f)
            candidate(lamps[i].center,.019f,-1,int(i));
    }
    if (lampIndex >= 0) {
        const auto& lamp = lamps[size_t(lampIndex)];
        gardenHover = trf("garden.lamp.owner",{tr(speciesDef(lamp.species).text.c_str())});
        const auto& hi = in.hands[hand];
        if (hi.use > .75f && !prevUse_[hand]) {
            if (lamp.visitor && !lamp.sleeping) { cnote = {}; cnote.sp = lamp.species; cnote.at = lamp.visitor->p; }
            else { notesFilter = lamp.species; notesOpen = true; notesAppear = .01f; }
        }
    } else if (seedKind >= 0) {
        DecorKind plant = seedInfo(seedKind).plant;
        PlantNeed need = world.plantNeedAt(sim,plant,gardenHoverAt.x,gardenHoverAt.z);
        gardenHoverThirsty = need == PlantNeed::Water;
        const char* status = gardenHoverThirsty ? "garden.crop.thirsty" : need == PlantNeed::Ground ? seedInfo(seedKind).needs :
            plant == DecorKind::Cactus ? "garden.crop.dry" : plant == DecorKind::Frostbloom ? "garden.crop.snow" : "garden.crop.watered";
        gardenHover = std::string(tr(seedInfo(seedKind).name)) + " · " + tr(status);
    }
}

void Game::updateCreatureNote(const FrameInput& in, Haptics& out, float dt) {
    // The Nuvlet a hand is at: the nearest one to its fingertip, within reach.
    auto bodyOf = [&](const Visitor& v) {
        return simToWorld(v.p + vec3(0, speciesDef(v.sp).height * v.size * 0.5f, 0));
    };
    auto nearestTo = [&](vec3 tip, float& dist) {
        int best = -1;
        dist = 1e9f;
        for (int k = 0; k < int(visitors.list.size()); ++k) {
            const Visitor& v = visitors.list[size_t(k)];
            if (v.gone || v.state == Visitor::Leaving || v.state == Visitor::OnHand) continue;
            const float reach = std::max(kReach, speciesDef(v.sp).height * v.size * 0.9f);
            const float d = length(tip - bodyOf(v));
            if (d < reach && d < dist) { dist = d; best = k; }
        }
        return best;
    };
    int hoverV = -1;
    float hoverD = 1e9f;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        const bool free = hi.valid && !holding(h) && pinchSeed[h] < 0 && handSeed[h] < 0;
        if (!free) { cnPinch_[h] = 0; cnPinchSp_[h] = kNoSpecies; cnFired_[h] = false; cnTouchSp_[h] = kNoSpecies; cnTouchT_[h] = 0; continue; }
        const bool bare = handBare[h] && handSkel[h].valid;
        const vec3 tip = bare ? handSkel[h].p[HJ_IndexTip] : (hi.aimValid ? hi.aim.p : hi.grip.p);
        const bool pinch = bare ? handPose[h].pinch > 0.80f : hi.use > 0.6f;
        const vec3 at = bare && pinch ? handPinchPt_[h] : tip;
        float d = 0;
        const int vi = nearestTo(at, d);
        if (vi >= 0 && d < hoverD) { hoverD = d; hoverV = vi; }
        // A tap (2026-11-28, Justin: "if I tap on a creature I should see its status"): a fingertip on it (within 3 cm of
        // its middle, or its own size for a big one) that comes away within 0.7 s without a pinch; or a controller's
        // trigger tapped (pulled and let go within 0.4 s) with its tip at it. Its page opens, or closes if it is open.
        {
            // (A pointing index, straighter than the others: an open hand petting it is not a tap.)
            const bool pointing = bare && 0.5f * (handPose[h].curl[2] + handPose[h].curl[3]) - handPose[h].curl[1] > 0.20f;
            const bool on = vi >= 0 && (bare ? !pinch && pointing && d < std::max(0.030f, speciesDef(visitors.list[size_t(vi)].sp).height *
                                                                                              visitors.list[size_t(vi)].size * 0.5f)
                                             : pinch);
            const Species sp = on ? visitors.list[size_t(vi)].sp : kNoSpecies;
            if (bare && pinch) cnTouchPinched_[h] = true;
            if (on && sp == cnTouchSp_[h]) cnTouchT_[h] += dt;
            else {
                const bool tapped = cnTouchSp_[h] != kNoSpecies && !cnTouchPinched_[h] && cnTouchT_[h] > 0.04f && cnTouchT_[h] < (bare ? 0.7f : 0.4f);
                if (tapped) {
                    int tv = -1;
                    for (int k = 0; k < int(visitors.list.size()); ++k)
                        if (visitors.list[size_t(k)].sp == cnTouchSp_[h] && !visitors.list[size_t(k)].gone) tv = k;
                    if (tv >= 0) {
                        Visitor& v = visitors.list[size_t(tv)];
                        if (cnote.sp == v.sp) {
                            cnote.sp = kNoSpecies;
                            LOGI("Creature note: %s closed with a tap", speciesDef(v.sp).key.c_str());
                        } else {
                            cnote = CreatureNote{};
                            cnote.sp = v.sp;
                            cnote.at = v.p;
                            v.cheer = 1;
                            const vec3 hs = worldToSim(in.head.p);
                            v.faceYaw = std::atan2(hs.x - v.p.x, hs.z - v.p.z);
                            v.faceFor = 1.5f;
                            sound.hit(SoundEv::Chime, bodyOf(v));
                            out.amplitude[h] = std::max(out.amplitude[h], 0.4f);
                            out.seconds[h] = 0.05f;
                            LOGI("Creature note: %s opened with a tap", speciesDef(v.sp).key.c_str());
                        }
                    }
                }
                cnTouchSp_[h] = sp;
                cnTouchT_[h] = 0;
                cnTouchPinched_[h] = bare && pinch;
            }
        }
        // A pinch held beside one Nuvlet: its page opens (or, if it is open, closes) once per pinch.
        if (!pinch) { cnPinch_[h] = 0; cnPinchSp_[h] = kNoSpecies; cnFired_[h] = false; continue; }
        if (vi < 0 || cnFired_[h]) { if (vi < 0) cnPinch_[h] = 0; continue; }
        Visitor& v = visitors.list[size_t(vi)];
        if (cnPinchSp_[h] != v.sp) { cnPinchSp_[h] = v.sp; cnPinch_[h] = 0; }
        cnPinch_[h] += dt;
        if (cnPinch_[h] < kHoldFor) continue;
        cnFired_[h] = true;
        if (cnote.sp == v.sp) {
            cnote.sp = kNoSpecies;
            LOGI("Creature note: %s closed with a pinch", speciesDef(v.sp).key.c_str());
        } else {
            cnote = CreatureNote{};
            cnote.sp = v.sp;
            cnote.at = v.p;
            v.cheer = 1;   // it turns to the player and chirps
            const vec3 hs = worldToSim(in.head.p);
            v.faceYaw = std::atan2(hs.x - v.p.x, hs.z - v.p.z);
            v.faceFor = 1.5f;
            sound.hit(SoundEv::Chime, bodyOf(v));
            out.amplitude[h] = std::max(out.amplitude[h], 0.4f);
            out.seconds[h] = 0.05f;
            LOGI("Creature note: %s opened", speciesDef(v.sp).key.c_str());
        }
    }

    // The name over the Nuvlet a fingertip lingers at (not the one whose page is open); it looks up at the finger.
    if (hoverV >= 0) {
        Visitor& v = visitors.list[size_t(hoverV)];
        if (chover.sp != v.sp) { chover.sp = v.sp; chover.t = 0; }
        chover.t += dt;
        chover.at = v.p;
        if (chover.t > kHoverFor * 0.5f && v.faceFor < 0.3f) {
            for (int h = 0; h < 2; ++h) {
                if (!in.hands[h].valid) continue;
                const vec3 hs = worldToSim(handBare[h] && handSkel[h].valid ? handSkel[h].p[HJ_IndexTip] : in.hands[h].grip.p);
                v.faceYaw = std::atan2(hs.x - v.p.x, hs.z - v.p.z);
                v.faceFor = 0.3f;
                break;
            }
        }
    } else {
        chover.t = 0;
    }
    const bool tagOn = hoverV >= 0 && chover.t > kHoverFor && chover.sp != cnote.sp;
    chover.appear = tagOn ? std::min(1.f, chover.appear + dt * 6.f) : std::max(0.f, chover.appear - dt * 5.f);
    if (chover.appear > 0) {
        const float ht = speciesDef(chover.sp).height;
        const vec3 top = simToWorld(chover.at + vec3(0, ht + 0.016f, 0));
        vec3 d = in.head.p - top;
        d.y = 0;
        chover.tag = {top, yawQuat(std::atan2(d.x, d.z))};
    }

    // The open page: beside its Nuvlet, toward the plot's middle, at its height, following it gently.
    if (cnote.sp == kNoSpecies) return;
    const int vi = cnoteVisitor();
    if (vi < 0 || visitors.list[size_t(vi)].state == Visitor::Leaving || phase != Phase::Playing) {
        LOGI("Creature note: closed (it went)");
        cnote.sp = kNoSpecies;
        return;
    }
    const Visitor& v = visitors.list[size_t(vi)];
    cnote.at = v.p;
    cnote.feet = simToWorld(v.p + vec3(0, 0.004f, 0));
    // (2026-11-28, Justin: "make the notes appear closer so people can read") A forearm from the eyes, on the way to the
    // Nuvlet but beside the line to it (toward the plot's middle), so it reads and the Nuvlet stays in view.
    const float u = clampf(v.p.x / std::max(sim.width(), 0.01f) * 2.f - 1.f, -1.f, 1.f);
    vec3 toIt = cnote.feet - in.head.p;
    toIt.y = 0;
    toIt = length(toIt) > 0.05f ? normalize(toIt) : dock().q.rotate({0, 0, -1});
    const vec3 side = normalize(cross(toIt, vec3{0, 1, 0})) * (u > 0 ? -1.f : 1.f);
    const vec3 near = in.head.p + toIt * 0.40f + side * (kCNote.x * 0.5f + 0.045f) + vec3(0, -0.09f, 0);
    const vec3 want = cnote.reading ? cnote.readAt : near;
    vec3 d = in.head.p - want;
    d.y = 0;
    const quat q = yawQuat(std::atan2(d.x, d.z)) * quat::axisAngle({1, 0, 0}, -0.12f);
    if (cnote.appear <= 0) cnote.pose = {want, q};
    const float k = std::min(1.f, dt * 5.f);
    cnote.pose.p = lerp(cnote.pose.p, want, k);
    cnote.pose.q = normalize(slerp(cnote.pose.q, q, k));
    cnote.appear = std::min(1.f, cnote.appear + dt * 5.f);
    // Looked well away for a few seconds: it closes.
    vec3 fwd = in.head.q.rotate({0, 0, -1});
    const vec3 to = normalize(cnote.pose.p - in.head.p);
    cnote.away = dot(fwd, to) < 0.35f ? cnote.away + dt : 0.f;
    if (cnote.away > 3.f) {
        LOGI("Creature note: closed (looked away)");
        cnote.sp = kNoSpecies;
        return;
    }
    // Its buttons.
    cnote.closeFlash = std::max(0.f, cnote.closeFlash - dt * 3.f);
    cnote.moreFlash = std::max(0.f, cnote.moreFlash - dt * 3.f);
    if (cnote.appear > 0.6f) {
        const vec2 ca = cnoteCloseAt(), ma = cnoteMoreAt();
        if (!pointerGardenTools && pokeButton(in,cnote.pose,{.031f,.022f},cnote.bodyPress,cnote.bodyHover,dt)) {
            if (time-cnote.bodyTapped < .55f) {
                cnote.reading = !cnote.reading;
                cnote.readAt = in.head.transform({0,-.045f,-.32f});
                cnote.bodyTapped = -10.f;
            } else cnote.bodyTapped = time;
        }
        if (pokeButton(in, cnote.pose * Pose{vec3(ca.x, ca.y, 0.002f), quat()}, {0.013f, 0.013f}, cnote.closePress, cnote.closeHover, dt)) {
            sound.hit(SoundEv::Click, cnote.pose.p);
            LOGI("Creature note: closed with its button");
            cnote.sp = kNoSpecies;
            return;
        }
        if (pokeButton(in, cnote.pose * Pose{vec3(ma.x, ma.y, 0.002f), quat()}, kCNoteMoreHalf, cnote.morePress, cnote.moreHover, dt)) {
            sound.hit(SoundEv::Click, cnote.pose.p);
            notesFilter = cnote.sp;
            notesOpen = true;
            notesAppear = std::max(notesAppear, 0.01f);
            openBasket(false);
            openSettings(false);
            openPlaces(false);
            LOGI("Creature note: SEE ALL NOTES for %s", speciesDef(cnote.sp).key.c_str());
            cnote.sp = kNoSpecies;
            return;
        }
    }
    // The Nuvlet itself stands in the page's top left corner, small, as the journal's sketch of it.
    creatureAsset(cnote.sp);
    const float ks = kCNote.x / 0.100f;   // the page's layout was drawn for 10 cm
    figures.push_back({cnote.sp, cnote.pose * Pose{vec3(-kCNote.x * 0.5f + 0.021f * ks, kCNote.y * 0.5f - 0.046f * ks, 0.006f), quat()},
                       0.026f * ks * smoothstep(0.f, 1.f, cnote.appear)});
}
