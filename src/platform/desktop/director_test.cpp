// "--script director": the message director and the new bench (docs/GAMEPLAY_LOOP.md sections 6 and 9).
//
// About three minutes of game time. Events are scripted: some happen for real (a Pottle wisp is brought in and blooms,
// five residents are placed, a controller picks the scoop up twice, fingertips press the bench and the boards), the
// rest are reported straight to the director as a system would report them. Every frame a monitor that knows nothing
// of the director's insides watches what the player would see and FAILS the run if
//   - a banner's words are shown a second time,
//   - two banners start less than 8 s apart (or, outside the lesson, less than a minute apart),
//   - a card opens in a frame the test did not press GUIDE (a card that opened by itself).
// The script also checks the rest of the step: who a banner names, banners dropped after 20 s, the lesson's silence
// and its own banners and plaque, how-tos learned after two goes and not shown again, the four bench buttons, PLACES
// shut until five lanterns and its board (asks once, TIDE only by the sea), Settings (bare hands dig, off by
// default: a flat hand still pats and a pointed finger still pokes), the journal shut until a bloom, and that what
// the director remembers is saved and read back. Each check logs an ok or FAILED line. Stills: the bench, the
// PLACES board, a named banner, the settings panel and the cards.
//
// The process ends with exit code 1 if anything failed (a hard exit at the last frame).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {

int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("director test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}

constexpr int kHz = 72;
constexpr int S(double seconds) { return int(seconds * kHz + 0.5); }
bool at(int f, double seconds) { return f == S(seconds); }
bool within(int f, double from, double to) { return f >= S(from) && f < S(to); }

std::string flat(std::string s) {
    for (char& c : s) if (c == '\n') c = '|';
    return s;
}
bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
std::string num(float v, const char* fmt = "%.2f") {
    char b[48];
    std::snprintf(b, sizeof(b), fmt, v);
    return b;
}

// ---- the monitor: what the player would see, checked every frame ----
struct Shown { std::string text; int frame; bool lesson; };
std::vector<Shown> gShown;
int gSerial = 0;
int gGuidePress = -100000;
int gBoops0 = 0;       // the frame the test last pressed GUIDE
bool gCardWas[2] = {false, false};
int gSelfOpened = 0, gRepeats = 0, gTooSoon = 0;

void monitor(const Game& g, int f) {
    if (const Director::Banner* b = g.director.banner(); b && b->serial != gSerial) {
        gSerial = b->serial;
        for (const Shown& s : gShown)
            if (s.text == b->text) { ++gRepeats; check(false, "a banner was shown a second time", flat(b->text)); }
        if (!gShown.empty()) {
            const float gap = float(f - gShown.back().frame) / kHz, need = g.director.lesson ? 8.f : 60.f;
            const std::string note = "\"" + flat(b->text) + "\" came " + num(gap, "%.1f") + " s after \"" + flat(gShown.back().text) + "\" (" +
                                     (g.director.lesson ? "in the lesson" : "outside the lesson") + ": at least " + num(need, "%.0f") + " s)";
            if (gap < need - 1.5f / kHz) { ++gTooSoon; check(false, "two banners too close together", note); }
            else LOGI("director test: banner spacing: %s", note.c_str());
        }
        gShown.push_back({b->text, f, g.director.lesson});
    }
    for (int c = 0; c < 2; ++c) {
        const bool open = g.director.cardOpen(Card(c));
        if (open && !gCardWas[c] && f - gGuidePress > 40) { ++gSelfOpened; check(false, c ? "the journal opened by itself" : "the guide opened by itself"); }
        gCardWas[c] = open;
    }
}

// ---- hands ----
const MenuButton* button(const Game& g, MenuButton::Action a) {
    for (const MenuButton& b : g.menu) if (b.action == a) return &b;
    return nullptr;
}
const Game::PlaceChip* place(const Game& g, Game::PlaceChip::Kind kind, Layout l = Layout::Garden) {
    for (const Game::PlaceChip& c : g.placeChips)
        if (c.kind == kind && (kind != Game::PlaceChip::Place || c.layout == l)) return &c;
    return nullptr;
}
const Game::SettingRow* row(const Game& g, Game::SettingRow::Kind kind) {
    for (const Game::SettingRow& r : g.settingsRows) if (r.kind == kind) return &r;
    return nullptr;
}
// Push a controller tip through the face of a button at `at` (face toward +Z) over ten frames, starting at `seconds`.
bool poke(FrameInput& in, int f, double seconds, const Pose& at) {
    const int k = f - S(seconds);
    if (k < 0 || k >= 10) return false;
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at.transform({0, 0, 0.002f - 0.0015f * float(k)}), at.q};
    in.hands[1].grip = in.hands[1].aim;
    return true;
}
// A controller takes the scoop: (2026-11-22) it reaches into the basket first, so the fan rises (unless the scoop is
// already out, lying where it was put down), then it goes to the scoop, squeezes, lifts it a little, and lets go.
constexpr int kReachIn = 30;   // frames in the basket before going to the scoop
void grabScoop(const Game& g, FrameInput& in, int f, double seconds) {
    int k = f - S(seconds);
    if (k < 0 || k >= kReachIn + 80) return;
    HandInput& h = in.hands[1];
    h = HandInput{};
    h.valid = true;
    if (k < kReachIn) { h.grip = {g.basketWorld().transform({0.f, 0.05f, 0.f}), quat()}; return; }
    k -= kReachIn;
    static Pose rest;
    if (k == 0) rest = g.tools[0].pose;
    h.grip = {rest.p + vec3(0, k > 12 ? 0.06f * std::min(1.f, (k - 12) / 20.f) : 0.f, 0), rest.q};
    h.grab = k >= 8 && k < 66 ? 1.f : 0.f;
}
// A bare right hand with `joint` at a point on the plot (sim space), palm down, fingers away from the player.
void bareHand(const Game& g, FrameInput& in, int joint, vec3 simAt, const float curl[5]) {
    Pose palm = {vec3(0, 0, 0), g.boxPose.q};
    HandSkeleton sk = makeHand(palm, true, curl, 0.2f);
    palm.p = g.simToWorld(simAt) - sk.p[joint];
    sk = makeHand(palm, true, curl, 0.2f);
    HandInput& h = in.hands[1];
    h = HandInput{};
    h.bare = true;
    h.skel = sk;
    for (float& r : h.skel.r) r = 0.015f;   // what the PICO runtime reports for every joint
}

