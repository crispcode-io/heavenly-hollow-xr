// "--script firstten": the First Lantern, played start to finish by scripted hands (docs/GAMEPLAY_LOOP.md section 5).
//
// A scripted player (HandDriver for the tools, a controller held still for the meeting, a controller carrying the slice
// and the umbrella from the tray) answers each beat as it comes, a second and a half after it begins (so the ghost
// hand and the glows show first). In the Dig beat it waits 46 s first, to see the if-stuck steps: the ghost comes
// closer at 20 s; the words are up at once (since 2026-11-22; they came at 45 s). A monitor that reads only what the lesson and the director expose FAILS
// the run if
//   - a beat finishes twice, or out of order,
//   - a beat finishes later than its section 5 clock time plus a margin (30 s),
//   - more than four banners show, or a banner does not name Pottle,
//   - anything else fires during the lesson (another Nuvlet arrives, a card opens other than the guide at the end).
// The time of each beat is logged. Then Settings replays the lesson and I KNOW THE WAY skips it: free play, the guide
// open. Stills of each beat (--out); the process exits with code 1 if anything failed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/text.h"

namespace {

int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("firstten test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
constexpr int kHz = 72;
constexpr float kMargin = 30.f;    // seconds a beat may run past its section 5 time
constexpr float kClock0 = 45.f;    // the intro card comes up at 0:45 on section 5's clock
std::string num(float v, const char* fmt = "%.1f") {
    char b[48];
    std::snprintf(b, sizeof(b), fmt, v);
    return b;
}
std::string clockText(float s) {
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", int(s) / 60, int(s) % 60);
    return b;
}
std::string flat(std::string s) { for (char& c : s) if (c == '\n') c = '|'; return s; }

const char* const kNames[] = {"intro", "dig", "water", "plant", "meet", "feed", "home", "turn", "handoff"};
const float kBy[] = {60, 120, 180, 270, 360, 420, 510, 570, 600};   // section 5: done by (s on its clock)
constexpr int kBeats = 9;

// The monitor.
int gFired[kBeats] = {};
int gNext = 0;                 // the beat that should finish next
float gDoneAt[kBeats] = {};
int gSerial = 0;
std::vector<std::string> gBanners;
int gArrivals0 = -1;
bool gFirstRunOver = false;
bool gStuckCloser = false, gStuckWords = false;
int gCardsAtStart = 0;

void monitor(const Game& g, int f) {
    const Tutorial& L = g.lesson;
    if (!gFirstRunOver) {
        for (int b = 0; b < kBeats; ++b) {
            if (L.beatsFired[b] == gFired[b]) continue;
            const float at = kClock0 + L.beatAt[b];
            if (L.beatsFired[b] > 1) check(false, "a beat fired twice", kNames[b]);
            if (b != gNext) check(false, "a beat fired out of order", std::string(kNames[b]) + " before " + kNames[gNext]);
            gFired[b] = L.beatsFired[b];
            gDoneAt[b] = at;
            LOGI("firstten test: beat %-7s done at %s on the section 5 clock (by %s; %.1f s of game time)", kNames[b], clockText(at).c_str(),
                 clockText(kBy[b]).c_str(), float(f) / kHz);
            if (at > kBy[b] + kMargin) check(false, "a beat finished too late", std::string(kNames[b]) + " at " + clockText(at) + ", due by " + clockText(kBy[b]));
            gNext = b + 1;
        }
    }
    if (const Director::Banner* b = g.director.banner(); b && b->serial != gSerial) {
        gSerial = b->serial;
        if (!gFirstRunOver) {
            gBanners.push_back(b->text);
            LOGI("firstten test: banner %zu at %.1f s: \"%s\"", gBanners.size(), float(f) / kHz, flat(b->text).c_str());
            if (gBanners.size() > 4) check(false, "more than four banners in the lesson", flat(b->text));
            if (b->text.find(tr("species.pottle")) == std::string::npos) check(false, "a banner that does not name Pottle", flat(b->text));
        }
    }
    if (L.active() && gArrivals0 >= 0) {
        // Nothing but Pottle may come while the lesson runs.
        int others = 0;
        for (const Visitor& v : g.visitors.list) others += v.sp != speciesByKey("snail") ? 1 : 0;
        static bool told = false;
        if (others > 0 && !told) { told = true; check(false, "another Nuvlet came during the lesson"); }
        if (!g.creatures.list.empty() && !told) { told = true; check(false, "a Scuttlebug came during the lesson"); }
    }
}

// ---- the scripted player ----
HandDriver gDrv;
vec3 gHand(0, 0, 0);           // a controller moved about smoothly (world), for meeting Pottle and carrying props
bool gHandOk = false;
int gPhase = 0;                // a small state within each beat
float gT = 0;                  // seconds in that state
Beat gBeat = Beat::Off;
float gGrab = 0;

// Move the smooth controller toward `to` at no more than `speed` m/s (a fast hand frightens Pottle).
void moveHand(const Game& g, FrameInput& in, vec3 to, float speed, float grab) {
    if (!gHandOk) { gHand = g.dock().transform({0.25f, 0.16f, 0.25f}); gHandOk = true; }
    const vec3 d = to - gHand;
    const float l = length(d), step = speed / kHz;
    gHand = l <= step ? to : gHand + d * (step / l);
    HandInput& h = in.hands[1];
    h = HandInput{};
    h.valid = true;
    h.grip = {gHand, g.boxPose.q};
    h.grab = grab;
}
bool near(vec3 a, vec3 b, float r) { return length(a - b) < r; }
// Push a controller tip through the face of a button at `at` over ten frames, from `k` frames on.
void poke(FrameInput& in, int k, const Pose& at) {
    HandInput& h = in.hands[1];
    h = HandInput{};
    h.valid = h.aimValid = true;
    h.aim = {at.transform({0, 0, 0.012f - 0.0022f * float(std::min(k, 10))}), at.q};
    h.grip = h.aim;
}

}  // namespace

extern const int kFirstTenFrames = 230 * kHz;   // the script ends itself (std::_Exit) as soon as both runs are checked

void firstTenTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    (void)f;
    const Tutorial& L = g.lesson;
    const vec3 spot = g.simToWorld({L.spot.x, g.sim.sandAt(L.spot.x, L.spot.y), L.spot.y});
    auto look = [&](vec3 p, float y, float pi, float d) { tgt = p; yaw = y; pitch = pi; dist = d; };
    look(spot + vec3(0, 0.01f, 0.0f), 0.20f, -0.95f, 0.50f);
    switch (L.beat) {
        case Beat::Intro: look(L.introPose.p + vec3(0, -0.02f, 0), 0, -0.25f, 0.46f); break;
        case Beat::Off: case Beat::Done:
            if (g.cardShow[0] > 0.1f) look(g.dock().transform(vec3(0.18f, 0.30f, 0.06f)), 0, -0.30f, 0.80f);
            else look(L.introPose.p, 0, -0.25f, 0.46f);
            break;
        case Beat::Feed: case Beat::Home: {
            const vec3 o = g.simToWorld({L.outline.x, g.sim.sandAt(L.outline.x, L.outline.y), L.outline.y});
            look(lerp(o, g.dock().transform({0, 0.12f, 0.05f}), 0.30f), 0.15f, -0.80f, 0.62f);
            break;
        }
        case Beat::Handoff: look(g.dock().transform(vec3(0.12f, 0.26f, 0.0f)), 0, -0.35f, 0.95f); break;
        default: break;
    }
    if (const Director::Banner* b = g.director.banner(); b && b->t < 2.2f && L.beat != Beat::Intro)
        look(g.dock().transform(vec3(0, 0.25f, -0.10f)), 0, -0.32f, 0.62f);
    for (const Visitor& o : g.visitors.list)
        if (o.sp == speciesByKey("snail") && o.fresh >= 0.f && o.fresh < 1.5f) look(g.simToWorld(o.p + vec3(0, 0.02f, 0)), 0.10f, -0.55f, 0.42f);
}

void firstTenTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    Tutorial& L = g.lesson;
    in.hands[0] = HandInput{};
    in.hands[1] = HandInput{};
    in.hands[1].valid = true;
    in.hands[1].grip = {g.dock().transform({0.30f, 0.16f, 0.30f}), g.dock().q};   // parked out of the way
    if (f == 0) {
        check(g.firstTen, "the script runs with firstten set");
        gCardsAtStart = g.director.cardOpens;
    }
    monitor(g, f);
    if (gArrivals0 < 0 && L.active()) gArrivals0 = g.visitors.arrivals;
    if (L.beat != gBeat) { gBeat = L.beat; gPhase = 0; gT = 0; }
    gT += 1.f / kHz;
    const vec2 s = L.spot;
    const float W = g.sim.width(), D = g.sim.depth();
    (void)W; (void)D;
    auto at = [&](float sec) { return L.beatT >= sec && L.beatT - 1.f / kHz < sec; };

    // Pottle just bloomed (whatever the beat): the pop and the pool of light under it, filmed close.
    for (const Visitor& o : g.visitors.list)
        if (o.sp == speciesByKey("snail") && o.fresh >= 0.7f && o.fresh < 0.7f + 1.f / kHz && shot.empty()) shot = "4c_newcomer";
    switch (gFirstRunOver ? Beat::Off : L.beat) {   // (the replay at the end is played by its own steps below)
        case Beat::Intro: {
            if (at(1.2f)) {
                shot = "0_intro";
                check(L.introShow > 0.9f, "the intro card is up once the table is placed");
                check(g.toolShown == 0, "the bench starts empty", std::to_string(int(g.toolShown)));
                check(g.director.lesson && g.world.growRate == 3.f, "the lesson holds the director quiet and plants grow three times as fast");
            }
            if (L.beatT >= 1.6f) {
                const Pose b = L.introPose * Pose{vec3(L.beginAt.x, L.beginAt.y, 0), quat()};
                poke(in, int((L.beatT - 1.6f) * kHz), b);
            }
            break;
        }
        case Beat::Dig: {
            // Stuck first: nothing for 46 s.
            if (at(3.0f)) {
                shot = "1_dig";
                check(g.toolShown == 1, "Dig: the scoop alone is on the bench", std::to_string(int(g.toolShown)));
                check(L.ghostDraw() > 0.15f && L.ghostHolds == Tool::Scoop, "Dig: the ghost hand shows the scoop", num(L.ghostDraw(), "%.2f"));
                check(!L.glows.empty(), "Dig: the ring and the scoop glow", std::to_string(L.glows.size()) + " glows");
                // (2026-11-22) What to do is written up at once now, in plain words (2.5 s in, after Kuro has begun).
                check(g.director.plaqueOn() && g.director.plaqueId() == "lesson.stuck.dig", "Dig: what to do is written up at once",
                      g.director.plaqueOn() ? flat(g.director.plaque()) : "no plaque");
            }
            if (at(19.0f)) gStuckCloser = false;
            if (at(21.0f)) { gStuckCloser = L.ghostAlpha > 0.5f; check(gStuckCloser, "stuck 20 s: the ghost comes closer (and shows more)", num(L.ghostAlpha, "%.2f")); }
            if (at(44.0f)) check(g.director.plaqueOn() && g.director.plaqueId() == "lesson.stuck.dig", "stuck 44 s: the words are still up");
            if (at(46.0f)) {
                gStuckWords = g.director.plaqueOn() && g.director.plaqueId() == "lesson.stuck.dig";
                check(gStuckWords, "stuck 45 s: the words stay up", g.director.plaqueOn() ? flat(g.director.plaque()) : "no plaque");
                shot = "1b_dig_stuck";
            }
            if (L.beatT < 46.5f) break;
            // Dig through the ring, carry it aside, tip it out; again until the hollow is deep enough.
            const float c = std::fmod(L.beatT - 46.5f, 3.6f);
            vec3 tgt;
            Mode m;
            if (c < 0.4f) { tgt = {s.x - 0.03f, 0, s.y}; m = Carry; }
            else if (c < 1.8f) { tgt = {s.x - 0.03f + 0.06f * (c - 0.4f) / 1.4f, 0, s.y}; m = Dig; }
            else if (c < 2.4f) { tgt = {s.x + 0.11f, 0, s.y - 0.06f}; m = Carry; }
            else { tgt = {s.x + 0.11f, 0, s.y - 0.06f}; m = Pour; }
            gDrv.drive(g, 1, m, tgt, 0);
            in.hands[1] = gDrv.hand;
            if (at(48.4f)) check(L.ghostDraw() < 0.2f, "copying: the ghost fades while the scoop is in the hand", num(L.ghostDraw(), "%.2f"));
            break;
        }
        case Beat::Water:
            if (at(1.4f)) { shot = "2_water"; check(g.toolShown == 3, "Water: the bottle joins the scoop", std::to_string(int(g.toolShown))); }
            if (L.beatT < 1.5f) { gDrv.drive(g, 0, Idle, {s.x, 0, s.y + 0.15f}, 0); in.hands[1] = gDrv.hand; break; }
            gDrv.drive(g, 2, Mist, {s.x + 0.012f * std::sin(gT * 3.f), 0, s.y + 0.012f * std::cos(gT * 2.f)}, 0);
            in.hands[1] = gDrv.hand;
            break;
        case Beat::Plant:
            if (at(1.4f)) {
                shot = "3_plant";
                check(g.toolShown == (1 | 2 | 16), "Plant: the pouch joins them", std::to_string(int(g.toolShown)));
                check(g.tools[4].species == int(SeedKind::Sunbell), "Plant: the pouch holds sunbells");
            }
            if (L.beatT < 1.5f) { gDrv.drive(g, 0, Idle, {s.x, 0, s.y + 0.15f}, 0); in.hands[1] = gDrv.hand; break; }
            gDrv.drive(g, 5, L.beatT < 2.4f ? Carry : Sow, {s.x, 0, s.y}, 0);
            in.hands[1] = gDrv.hand;
            break;
        case Beat::Meet: {
            if (gDrv.heldTool != 0) { gDrv.drive(g, 0, Idle, {s.x, 0, s.y + 0.2f}, 0); in.hands[1] = gDrv.hand; gHand = in.hands[1].grip.p; gHandOk = true; break; }
            const Visitor* v = nullptr;
            for (const Visitor& o : g.visitors.list) if (o.sp == speciesByKey("snail")) v = &o;
            if (at(2.0f)) shot = "4_meet";
            // Nothing to do: Pottle goes to the sunbell and blooms there. The hand stays well away.
            moveHand(g, in, g.dock().transform({0.10f, 0.12f, 0.15f}), 0.15f, 0);
            if (v && gPhase == 0 && L.meetFill > 0.45f && shot.empty()) { gPhase = 1; shot = "4b_meet_walks"; }
            if (at(1.0f)) check(L.ghostDraw() < 0.05f && !g.director.plaqueOn(), "Meet: no ghost and no words (nothing to do but watch)");
            break;
        }
        case Beat::Feed: {
            if (std::fmod(L.beatT, 2.f) < 1.f / kHz) {
                const Visitor* pv = nullptr;
                for (const Visitor& o : g.visitors.list) if (o.sp == speciesByKey("snail")) pv = &o;
                const Prop* lp = g.world.props.empty() ? nullptr : &g.world.props.back();
                LOGI("firstten test: feed t %.0f: player step %d, hand (%.3f %.3f %.3f), holding prop %d, %zu props (last kind %d held %d at %.3f %.3f %.3f), tray %zu, pottle %s state %d at (%.3f %.3f) spirit %.2f",
                     L.beatT, gPhase, gHand.x, gHand.y, gHand.z, g.heldProp[1], g.world.props.size(), lp ? int(lp->kind) : -1, lp ? int(lp->held) : -1,
                     lp ? lp->p.x : 0.f, lp ? lp->p.y : 0.f, lp ? lp->p.z : 0.f, g.propTray.size(), pv ? "here" : "gone", pv ? int(pv->state) : -1,
                     pv ? pv->p.x : 0.f, pv ? pv->p.z : 0.f, pv ? pv->spirit : -1.f);
            }
            const Game::TrayProp* tp = nullptr;
            for (const Game::TrayProp& t : g.propTray) if (t.kind == Prop::Cucumber) tp = &t;
            if (at(1.4f)) {
                shot = "5_feed";
                check(g.propTray.size() == 1 && tp, "Feed: a cucumber slice alone in the tray", std::to_string(g.propTray.size()) + " in the tray");
            }
            if (L.beatT < 1.5f) { moveHand(g, in, g.dock().transform({0.10f, 0.14f, 0.15f}), 0.15f, 0); break; }
            const vec3 down = g.simToWorld({L.outline.x, g.sim.sandAt(L.outline.x, L.outline.y) + 0.012f, L.outline.y});
            if (gPhase == 0) {   // to the tray
                if (!tp) { moveHand(g, in, gHand, 0.2f, 0); break; }
                moveHand(g, in, tp->p, 0.25f, 0);
                if (near(gHand, tp->p, 0.004f)) { gPhase = 1; gT = 0; }
            } else if (gPhase == 1) {   // take it
                moveHand(g, in, gHand, 0.2f, 1);
                if (gT > 0.3f) gPhase = 2;
            } else if (gPhase == 2) {   // carry it to the outline
                moveHand(g, in, down + vec3(0, 0.05f, 0), 0.20f, 1);
                if (near(gHand, down + vec3(0, 0.05f, 0), 0.003f)) gPhase = 3;
            } else if (gPhase == 3) {
                moveHand(g, in, down, 0.08f, 1);
                if (near(gHand, down, 0.002f)) { gPhase = 4; gT = 0; }
            } else {   // let go, and lift away slowly
                moveHand(g, in, down + vec3(0, 0.10f, 0.08f), 0.08f, 0);
                if (gPhase == 4 && gT > 1.0f) { gPhase = 5; shot = "5b_feed_set"; }
            }
            break;
        }
        case Beat::Home: {
            const Game::TrayProp* tp = nullptr;
            for (const Game::TrayProp& t : g.propTray) if (t.kind == Prop::Umbrella) tp = &t;
            if (at(1.4f)) {
                shot = "6_home";
                check(g.propTray.size() == 1 && tp, "Home: the umbrella alone in the tray", std::to_string(g.propTray.size()) + " in the tray");
            }
            if (L.beatT < 1.5f) { moveHand(g, in, g.dock().transform({0.10f, 0.14f, 0.15f}), 0.15f, 0); break; }
            const vec3 down = g.simToWorld({L.outline.x, g.sim.sandAt(L.outline.x, L.outline.y) + 0.065f, L.outline.y});
            if (gPhase == 0) {
                if (!tp) { moveHand(g, in, gHand, 0.2f, 0); break; }
                moveHand(g, in, tp->p, 0.25f, 0);
                if (near(gHand, tp->p, 0.004f)) { gPhase = 1; gT = 0; }
            } else if (gPhase == 1) {
                moveHand(g, in, gHand, 0.2f, 1);
                if (gT > 0.3f) gPhase = 2;
            } else if (gPhase == 2) {
                moveHand(g, in, down + vec3(0, 0.05f, 0), 0.20f, 1);
                if (near(gHand, down + vec3(0, 0.05f, 0), 0.003f)) gPhase = 3;
            } else if (gPhase == 3) {
                moveHand(g, in, down, 0.08f, 1);
                if (near(gHand, down, 0.002f)) { gPhase = 4; gT = 0; }
            } else {
                moveHand(g, in, down + vec3(0, 0.12f, 0.10f), 0.08f, 0);
            }
            break;
        }
        case Beat::Turn: {
            if (at(0.6f)) { shot = "6b_lantern"; check(L.ghostDraw() > 0.1f, "Turn: the ghost hand shows the rim being turned", num(L.ghostDraw(), "%.2f")); }
            if (at(2.0f)) { shot = "6c_turn"; check(!L.glows.empty(), "Turn: the rim glows"); }
            // A controller's stick pushed right once, at 2.5 s (2026-11-28: the rim's turn arrows are gone).
            if (L.beatT >= 2.5f && L.beatT < 2.5f + 6.f / kHz) {
                HandInput& c = in.hands[1];
                c.valid = c.aimValid = true;
                c.grip = c.aim = {g.tablePose.transform({0.25f, 0.20f, 0.40f}), g.tablePose.q};
                c.stick = {1.f, 0.f};
            }
            break;
        }
        case Beat::Handoff:
            if (at(2.5f)) {
                shot = "7_handoff";
                check(!g.director.cardOpen(Card::Guide) && !g.director.cardOpen(Card::Journal), "Hand-off: nothing opens by itself");
                check(g.toolShown == 0 && !g.basketOpen, "Hand-off: no tool is out on the table (they wait in the basket)", std::to_string(int(g.toolShown)));
                // (2026-11-22) What now, in plain words: it lives here, how to befriend it, and grow more to bring more.
                check(g.director.plaqueOn() && g.director.plaqueId() == "lesson.next" && g.director.plaque().find(tr("species.pottle")) == 0,
                      "Hand-off: the last line says what now (it lives here, how to befriend it, grow more to bring more)",
                      g.director.plaqueOn() ? flat(g.director.plaque()) : "no plaque");
            }
            moveHand(g, in, g.dock().transform({0.25f, 0.16f, 0.25f}), 0.15f, 0);
            break;
        default: break;
    }

    // ---- the first run is over: check it all, then replay from Settings and skip ----
    static int overAt = -1, phase2 = 0;
    if (!gFirstRunOver && L.beat == Beat::Done) {
        gFirstRunOver = true;
        overAt = f;
        const Visitor* v = nullptr;
        for (const Visitor& o : g.visitors.list) if (o.sp == speciesByKey("snail")) v = &o;
        bool all = true;
        for (int b = 0; b < kBeats; ++b) all = all && gFired[b] == 1;
        check(all && gNext == kBeats, "every beat fired once, in order");
        check(gBanners.size() == 4, "four banners in the lesson, each naming Pottle", std::to_string(gBanners.size()));
        check(gStuckCloser && gStuckWords, "the if-stuck steps came at 20 s and 45 s");
        check(v && v->resident && v->spirit < 0.01f, "Pottle has bloomed and lives here");
        check(g.visitors.lanterns >= 1, "the first lantern is lit", std::to_string(g.visitors.lanterns) + " lit");
        check(g.visitors.arrivals == gArrivals0 + 1, "no other Nuvlet came in the lesson (one arrival: Pottle)", std::to_string(g.visitors.arrivals - gArrivals0));
        check(!g.director.lesson && g.world.growRate == 1.f && g.lessonTools == 0 && !g.trayLimited, "after it, the director speaks again, plants grow at the garden's pace and the tools are the basket's again");
        check(g.director.cardOpens - gCardsAtStart == 0, "no card opened in the lesson, not even at its end", std::to_string(g.director.cardOpens - gCardsAtStart) + " openings");
        float total = 0;
        for (int b = 0; b < kBeats; ++b) {
            LOGI("firstten test: %-7s %s (due by %s)", kNames[b], clockText(gDoneAt[b]).c_str(), clockText(kBy[b]).c_str());
            total = gDoneAt[b];
        }
        LOGI("firstten test: the first lantern lit at %s on the section 5 clock (%s of lesson)", clockText(gDoneAt[6]).c_str(), clockText(total - kClock0).c_str());
    }
    if (gFirstRunOver) {
        const int k = f - overAt;
        // The basket, then its SETTINGS tab: PLAY. Then I KNOW THE WAY.
        const MenuButton* settings = nullptr;
        const MenuButton* basket = nullptr;
        for (const MenuButton& b : g.menu) if (b.action == MenuButton::Settings) settings = &b; else if (b.action == MenuButton::Basket) basket = &b;
        if (k >= 2 * kHz && k < 2 * kHz + 12 && basket) poke(in, k - 2 * kHz, g.menuWorld(*basket));
        if (k == 2 * kHz + 50) check(g.basketOpen && settings && settings->shown, "the basket opens and shows its tabs");
        if (k == 2 * kHz + 60) shot = "7b_basket_open";
        if (k >= 3 * kHz && k < 3 * kHz + 12 && settings) poke(in, k - 3 * kHz, g.menuWorld(*settings));
        const Game::SettingRow* row = nullptr;
        for (const Game::SettingRow& r : g.settingsRows) if (r.kind == Game::SettingRow::Lesson) row = &r;
        if (k == 4 * kHz) {
            check(g.settingsOpen && row && !row->choices.empty(), "Settings has the lesson's row");
            if (row) check(std::string(row->choices[0].textKey) == "settings.lesson.play", "and it offers PLAY once the lesson is over");
        }
        if (k == 4 * kHz + 30) shot = "8_settings";
        if (row && k >= 5 * kHz && k < 5 * kHz + 12) poke(in, k - 5 * kHz, g.settingsWorld(row->choices[0].c));
        if (k == 6 * kHz) check(L.beat == Beat::Intro && !g.settingsOpen && g.lessonTools == 0, "PLAY replays it: the intro card again, no tool put out");
        if (L.beat == Beat::Intro && k >= 7 * kHz && k < 7 * kHz + 12) poke(in, k - 7 * kHz, L.introPose * Pose{vec3(L.skipAt.x, L.skipAt.y, 0), quat()});
        if (k == 8 * kHz) {
            check(L.beat == Beat::Done && L.skipped && L.done, "I KNOW THE WAY skips to free play");
            check(g.director.cardOpen(Card::Guide) && g.lessonTools == 0 && !g.director.lesson, "with the guide open (the player chose free play)");
            shot = "9_skipped";
            phase2 = 1;
        }
        if (phase2 && k >= 8 * kHz + 30) {
            LOGI("firstten test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
            std::fflush(stdout);
            std::_Exit(gFailed ? 1 : 0);
        }
    }
    if (f == kFirstTenFrames - 2) {
        check(false, "the lesson did not finish in time", std::string("stopped at the ") + Tutorial::beatName(L.beat) + " beat");
        LOGI("firstten test: FAILED (%d ok, %d failed)", gOk, gFailed);
        std::fflush(stdout);
        std::_Exit(1);
    }
}
