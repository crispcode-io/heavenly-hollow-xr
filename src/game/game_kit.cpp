// The small kit (docs/PLAYER_PATH_PLAN.md): the basket that holds the tools, seeds and props and opens the panels, and
// what decides which tools are out. Step 5 of the player-path plan, built first because step 1 (nothing on the near edge)
// needs somewhere for the tools to be.
#include "game/game.h"
#include <algorithm>
#include "core/log.h"
#include "game/text.h"
#include "game/demo.h"   // quatFromBasis

static quat yawQuat(float a) { return quat::axisAngle({0, 1, 0}, a); }

namespace {
constexpr float kCornerOut = 0.080f, kCornerBack = 0.070f;   // the basket: past the plot's side, back from its near edge
constexpr float kRecentFor = 30.f;     // seconds a used tool stays out
constexpr float kFoldAfter = 6.f;      // seconds with no hand near before the open basket folds
// How high each tool's origin stands above the basket's floor so it rests in it (head down for the long ones), and
// whether it stands on its head (the long tools: handle up).
constexpr float kStand[Game::kTools] = {0.205f, 0.20f, 0.028f, 0.17f, 0.004f, 0.195f, 0.075f, 0.004f};
constexpr bool kOnHead[Game::kTools] = {true, false, false, true, false, true, true, false};
}  // namespace

Pose Game::basketLocal() const {
    // (2026-11-28, Justin: "the basket is way too obnoxious and probably should not sit in front of the garden ... what I
    // see in front of me should mostly just be the garden".) Beside the plot at the near corner on the player's hand
    // side, just outside it and a little back from its near edge, turned toward the player; MENU's post mirrors it.
    const float s = basketLeft ? -1.f : 1.f;
    const vec3 c = dockLocal.inverse().transform({0, 0, 0});   // the table's centre in the dock's frame
    const float half = ((dockSide_ & 1) ? turnedHalfZ() : turnedHalfX()) + (slab ? 0.f : kWallT);
    return {vec3(c.x + s * (half + kCornerOut), 0.f, -kCornerBack), yawQuat(-s * 0.55f)};
}

Pose Game::postLocal() const {
    // (2026-11-28, Justin: MENU, NOTES and the level "in a corner somewhere, not right in front of my face".) At the near
    // corner opposite the basket, just outside the plot and a little back from its near edge, turned toward the player.
    // It keeps to that corner of the table (the turned plot's outline), wherever the player sits along the edge.
    const float s = basketLeft ? 1.f : -1.f;
    const vec3 c = dockLocal.inverse().transform({0, 0, 0});   // the table's centre in the dock's frame
    const float half = ((dockSide_ & 1) ? turnedHalfZ() : turnedHalfX()) + (slab ? 0.f : kWallT);
    return {vec3(c.x + s * (half + 0.055f), 0.f, -0.045f), yawQuat(-s * 0.55f)};
}


Pose Game::levelDialLocal() const {
    // Beside NOTES on the lantern post, on its outer side (the tabs open toward the middle), at NOTES' height and lean.
    const float out = basketLeft ? 1.f : -1.f;
    return postLocal() * Pose{vec3(out * 0.046f, 0.054f, 0.017f), quat::axisAngle({1, 0, 0}, -0.38f)};
}

Pose Game::levelCardWorld() const {
    // On the post's outer side at MENU's height, turned in toward the player, leaning back (over the post, MENU's own
    // teaching sign stands): GARDEN LEVEL, the coins, the bar and what earns more.
    const float out = basketLeft ? 1.f : -1.f;
    return dock() * postLocal() * Pose{vec3(out * 0.130f, 0.110f, 0.030f), yawQuat(-out * 0.30f) * quat::axisAngle({1, 0, 0}, -0.25f)};
}

Pose Game::notesLocal() const {
    // NOTES hangs on the lantern post, under MENU (its lantern hangs out on the crook above them both).
    return postLocal() * Pose{vec3(0.f, 0.054f, 0.017f), quat::axisAngle({1, 0, 0}, -0.38f)};
}

// The fan (docs/ux/2026-11-22_basket, option A): one shallow arc over the basket like a rainbow, facing the player, its
// first slot at the inner end (toward the middle of the table) and PROPS at the outer end. A few things make a little
// crown over the basket; more make a wider arc, neighbours some 8 cm apart, its ends never steeper than 50 degrees
// (a name tag under one then never covers the next). A small fan's top is some 14 cm over the rim, a full one's 4 cm
// higher (its ends hang lower); higher slots lean back a little.
namespace {
constexpr float kFanStep = 0.095f, kFanSpanMax = 1.4f, kFanRadiusMin = 0.15f;   // (2026-11-28: 9.5 cm apart, was 8: a hand took a neighbour)
float fanTop(int n) { return 0.20f + 0.04f * std::min(1.f, std::max(0.f, float(n - 3) / 6.f)); }
float fanRadius(int n) { return std::max(kFanRadiusMin, kFanStep * float(std::max(0, n - 1)) / kFanSpanMax); }
float fanAngle(int i, int n) {   // from the basket's outer side; pi/2 is straight up
    if (n <= 1) return kPi * 0.5f;
    const float span = kFanStep * float(n - 1) / fanRadius(n);
    return kPi * 0.5f + span * 0.5f - span * float(i) / float(n - 1);
}
}  // namespace

// What stands over the basket turns to face the player (2026-11-28, Justin: "the props should face the user when they
// tap on the basket"): a turn about the vertical, from a place in the dock's frame toward the eyes (where the head is,
// not where it looks, so nothing swims as the eyes move).
quat Game::faceHeadLocal(vec3 atLocal) const {
    vec3 d = dock().inverseTransform(headNow_.p) - atLocal;
    d.y = 0;
    if (length(d) < 0.05f) return quat();
    return yawQuat(clampf(std::atan2(d.x, d.z), -1.4f, 1.4f));
}

quat Game::fanFaceLocal() const { return faceHeadLocal(basketLocal().p); }

vec3 Game::fanSlotLocal(int i, int n) const {
    const float s = basketLeft ? -1.f : 1.f;   // the basket's side of the table: outward
    const float R = fanRadius(n), th = fanAngle(i, n);
    // A wide fan leans in toward the middle: it reaches at most 15 cm past the basket, so it keeps over the table.
    const float half = R * std::cos(fanAngle(n - 1, n)), in = std::max(0.f, half - 0.15f);
    const float y = fanTop(n) - R * (1.f - std::sin(th));
    // Laid out square to the player, round the basket (its arc in the plane facing the eyes).
    return basketLocal().p + fanFaceLocal().rotate({-s * in + s * R * std::cos(th), y, -0.020f - 0.15f * (y - 0.10f)});
}

float Game::fanSlotRoll(int i, int n) const {
    // Each one leans out along the arc like a card in a hand, its top away from the arc's middle (a turn about the
    // dock's z, which points at the player).
    const float th = fanAngle(i, n);
    return (basketLeft ? kPi - th : th) - kPi * 0.5f;
}

Pose Game::notesPanelLocal() const {
    if (notesUserSet) return notesUser;   // where the player carried it
    // The open list stands over that corner, a little toward the middle, leaning back to face the player.
    const float s = basketLeft ? 1.f : -1.f;
    return Pose{vec3(s * 0.190f, 0.175f, 0.045f), yawQuat(-s * 0.18f) * quat::axisAngle({1, 0, 0}, -0.22f)};
}

void Game::addNote(const std::string& text, const char* pic, Species who) {
    if (text.empty()) return;
    std::string t = text;
    for (char& c : t) if (c == '\n') c = ' ';
    if (!notes.empty() && notes.back().text == t) return;   // the same note again: once is enough
    Note n;
    n.text = t;
    n.pic = pic ? pic : "";
    n.at = time;
    n.who = who;
    n.unread = !notesOpen;
    notes.push_back(n);
    if (notes.size() > 40) notes.erase(notes.begin());
    if (!notesOpen) noteNewT = 6.f;
    LOGI("Notes: \"%s\" (%d unread)", t.c_str(), notesUnread());
}

void Game::updateNotes(const FrameInput& in, float dt) {
    noteNewT = std::max(0.f, noteNewT - dt);
    if (phase != Phase::Playing) notesOpen = false;
    notesAppear = notesOpen ? std::min(1.f, notesAppear + dt * 6.f) : std::max(0.f, notesAppear - dt * 7.f);
    // Carrying the open list: a pinch (bare hand) or a grip (controller) anywhere on it takes it; it follows the hand,
    // turned to face the player, and stays where it is let go.
    float near = 0;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        const bool bare = handBare[h];
        const bool grab = hi.valid && !holding(h) && (bare ? std::max(handPose[h].pinch, handPose[h].grasp) > 0.78f : hi.grab > 0.6f);
        const vec3 at = bare ? handPinchPt_[h] : hi.grip.p;
        if (notesOpen && notesAppear > 0.5f && hi.valid && !holding(h)) {
            const vec3 l = notesPanelPose().inverseTransform(at);
            const bool on = std::fabs(l.x) < kNotesPanel.x * 0.5f + 0.012f && std::fabs(l.y) < kNotesPanel.y * 0.5f + 0.012f && std::fabs(l.z) < 0.05f;
            if (on) near = 1;
            if (grab && !notesGrabPrev_[h] && on && notesDrag < 0) {
                notesDrag = h;
                notesDragOff = notesPanelPose().p - at;
                sound.hit(SoundEv::Grab, at);
                LOGI("Notes: carried by the %s hand", h ? "right" : "left");
            }
        }
        if (notesDrag == h) {
            if (!grab || !notesOpen) {
                notesDrag = -1;
                LOGI("Notes: put down");
            } else {
                const vec3 c = at + notesDragOff;
                vec3 d = in.head.p - c;
                d.y = 0;
                const float yaw = length(d) > 1e-3f ? std::atan2(d.x, d.z) : 0.f;
                notesUser = dock().inverse() * Pose{c, quat::axisAngle({0, 1, 0}, yaw) * quat::axisAngle({1, 0, 0}, -0.22f)};
                notesUserSet = true;
            }
        }
        notesGrabPrev_[h] = grab;
    }
    notesHandNear += ((near > 0 || notesDrag >= 0 ? 1.f : 0.f) - notesHandNear) * std::min(1.f, dt * 8.f);
    if (!notesOpen && notesAppear <= 0) notesFilter = kNoSpecies;   // shut: next time it shows everything
    // Its buttons ride with it; not while it is being carried (a carrying hand presses nothing).
    const Pose pl = notesPanelLocal();
    for (MenuButton& b : menu) {
        if (b.action == MenuButton::Notes) b.shown = phase == Phase::Playing;
        if (b.action == MenuButton::NotesGuide) {
            b.local = pl * Pose{vec3(kNotesPanel.x * 0.5f - kButtonW * 0.625f - 0.010f, -kNotesPanel.y * 0.5f + kButtonH * 0.5f + 0.008f, 0.004f), quat()};
            b.shown = notesOpen && notesAppear > 0.5f && notesDrag < 0;
        }
        if (b.action == MenuButton::NotesClose) {
            b.local = pl * Pose{vec3(kNotesPanel.x * 0.5f - 0.016f, kNotesPanel.y * 0.5f - 0.016f, 0.004f), quat()};
            b.shown = notesOpen && notesAppear > 0.5f && notesDrag < 0;
        }
        if (b.action == MenuButton::PropsMore) b.shown = phase == Phase::Playing && !propTray.empty() && !trayLimited && propPages > 1 && !shopOpen;
    }
    if (phase != Phase::Playing) return;
    // A banner as it goes up.
    if (const Director::Banner* bn = director.banner(); bn && bn->serial != noteBanner_) {
        noteBanner_ = bn->serial;
        addNote(bn->text, "ic_info", bn->who);
    }
    // A how-to as it first shows.
    if (director.plaqueOn() && director.plaque() != notePlaque_) {
        notePlaque_ = director.plaque();
        // Its first two lines (what it is, what it needs); the hand-by-hand steps stay on the plaque.
        size_t cut = notePlaque_.find('\n');
        if (cut != std::string::npos) cut = notePlaque_.find('\n', cut + 1);
        addNote(cut == std::string::npos ? notePlaque_ : notePlaque_.substr(0, cut), "ic_info");
    } else if (!director.plaqueOn()) {
        notePlaque_.clear();
    }
    // What each Nuvlet asks for, when it changes (its sign says it in the garden; this keeps it).
    for (const Visitor& v : visitors.list) {
        if (v.sp >= kMaxSpecies) continue;
        const std::string feed = feedLabel(v), home = feed.empty() ? homeLabel(v) : std::string();
        const std::string fr = feed.empty() && home.empty() ? friendLabel(v) : std::string();
        std::string want = !feed.empty() ? feed : !home.empty() ? home : fr;
        const char* pic = !feed.empty() ? "mood_hungry" : !home.empty() ? "home_lantern" : "hands_gentle";
        if (want.empty() && v.state == Visitor::Watch) { want = traceLabel(v.sp); pic = "pic_grow"; }
        if (want.empty() || want == noteWant_[v.sp]) continue;
        noteWant_[v.sp] = want;
        const std::string name = tr(speciesDef(v.sp).text.c_str());
        addNote(want.find(name) == std::string::npos ? name + ": " + want : want, pic, v.sp);
    }
}