// ---- the ground under the pat ----
vec2 gBump;                      // sim x, z
float gRef = 0, gBumpBefore = 0, gBumpAfterCurled = 0, gHoleRef = 0, gLowBefore = 0;
float around(const Game& g, vec2 c, float r) {
    float s = 0;
    for (int k = 0; k < 8; ++k) s += g.sim.sandAt(c.x + std::cos(k * 0.785f) * r, c.y + std::sin(k * 0.785f) * r);
    return s / 8;
}
float bumpHeight(const Game& g) {
    float top = -1e9f;
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) top = std::max(top, g.sim.sandAt(gBump.x + i * 0.0025f, gBump.y + j * 0.0025f));
    return top - around(g, gBump, 0.05f);
}
float lowestUnder(const Game& g, vec2 c, float r) {
    float low = 1e9f;
    for (float z = -r; z <= r; z += 0.0025f)
        for (float x = -r; x <= r; x += 0.0025f) low = std::min(low, g.sim.sandAt(c.x + x, c.y + z));
    return low;
}

std::string gTmp;
int gBloomFrame = -1, gShownBeforeLesson = 0, gDroppedBefore = 0;
const float kFlat[5] = {0, 0, 0, 0, 0}, kCurled[5] = {0.5f, 0.6f, 0.6f, 0.6f, 0.6f}, kPoint[5] = {0.7f, 0, 1, 1, 1};

}  // namespace

extern const int kDirectorTestFrames = S(176);

void directorTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    auto look = [&](vec3 p, float y, float pi, float d) { tgt = p; yaw = y; pitch = pi; dist = d; };
    look(g.dock().transform(vec3(0, 0.06f, 0.05f)), 0, -0.62f, 0.40f);                                        // the bench
    const bool banner = within(f, 4.2, 8.2) || within(f, 70.2, 74) || within(f, 77.5, 90) || within(f, 147.2, 152);
    const bool cards = within(f, 8.7, 10.5) || within(f, 66.3, 69.7);
    const bool panel = within(f, 18.3, 24) || within(f, 46.3, 53.6) || within(f, 58.3, 62) || within(f, 171.3, 173.5);
    const bool ground = within(f, 28.5, 36.5);
    if (banner) look(g.dock().transform(vec3(0, 0.27f, -0.12f)), 0, -0.30f, 0.52f);
    if (cards) look(g.dock().transform(vec3(0, 0.36f, 0.06f)), 0, -0.22f, 0.95f);
    if (panel) look(g.settingsPose.p, 0, -0.30f, 0.40f);
    if (ground) look(g.simToWorld({gBump.x - 0.04f, 0.01f, gBump.y}), 0.5f, -0.55f, 0.42f);
    // Close on the guide's picture card, then on the wish card pinned out of it.
    if (within(f, 8.9, 9.25)) look(g.guidePose.p, -0.25f, -0.18f, 0.34f);
    if (within(f, 9.9, 10.1) && g.wish.sp >= 0) look(g.wishPose().p, 0, -0.20f, 0.30f);
}

void directorTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    Director& d = g.director;
    const Species snail = speciesByKey("snail"), worm = speciesByKey("worm"), ant = speciesByKey("ant"), bee = speciesByKey("bee");
    const std::string pottle = tr("species.pottle");
    // The script's own hands only. Between presses the right hand is parked over the bench, in view: a hand that
    // vanishes is held where it was for a quarter of a second (tracking drop-outs), which would hold a button down.
    in.hands[0] = HandInput{};
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].grip = in.hands[1].aim = {g.dock().transform({0.50f, 0.16f, 0.36f}), g.dock().q};
    g.creatures.nextArrivalIn = 1e9f;   // no Scuttlebug of its own accord: every event here is the script's
    monitor(g, f);

    const MenuButton* guide = button(g, MenuButton::Guide);
    const MenuButton* props = button(g, MenuButton::PropsFan);   // (2026-11-22) PROPS lives in the basket's fan now
    const MenuButton* places = button(g, MenuButton::Places);
    const MenuButton* settings = button(g, MenuButton::Settings);
    if (f == 0) {
        g.handsDig = false;             // the default (scripts otherwise run with digging hands)
        g.weatherForce = 1; g.timeOfDay = 11.f;
        g.visitors.onlyRing = 9;        // nobody comes unless the script brings them
        g.visitors.noLeaving = true;
        g.visitors.bloomAfter = 4.f;
        gBump = {Game::kW * 0.50f, Game::kD * 0.50f};
        check(snail != kNoSpecies && worm != kNoSpecies && ant != kNoSpecies && bee != kNoSpecies, "the cast has a snail, an earthworm, an ant and a bee");
        // (2026-11-18) No bench: the basket's handle, its six tabs (shown only while it is open) and two turn arrows.
        // (2026-11-20) Seven tabs now (MOVE joined them), and a wrist button that shows only on a palm turned to the eyes.
        int tabs = 0, arrows = 0, handles = 0, shownTabs = 0, wrists = 0;
        for (const MenuButton& b : g.menu) {
            if (b.action == MenuButton::TurnLeft || b.action == MenuButton::TurnRight) ++arrows;
            else if (b.action == MenuButton::Basket) ++handles;
            else if (b.action == MenuButton::Wrist) { ++wrists; shownTabs += b.shown ? 1 : 0; }
            else if (b.action == MenuButton::Notes || b.action == MenuButton::NotesGuide || b.action == MenuButton::NotesClose || b.action == MenuButton::PropsMore ||
                     b.action == MenuButton::PropsFan || b.action == MenuButton::Visit) continue;   // NOTES (and its buttons), the prop shelf's MORE, and VISIT (the headset's garden visits only)
            else { ++tabs; shownTabs += b.shown ? 1 : 0; }
        }
        check(tabs == 4 && arrows == 2 && handles == 1 && wrists == 1 && shownTabs == 0 && guide && places && settings,
              "MENU (on the lantern post) has four tabs (shut at the start), a hidden wrist button, and two turn arrows",
              std::to_string(tabs) + " tabs (" + std::to_string(shownTabs) + " shown), " + std::to_string(arrows) + " arrows");
        check(props && !props->shown, "PROPS waits in the basket's fan (hidden until a hand reaches in)");
        if (guide && props && places && settings)
            check(std::string(guide->label) == tr("bench.guide") && std::string(props->label) == tr("bench.props") &&
                      std::string(places->label) == tr("bench.places") && std::string(settings->label) == tr("bench.settings"),
                  "their labels come from the string table");
        check(!d.cardOpen(Card::Guide) && !d.cardOpen(Card::Journal), "both cards start shut");
        check(!d.journalUnlocked(), "the journal is locked before anything has bloomed");
        check(!has(tr("hint.start.hands"), "POKE HANDS") && !has(tr("hint.start.hands"), "LEAVE THE LAND"), "the start plaque no longer says POKE HANDS");
        // The trigger table is data: every event has one row.
        bool rows = triggerCount() == int(Ev::Count);
        for (int e = 0; e < int(Ev::Count); ++e) rows = rows && triggerFor(Ev(e)).ev == Ev(e);
        check(rows, "the trigger table has one row for every event", std::to_string(triggerCount()) + " rows");
    }
    if (!guide || !places || !settings) return;
    // This script is about the director, not the basket: from the first second the basket is kept open so its tabs can
    // be pressed (a tab that opens a panel folds it; it is opened again the next frame).
    if (f > 72 && g.phase == Phase::Playing) { g.basketOpen = true; g.basketIdle = 0; }

    // ---------------- 1. the bench at the start: PLACES is shown shut ----------------
    if (at(f, 1.0)) check(places->closed && !g.placesAvailable(), "PLACES is shown shut before Ring I is done (it is there, not hidden)");
    if (at(f, 1.6)) shot = "bench";
    poke(in, f, 2.0, g.menuWorld(*places));
    if (at(f, 2.6)) {
        check(!g.placesOpen && g.placesAppear == 0, "pressing PLACES while it is shut opens nothing");
        check(d.plaqueOn() && d.plaqueId() == "places.locked" && has(d.plaque(), "5"), "and a plaque says when it opens", flat(d.plaque()));
    }

    // ---------------- 2. a Pottle wisp comes in: the first banner names it ----------------
    if (at(f, 4.0)) {
        g.visitors.spawnNow(snail, g.sim);
        if (!g.visitors.list.empty()) {
            Visitor& v = g.visitors.list.back();
            v.p = {Game::kW * 0.30f, 0, Game::kD * 0.70f};
            v.p.y = g.sim.sandAt(v.p.x, v.p.z);
            v.target = {v.p.x + 0.04f, v.p.z + 0.02f};
        }
    }
    if (at(f, 4.6)) {
        const Director::Banner* b = d.banner();
        check(b && has(b->text, pottle) && b->ev == Ev::Seen, "a kind seen for the first time gets a banner that names it", b ? flat(b->text) : "no banner");
        check(d.met(snail) && !d.hasBloomed(snail), "the director has met the Pottle (not bloomed yet)");
    }
    if (at(f, 7.9)) shot = "banner_seen";
    // GUIDE: the cards open on the player's press, and the journal shows its shut cover.
    if (poke(in, f, 8.4, g.menuWorld(*guide)) && f == S(8.4)) gGuidePress = f;
    if (at(f, 9.1)) {
        check(d.cardOpen(Card::Guide) && !d.cardOpen(Card::Journal) && d.cardOpensByPlayer == 1, "pressing GUIDE opens the guide alone (one surface at a time)");
        check(has(g.journal, tr("journal.locked")) && !has(g.journal, tr("species.scuttlebug")), "the journal shows its shut cover (no Scuttlebug heading)", flat(g.journal));
    }
    if (at(f, 9.15)) check(g.guideCardOn() && g.guideKind() >= 0, "the guide is a picture card of one Nuvlet",
                           std::to_string(g.visitors.guideKinds.size()) + " kinds on it");
    if (at(f, 9.2)) shot = "cards_journal_shut";
    // The wish card: the trigger at the guide card's face pulls one out; carried a little way and let go, it stays.
    if (f >= S(9.3) && f < S(9.9)) {
        const vec2 fc = Game::cardFace();
        const vec3 face = g.guidePose.transform({fc.x, fc.y, 0.004f});
        const float t = clampf((float(f) - float(S(9.4))) / float(S(9.8) - S(9.4)), 0.f, 1.f);
        in.hands[1].aim.p = lerp(face, face + g.dock().q.rotate({-0.18f, -0.04f, 0.06f}), t);
        in.hands[1].grip.p = in.hands[1].aim.p;
        in.hands[1].use = f < S(9.85) ? 1.f : 0.f;
    }
    if (at(f, 9.4)) check(g.wish.sp >= 0 && g.wish.hand == 1, "pinching the guide's face pulls out a wish card", std::to_string(g.wish.sp));
    if (at(f, 10.0)) {
        check(g.wish.sp >= 0 && g.wish.hand < 0 && length(g.wishPose().p - g.guidePose.p) > 0.10f, "let go away from the guide, the wish card stays pinned there");
        shot = "wish_pinned";
    }
    // GUIDE again shows the whole list (the short card is the default), and a third press shuts them.
    if (poke(in, f, 10.2, g.menuWorld(*guide)) && f == S(10.2)) gGuidePress = f;
    if (at(f, 10.4)) check(d.cardOpen(Card::Guide) && d.guideFull && g.visitors.guideFull && has(g.visitors.guide, tr("guide.less")),
                           "pressing GUIDE again shows the whole list", flat(g.visitors.guide).substr(0, 120));
    if (poke(in, f, 10.6, g.menuWorld(*guide)) && f == S(10.6)) gGuidePress = f;
    if (at(f, 10.9)) check(!d.cardOpen(Card::Guide) && !d.cardOpen(Card::Journal) && !d.guideFull, "and a third press shuts them");
    // It has been content long enough (scripted) and blooms. That banner has to wait (one a minute) and is dropped after 20 s.
    if (at(f, 10.9))
        for (Visitor& v : g.visitors.list) if (v.sp == snail) v.content = 1e3f;
    if (gBloomFrame < 0 && g.visitors.blooms > 0) { gBloomFrame = f; LOGI("director test: the Pottle wisp bloomed at %.1f s", float(f) / kHz); }

    // ---------------- 3. plaques: stuck, holding something new, learned after two goes ----------------
    if (at(f, 11.8)) check(d.plaqueOn() && d.plaqueId() == "hint.start" && d.plaque() == tr("hint.start.controllers"),
                           "nothing picked up for ten seconds: the pick-up plaque (the player looks stuck)", d.plaqueOn() ? flat(d.plaque()) : "no plaque");
    grabScoop(g, in, f, 13.0);
    if (at(f, 14.0)) check(g.tools[0].heldBy == 1 && d.plaqueOn() && d.plaqueId() == "hint.scoop", "holding the scoop for the first time: its how-to",
                           d.plaqueOn() ? d.plaqueId() : "no plaque");
    grabScoop(g, in, f, 15.0);
    if (at(f, 16.6)) check(d.done(HowTo::PickUp) == 2 && d.learned(HowTo::PickUp) && d.learned(HowTo::PutDown), "picked up and put down twice: both how-tos are learned",
                           "picked up " + std::to_string(d.done(HowTo::PickUp)) + ", put down " + std::to_string(d.done(HowTo::PutDown)));
    if (at(f, 28.0)) check(!(d.plaqueOn() && d.plaqueId() == "hint.start"), "empty-handed for ten seconds again: the learned plaque is not shown again",
                           d.plaqueOn() ? d.plaqueId() : "no plaque");

    // ---------------- 3b. leaning in: the want bubble, and a boop ----------------
    if (f >= S(24.2) && f < S(27.2)) {
        for (const Visitor& v : g.visitors.list) {
            if (v.sp != snail) continue;
            const vec3 body = g.simToWorld(v.p + vec3(0, 0.02f, 0));
            const vec3 eye = body + g.dock().q.rotate({0.0f, 0.13f, 0.20f});
            vec3 fwd = normalize(body - eye);
            in.head = {eye, quat::axisAngle({0, 1, 0}, std::atan2(-fwd.x, -fwd.z)) * quat::axisAngle({1, 0, 0}, std::asin(clampf(fwd.y, -1.f, 1.f)))};
            if (f >= S(26.4)) { in.hands[1].aim.p = in.hands[1].grip.p = body; }   // a fingertip on its back
        }
    }
    if (at(f, 24.1)) gBoops0 = g.boops;
    if (at(f, 26.2)) check(g.bubbleShow > 0.5f && g.bubbleVisitor >= 0, "leaning in and looking at Pottle shows its want bubble", num(g.bubbleShow));
    if (at(f, 26.3)) shot = "bubble";
    if (at(f, 27.0)) check(g.boops > gBoops0, "a fingertip on Pottle gets a little reaction (a boop)", std::to_string(g.boops - gBoops0));

    // ---------------- 4. Settings: size, move, bare hands dig ----------------
    poke(in, f, 18.0, g.menuWorld(*settings));
    const Game::SettingRow* hands = row(g, Game::SettingRow::HandsDig);
    if (at(f, 18.7)) {
        const Game::SettingRow* size = row(g, Game::SettingRow::PlotSize);
        check(g.settingsOpen && settings->active, "SETTINGS opens the panel");
        check(size && size->choices.size() == 4 && row(g, Game::SettingRow::MoveTable) && hands && hands->choices.size() == 2,
              "it has the plot size (four sizes), MOVE THE TABLE and BARE HANDS DIG");
        check(g.debugSun == (row(g, Game::SettingRow::DebugSun) != nullptr), "the time skip is there only as a debug setting");
        check(hands && !g.handsDig && hands->choices[0].on && !hands->choices[1].on, "bare hands dig is off by default, and OFF is lit");
    }
    if (at(f, 19.4)) shot = "settings";
    if (hands) {
        poke(in, f, 20.0, g.settingsWorld(hands->choices[1].c));
        if (at(f, 20.7)) check(g.handsDig && hands->choices[1].on, "pressing ON turns bare-hand digging on");
        poke(in, f, 21.5, g.settingsWorld(hands->choices[0].c));
        if (at(f, 22.2)) check(!g.handsDig && hands->choices[0].on, "pressing OFF turns it off again");
    }
    poke(in, f, 23.0, g.settingsWorld(g.settingsCloseAt));
    if (at(f, 23.7)) check(!g.settingsOpen, "the close button shuts the panel");

    // ---------------- 5. bare hands with digging off: a flat hand pats, a pointed finger pokes, nothing else ----------------
    if (at(f, 28.6)) {
        // A small heap to pat down: 9 mm proud over a centimetre and a half.
        for (int j = -8; j <= 8; ++j)
            for (int i = -8; i <= 8; ++i) {
                const float r = std::sqrt(float(i * i + j * j)) * g.sim.dx;
                const int ci = int(gBump.x / g.sim.dx) + i, cj = int(gBump.y / g.sim.dx) + j;
                if (r < 0.016f) g.sim.h[size_t(g.sim.idx(ci, cj))] += 0.009f * (1.f - smoothstep(0.008f, 0.016f, r));
            }
        g.sim.wakeAll();
    }
    if (at(f, 29.9)) { gRef = around(g, gBump, 0.05f); gBumpBefore = bumpHeight(g); gLowBefore = lowestUnder(g, gBump, 0.04f); }
    // (a) a half-curled hand pressed onto it: the land is left alone.
    if (within(f, 30.0, 31.4)) {
        const float y = gRef + lerpf(0.06f, 0.005f, saturate(float(f - S(30.0)) / 40.f));
        bareHand(g, in, HJ_Palm, {gBump.x, y, gBump.y + 0.01f}, kCurled);
    }
    if (at(f, 31.6)) {
        gBumpAfterCurled = bumpHeight(g);
        check(std::fabs(gBumpAfterCurled - gBumpBefore) < 0.0008f, "digging off: a curled hand pressed on a heap leaves it as it was",
              num(gBumpBefore * 1000, "%.1f") + " mm before, " + num(gBumpAfterCurled * 1000, "%.1f") + " mm after");
    }
    // (b) a flat hand, palm down: it pats the heap level and digs no hollow.
    if (within(f, 32.0, 34.0)) {
        const float y = gRef + lerpf(0.06f, 0.005f, saturate(float(f - S(32.0)) / 40.f));
        bareHand(g, in, HJ_Palm, {gBump.x, y, gBump.y + 0.01f}, kFlat);
    }
    if (at(f, 33.0)) shot = "pat";
    if (at(f, 34.3)) {
        const float after = bumpHeight(g), sank = gLowBefore - lowestUnder(g, gBump, 0.04f);
        check(gBumpBefore > 0.004f && after < gBumpBefore * 0.5f, "digging off: a flat hand pats the heap smooth",
              num(gBumpBefore * 1000, "%.1f") + " mm proud before, " + num(after * 1000, "%.1f") + " mm after");
        check(sank < 0.001f, "and a pat digs no hollow", "the lowest ground under the hand sank " + num(sank * 1000, "%.1f") + " mm");
        gHoleRef = g.sim.sandAt(gBump.x - 0.10f, gBump.y);
    }
    // (c) a pointed finger pushed 8 mm into the ground: a seed hole.
    if (within(f, 34.5, 35.8)) {
        const float y = gHoleRef + lerpf(0.05f, -0.008f, saturate(float(f - S(34.5)) / 40.f));
        bareHand(g, in, HJ_IndexTip, {gBump.x - 0.10f, y, gBump.y}, kPoint);
    }
    if (at(f, 36.0)) {
        const float depth = gHoleRef - lowestUnder(g, {gBump.x - 0.10f, gBump.y}, 0.008f);
        check(depth > 0.003f, "digging off: a pointed finger still pokes a seed hole", num(depth * 1000, "%.1f") + " mm deep");
    }

    // ---------------- 6. five residents: Ring I is done, PLACES opens ----------------
    if (at(f, 37.0)) {
        gDroppedBefore = d.bannersDropped;
        const char* kinds[5] = {"worm", "ant", "bee", "butterfly", "beetle"};
        for (int k = 0; k < 5; ++k)
            if (const Species s = speciesByKey(kinds[k]); s != kNoSpecies)
                g.visitors.placeResident(s, g.sim, {Game::kW * (0.15f + 0.17f * k), Game::kD * 0.25f}, 0.3f);
    }
    if (at(f, 40.0)) {
        check(gBloomFrame >= 0 && d.hasBloomed(snail) && d.journalUnlocked(), "the Pottle wisp bloomed, and the journal is unlocked");
        check(gShown.size() == 1 && d.bannersDropped >= 1, "its bloom banner waited for its turn and was dropped after 20 s (one banner a minute)",
              std::to_string(gShown.size()) + " shown, " + std::to_string(d.bannersDropped) + " dropped");
        check(!d.cardOpen(Card::Guide) && !d.cardOpen(Card::Journal) && g.cardShow[0] == 0 && g.cardShow[1] == 0, "no card opened when it bloomed");
        check(g.visitors.lanterns >= 5 && g.visitors.ring >= 2, "five residents: five lanterns, Ring II", std::to_string(g.visitors.lanterns) + " lanterns");
        check(d.placesUnlocked && !places->closed, "PLACES is open now");
        check(d.met(ant) && d.hasBloomed(ant), "residents who are simply here count as met");
    }
    poke(in, f, 46.0, g.menuWorld(*places));
    const Game::PlaceChip *cGarden = place(g, Game::PlaceChip::Place, Layout::Garden), *cBeach = place(g, Game::PlaceChip::Place, Layout::Beach);
    const Game::PlaceChip *cTide = place(g, Game::PlaceChip::Tide), *cGo = place(g, Game::PlaceChip::Go), *cStay = place(g, Game::PlaceChip::Stay);
    if (!cGarden || !cBeach || !cTide || !cGo || !cStay) { if (f == 0) check(false, "the PLACES board has its chips"); return; }
    if (at(f, 46.7)) {
        int shown = 0;
        for (const Game::PlaceChip& c : g.placeChips) shown += c.kind == Game::PlaceChip::Place && c.shown ? 1 : 0;
        check(g.placesOpen && shown == 5 && cGarden->on && !cBeach->on, "PLACES opens a board of five places, the garden lit");
        check(!cTide->shown && !cGo->shown && !cStay->shown, "in the garden it has no TIDE, and it is not asking anything yet");
        check(std::string(tr("places.kept")) == "YOUR GARDEN IS KEPT" || !languageIsEnglish(), "it says YOUR GARDEN IS KEPT");
    }
    if (at(f, 47.3)) shot = "places";
    poke(in, f, 48.0, g.placesWorld(cBeach->c));
    if (at(f, 48.7)) check(g.placesAsk >= 0 && cGo->shown && cStay->shown && g.layout == Layout::Garden && has(g.placesQuestion, tr("place.beach")),
                           "choosing the Beach asks before leaving (nothing has changed yet)", g.placesQuestion);
    if (at(f, 49.3)) shot = "places_ask";
    poke(in, f, 50.0, g.placesWorld(cStay->c));
    if (at(f, 50.7)) check(g.placesAsk < 0 && g.layout == Layout::Garden && g.placesOpen && g.phase == Phase::Playing, "STAY: still in the garden, nothing rebuilt");
    poke(in, f, 51.5, g.placesWorld(cBeach->c));
    poke(in, f, 53.0, g.placesWorld(cGo->c));
    if (at(f, 53.7)) check(g.layout == Layout::Beach && !g.placesOpen, "GO: the plot is the Beach, and the board has shut", layoutName(g.layout));
    if (at(f, 57.5)) check(g.phase == Phase::Playing && !places->closed, "on the Beach PLACES is open (there is always a way home)");
    poke(in, f, 58.0, g.menuWorld(*places));
    if (at(f, 58.7)) check(g.placesOpen && cTide->shown && cBeach->on && !cTide->on, "on the Beach the board has TIDE");
    if (at(f, 59.3)) shot = "places_beach";
    poke(in, f, 60.0, g.placesWorld(cGarden->c));
    poke(in, f, 61.5, g.placesWorld(cGo->c));
    if (at(f, 62.2)) check(g.layout == Layout::Garden, "and GARDEN, GO leads home", layoutName(g.layout));
    if (at(f, 66.0)) {
        check(g.phase == Phase::Playing && !places->closed && d.placesUnlocked, "once opened, PLACES stays open");
        check(gShown.size() == 1, "one banner so far (the ring's banner also waited and was dropped)", std::to_string(gShown.size()) + " shown, " +
                                                                                                     std::to_string(d.bannersDropped) + " dropped");
        check(d.bannersDropped > gDroppedBefore, "the ring opening was reported, queued and dropped by the budget");
    }
    // The journal, unlocked: kinds met by name, kinds not met as a mark with no name.
    if (poke(in, f, 66.2, g.menuWorld(*guide)) && f == S(66.2)) gGuidePress = f;
    if (poke(in, f, 66.6, g.menuWorld(*guide)) && f == S(66.6)) gGuidePress = f;   // again: the whole list and the journal
    if (at(f, 67.0)) {
        check(d.cardOpen(Card::Journal) && has(g.journal, tr("species.ant")) && has(g.journal, "\n ?\n"), "the journal names the kinds met and marks the rest without a name",
              flat(g.journal).substr(0, 150));
        check(!has(g.journal, tr("species.cloverbun")) || d.met(speciesByKey("rabbit")), "a kind not met is not named");
    }
    if (at(f, 67.8)) shot = "cards";
    if (poke(in, f, 69.0, g.menuWorld(*guide)) && f == S(69.0)) gGuidePress = f;
    if (at(f, 69.7)) check(!d.cardOpen(Card::Guide) && !d.cardOpen(Card::Journal), "the cards shut again (whole list, then shut)");

    // ---------------- 7. a scripted settle: the second banner, a minute after the first ----------------
    if (at(f, 70.0)) d.report(Ev::Settled, snail, 1);
    if (at(f, 70.6)) {
        const Director::Banner* b = d.banner();
        check(b && b->text == trf("banner.settled.one", {pottle, "1"}), "a Nuvlet settling gets a banner that names it and counts the lanterns", b ? flat(b->text) : "no banner");
    }
    if (at(f, 71.6)) shot = "banner";
    if (at(f, 72.0)) {
        // The same things again: none may be told twice.
        d.report(Ev::Bloomed, snail);
        d.report(Ev::Settled, snail, 1);
        d.report(Ev::Seen, snail);
        d.report(Ev::Fed, snail);       // never banner-worthy
        d.report(Ev::Job, snail);
        check(d.bannersWaiting() == 0, "the same event for the same Nuvlet is not told twice, and a feed or a job is never a banner");
    }

    // ---------------- 8. the lesson: silence, except what it asks for ----------------
    if (at(f, 75.0)) { d.lesson = true; gShownBeforeLesson = int(gShown.size()); }
    if (at(f, 76.0)) check(d.lessonBanner("banner.noticed"), "the lesson can ask for a banner");
    if (at(f, 77.6)) check(int(gShown.size()) == gShownBeforeLesson, "it waits: not yet 8 s since the last banner");
    if (at(f, 78.6)) check(int(gShown.size()) == gShownBeforeLesson + 1 && d.banner() && d.banner()->text == tr("banner.noticed"), "then it is shown",
                           d.banner() ? flat(d.banner()->text) : "no banner");
    if (at(f, 79.0)) {
        check(d.lessonBanner("banner.ate", {pottle}, "evt_ate"), "the lesson asks for a second banner");
        check(!d.lessonBanner("banner.noticed"), "and is refused the same words twice");
        d.report(Ev::Seen, worm);       // a new kind: outside the lesson this would be a banner
        d.lessonPlaque("lesson.test", tr("hint.start.hands"));
    }
    if (at(f, 79.6)) check(d.plaqueOn() && d.plaqueId() == "lesson.test", "the lesson can put up a plaque");
    if (at(f, 80.0)) { d.lessonPlaque("", ""); g.propTrayT = 4.f; }   // the prop tray would normally bring its how-to
    if (at(f, 81.0)) check(!d.plaqueOn(), "in the lesson nothing else puts a plaque up", d.plaqueOn() ? d.plaqueId() : "");
    if (at(f, 88.0)) {
        check(int(gShown.size()) == gShownBeforeLesson + 2 && gShown.back().text == trf("banner.ate", {pottle}), "the lesson's banners came 8 s apart, and nothing else was shown",
              std::to_string(gShown.size()) + " shown");
        check(d.met(worm), "what happened in the lesson is still remembered");
    }
    if (at(f, 89.0)) shot = "banner_lesson";
    if (at(f, 90.0)) { d.lesson = false; g.basketPage = Game::Page::Props; g.propShelfOn = true; g.propTrayT = 4.f; }   // PROPS from the basket's fan
    if (at(f, 90.6)) check(d.plaqueOn() && d.plaqueId() == "hint.prop.tray", "after the lesson the prop tray's how-to shows as usual", d.plaqueOn() ? d.plaqueId() : "no plaque");
    if (at(f, 91.0)) {
        d.report(Ev::Seen, worm);
        check(d.bannersWaiting() == 0, "a kind first seen during the lesson is not announced again after it");
        gDroppedBefore = d.bannersDropped;
        d.report(Ev::Bloomed, ant);     // 5 s after the last banner: it cannot be shown inside its 20 s
    }
    if (at(f, 113.0)) check(int(gShown.size()) == gShownBeforeLesson + 2 && d.bannersDropped == gDroppedBefore + 1 && d.bannersWaiting() == 0,
                            "outside the lesson a banner that cannot be shown within 20 s is dropped", std::to_string(d.bannersDropped - gDroppedBefore) + " dropped");

    // ---------------- 9. two at once: the weightier goes first ----------------
    if (at(f, 147.0)) {
        d.report(Ev::Seen, bee);
        d.report(Ev::Friend, snail);
    }
    if (at(f, 147.6)) check(d.banner() && d.banner()->text == trf("banner.friend", {pottle}), "of two waiting together the weightier (a new friend) goes first",
                            d.banner() ? flat(d.banner()->text) : "no banner");
    if (at(f, 168.5)) check(int(gShown.size()) == gShownBeforeLesson + 3 && d.bannersWaiting() == 0, "and the other is dropped, not shown late",
                            std::to_string(gShown.size()) + " shown in all");

    // ---------------- 10. what it remembers is kept ----------------
    if (at(f, 169.0)) {
        const char* tmp = std::getenv("TEMP");
        gTmp = std::string(tmp ? tmp : ".") + "/hollow_director_test.txt";
        d.save(gTmp);
        Director copy;
        const bool read = copy.load(gTmp);
        check(read && copy.met(snail) && copy.hasBloomed(snail) && copy.met(worm) && copy.journalUnlocked() && copy.placesUnlocked, "kinds met, the journal and PLACES are saved and read back");
        check(copy.learned(HowTo::PickUp) && copy.learned(HowTo::PutDown) && !copy.learned(HowTo::Scoop), "so are the how-tos learned");
        copy.report(Ev::Seen, snail);
        copy.report(Ev::Settled, snail, 1);
        copy.report(Ev::Friend, snail);
        check(copy.bannersWaiting() == 0, "and what has been told: nothing is announced again after a restart");
        std::remove(gTmp.c_str());
    }
    // In Chinese: the bench and the board relabel (stills).
    if (at(f, 170.0)) setLanguage("zh-Hans");
    if (at(f, 170.8)) { shot = "bench_zh"; check(std::string(guide->label) == tr("bench.guide") && !languageIsEnglish(), "the bench relabels in Chinese", guide->label); }
    poke(in, f, 171.0, g.menuWorld(*places));
    if (at(f, 172.2)) shot = "places_zh";
    if (at(f, 173.6)) setLanguage("en");

    if (f == kDirectorTestFrames - 2) {
        check(gRepeats == 0, "no banner was shown twice", std::to_string(gShown.size()) + " banners in " + num(float(f) / kHz, "%.0f") + " s");
        check(gTooSoon == 0, "no two banners came too close together");
        check(gSelfOpened == 0 && d.cardOpens == d.cardOpensByPlayer, "no card opened by itself",
              std::to_string(d.cardOpens) + " openings, " + std::to_string(d.cardOpensByPlayer) + " of them the player's press");
        for (const Shown& s : gShown) LOGI("director test: banner at %6.1f s%s: %s", float(s.frame) / kHz, s.lesson ? " (lesson)" : "", flat(s.text).c_str());
        LOGI("director test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
        std::fflush(stdout);
        if (gFailed) std::_Exit(1);   // the script's exit code (main returns 0 for every script)
    }
}