void Game::openBasket(bool open) {
    if (open == basketOpen) return;
    basketOpen = open;
    basketIdle = 0;
    if (open && !menuTaught) { menuTaught = true; saveKit(); }
    if (open) { openSettings(false); openPlaces(false); }
    LOGI("Basket: %s (page %d)", open ? "opened" : "folded", int(basketPage));
}

void Game::updateFan(const FrameInput& in, float dt) {
    fanCool = std::max(0.f, fanCool - dt);
    // What it offers: in the lesson, the lesson's tools; otherwise every tool the gardener's path has opened. Not one
    // that is in a hand or lying where it was put down.
    uint8_t offer = 0;
    for (int k = 0; k < kTools; ++k) {
        const bool open = lesson.active() ? (lessonTools & (1 << k)) != 0 : opened(Unlock::Tool, k);
        if (open && tools[k].heldBy < 0 && tools[k].homeT <= 0) offer |= uint8_t(1 << k);
    }
    const bool props = !lesson.active() && (layout == Layout::Garden || opened(Unlock::Prop, Prop::Umbrella));
    // A free hand inside the basket's rim opens it; it stays while a hand is near it, and folds a moment after.
    const Pose bw = basketWorld();
    bool inside = false, nearIt = false;
    const int nf = std::max(1, fanCount);
    const vec3 e0 = fanSlotLocal(0, nf), e1 = fanSlotLocal(nf - 1, nf);
    const vec3 fanMid = dock().transform((e0 + e1) * 0.5f + vec3(0.f, 0.02f, 0.f));
    const float fanReach = std::max(0.30f, 0.5f * length(e1 - e0) + 0.14f);   // a hand this near keeps it up
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        if (!hi.valid || holding(h)) continue;
        const vec3 pts[2] = {hi.grip.p, handBare[h] ? handPinchPt_[h] : (hi.aimValid ? hi.aim.p : hi.grip.p)};
        for (const vec3& p : pts) {
            const vec3 l = bw.inverseTransform(p);
            // (2026-11-27) A little wider than the rim, so the fan rises without a careful aim into it; no higher than
            // before (a hand reaching for a tool that stands up out of the basket must not raise the fan and move it).
            if (std::sqrt(l.x * l.x + l.z * l.z) < 0.090f && l.y > -0.02f && l.y < 0.115f) inside = true;
            if (length(p - fanMid) < fanReach) nearIt = true;
        }
    }
    // A hand right at something in the fan (a tool, PROPS) is reaching for it.
    bool reaching = inside;
    if (fanOpen)
        for (int h = 0; h < 2 && !reaching; ++h) {
            const HandInput& hi = in.hands[h];
            if (!hi.valid || holding(h)) continue;
            const vec3 p = handBare[h] ? handPinchPt_[h] : (hi.aimValid ? hi.aim.p : hi.grip.p);
            for (int i = 0; i < fanCount && !reaching; ++i) reaching = length(p - dock().transform(fanSlotLocal(i, fanCount))) < 0.09f;
        }
    const bool tapIn = inside && !fanInsidePrev_;
    fanInsidePrev_ = inside;
    if (fanOpen) fanOpenFor_ += dt; else fanOpenFor_ = 0;
    if (phase != Phase::Playing || (offer == 0 && !props)) {
        fanOpen = false;
    } else if (fanOpen && tapIn && fanOpenFor_ > 0.6f) {
        // (2026-11-28, Justin) A tap on the basket while it is up folds it.
        fanOpen = false;
        fanCool = 0.8f;
        sound.hit(SoundEv::Plop, bw.p);
        LOGI("Basket: tapped; the fan sinks back");
    } else if (tapIn && !fanOpen && fanCool <= 0) {
        fanOpen = true;
        fanIdle = 0;
        propShelfOn = false;
        propTrayT = trayLimited ? propTrayT : 0.f;
        sound.hit(SoundEv::Plop, bw.p);
        LOGI("Basket: reached into; the fan rises");
    }
    if (fanOpen) {
        // (2026-11-28, Justin: it stayed open too long; "the basket needs to collapse its tools after someone stops looking
        // at it, or if they tap it".) Unless a hand is in the basket or right at something in the fan, it sinks back
        // 0.8 s after the eyes leave it, or 2.5 s after the last hand while it is looked at.
        const vec3 ahead = headNow_.q.rotate({0, 0, -1});
        const bool looked = dot(normalize(fanMid - headNow_.p), ahead) > std::cos(35.f * kPi / 180.f);
        fanAway_ = looked || reaching ? 0.f : fanAway_ + dt;
        fanIdle = reaching || (nearIt && looked) ? 0.f : fanIdle + dt;
        if (fanIdle > 2.5f || fanAway_ > 0.8f) { fanOpen = false; LOGI("Basket: the fan sinks back (%s)", fanAway_ > 0.8f ? "looked away" : "no hand near"); }
    } else {
        fanAway_ = 0;
    }
    fanAppear += ((fanOpen ? 1.f : 0.f) - fanAppear) * std::min(1.f, dt * (fanOpen ? 7.f : 5.f));
    if (fanOpen) fanTools = offer;
    int n = 0;
    for (int k = 0; k < kTools; ++k) n += (fanTools >> k) & 1;
    fanCount = n + (props ? 1 : 0);
    // The one that glows: the lesson's first tool not yet taken, or one never taken (NEW).
    fanGlow = -1;
    for (int k = 0; k < kTools && fanGlow < 0; ++k)
        if ((fanTools & (1 << k)) && !(toolsTaken & (1 << k))) fanGlow = k;
    // PROPS, in the fan's last slot.
    for (MenuButton& b : menu) {
        if (b.action != MenuButton::PropsFan) continue;
        const quat face = fanFaceLocal();
        b.local = Pose{fanSlotLocal(std::max(0, fanCount - 1), fanCount) + face.rotate({0, 0.012f, 0.004f}), face * quat::axisAngle({1, 0, 0}, -0.18f)};
        b.shown = props && fanAppear > 0.6f && fanOpen;
    }
    // Teaching it, until it has been used twice: the basket glows, a ghost hand reaches into it, and a slate says what to do.
    const bool teach = phase == Phase::Playing && basketTakes < 2 && offer != 0 && !lesson.active() && !holding(0) && !holding(1) &&
                       levelCardShow < 0.05f && lesson.introShow < 0.01f;
    basketTeach.clear();
    if (teach) basketTeach = !fanOpen ? std::string(tr("basket.reach"))
                           : fanGlow >= 0 ? trf("basket.take", {unlockName({Unlock::Tool, fanGlow})}) : std::string(tr("basket.takeone"));
    basketTeachA += ((teach ? 1.f : 0.f) - basketTeachA) * std::min(1.f, dt * 4.f);
    // The ghost hand: down into the basket and up again, over and over, while the basket waits to be reached into.
    const bool ghost = teach && !fanOpen;
    basketGhostA += ((ghost ? 1.f : 0.f) - basketGhostA) * std::min(1.f, dt * 3.f);
    if (fanOpen) basketGhostA = 0.f;   // a real hand is in: gone at once (fading, it hid the fan's tags behind it)
    if (basketGhostA > 0.01f) {
        const float cyc = std::fmod(time, 2.6f) / 2.6f;
        const float dip = cyc < 0.45f ? smoothstep(0.f, 0.45f, cyc) : cyc < 0.65f ? 1.f : 1.f - smoothstep(0.65f, 1.f, cyc);
        const vec3 top = bw.transform({0.f, 0.20f, 0.03f}), down = bw.transform({0.f, 0.07f, 0.0f});
        const vec3 palm = top + (down - top) * dip;
        // Fingers down into the basket, the back of the hand to the player.
        const vec3 z = vec3(0, 1, 0), y = normalize(dock().q.rotate({0, 0, 1}) * -1.f), x = cross(y, z);
        const float curl[5] = {0.2f, 0.15f, 0.15f, 0.2f, 0.25f};
        basketGhost = makeHand({palm, quatFromBasis(x, y, z)}, !basketLeft, curl);
        basketGhostA *= 1.f;   // (its own fade; it also fades at each loop's ends in the renderer)
    }
}

void Game::updateBasket(const FrameInput& in, float dt) {
    // The tabs fan out and fold.
    basketAppear += ((basketOpen ? 1.f : 0.f) - basketAppear) * std::min(1.f, dt * (basketOpen ? 9.f : 6.f));
    if (basketOpen) {
        bool near = false;
        const vec3 c = (dock() * postLocal()).transform({0, 0.12f, 0});   // MENU's tabs open beside the lantern post
        for (int h = 0; h < 2; ++h) if (in.hands[h].valid && length(in.hands[h].grip.p - c) < 0.25f) near = true;
        // (2026-11-28) MENU's tabs fold too once the eyes have been off them a moment, as the basket's fan does.
        const vec3 ahead = headNow_.q.rotate({0, 0, -1});
        const bool looked = dot(normalize(c - headNow_.p), ahead) > std::cos(40.f * kPi / 180.f);
        basketAway_ = looked ? 0.f : basketAway_ + dt;
        basketIdle = near ? 0.f : basketIdle + dt;
        if ((basketIdle > kFoldAfter || basketAway_ > 1.5f) && propTrayT <= 0) openBasket(false);
    } else {
        basketAway_ = 0;
    }
    // MENU's tabs, two to a row beside the lantern post, toward the middle: VISIT first when the headset has garden
    // visits (in the garden, outside the lesson), then GUIDE, PLACES, SETTINGS and MOVE. MENU and NOTES ride on the
    // post, which keeps to the table's corner as the garden turns.
    {
        const Pose pl = postLocal();
        for (MenuButton& b : menu) {
            if (b.action == MenuButton::Basket) b.local = pl * Pose{vec3(0.f, 0.120f, 0.017f), quat::axisAngle({1, 0, 0}, -0.30f)};
            if (b.action == MenuButton::Notes) b.local = notesLocal();
        }
        const float toMid = basketLeft ? -1.f : 1.f;
        const quat face = pl.q * quat::axisAngle({1, 0, 0}, -0.30f);
        int slot = 0;
        for (MenuButton& b : menu) {
            const bool tab = b.action == MenuButton::Visit || b.action == MenuButton::Guide || b.action == MenuButton::Places ||
                             b.action == MenuButton::Settings || b.action == MenuButton::Move;
            if (tab) {
                b.shown = basketAppear > 0.5f && phase == Phase::Playing;
                if (b.action == MenuButton::Visit) b.shown = b.shown && visitsOn && layout == Layout::Garden && mode == GameMode::Sandbox && !lesson.active();
                if (b.shown || b.action != MenuButton::Visit) {
                    const int row = slot / 2, col = slot % 2;
                    b.local = {pl.transform({toMid * (0.072f + 0.054f * float(col)), kTabTop - 0.056f * float(row), -0.004f}), face};
                    ++slot;
                }
            }
            // (2026-11-28, Justin: the round turn arrows on the rim crowded the basket and the lanterns: gone. The garden
            // turns by its rim in a hand, or a controller's stick.)
            if (b.action == MenuButton::TurnLeft || b.action == MenuButton::TurnRight) b.shown = false;
        }
    }
    updateFan(in, dt);

    // Which tools are out. Held, or lying where it was put down: always. Then the lesson's, or the open page's, or a
    // recently used one.
    uint8_t keep = 0;
    for (int k = 0; k < kTools; ++k) {
        Tool& t = tools[k];
        if (t.heldBy >= 0) { toolRecent[k] = kRecentFor; toolUsedAt[k] = time; keep |= uint8_t(1 << k); continue; }
        toolRecent[k] = std::max(0.f, toolRecent[k] - dt);
        if (t.homeT > 0) keep |= uint8_t(1 << k);
    }
    // The order things stand in the basket: newest used first, then the tools' own order.
    int order[kTools];
    for (int k = 0; k < kTools; ++k) order[k] = k;
    std::stable_sort(order, order + kTools, [&](int a, int b) { return toolUsedAt[a] > toolUsedAt[b]; });
    // The fan (updateFan): every tool in it stands in its slot, near full size, the glowing one bobbing.
    if (fanOpen || fanAppear > 0.05f) {
        int i = 0;
        for (int k = 0; k < kTools; ++k) {
            if (!(fanTools & (1 << k)) || (keep & (1 << k))) continue;
            vec3 at = fanSlotLocal(i, fanCount);
            const float roll = fanSlotRoll(i, fanCount);
            ++i;
            if (k == fanGlow) at.y += 0.006f * std::sin(time * 3.2f);
            // Long tools stand working end up, the rest as they sit; each leans out along the arc like a card in a hand,
            // and back a little to the player.
            const quat q0 = kOnHead[k] ? quat::axisAngle({0, 0, 1}, roll * 0.85f + 0.12f) * quat::axisAngle({1, 0, 0}, -kPi * 0.5f + 0.18f)
                                       : quat::axisAngle({0, 0, 1}, roll * 0.55f) * quat::axisAngle({1, 0, 0}, 0.12f);
            tools[k].restLocal = Pose{at, fanFaceLocal() * q0};
        }
        toolShown = uint8_t(keep | (fanOpen ? fanTools : 0));
        for (int k = 0; k < kTools; ++k) {
            Tool& t = tools[k];
            const bool inFan = fanOpen && (fanTools & (1 << k));
            const float goal = (t.heldBy >= 0 || t.homeT > 0 || toolsFullSize) ? 1.f : inFan ? fanSizeOf(k) : kBasketSize;
            t.size += (goal - t.size) * std::min(1.f, dt * (goal > t.size ? 9.f : 6.f));
            if (!fanOpen && !(keep & (1 << k))) t.restLocal = basketLocal() * Pose{vec3(0, -0.02f, 0), quat()};   // sinking back in
        }
        return;
    }
    // Otherwise a few small ones peek out of the basket: the lesson's first, then the newest used.
    uint8_t first = 0, recent = 0;
    if (lesson.active()) first = lessonTools;
    for (int k = 0; k < kTools; ++k) if (toolRecent[k] > 0) recent |= uint8_t(1 << k);
    // At most three stand in the basket.
    uint8_t stand = 0;
    int slots = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int q = 0; q < kTools && slots < 3; ++q) {
            const int k = order[q];
            const uint8_t bit = uint8_t(1 << k);
            if ((keep & bit) || (stand & bit) || !((pass == 0 ? first : recent) & bit)) continue;
            stand |= bit;
            // Its place in the basket: three slots side by side, the long tools on their heads, fanned a little.
            const float x = (slots - 1) * (toolsFullSize ? 0.048f : 0.052f);
            quat q0 = kOnHead[k] ? quat::axisAngle({1, 0, 0}, -1.30f) : quat();
            q0 = quat::axisAngle({0, 0, 1}, (slots - 1) * -0.22f) * q0;
            const float sz = toolsFullSize ? 1.f : kBasketSize;
            tools[k].restLocal = basketLocal() * Pose{vec3(x, kStand[k] * sz + 0.005f, kOnHead[k] ? 0.012f * sz : 0.f), q0};
            ++slots;
        }
    // Everything else waits inside the basket, out of sight.
    for (int k = 0; k < kTools; ++k)
        if (!((keep | stand) & (1 << k))) tools[k].restLocal = basketLocal() * Pose{vec3(0, -0.02f, 0), quat()};
    toolShown = uint8_t(keep | stand);
    // Small in the basket, full size in the hand or lying where it was put down (2026-11-19: at full size they
    // passed through one another in the basket).
    for (int k = 0; k < kTools; ++k) {
        Tool& t = tools[k];
        const float goal = (t.heldBy >= 0 || t.homeT > 0 || toolsFullSize) ? 1.f : kBasketSize;
        t.size += (goal - t.size) * std::min(1.f, dt * (goal > t.size ? 9.f : 6.f));
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Pictures instead of lists: the guide card, the wish card, arrival seals and the want bubble (steps 3 and 5).

namespace {
// A pinch, bare or with a controller's trigger: where it is and whether it is closed (with hysteresis).
bool pinchNow(const Game& g, const HandInput& hi, int h, bool was, vec3& at) {
    if (!hi.valid) return false;
    if (g.handBare[h]) { at = g.handPose[h].pinchPoint; return g.handPose[h].pinch > (was ? 0.45f : 0.75f); }
    at = hi.aimValid ? hi.aim.p : hi.grip.p;
    return hi.use > (was ? 0.3f : 0.6f);
}
}  // namespace

void Game::updateKit(const FrameInput& in, float dt) {
    figures.clear();
    const bool playing = phase == Phase::Playing;
    const vec3 up = tablePose.q.rotate({0, 1, 0});
    // ---- the guide card: beside the basket, facing the player ----
    {
        const float inner = basketLeft ? 1.f : -1.f;
        guidePose = dock() * basketLocal() * Pose{vec3(inner * 0.150f, 0.250f, -0.050f), yawQuat(inner * 0.20f) * quat::axisAngle({1, 0, 0}, -0.18f)};
    }
    for (int k = 0; k < 2; ++k) guideArrowFlash[k] = std::max(0.f, guideArrowFlash[k] - dt * 3.f);
    // Each open card closes with the button in its top right corner (2026-11-22: they had none; GUIDE again was the
    // only way, and nothing said so).
    for (int c = 0; c < 2; ++c) {
        cardCloseFlash[c] = std::max(0.f, cardCloseFlash[c] - dt * 3.f);
        if (!playing || cardShow[c] < 0.5f || cardHalf[c].x <= 0) { cardCloseHover[c] = 0; cardClosePress[c] = Press{}; continue; }
        if (pokeButton(in, cardCloseAt(c), {0.012f, 0.012f}, cardClosePress[c], cardCloseHover[c], dt) && cardCloseFlash[c] <= 0) {
            cardCloseFlash[c] = 1;
            sound.hit(SoundEv::Click, cardCloseAt(c).p);
            director.closeCards();
            LOGI("Cards: closed with their button");
        }
    }
    // Opened: on a kind that came in unseen, if it is one of the three.
    const bool guideOn = guideCardOn();
    if (guideOn && !guideWasOn_ && !missed.empty()) {
        for (size_t q = 0; q < visitors.guideKinds.size(); ++q)
            if (std::find(missed.begin(), missed.end(), Species(visitors.guideKinds[q])) != missed.end()) { guidePick = int(q); break; }
        missed.clear();
    }
    guideWasOn_ = guideOn;
    const int kind = guideKind();
    if (playing && guideCardOn() && kind >= 0) {
        for (int k = 0; k < 2; ++k) {
            const vec2 a = cardArrow(k);
            if (pokeButton(in, guidePose * Pose{vec3(a.x, a.y, 0.002f), quat()}, {0.011f, 0.011f}, guideArrowPress[k], guideArrowHover[k], dt) &&
                guideArrowFlash[k] <= 0) {
                guideArrowFlash[k] = 1;
                const int n = int(visitors.guideKinds.size());
                guidePick = (guidePick + (k ? 1 : n - 1)) % std::max(n, 1);
                sound.hit(SoundEv::Click, guidePose.p);
            }
        }
        const vec2 f = cardFace();
        creatureAsset(Species(kind));
        figures.push_back({Species(kind), guidePose * Pose{vec3(f.x, f.y - 0.030f, 0.012f), quat()}, 0.042f});
    }
    // ---- the wish card ----
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        vec3 at;
        const bool pinch = playing && pinchNow(*this, hi, h, wishPrevPinch_[h], at);
        const bool starts = pinch && !wishPrevPinch_[h] && !holding(h) && pinchSeed[h] < 0;
        wishPrevPinch_[h] = pinch;
        if (wish.hand == h) {
            if (pinch) {
                // Carried by its top: it hangs just under the pinch, turned to face the head.
                vec3 to = in.head.p - at;
                to.y = 0;
                const float yaw = std::atan2(to.x, to.z);
                const Pose world{at - up * (kGuideH * kWishScale * 0.45f), yawQuat(yaw) * quat::axisAngle({1, 0, 0}, -0.12f)};
                wish.local = tablePose.inverse() * world;
            } else {
                wish.hand = -1;
                const vec3 p = wishPose().p;
                const vec2 f = cardFace();
                if (length(p - guidePose.transform({f.x, f.y, 0})) < 0.06f || length(tablePose.inverseTransform(p)) > 0.95f) {
                    LOGI("Wish card: put away (%s)", speciesDef(Species(wish.sp)).key.c_str());
                    wish.sp = -1;
                } else {
                    wish.bright = 1;
                    LOGI("Wish card: pinned (%s)", speciesDef(Species(wish.sp)).key.c_str());
                }
            }
        } else if (starts && wish.hand < 0) {
            const vec2 f = cardFace();
            if (guideCardOn() && kind >= 0 && length(at - guidePose.transform({f.x, f.y, 0})) < 0.040f) {
                wish.sp = kind;   // pulled out of the guide (a new one replaces an old)
                wish.hand = h;
                wish.appear = 0.3f;
                sound.hit(SoundEv::Grab, at);
                LOGI("Wish card: pulled out of the guide (%s)", speciesDef(Species(kind)).key.c_str());
            } else if (wish.sp >= 0 && length(at - wishPose().transform({0, kGuideH * kWishScale * 0.45f, 0})) < 0.035f) {
                wish.hand = h;   // taken up again by its top
                sound.hit(SoundEv::Grab, at);
            }
        }
    }
    if (wish.sp >= 0) {
        wish.appear = std::min(1.f, wish.appear + dt * 3.f);
        wish.bright = std::max(0.f, wish.bright - dt * 0.8f);
        // Low over the bed (the head within 30 cm of the plot's surface, over the plot): it folds to the face.
        const vec3 hl = boxPose.inverseTransform(in.head.p);
        const bool low = std::fabs(hl.x) < kW * 0.5f + 0.05f && std::fabs(hl.z) < kD * 0.5f + 0.15f && hl.y < 0.30f;
        wish.compact += ((low && wish.hand < 0 ? 1.f : 0.f) - wish.compact) * std::min(1.f, dt * 4.f);
        const Pose wp = wishPose();
        const vec2 f = cardFace();
        const float s = kWishScale;
        creatureAsset(Species(wish.sp));
        figures.push_back({Species(wish.sp), wp * Pose{vec3(f.x * s * (1.f - wish.compact), (f.y - 0.030f) * s, 0.010f), quat()}, 0.042f * s});
    }
    // ---- arrival seals ----
    for (int s = 0; s < kMaxSpecies; ++s) {
        bool here = false;
        for (const Visitor& v : visitors.list) if (int(v.sp) == s) here = true;
        if (!here) sealed_[s] = 0;
    }
    for (const Visitor& v : visitors.list) {
        if (v.sp >= Species(kMaxSpecies) || sealed_[v.sp] || v.spirit < 0.5f || v.state != Visitor::Arriving) continue;
        sealed_[v.sp] = 1;
        if (seals.size() >= 3) seals.erase(seals.begin());
        const float gx = clampf(v.p.x, 0.f, sim.width()), gz = clampf(v.p.z, 0.f, sim.depth());
        seals.push_back({v.sp, vec3(v.p.x, sim.sandAt(gx, gz) + 0.075f, v.p.z)});
        LOGI("Seal: %s comes in at (%.2f %.2f)", speciesDef(v.sp).key.c_str(), v.p.x, v.p.z);
    }
    const vec3 gaze = in.head.q.rotate({0, 0, -1});
    for (size_t k = 0; k < seals.size();) {
        Seal& sl = seals[k];
        sl.t += dt;
        const vec3 w = simToWorld(sl.at);
        const vec3 to = normalize(w - in.head.p);
        if (dot(to, gaze) > 0.87f) sl.seenFor += dt;   // within 30 degrees of where the head points
        const float life = sl.seenFor > 0 ? std::min(12.f, sl.t - sl.seenFor + 4.f) : 12.f;
        const float target = sl.t < life ? 1.f : 0.f;
        sl.alpha += (target - sl.alpha) * std::min(1.f, dt * 3.f);
        if (sl.t > life && sl.alpha < 0.02f) {
            // Never looked at: the guide opens on it next time (step 6).
            if (sl.seenFor <= 0 && std::find(missed.begin(), missed.end(), sl.sp) == missed.end()) {
                missed.push_back(sl.sp);
                if (missed.size() > 3) missed.erase(missed.begin());
                LOGI("Seal: %s came in unseen; the guide will open on it", speciesDef(sl.sp).key.c_str());
            }
            seals.erase(seals.begin() + long(k));
            continue;
        }
        // Its face, small, standing on the seal (facing the player across the table).
        creatureAsset(sl.sp);
        vec3 tp = in.head.p - w;
        tp.y = 0;
        figures.push_back({sl.sp, Pose{w - up * 0.020f, yawQuat(std::atan2(tp.x, tp.z))}, 0.036f * sl.alpha});
        ++k;
    }
    // ---- boop: a fingertip on a Nuvlet always gets a little reaction (its happy clip), every couple of seconds ----
    boopCool_.resize(visitors.list.size(), 0.f);
    for (float& c : boopCool_) c = std::max(0.f, c - dt);
    for (int h = 0; h < 2 && playing; ++h) {
        const HandInput& hi = in.hands[h];
        if (!hi.valid || holding(h) || pinchSeed[h] >= 0 || h == rimGrip || h == rimGrip2) continue;
        const vec3 tip = worldToSim(handBare[h] ? handTip[h] : (hi.aimValid ? hi.aim.p : hi.grip.p));
        for (size_t i = 0; i < visitors.list.size(); ++i) {
            Visitor& v = visitors.list[i];
            if (v.spirit > 0.5f || boopCool_[i] > 0 || v.state == Visitor::OnHand || v.state == Visitor::Leaving) continue;
            const float hgt = speciesDef(v.sp).height * v.size;
            const vec3 c = v.p + vec3(0, hgt * 0.5f, 0);
            const float r = std::max(0.012f, hgt * 0.45f);
            if (length(tip - c) > r) continue;
            v.cheer = 1;
            boopCool_[i] = 2.5f;
            ++boops;
            sound.hit(SoundEv::Plop, simToWorld(c));
            LOGI("Boop: the %s", speciesDef(v.sp).key.c_str());
        }
    }
    // ---- leaning in: the open basket folds while the head is low over the bed (nothing between face and garden) ----
    {
        const vec3 hl = boxPose.inverseTransform(in.head.p);
        const bool low = std::fabs(hl.x) < kW * 0.5f && std::fabs(hl.z) < kD * 0.5f + 0.05f && hl.y < 0.28f;
        lowFor_ = low ? lowFor_ + dt : 0.f;
        if (lowFor_ > 1.0f && basketOpen && propTrayT <= 0) openBasket(false);
    }
    // ---- coming back: the newest resident cheers once, a few seconds after the garden is there (step 6) ----
    if (returnCue_ && playing && playTime_ > 3.f) {
        returnCue_ = false;
        for (size_t i = visitors.list.size(); i-- > 0;)
            if (visitors.list[i].resident && visitors.list[i].spirit < 0.5f) {
                visitors.list[i].cheer = 1;
                LOGI("Kit: welcome back: the %s cheers", speciesDef(visitors.list[i].sp).key.c_str());
                break;
            }
    }
    // ---- the want bubble ----
    {
        int best = -1;
        float bestCos = 0.978f;   // within about 12 degrees of the gaze
        for (size_t i = 0; i < visitors.list.size(); ++i) {
            const Visitor& v = visitors.list[i];
            if (v.spirit > 0.5f || v.state == Visitor::Leaving || v.state == Visitor::Watch) continue;   // (a waiting wisp has its sign)
            const vec3 w = simToWorld(v.p + vec3(0, speciesDef(v.sp).height * 0.5f, 0));
            const vec3 d = w - in.head.p;
            const float dist = length(d);
            if (dist > 0.40f || dist < 0.02f) continue;   // only when leaning in close
            const float c = dot(d / dist, gaze);
            if (c > bestCos) { bestCos = c; best = int(i); }
        }
        if (playing && best >= 0 && best == bubbleVisitor) bubbleLook += dt;
        else if (best >= 0) { bubbleVisitor = best; bubbleLook = 0; }
        else bubbleLook = std::max(0.f, bubbleLook - dt * 2.f);
        const bool show = bubbleVisitor >= 0 && bubbleLook > 0.8f && bubbleVisitor < int(visitors.list.size());
        bubbleShow += ((show ? 1.f : 0.f) - bubbleShow) * std::min(1.f, dt * (show ? 5.f : 2.5f));
        if (bubbleShow < 0.01f && best < 0) bubbleVisitor = -1;
        if (bubbleVisitor >= int(visitors.list.size())) { bubbleVisitor = -1; bubbleShow = 0; }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Easy to come back to (step 6): the pinned wish card and the basket's side are kept beside the garden; on return the
// wish card brightens once.

void Game::saveKit() const {
    if (savePath.empty()) return;
    progress.save(savePath + ".progress");
    if (FILE* f = std::fopen((savePath + ".kit").c_str(), "wb")) {
        const Pose& l = wish.local;
        std::fprintf(f, "kit 1\nbasket %d\nlanternnight %d\nwish %d %.5f %.5f %.5f %.5f %.5f %.5f %.5f\ntaught %d\ntaken %d %d\ntips %d %d\n", basketLeft ? 1 : 0,
                     lanternNightDone ? 1 : 0, wish.hand < 0 ? wish.sp : -1, l.p.x, l.p.y, l.p.z, l.q.x, l.q.y, l.q.z, l.q.w,
                     (menuTaught ? 1 : 0) | (notesTaught ? 2 : 0), int(toolsTaken), basketTakes, pouchTips, sackTips);
        std::fclose(f);
    }
}

void Game::loadKit() {
    if (savePath.empty() || freshGarden) { if (prefsBasketSet_) basketLeft = prefsBasket_; return; }
    progressLoaded_ = progress.load(savePath + ".progress");
    FILE* f = std::fopen((savePath + ".kit").c_str(), "rb");
    if (!f) { if (prefsBasketSet_) basketLeft = prefsBasket_; return; }
    char key[32];
    while (std::fscanf(f, "%31s", key) == 1) {
        const std::string k = key;
        int a = 0;
        if (k == "basket" && std::fscanf(f, "%d", &a) == 1) basketLeft = a != 0;
        else if (k == "lanternnight" && std::fscanf(f, "%d", &a) == 1) lanternNightDone = a != 0;
        else if (k == "taught" && std::fscanf(f, "%d", &a) == 1) { menuTaught = (a & 1) != 0; notesTaught = (a & 2) != 0; }
        else if (k == "tips") {
            int sb = 0;
            if (std::fscanf(f, "%d %d", &a, &sb) == 2) { pouchTips = std::max(0, std::min(2, a)); sackTips = std::max(0, std::min(2, sb)); }
        }
        else if (k == "taken") {
            int tb = 0;
            if (std::fscanf(f, "%d %d", &a, &tb) == 2) { toolsTaken = uint8_t(a); basketTakes = tb; }
        }
        else if (k == "wish") {
            Pose l;
            if (std::fscanf(f, "%d %f %f %f %f %f %f %f", &a, &l.p.x, &l.p.y, &l.p.z, &l.q.x, &l.q.y, &l.q.z, &l.q.w) == 8 && a >= 0 && a < speciesCount()) {
                wish.sp = a;
                wish.local = {l.p, normalize(l.q)};
                wish.hand = -1;
                wish.appear = 0;
                wish.bright = 1;   // the return cue: it brightens once
            }
        } else if (k == "kit") {
            std::fscanf(f, "%d", &a);
        }
    }
    std::fclose(f);
    if (prefsBasketSet_) basketLeft = prefsBasket_;   // the player's own hand, kept for every garden
    returnCue_ = true;
    buildMenu();
    LOGI("Kit: basket at the %s, wish card %s, Lantern Night %s", basketLeft ? "left" : "right",
         wish.sp >= 0 ? speciesDef(Species(wish.sp)).key.c_str() : "none", lanternNightDone ? "has been" : "not yet");
}

// ---------------------------------------------------------------------------------------------------------------
// Lantern Night (step 7).

bool Game::lanternNightReady(std::string* why) const {
    bool ring[7] = {};
    int legends = 0;
    auto mark = [&](const Visitor& v, bool resting) {
        if (!resting && (!v.resident || v.state == Visitor::Leaving)) return;
        const int r = speciesDef(v.sp).ring;
        if (r >= 1 && r <= 6) ring[r] = true;
        if (r == 6) ++legends;
    };
    for (const Visitor& v : visitors.list) mark(v, false);
    for (const Visitor& v : visitors.resting) mark(v, true);
    const bool lit = visitors.lanterns >= 60;
    bool rings = true;
    for (int r = 1; r <= 5; ++r) rings = rings && ring[r];
    if (why) {
        char b[160];
        std::snprintf(b, sizeof(b), "%d of 60 lanterns; rings %d%d%d%d%d; %d legend%s settled", visitors.lanterns, ring[1], ring[2], ring[3], ring[4], ring[5],
                      legends, legends == 1 ? "" : "s");
        *why = b;
    }
    if (levelsOn && !progress.feature(Feature::LanternNight)) return false;   // level 38 (docs/LEVELS.md)
    return lit && rings && legends >= 1;
}

void Game::startLanternNight(const char* why) {
    if (finaleT >= 0) return;
    finaleT = 0;
    lanternNightDone = true;   // once: recorded at its start, so leaving in the middle does not bring it back
    saveKit();
    openBasket(false);
    openSettings(false);
    openPlaces(false);
    director.closeCards();
    director.report(Ev::LanternNight);
    std::string state;
    lanternNightReady(&state);
    LOGI("Lantern Night (%s): %s, %.1f h", why, state.c_str(), timeOfDay);
}

void Game::updateFinale(float dt) {
    // At the first dusk once everything is there (in the garden, outside the lesson).
    if (!lanternNightDone && finaleT < 0 && layout == Layout::Garden && !lesson.active() && timeOfDay >= 18.5f && timeOfDay < 21.f &&
        lanternNightReady())
        startLanternNight("dusk with every ring and a legend");
    if (finaleT < 0) return;
    finaleT += dt;
    if (finaleT > 48.f) {
        finaleT = -1;
        LOGI("Lantern Night: over; the garden plays on");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The gardener's path (docs/LEVELS.md): experience from the garden's firsts, and what the level opens.

bool Game::opened(Unlock::Type t, int id) const {
    if (!levelsOn) return true;
    switch (t) {
        case Unlock::Tool: return progress.level >= Progress::toolLevel(id, layout == Layout::Garden);
        case Unlock::Seed: return progress.level >= Progress::seedLevel(id, layout == Layout::Garden);
        case Unlock::Prop: return progress.prop(id);
        case Unlock::Kind: return progress.kind(Species(id));
        case Unlock::Plot: return Progress::plotForLevel(progress.level) >= id;
        case Unlock::Feature: return progress.feature(Feature(id));
    }
    return true;
}

void Game::updateProgress(float dt) {
    const int n = speciesCount();
    progress.sized(n);
    progress.update(dt);
    // Which kinds may come (the visitors' gate).
    visitors.levelGate = levelsOn;
    visitors.soilPourAt = soilPourAt;
    visitors.soilPourAge = time - soilPourT;
    if (levelsOn) {
        visitors.kindOpen.resize(size_t(n));
        visitors.kindVisit.resize(size_t(n));
        // Notice: its level; the Earthworm also waits under the big stone until it is lifted away (section 4.2).
        bool bigStone = false;
        for (const Prop& p : world.props) bigStone |= p.variant == kBigStoneVariant;
        const Species worm = speciesByKey("worm");
        for (int k = 0; k < n; ++k) {
            visitors.kindOpen[size_t(k)] = progress.kind(Species(k)) && !(Species(k) == worm && bigStone) ? 1 : 0;
            visitors.kindVisit[size_t(k)] = progress.visit(Species(k)) ? 1 : 0;
        }
        visitors.preferKind = wish.sp >= 0 ? wish.sp : -1;
        visitors.soilFood = progress.feature(Feature::Food);
        visitors.crustCounts = overgrown;
        visitors.troublesOn = progress.feature(Feature::Trouble1);
        const Species lady = speciesByKey("beetle");
        visitors.keepSick = progress.level >= 7 && lady != kNoSpecies && size_t(lady) < progress.visited.size() && !progress.visited[size_t(lady)];
        // Level 7 (docs/LEVELS.md section 6): one planted bed falls sick, once, and stays sick until the Ladybird visits.
        if (progress.level >= 7 && !(progress.beats & 1u)) {
            Decor* pick = nullptr;
            for (Decor& d : world.decor) {
                if (d.state != 0 || d.kind < uint8_t(DecorKind::Sunbell) || d.kind > uint8_t(DecorKind::Moonflower) || d.kind == uint8_t(DecorKind::Reed) || d.grow < 0.9f || d.health != 0) continue;
                if (!pick || d.kind == uint8_t(DecorKind::Sunbell)) pick = &d;
            }
            if (pick) {
                pick->health = 1;
                pick->tint = 0.6f;
                ++world.version;
                progress.beats |= 1u;
                saveKit();
                LOGI("Levels: level 7: a bed falls sick and waits for the Ladybird");
            }
        }
    }
    for (size_t k = 0; k < poofs.size();) { poofs[k].t += dt; if (poofs[k].t > 1.2f) poofs.erase(poofs.begin() + long(k)); else ++k; }
    for (int k = 0; k < kTools; ++k) if (toolNew[k] >= 0) { toolNew[k] += dt; if (toolNew[k] > 25.f || tools[k].heldBy >= 0) toolNew[k] = -1; }
    if (phase != Phase::Playing || layout != Layout::Garden) { grownBaseSet_ = false; levelDialLook = 0; return; }
    {
        // The level dial's card: it opens once the dial has been looked at for 0.4 s and stays while the eyes are on
        // the dial or the card.
        const vec3 ahead = headNow_.q.rotate({0, 0, -1});
        auto within = [&](vec3 at, float deg) { return dot(normalize(at - headNow_.p), ahead) > std::cos(deg * kPi / 180.f); };
        const bool open = levelDialLook > 0.5f;
        const bool look = levelsOn && (within(levelDialWorld().p, open ? 12.f : 6.f) || (open && within(levelCardWorld().p, 14.f)));
        levelDialDwell_ = look ? levelDialDwell_ + dt : 0.f;
        const float want = look && (open || levelDialDwell_ > 0.4f) ? 1.f : 0.f;
        levelDialLook += (want - levelDialLook) * std::min(1.f, dt * 6.f);
    }
    const vec3 up = tablePose.q.rotate({0, 1, 0});
    // The ghost hand on the big stone (docs/LEVELS.md section 4.2): if nobody has touched any mess 12 s after the start,
    // a see-through hand shows the move once a loop: down to the stone, close, carry it past the near rim, let go.
    for (int h = 0; h < 2; ++h)
        if (heldProp[h] >= 0 && heldProp[h] < int(world.props.size()) && isMess(world.props[size_t(heldProp[h])].variant)) messTouched_ = true;
    if (levelsOn && overgrown && !messTouched_ && !lesson.active()) {
        const Prop* big = nullptr;
        for (const Prop& p : world.props) if (p.variant == kBigStoneVariant && !p.held) big = &p;
        stoneIdle_ = big && !holding(0) && !holding(1) ? stoneIdle_ + dt : 0.f;
        if (big && stoneIdle_ > 12.f) {
            static const float kOpenC[5] = {0.05f, 0.05f, 0.05f, 0.05f, 0.05f}, kFistC[5] = {0.8f, 1, 1, 1, 1};
            const float u = std::fmod(stoneIdle_ - 12.f, 4.2f);
            const float ground = sim.sandAt(clampf(big->p.x, 0.f, sim.width()), clampf(big->p.z, 0.f, sim.depth()));
            const vec3 above = {big->p.x, ground + 0.075f, big->p.z + 0.09f}, on = {big->p.x, ground + 0.030f, big->p.z};
            const vec3 lifted = {big->p.x, ground + 0.080f, big->p.z + 0.02f}, past = {big->p.x, ground + 0.070f, sim.depth() + 0.10f};
            auto ease = [](float x) { x = clampf(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); };
            vec3 at = above;
            float shut = 0;
            if (u < 1.0f) at = lerp(above, on, ease(u / 1.0f));
            else if (u < 1.4f) { at = on; shut = ease((u - 1.0f) / 0.4f); }
            else if (u < 2.0f) { at = lerp(on, lifted, ease((u - 1.4f) / 0.6f)); shut = 1; }
            else if (u < 3.0f) { at = lerp(lifted, past, ease((u - 2.0f) / 1.0f)); shut = 1; }
            else { at = past; shut = 1.f - ease((u - 3.0f) / 0.3f); }
            float curl[5];
            for (int f = 0; f < 5; ++f) curl[f] = kOpenC[f] + (kFistC[f] - kOpenC[f]) * shut;
            const quat q = boxPose.q * quat::axisAngle({1, 0, 0}, -0.55f);
            lesson.ghost = makeHand({simToWorld(at), q}, true, curl, 0.1f);
            lesson.ghostHolds = -1;
            lesson.ghostAlpha = 0.5f;
            lesson.ghostFade_ = std::min(1.f, std::min(u / 0.3f, (4.2f - u) / 0.5f));
        }
    }
    // The bottle's first pour (docs/LEVELS.md level 2): once it is open, if a waiting wisp asks for water and the bottle
    // has not been taken for 10 s, a ghost hand holds it over the ring and sprays.
    if (tools[Tool::Bottle].heldBy >= 0) bottleUsed_ = true;
    if (levelsOn && overgrown && !bottleUsed_ && progress.tool(Tool::Bottle) && !lesson.active() && levelCardShow < 0.05f) {
        const int ti = traceShown();
        const Visitor* w = ti >= 0 ? &visitors.list[size_t(ti)] : nullptr;
        const bool wantsWater = w && (speciesDef(w->sp).lure == Lure::DampSoil || speciesDef(w->sp).lure == Lure::SoilDamp);
        bottleIdle_ = wantsWater && !holding(0) && !holding(1) ? bottleIdle_ + dt : 0.f;
        if (wantsWater && bottleIdle_ > 7.f) {
            static const float kHoldC[5] = {0.7f, 0.85f, 0.9f, 0.9f, 0.9f};
            const float u = std::fmod(bottleIdle_ - 7.f, 3.5f);
            const vec2 r = w->target;
            const float ground = sim.sandAt(clampf(r.x, 0.f, sim.width()), clampf(r.y, 0.f, sim.depth()));
            const vec3 at = {r.x, ground + 0.085f + 0.004f * std::sin(u * 6.f), r.y + 0.04f};
            float curl[5];
            for (int f = 0; f < 5; ++f) curl[f] = kHoldC[f];
            curl[1] = u > 0.8f && u < 2.8f ? 0.55f + 0.25f * std::sin(u * 14.f) : 0.85f;   // the index squeezes the trigger
            const quat q = boxPose.q * quat::axisAngle({1, 0, 0}, -0.35f);
            lesson.ghost = makeHand({simToWorld(at), q}, true, curl, 0.1f);
            lesson.ghostHolds = Tool::Bottle;
            lesson.ghostHoldPose = Pose{simToWorld(at + vec3(0, -0.010f, -0.012f)), q * quat::axisAngle({1, 0, 0}, 0.9f)};
            lesson.ghostAlpha = 0.5f;
            lesson.ghostFade_ = std::min(1.f, std::min(u / 0.3f, (3.5f - u) / 0.4f));
        }
    }
    // The big stone of the overgrown start: every 2.5 s it gives a little nudge from below, and the Earthworm's head
    // peeks out of the seam on the player's side (docs/LEVELS.md section 4.2: something is alive under there).
    {
        const Species worm = speciesByKey("worm");
        for (Prop& p : world.props) {
            if (p.variant != kBigStoneVariant || p.held) continue;
            const float ph = std::fmod(time, 2.5f);
            p.tilt = ph < 0.28f ? 0.07f * std::sin(ph / 0.28f * kPi) : 0.f;
            if (worm == kNoSpecies || (size_t(worm) < progress.noticed.size() && progress.noticed[size_t(worm)])) continue;
            creatureAsset(worm);
            const float peek = ph > 0.15f && ph < 1.9f ? std::min(1.f, std::sin((ph - 0.15f) / 1.75f * kPi) * 1.6f) : 0.f;
            const vec3 seam = {p.p.x, sim.sandAt(clampf(p.p.x, 0.f, sim.width()), clampf(p.p.z + 0.03f, 0.f, sim.depth())) - 0.006f + 0.012f * peek,
                               p.p.z + 0.032f};
            const vec3 w = simToWorld(seam), toPlayer = simToWorld(seam + vec3(0, 0, 1)) - w;
            figures.push_back({worm, Pose{w, yawQuat(std::atan2(toPlayer.x, toPlayer.z))}, 0.019f});
        }
    }
    // A garden saved before levels: what it already has is credited once, quietly (no ceremony for old news).
    if (!progressLoaded_ && !progressCredited_ && playTime_ > 0.5f) {
        progressCredited_ = true;
        int credit = 0;
        auto creditOne = [&](const Visitor& v) {
            const size_t s = size_t(v.sp);
            if (s >= progress.settled.size() || progress.settled[s]) return;
            progress.noticed[s] = progress.visited[s] = progress.settled[s] = 1;
            progress.residentsOf[s] = 1;
            credit += 40 + 80 + 250;
            if (v.friendly) { progress.befriended[s] = 1; credit += 150; }
        };
        for (const Visitor& v : visitors.list) if (v.resident) creditOne(v);
        for (const Visitor& v : visitors.resting) creditOne(v);
        if (credit > 0) {
            progress.xp += credit;
            while (progress.xp >= Progress::xpFor(progress.level + 1) && progress.level < 99) ++progress.level;
            LOGI("Progress: a garden from before levels: %d XP credited for its residents, level %d", credit, progress.level);
            saveKit();
        }
    }
    if (levelSeen_ < 0) levelSeen_ = progress.level;   // (a loaded garden's level is not news)
    const int levelWas = levelSeen_;   // level-ups since last frame, wherever the XP came from
    // The welcome's stages, first of each kind.
    std::vector<int> residents(size_t(n), 0);
    for (const Visitor& v : visitors.resting) if (size_t(v.sp) < residents.size()) ++residents[size_t(v.sp)];
    for (const Visitor& v : visitors.list) {
        const size_t s = size_t(v.sp);
        if (s >= size_t(n) || v.state == Visitor::Leaving) continue;
        const vec3 at = simToWorld(v.p) + up * (speciesDef(v.sp).height * v.size + 0.02f);
        const char* key = speciesDef(v.sp).key.c_str();
        if (!progress.noticed[s]) { progress.noticed[s] = 1; progress.add(40, at, (std::string(key) + " noticed").c_str()); }
        if (v.state == Visitor::Watch) continue;
        if (!progress.visited[s]) { progress.visited[s] = 1; progress.add(80, at, (std::string(key) + " visits").c_str()); }
        if (v.resident) {
            ++residents[s];
            if (!progress.settled[s] && (!levelsOn || v.settledFor > 1.6f)) { progress.settled[s] = 1; progress.add(250, at, (std::string(key) + " settles").c_str()); }
        }
        if (v.friendly && !progress.befriended[s]) {
            progress.befriended[s] = 1;
            progress.add(150, at, (std::string(key) + " befriended").c_str());
            if (levelsOn && mealOf(v.sp) == Meal::Soil) {
                // Its gift (docs/LEVELS.md level 5): a strip of dark, loose soil beside its home, ready to plant.
                const float cx = clampf(v.home.x + 0.05f, 0.05f, sim.width() - 0.05f), cz = clampf(v.home.y, 0.03f, sim.depth() - 0.03f);
                for (int j = 0; j < sim.nz; ++j)
                    for (int i = 0; i < sim.nx; ++i) {
                        const float x = (i + 0.5f) * sim.dx, z = (j + 0.5f) * sim.dx;
                        if (std::fabs(x - cx) > 0.040f || std::fabs(z - cz) > 0.015f) continue;
                        const int c = sim.idx(i, j);
                        sim.m[c] = std::max(sim.m[c], 0.42f); sim.dirt[c] = 1.f; sim.grass[c] = 0.f;
                    }
                ++sim.grassVersion;
                giftAt_ = {cx, cz};
                giftT_ = 0;
                LOGI("Garden: the %s, a friend now, loosens a strip of soil beside its home", key);
            }
        }
    }
    for (int s = 0; s < n; ++s) {
        const int was = progress.residentsOf[size_t(s)];
        if (residents[size_t(s)] > was) {
            if (was >= 1 && (!levelsOn || progress.feature(Feature::SecondOfKind))) progress.add(60, basketWorld().p + up * 0.15f, "a second of a kind settles");
            progress.residentsOf[size_t(s)] = uint8_t(std::min(residents[size_t(s)], 255));
        }
    }
    // Plants: each kind's first bloom; the first thirty sprouts. Only a bloom the player grew pays (2026-11-19 polish):
    // the plants the scene starts with are counted when play begins, and a kind pays once it has more grown than that.
    int16_t grown[32] = {};
    const Decor* grownAt[32] = {};
    for (const Decor& d : world.decor) {
        if (d.state != 0 || d.grow < 0.9f) continue;
        for (int k = 0; k < kSeedKinds && k < 32; ++k)
            if (seedInfo(k).plant == DecorKind(d.kind)) { ++grown[k]; grownAt[k] = &d; }
    }
    for (int k = 0; k < kSeedKinds && k < 32; ++k) {
        if (!grownBaseSet_) { grownBase_[k] = grown[k]; continue; }
        if (grown[k] < grownBase_[k]) grownBase_[k] = grown[k];   // one of the scene's own has gone
        if (grown[k] <= grownBase_[k] || (progress.bloomedKinds >> k) & 1u) continue;
        progress.bloomedKinds |= 1u << k;
        const Decor& d = *grownAt[k];
        progress.add(40, simToWorld({d.x, world.decorBaseY(sim, d) + 0.03f, d.z}), (std::string(tr(seedInfo(k).name)) + " blooms").c_str());
    }
    grownBaseSet_ = true;
    if (seenSprouted_ < 0) seenSprouted_ = world.sprouted;
    while (world.sprouted > seenSprouted_) {
        ++seenSprouted_;
        if (progress.sprouts < 30) {
            ++progress.sprouts;
            const vec2 at = world.plantedAt;
            progress.add(3, simToWorld({at.x, sim.sandAt(clampf(at.x, 0.f, sim.width()), clampf(at.y, 0.f, sim.depth())) + 0.02f, at.y}), "a sprout");
        }
    }
    payDecorating(dt);
    // The lawn grows and creeps a little, once a second (SandSim::growGrass).
    grassClock_ += dt;
    if (grassClock_ >= 1.f) { sim.growGrass(grassClock_, uint32_t(time * 13.f) + 7u); grassClock_ = 0; }
    if (progress.level != levelWas && levelsOn) {   // (with levels off nothing opens, so the basket is left as it is)
        // A tool the level opened hops into the basket: it stands there, newest first, and glows a while.
        for (int L = levelWas + 1; L <= progress.level; ++L)
            for (const Unlock& u : Progress::unlocksAt(L, layout == Layout::Garden))
                if (u.type == Unlock::Tool && u.id >= 0 && u.id < kTools) { toolRecent[u.id] = 90.f; toolUsedAt[u.id] = time + 1.f; toolNew[u.id] = 0; }
        saveKit();
        openBasket(false);
        buildMenu();   // a tab or an arrow may have opened
        const int want = std::min(Progress::plotForLevel(progress.level), kPlots - 2);
        if (overgrown && want > plot) growPending_ = true;   // (a garden from before levels keeps its chosen size)
    }
    levelSeen_ = progress.level;
    if (growPending_) {
        bool onHand = false;
        for (const Visitor& v : visitors.list) onHand |= v.state == Visitor::OnHand || v.state == Visitor::ToHand;
        for (const Critter& k : creatures.list) onHand |= k.state == Critter::OnHand || k.state == Critter::GoHand;
        if (!holding(0) && !holding(1) && rimGrip < 0 && rimGrip2 < 0 && !onHand) {
            growPending_ = false;
            const int want = std::min(Progress::plotForLevel(progress.level), kPlots - 2);
            if (want > plot) growGarden(want);
        }
    }
    if (growT >= 0) { growT += dt; if (growT > 4.f) growT = -1; }
    if (giftT_ >= 0) { giftT_ += dt; if (giftT_ > 6.f) giftT_ = -1; }
    // The garden comes alive round the life in it (the overgrown start): the crust softens within a few centimetres of
    // each resident's home and of each grown plant, and round a resident a ring of short turf creeps in. Once a second.
    aliveClock_ += dt;
    if (levelsOn && overgrown && aliveClock_ > 1.f) {
        aliveClock_ = 0;
        auto tend = [&](float cx, float cz, float r, float turf) {
            const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
            const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
            bool grew = false;
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float x = (i + 0.5f) * sim.dx, z = (j + 0.5f) * sim.dx, d2 = ((x - cx) * (x - cx) + (z - cz) * (z - cz)) / (r * r);
                    if (d2 > 1.f) continue;
                    const int c = sim.idx(i, j);
                    if (sim.w[c] > 0.002f) continue;
                    sim.m[c] = std::max(sim.m[c], 0.14f * (1.f - 0.5f * d2));
                    // turf creeps in as an uneven patch (noise at its edge), thinner toward the rim of it
                    const float edge = 0.55f + 0.45f * std::sin(x * 211.f + z * 97.f) * std::sin(x * 63.f - z * 151.f);
                    if (turf > 0 && d2 < edge && sim.dirt[c] > 0.5f && sim.grass[c] < 0.32f) { sim.grass[c] = std::min(0.32f, sim.grass[c] + turf * (1.f - d2)); grew = true; }
                }
            if (grew) ++sim.grassVersion;
        };
        for (const Visitor& v : visitors.list)
            if (v.resident && v.state != Visitor::Leaving) {
                // (no turf over a soil-dweller's home: its bare damp soil is what it lives on)
                const Stay st = speciesDef(v.sp).stay;
                const bool soilHome = st == Stay::Soil || st == Stay::Same || mealOf(v.sp) == Meal::Soil;
                tend(v.home.x, v.home.y, v.friendly ? 0.075f : 0.055f, soilHome ? 0.f : 0.012f);
            }
        for (const Decor& d : world.decor)
            if (d.state == 0 && d.grow > 0.5f && d.kind >= uint8_t(DecorKind::Sunbell) && d.kind <= uint8_t(DecorKind::Moonflower)) tend(d.x, d.z, 0.022f, 0.f);
        // Level 11: the first meadow (60 cm2 of tall grass) pays once (docs/LEVELS.md: a habitat, +50).
        if (!(progress.beats & 4u) && progress.level >= 11 && visitors.reading.tall * 1e4f >= 60.f) {
            progress.beats |= 4u;
            progress.add(50, basketWorld().p + tablePose.q.rotate({0, 0.15f, 0}), "the first meadow");
            saveKit();
        }
        // Wilting (from level 12; the scripted bed waits for the Ladybird): a wilting plant watered well recovers; the
        // first recovery pays once (+30).
        if (!visitors.keepSick)
            for (Decor& d : world.decor) {
                if (d.state != 0 || d.health != 1 || sim.moistureAt(d.x, d.z) < 0.45f) continue;
                d.health = 0;
                d.tint = 1.f;
                ++world.version;
                LOGI("Garden: a wilting plant, watered, recovers");
                if (!(progress.beats & 8u)) {
                    progress.beats |= 8u;
                    progress.add(30, simToWorld({d.x, world.decorBaseY(sim, d) + 0.04f, d.z}), "a wilting plant saved");
                    saveKit();
                }
            }
    }
    // Ponds (docs/LEVELS.md, level 9): from the pond reed's level, a hollow dug more than 6 mm below the ground as it
    // was fills slowly from below (the damp line), up to 2 mm under the old surface. Once a second.
    seepClock_ += dt;
    if (levelsOn && overgrown && progress.seed(int(SeedKind::Reed)) && seepClock_ > 1.f && terrain.nx == sim.nx && terrain.nz == sim.nz) {
        const float step = seepClock_;
        seepClock_ = 0;
        int filling = 0;
        for (int j = 0; j < sim.nz; j += 2)
            for (int i = 0; i < sim.nx; i += 2) {
                const int c = sim.idx(i, j);
                const float bare = terrain.bare[size_t(terrain.at(i, j))];
                if (sim.h[c] > bare - 0.006f) continue;
                const float top = bare - 0.002f;
                if (sim.h[c] + sim.w[c] >= top) continue;
                const float rise = std::min(0.0006f * step, top - sim.h[c] - sim.w[c]);
                sim.addWater((i + 1.0f) * sim.dx, (j + 1.0f) * sim.dx, rise * 4.f * sim.dx * sim.dx, 0, 0, 0.02f);
                ++filling;
            }
        if (filling > 0 && !pondSeen_) { pondSeen_ = true; LOGI("Garden: water seeps into a hollow dug below the damp line (%d cells)", filling); }
        // The first pond that holds water pays once (docs/LEVELS.md section 2.1: a habitat, +50).
        if (!(progress.beats & 2u)) {
            int deep = 0;
            vec3 at{0, 0, 0};
            for (int j = 0; j < sim.nz; j += 2)
                for (int i = 0; i < sim.nx; i += 2)
                    if (sim.w[sim.idx(i, j)] > 0.004f) { ++deep; at = {(i + 0.5f) * sim.dx, 0.f, (j + 0.5f) * sim.dx}; }
            if (deep * 4.f * sim.dx * sim.dx * 1e4f >= 20.f) {   // 20 cm2 of water deeper than 4 mm
                progress.beats |= 2u;
                at.y = sim.sandAt(at.x, at.z) + 0.03f;
                progress.add(50, simToWorld(at), "the first pond");
                saveKit();
            }
        }
    }
}

// Decorating pays (2026-11-27, Justin: "level up by getting new Nuvlets and decorating your garden with different
// surfaces, water, props"): each ground surface the bag lays (a second and more of pouring, from the hand, the cursor or
// a visit), a pond's water held over three marks, each kind of prop set out, and the first twenty props set out. What the garden
// had when this began counting pays nothing (decorSeeded); the level plaque shows each of them (renderer).
void Game::payDecorating(float dt) {
    static const char* kSurfaceName[] = {"sand", "snow", "dirt", "grass", "tall grass"};
    for (int m = 0; m < int(GroundMaterial::Count); ++m)
        if (surfacePour_[m] >= 1.2f && !((progress.surfacesLaid >> m) & 1u)) {
            progress.surfacesLaid |= 1u << m;
            progress.add(Progress::kSurfaceXp, surfacePourAt_[m] + tablePose.q.rotate({0, 0.03f, 0}),
                         (std::string("a new surface, ") + kSurfaceName[m]).c_str());
            saveKit();
        }
    decorClock_ += dt;
    if (decorClock_ < 1.f) return;
    decorClock_ = 0;
    // Water a player made: deeper than 6 mm, in ground dug at least 4 mm below where it was (a pond, not the puddles a
    // watering or a shower leaves on the level ground).
    int deep = 0;
    vec3 wet{};
    const bool dug = terrain.nx == sim.nx && terrain.nz == sim.nz && !terrain.bare.empty();
    for (int j = 0; dug && j < sim.nz; j += 2)
        for (int i = 0; i < sim.nx; i += 2) {
            const int c = sim.idx(i, j);
            if (sim.w[c] > 0.006f && sim.h[c] < terrain.bare[size_t(terrain.at(i, j))] - 0.004f) {
                ++deep;
                wet = {(i + 0.5f) * sim.dx, 0.f, (j + 0.5f) * sim.dx};
            }
        }
    const int cm2 = int(float(deep) * 4.f * sim.dx * sim.dx * 1e4f);
    uint32_t kinds = 0;
    int count = 0;
    for (const Prop& p : world.props) {
        if (isMess(p.variant) || isProduce(p.kind) || p.held || p.kind >= Prop::KindCount) continue;
        kinds |= 1u << unsigned(p.kind);
        ++count;
    }
    if (!progress.decorSeeded) {
        progress.decorSeeded = true;
        progress.surfacesLaid = 0;
        progress.propKinds = kinds;
        progress.waterStartCm2 = cm2;
        propsHigh_ = count;
        LOGI("Progress: decorating pays from here (%d props of %d kinds out, %d cm2 of water)", count, progress.propKindsCount(), cm2);
        saveKit();
        return;
    }
    bool paid = false;
    if (propsHigh_ < 0) propsHigh_ = count;
    const uint32_t fresh = kinds & ~progress.propKinds;
    for (int k = 0; k < Prop::KindCount; ++k) {
        if (!((fresh >> k) & 1u)) continue;
        progress.propKinds |= 1u << k;
        vec3 at = basketWorld().p;
        for (const Prop& p : world.props) if (p.kind == k && !isMess(p.variant)) at = simToWorld(p.p + vec3(0, 0.05f, 0));
        progress.add(Progress::kPropKindXp, at, ("a new kind of prop, " + unlockName({Unlock::Prop, k})).c_str());
        paid = true;
    }
    if (count > propsHigh_) {
        for (int more = count - propsHigh_; more > 0 && progress.propsPaid < Progress::kPropsPaying; --more) {
            ++progress.propsPaid;
            const Prop& p = world.props.back();
            progress.add(Progress::kPropXp, simToWorld(p.p + vec3(0, 0.05f, 0)), "a prop set out");
            paid = true;
        }
        propsHigh_ = count;
    }
    // Water: the next mark has to hold for five seconds (a shower's puddles soak away first).
    const int over = cm2 - progress.waterStartCm2;
    int next = -1;
    for (int k = 0; k < Progress::kWaterMarks && next < 0; ++k) if (!((progress.waterMarks >> k) & 1u)) next = k;
    waterHeldFor_ = next >= 0 && over >= Progress::kWaterCm2[next] ? waterHeldFor_ + 1 : 0;
    if (next >= 0 && waterHeldFor_ >= 5) {
        waterHeldFor_ = 0;
        for (int k = next; k < Progress::kWaterMarks; ++k) {
            if (over < Progress::kWaterCm2[k]) break;
            progress.waterMarks |= 1u << k;
            wet.y = sim.sandAt(wet.x, wet.z) + 0.03f;
            progress.add(Progress::kWaterXp[k], simToWorld(wet), (std::to_string(Progress::kWaterCm2[k]) + " cm2 of water").c_str());
            paid = true;
        }
    }
    if (paid) saveKit();
}

vec2 Game::feedSpot(const Visitor& v) {
    return {v.p.x + 0.030f, v.p.z + 0.028f};
}

std::string Game::feedLabel(const Visitor& v) const {
    if (v.resident || v.fed || v.spirit > 0.01f || v.state == Visitor::Leaving || v.state == Visitor::Watch || !visitors.needFood) return {};
    switch (mealOf(v.sp)) {
        case Meal::Soil: return levelsOn && !progress.feature(Feature::Food) ? std::string() : std::string(tr("feed.soil"));
        case Meal::Seed:
            if (levelsOn && !progress.tool(Tool::Seeds)) return trf("feed.seed.later", {std::to_string(Progress::toolLevel(Tool::Seeds))});
            return tr("feed.seed");
        case Meal::Berry:
            if (levelsOn && !opened(Unlock::Seed, int(SeedKind::Berry))) return trf("feed.berry.later", {std::to_string(Progress::seedLevel(int(SeedKind::Berry), layout == Layout::Garden))});
            return tr("feed.berry");
        case Meal::Slice: break;
    }
    if (levelsOn && !progress.prop(Prop::Cucumber)) return trf("feed.later", {std::to_string(Progress::propLevel(Prop::Cucumber))});
    return tr("feed.slice");
}

std::string Game::homeLabel(const Visitor& v) const {
    if (v.resident || !v.fed || v.spirit > 0.01f || v.state == Visitor::Leaving || v.state == Visitor::Watch) return {};
    if (v.sp < visitors.stayMet.size() && visitors.stayMet[v.sp]) return {};
    switch (speciesDef(v.sp).stay) {
        case Stay::Shade: return trf("home.shade", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Hut: return trf("home.hut", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Tall: return trf("home.tall", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Stone: return trf("home.stone", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Reeds: return trf("home.reeds", {tr(speciesDef(v.sp).text.c_str()), std::to_string(std::max(1, int(speciesDef(v.sp).stayArg)))});
        case Stay::Plants: return trf("home.plants", {tr(speciesDef(v.sp).text.c_str()), std::to_string(std::max(1, int(speciesDef(v.sp).stayArg)))});
        case Stay::Tree: return trf("home.tree", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::LeafPile: return trf(int(speciesDef(v.sp).stayArg) == 1 ? "home.leafpile.or.hut" : "home.leafpile", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Hollow: return trf("home.hollow", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Perch: return trf("home.perch", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::Moonflowers: return trf("home.moonflowers", {tr(speciesDef(v.sp).text.c_str()), std::to_string(std::max(1, int(speciesDef(v.sp).stayArg)))});
        case Stay::PerchFlowers: return trf("home.perch.flowers", {tr(speciesDef(v.sp).text.c_str())});
        case Stay::FlowerKinds: return trf("home.flower.kinds", {tr(speciesDef(v.sp).text.c_str()), std::to_string(std::max(1, int(speciesDef(v.sp).stayArg)))});
        default: return trf("home.need", {tr(speciesDef(v.sp).text.c_str()), tr((speciesDef(v.sp).text + ".stay").c_str())});
    }
}

namespace {
// What a waiting wisp's ring asks for, by its want (docs/LEVELS.md section 3): the words, and what must be open first.
struct TraceAsk { const char* words; Unlock need; };
bool traceAsk(Lure l, TraceAsk& a) {
    const Unlock none{Unlock::Feature, -1};
    switch (l) {
        case Lure::DampSoil: case Lure::SoilDamp: case Lure::Damp: case Lure::DampSand: a = {"trace.water", {Unlock::Tool, Tool::Bottle}}; return true;
        case Lure::LooseSeeds: a = {"trace.seeds", {Unlock::Tool, Tool::Seeds}}; return true;
        case Lure::Flowers: a = {"trace.flowers.n", {Unlock::Seed, int(SeedKind::Sunbell)}}; return true;
        case Lure::FlowerPair: a = {"trace.flowers", {Unlock::Seed, int(SeedKind::Sunbell)}}; return true;
        case Lure::FlowerKinds: a = {"trace.flower.kinds", {Unlock::Seed, int(SeedKind::Berry)}}; return true;
        case Lure::LawnSunbell: a = {"trace.lawn", {Unlock::Seed, int(SeedKind::Sunbell)}}; return true;
        case Lure::BareDirt: a = {"trace.bare", none}; return true;
        case Lure::SickPlant: a = {"trace.sick", none}; return true;
        case Lure::TallSeeds: a = {"trace.tall.seeds", {Unlock::Seed, int(SeedKind::Grass)}}; return true;
        case Lure::Tall: a = {"trace.tall", {Unlock::Seed, int(SeedKind::Grass)}}; return true;
        case Lure::TallWater: a = {"trace.tall.water", {Unlock::Seed, int(SeedKind::Reed)}}; return true;
        case Lure::TallStone: a = {"trace.tall.stone", {Unlock::Prop, Prop::Stone}}; return true;
        case Lure::TwoTall: a = {"trace.two.tall", {Unlock::Seed, int(SeedKind::Sunbell)}}; return true;
        case Lure::DryDirtLawn: a = {"trace.dry.lawn", {Unlock::Seed, int(SeedKind::Grass)}}; return true;
        case Lure::TreePond: a = {"trace.tree.pond", {Unlock::Seed, int(SeedKind::Acorn)}}; return true;
        case Lure::PondStones: a = {"trace.pond.stones", {Unlock::Prop, Prop::PondStones}}; return true;
        case Lure::ShrubBloom: a = {"trace.berry.bloom", {Unlock::Seed, int(SeedKind::Berry)}}; return true;
        case Lure::Residents: a = {"trace.residents", none}; return true;
        case Lure::Lawn: a = {"trace.grass", {Unlock::Seed, int(SeedKind::Grass)}}; return true;
        case Lure::Sapling: a = {"trace.sapling", {Unlock::Seed, int(SeedKind::Acorn)}}; return true;
        case Lure::Tree: a = {"trace.tree", {Unlock::Seed, int(SeedKind::Acorn)}}; return true;   // (refined by its arg in traceLabel)
        case Lure::PondReed: case Lure::Pond: a = {"trace.pond", {Unlock::Seed, int(SeedKind::Reed)}}; return true;
        case Lure::PondReedClean: a = {"trace.pond.two.reeds", {Unlock::Seed, int(SeedKind::Reed)}}; return true;
        case Lure::Hut: a = {"trace.hut", {Unlock::Prop, Prop::Hut}}; return true;
        case Lure::HutResidents: a = {"trace.hut.residents", {Unlock::Prop, Prop::Hut}}; return true;
        case Lure::LeafPile: a = {"trace.leafpile", {Unlock::Prop, Prop::LeafPile}}; return true;
        case Lure::Perch: a = {"trace.perch", {Unlock::Prop, Prop::Perch}}; return true;
        case Lure::Trinkets: a = {"trace.trinket", {Unlock::Prop, Prop::Trinket}}; return true;
        case Lure::NightBloom: a = {"trace.moonflower.night", {Unlock::Seed, int(SeedKind::Moonflower)}}; return true;
        default: return false;
    }
}
}  // namespace

std::string Game::friendLabel(const Visitor& v) const {
    if (!levelsOn || progress.level < 5 || !v.resident || v.friendly || v.spirit > 0.5f || v.state == Visitor::Leaving) return {};
    // Looked at closely (the want bubble's gaze), or, when nothing else is asking, the first resident not yet a friend.
    const bool looked = bubbleVisitor >= 0 && bubbleVisitor < int(visitors.list.size()) && &visitors.list[size_t(bubbleVisitor)] == &v && bubbleShow > 0.4f;
    if (!looked) {
        if (traceShown() >= 0 || visitors.keepSick || (basinAt.x > 0 && progress.seed(int(SeedKind::Reed)) && !(progress.beats & 2u))) return {};   // a beat's sign has the floor
        for (const Visitor& o : visitors.list) {
            if (!o.resident || o.friendly || o.state == Visitor::Leaving) continue;
            if (&o != &v) return {};
            break;
        }
    }
    return trf("friend.ask", {std::to_string(std::min(2, int(v.trust / 0.34f + 0.01f)))});
}

bool Game::signsQuiet(bool showLevelCard) const {
    if (showLevelCard && levelCardShow > 0.05f) return true;
    for (int h = 0; h < 2; ++h)
        if (heldProp[h] >= 0 && heldProp[h] < int(world.props.size()) && isMess(world.props[size_t(heldProp[h])].variant)) return true;
    return false;
}

std::string Game::waitLabel(Species s) const {
    switch (speciesDef(s).when) {
        case When::Night: return tr("wait.night");
        case When::Dusk: return tr("wait.dusk");
        case When::Rain: return tr("wait.rain");
        case When::Dawn: return tr("wait.dawn");
        case When::Grey: return tr("wait.grey");
        default: return {};
    }
}

int Game::traceShown() const {
    // Nothing new while a guest still shows its own sign (hungry, its home); then the pinned kind, then the first
    // waiting wisp whose want can be worked on now, then the first at all.
    for (const Visitor& v : visitors.list) if (!feedLabel(v).empty() || !homeLabel(v).empty()) return -1;
    int open = -1, any = -1;
    for (size_t i = 0; i < visitors.list.size(); ++i) {
        const Visitor& v = visitors.list[i];
        if (v.state != Visitor::Watch || v.glide < 1 || (v.sp < visitors.lureMet.size() && visitors.lureMet[v.sp])) continue;
        if (int(v.sp) == wish.sp) return int(i);
        if (speciesDef(v.sp).lure == Lure::SickPlant) return int(i);   // a scripted beat (the sick bed) is the level's main thing
        if (open < 0 && !traceLocked(v.sp)) open = int(i);
        if (any < 0) any = int(i);
    }
    return open >= 0 ? open : any;
}

namespace {
// The Tree want's own tree, by its arg (-1 any grown tree or 0 an oak, 1 a mulberry, 2 a chestnut, 3 an apple).
void treeAsk(const SpeciesDef& d, TraceAsk& a) {
    const int arg = int(d.lureArg);
    if (arg == 1) a = {"trace.tree.mulberry", {Unlock::Seed, int(SeedKind::Mulberry)}};
    else if (arg == 2) a = {"trace.tree.chestnut", {Unlock::Seed, int(SeedKind::Chestnut)}};
    else if (arg == 3) a = {"trace.tree.apple", {Unlock::Seed, int(SeedKind::Apple)}};
    else if (arg == 0) a = {"trace.tree.oak", {Unlock::Seed, int(SeedKind::Acorn)}};
    else a = {"trace.tree.grown", {Unlock::Seed, int(SeedKind::Acorn)}};
}
}  // namespace

bool Game::traceLocked(Species s) const {
    TraceAsk a;
    if (!traceAsk(speciesDef(s).lure, a)) return false;
    if (speciesDef(s).lure == Lure::Tree) treeAsk(speciesDef(s), a);
    return levelsOn && a.need.id >= 0 && !opened(a.need.type, a.need.id);
}

std::string Game::traceLabel(Species s) const {
    TraceAsk a;
    if (!traceAsk(speciesDef(s).lure, a)) return {};
    if (speciesDef(s).lure == Lure::Tree) treeAsk(speciesDef(s), a);
    if (traceLocked(s)) {
        int lv = 1;
        switch (a.need.type) {
            case Unlock::Tool: lv = Progress::toolLevel(a.need.id, layout == Layout::Garden); break;
            case Unlock::Seed: lv = Progress::seedLevel(a.need.id, layout == Layout::Garden); break;
            case Unlock::Prop: lv = Progress::propLevel(a.need.id); break;
            default: break;
        }
        return trf("trace.locked", {unlockName(a.need), std::to_string(lv)});
    }
    const int n = std::max(1, int(speciesDef(s).lureArg + 0.5f));
    if (std::string(a.words) == "trace.pond" && visitors.reading.pond * 1e4f >= 10.f && visitors.reading.reeds == 0) return tr("trace.reed.here");   // the pond is there; a reed by it
    if (std::string(a.words) == "trace.seeds") return n == 1 ? tr("trace.seed1") : trf("trace.seedsn", {std::to_string(n)});
    if (std::string(a.words) == "trace.flowers.n") return trf("trace.flowers.n", {std::to_string(n)});
    if (std::string(a.words) == "trace.residents" || std::string(a.words) == "trace.hut.residents" || std::string(a.words) == "trace.flower.kinds")
        return trf(a.words, {std::to_string(n)});
    return tr(a.words);
}

std::string Game::unlockName(const Unlock& u) {
    static const char* tools[kTools] = {"tool.scoop", "tool.bottle", "tool.bucket", "tool.rake", "tool.seeds", "tool.hoe", "tool.shears", "tool.sack"};
    static const char* props[Prop::KindCount] = {"prop.umbrella", "prop.ball", "prop.buoy", "prop.boat", "prop.torch", "prop.fence", "prop.hut",
        "prop.stone", "prop.pondstones", "prop.leafpile", "prop.nestbox", "prop.perch", "prop.trinket", "prop.coop", "prop.trough", "prop.ledge",
        "prop.keepsake", "prop.hollowlog", "prop.nest", "prop.den", "prop.bridge", "prop.stepping", "prop.spring", "prop.dishstone", "prop.cucumber",
        "prop.gate", "prop.shrine", "prop.scarredtree", "prop.berries", "prop.applefruit"};
    static const char* feats[int(Feature::Count)] = {"feature.turn", "feature.food", "feature.lift", "feature.helpers", "feature.night",
        "feature.trouble", "feature.requests", "feature.second", "feature.house", "feature.friends", "feature.weather", "feature.trouble",
        "feature.trouble", "feature.beach", "feature.island", "feature.arch", "feature.lanternnight"};
    switch (u.type) {
        case Unlock::Tool: return u.id >= 0 && u.id < kTools ? tr(tools[u.id]) : "";
        case Unlock::Seed: return u.id >= 0 && u.id < kSeedKinds ? tr(seedInfo(u.id).name) : "";
        case Unlock::Prop: return u.id >= 0 && u.id < Prop::KindCount ? tr(props[u.id]) : "";
        case Unlock::Kind: return tr(speciesDef(Species(u.id)).text.c_str());
        case Unlock::Plot: return tr("feature.plot");
        case Unlock::Feature: return u.id >= 0 && u.id < int(Feature::Count) ? tr(feats[u.id]) : "";
    }
    return {};
}

void Game::growGarden(int to) {
    if (layout != Layout::Garden || to <= plot || to >= kPlots - 1) return;
    // What the garden is now.
    const int nx0 = sim.nx, nz0 = sim.nz;
    std::vector<float> H(size_t(nx0) * nz0), W(H.size()), M(H.size()), Dt(H.size()), Sn(H.size()), Gr(H.size()), Rk(H.size());
    for (int j = 0; j < nz0; ++j)
        for (int i = 0; i < nx0; ++i) {
            const int c = sim.idx(i, j);
            const size_t k = size_t(j) * nx0 + i;
            H[k] = sim.h[c]; W[k] = sim.w[c]; M[k] = sim.m[c]; Dt[k] = sim.dirt[c]; Sn[k] = sim.snow[c]; Gr[k] = sim.grass[c]; Rk[k] = sim.rock[c];
        }
    std::vector<Decor> decor = world.decor;
    std::vector<Prop> props = world.props;
    std::vector<PlantedSeed> seeds = world.seeds;
    for (int i = int(props.size())-1; i >= 0; --i) {
        if ((shopPending[0] && heldProp[0] == i) || (shopPending[1] && heldProp[1] == i)) props.erase(props.begin()+i);
        else props[size_t(i)].held = false;
    }
    heldProp[0] = heldProp[1] = -1;
    shopPending[0] = shopPending[1] = false;
    pointerCarryingProp = false;
    // The bigger plot: the near edge (+Z, the player's) stays; the plot grows away and to both sides.
    const int from = plot;
    applyPlot(to);
    const int nx1 = sim.nx, nz1 = sim.nz;
    const int oi = (nx1 - nx0) / 2, oj = nz1 - nz0;
    const float ox = oi * kCell, oz = oj * kCell;
    grownFrom = {ox, oz, ox + nx0 * kCell, oz + nz0 * kCell};
    Terrain t = makeOvergrown(nx1, nz1, kCell, seed_ * 7919u + uint32_t(to) * 31u);
    for (int j = 0; j < nz0; ++j)
        for (int i = 0; i < nx0; ++i) {
            const size_t k = size_t(j) * nx0 + i;
            const int c = t.at(i + oi, j + oj);
            t.surface[c] = H[k]; t.bare[c] = H[k]; t.moist[c] = M[k]; t.dirt[c] = Dt[k]; t.snow[c] = Sn[k]; t.grass[c] = Gr[k]; t.rock[c] = Rk[k];
        }
    Rng mr(seed_ * 2654435761u + uint32_t(to) * 977u);
    // The first growth uncovers a shallow basin in the new strip, on the side away from the basket: the pond to come.
    if (from == 0) {
        basinAt = {grownFrom.x * 0.5f + 0.01f, std::max(0.06f, grownFrom.y + (grownFrom.w - grownFrom.y) * 0.45f)};
        if (basinAt.x < 0.05f) basinAt.x = 0.05f;
        for (int j = 0; j < nz1; ++j)
            for (int i = 0; i < nx1; ++i) {
                const float x = (i + 0.5f) * kCell, z = (j + 0.5f) * kCell;
                const float d2 = ((x - basinAt.x) * (x - basinAt.x) + (z - basinAt.y) * (z - basinAt.y)) / (0.045f * 0.045f);
                if (d2 > 1.f) continue;
                const int c = t.at(i, j);
                t.surface[c] = std::max(0.004f, t.surface[c] - 0.004f * (1.f - d2));
                t.grass[c] = 0.f;
            }
    }
    // Mess in the new strip: a few slabs half sunk in dents, chips beside them.
    std::vector<vec3> mess;   // x, z, variant
    for (int tries = 0; tries < 200 && mess.size() < 9; ++tries) {
        const float x = mr.range(0.04f, t.width() - 0.04f), z = mr.range(0.04f, t.depth() - 0.04f);
        if (x > grownFrom.x - 0.03f && x < grownFrom.z + 0.03f && z > grownFrom.y - 0.03f) continue;   // only in the new strip
        if (basinAt.x > 0 && (x - basinAt.x) * (x - basinAt.x) + (z - basinAt.y) * (z - basinAt.y) < 0.07f * 0.07f) continue;   // not in the basin
        bool close = false;
        for (const vec3& m : mess) close |= (m.x - x) * (m.x - x) + (m.y - z) * (m.y - z) < 0.06f * 0.06f;
        if (close) continue;
        mess.push_back({x, z, float(mess.size() % 3 == 2 ? kChipVariant : kMessVariant)});
    }
    for (const vec3& m : mess) {
        const float r = m.z == float(kChipVariant) ? 0.011f : 0.022f, dent = m.z == float(kChipVariant) ? 0.0015f : 0.003f;
        for (int j = 0; j < nz1; ++j)
            for (int i = 0; i < nx1; ++i) {
                const float x = (i + 0.5f) * kCell, z = (j + 0.5f) * kCell;
                const float d2 = ((x - m.x) * (x - m.x) + (z - m.y) * (z - m.y)) / (r * r);
                if (d2 > 1.f) continue;
                const int c = t.at(i, j);
                t.surface[c] = std::max(0.004f, t.surface[c] - dent * (1.f - d2) * (1.f - d2));
                t.bare[c] = t.surface[c];
                t.grass[c] *= d2;
            }
    }
    terrain = t;
    world.clear();
    world.buildRocks(terrain);
    sim.loadTerrain(terrain);
    for (int j = 0; j < nz0; ++j)
        for (int i = 0; i < nx0; ++i) sim.w[sim.idx(i + oi, j + oj)] = W[size_t(j) * nx0 + i];
    sim.wakeAll();
    // Everything on it, moved with it.
    for (Decor& d : decor) { d.x += ox; d.z += oz; }
    for (Prop& p : props) { p.p.x += ox; p.p.z += oz; p.anchor.x += ox; p.anchor.y += oz; }
    for (PlantedSeed& s : seeds) { s.x += ox; s.z += oz; }
    world.decor = decor;
    world.props = props;
    world.seeds = seeds;
    for (const vec3& m : mess) {
        const int i = world.addProp(sim, Prop::Stone, m.x, m.y);
        Prop& p = world.props[size_t(i)];
        p.variant = uint8_t(m.z);
        p.anchor = {m.x, m.y};
        p.yaw = mr.range(0.f, 6.28f);
        p.p.y -= p.variant == kChipVariant ? 0.0015f : 0.003f;
        if (p.variant == kChipVariant) p.radius *= 0.6f;
    }
    auto shift3 = [&](vec3& a) { a.x += ox; a.z += oz; };
    auto shift2 = [&](vec2& a) { a.x += ox; a.y += oz; };
    for (std::vector<Visitor>* L : {&visitors.list, &visitors.resting})
        for (Visitor& v : *L) {
            shift3(v.p); shift2(v.target); shift2(v.home); shift2(v.jobAt); shift2(v.via); shift3(v.watchAt); shift3(v.flyFrom); shift3(v.flyTo);
            shift2(v.afterTarget);
            v.perched = false; v.perch = -1; v.flying = false; v.viaOn = false; v.toPerch = false;
            if (v.state == Visitor::OnHand || v.state == Visitor::ToHand) { v.state = Visitor::Idle; v.hand = -1; }
        }
    // Wisps that waited on the old rim (now inside the plot) step back; they notice again from the new rim.
    visitors.list.erase(std::remove_if(visitors.list.begin(), visitors.list.end(), [](const Visitor& v) { return v.state == Visitor::Watch; }),
                        visitors.list.end());
    for (Visitors::Mark& m : visitors.marks) shift2(m.at);
    shift3(visitors.noticeFrom);
    if (soilPourAt.x >= 0) shift2(soilPourAt);
    for (vec2& l : visitors.lined) shift2(l);
    for (Critter& k : creatures.list) { shift3(k.p); shift2(k.target); shift2(k.home); }
    ++world.version;
    ++sim.grassVersion;
    particles.clear();
    resetTools();
    setToolRests();
    buildMenu();
    growT = 0;
    saveGarden();
    LOGI("Plot: the garden grows from %s to %s (%.0f x %.0f cm); %zu pieces of mess in the new strip", plotInfo(from).name, plotInfo(plot).name, kW * 100,
         kD * 100, mess.size());
}

// ---------------------------------------------------------------------------------------------------------------
// The level-up card.

const char* Game::unlockPicture(const Unlock& u) {
    switch (u.type) {
        case Unlock::Tool: {
            static const char* const k[kTools] = {"pic_land", "tool_bottle", "tool_bucket", "tool_rake", "pic_grow", "tool_hoe", "tool_shears", "tool_sack"};
            return u.id >= 0 && u.id < kTools ? k[u.id] : "pic_land";
        }
        case Unlock::Seed: {
            switch (SeedKind(u.id)) {
                case SeedKind::Grass: return "seed_grass";
                case SeedKind::Sunbell: return "seed_sunbell";
                case SeedKind::Berry: return "seed_berry";
                case SeedKind::Cactus: return "seed_cactus";
                case SeedKind::Frostbloom: return "seed_frost";
                case SeedKind::Reed: case SeedKind::Bamboo: case SeedKind::Rice: case SeedKind::Lotus: return "seed_reed";
                default: return "pic_grow";
            }
        }
        case Unlock::Prop:
            switch (Prop::Kind(u.id)) {
                case Prop::Umbrella: return "home_umbrella";
                case Prop::Hut: case Prop::Coop: return "home_hut";
                case Prop::Fence: case Prop::Trough: return "home_fence";
                case Prop::Torch: case Prop::Trinket: return "home_lantern";
                case Prop::Gate: case Prop::Shrine: return "home_gate";
                case Prop::Boat: case Prop::Buoy: return "home_boat";
                case Prop::NestBox: case Prop::Perch: case Prop::Nest: return "home_nestbox";
                case Prop::LeafPile: case Prop::HollowLog: case Prop::Den: return "home_burrow";
                case Prop::Stone: case Prop::PondStones: case Prop::Ledge: case Prop::DishStone: case Prop::SteppingStones: return "need_rock";
                case Prop::Cucumber: return "mood_hungry";
                case Prop::Bridge: case Prop::Spring: return "need_pond";
                default: return "need_unknown";
            }
        case Unlock::Plot: return u.id == 1 ? "size_1" : u.id == 2 ? "size_2" : "size_3";
        case Unlock::Feature:
            switch (Feature(u.id)) {
                case Feature::Turn: return "ic_back";
                case Feature::Food: return "mood_hungry";
                case Feature::Lift: return "hands_gentle";
                case Feature::Helpers: return "ic_journal";
                case Feature::Night: return "tod_night";
                case Feature::Trouble1: case Feature::Trouble2: case Feature::Trouble3: return "mood_scared";
                case Feature::Requests: return "hands_dig";
                case Feature::SecondOfKind: case Feature::LanternHouse: case Feature::LanternNight: return "home_lantern";
                case Feature::Dependencies: return "ic_info";
                case Feature::Weather: return "tod_dawn";
                case Feature::PlacesBeach: case Feature::PlacesIsland: return "home_boat";
                case Feature::Arch: return "home_gate";
                default: return "ic_info";
            }
        case Unlock::Kind: return nullptr;
    }
    return "ic_info";
}

namespace {
// What a card shows from a level's unlocks: the things first, then up to two Nuvlets; four at most.
std::vector<Unlock> cardPick(const std::vector<Unlock>& all, int most) {
    std::vector<Unlock> out;
    for (const Unlock& u : all) if (u.type != Unlock::Kind && int(out.size()) < most) out.push_back(u);
    int kinds = 0;
    for (const Unlock& u : all)
        if (u.type == Unlock::Kind && kinds < 2 && int(out.size()) < most + 1) { out.push_back(u); ++kinds; }
    if (int(out.size()) > most) out.resize(size_t(most));
    return out;
}
}  // namespace

void Game::updateLevelCard(const FrameInput& in, float dt) {
    (void)in;
    const bool handsBusy = holding(0) || holding(1) || rimGrip >= 0;
    // The card takes its turn (docs/LEVELS.md section 3.1): after a resident's settling ceremony and its banner, with
    // free hands; the level-up ring round the rim plays at once.
    bool ceremony = false;
    for (const Visitor& v : visitors.list) ceremony |= v.settledFor < 2.6f;
    const bool wait = handsBusy || ceremony || (growT >= 0 && growT < 3.f) || (director.banner() != nullptr && levelCardShow < 0.05f);
    if (progress.levelUps != cardLevelUps_) { cardLevelUps_ = progress.levelUps; cardT_ = 0; }   // a card is due
    if (cardT_ >= 0 && !wait) cardT_ += dt;
    const float cardLife = (kuro.levelFooterFor == progress.level && !kuro.levelFooterKey.empty())
                               ? (kuro.levelFooter ? std::max(9.2f, kuro.hold) : 9.2f)
                               : 7.f;
    if (cardT_ > cardLife) cardT_ = -1;
    const bool show = levelsOn && cardT_ >= 0 && phase == Phase::Playing && !wait;
    levelCardShow += ((show ? 1.f : 0.f) - levelCardShow) * std::min(1.f, dt * (show ? 4.f : 2.5f));
    levelPics.clear();
    nextPics.clear();
    if (levelCardShow < 0.01f) return;
    const float inner = basketLeft ? 1.f : -1.f;
    levelCardPose = dock() * basketLocal() * Pose{vec3(inner * 0.14f, 0.25f, -0.05f), yawQuat(inner * 0.20f) * quat::axisAngle({1, 0, 0}, -0.15f)};
    {
        // Turned to face the player (yaw toward the head, a slight lean back).
        vec3 to = in.head.p - levelCardPose.p;
        to.y = 0;
        if (length(to) > 0.05f) levelCardPose.q = yawQuat(std::atan2(to.x, to.z)) * quat::axisAngle({1, 0, 0}, -0.12f);
    }
    const std::vector<Unlock> now = cardPick(Progress::unlocksAt(progress.level, layout == Layout::Garden), 4);
    const std::vector<Unlock> next = cardPick(Progress::unlocksAt(progress.level + 1, layout == Layout::Garden), 3);
    // Now: up to four pictures across the middle, each with its name under it; next: smaller, across the foot.
    for (size_t k = 0; k < now.size(); ++k) levelPics.push_back({now[k], {(float(k) - (float(now.size()) - 1) * 0.5f) * 0.064f, 0.026f}, 0.044f});
    for (size_t k = 0; k < next.size(); ++k) nextPics.push_back({next[k], {-0.010f + float(k) * 0.058f, -0.070f}, 0.024f});
    // A new Nuvlet kind stands on the card as itself.
    for (const CardPic& cp : levelPics)
        if (cp.u.type == Unlock::Kind) {
            creatureAsset(Species(cp.u.id));
            figures.push_back({Species(cp.u.id), levelCardPose * Pose{vec3(cp.c.x, cp.c.y - 0.018f, 0.012f), quat()}, 0.034f * levelCardShow, true});
        }
    for (const CardPic& cp : nextPics)
        if (cp.u.type == Unlock::Kind) {
            creatureAsset(Species(cp.u.id));
            figures.push_back({Species(cp.u.id), levelCardPose * Pose{vec3(cp.c.x, cp.c.y - 0.012f, 0.010f), quat()}, 0.020f * levelCardShow, true});
        }
}
