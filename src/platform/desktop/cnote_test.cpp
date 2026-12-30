// "--script cnote": notes on a creature (game.h, CreatureNote; docs/ux/2026-11-22_creature_notes). A Pottle lives in the
// garden and stands still. A controller tip lingers by it (its name lights), the trigger held beside it opens its
// page, the page's close button shuts it, a second hold opens it again, SEE ALL NOTES opens NOTES with only its notes,
// NOTES closes and forgets the filter, a quick tap of the trigger opens nothing, and a pinched seed held out beside it
// brings the plaque on feeding from an open hand. Each check logs an ok or FAILED
// line; stills of the name tag, the page and the filtered NOTES.
#include <cmath>
#include <string>
#include "core/log.h"
#include "game/game.h"

namespace {
int gOk = 0, gFailed = 0;
Species gSnail = kNoSpecies;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("cnote test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
const Visitor* pottle(const Game& g) {
    for (const Visitor& v : g.visitors.list) if (v.sp == gSnail && !v.gone) return &v;
    return nullptr;
}
vec3 body(const Game& g, const Visitor& v) { return g.simToWorld(v.p + vec3(0, speciesDef(v.sp).height * v.size * 0.5f, 0)); }
// A controller tip beside it (trigger held or not).
void tipAt(FrameInput& in, vec3 at, bool trigger) {
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at, quat()};
    in.hands[1].grip = in.hands[1].aim;
    in.hands[1].use = trigger ? 1.f : 0.f;
}
// A controller tip pushed through a button's face over ten frames.
void poke(FrameInput& in, const Pose& at, int k) {
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at.transform({0, 0, 0.004f - 0.0015f * float(k)}), at.q};
    in.hands[1].grip = in.hands[1].aim;
}
}  // namespace

extern const int kCNoteTestFrames = 600;

void cnoteTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const vec3 fz = g.dock().q.rotate({0, 0, 1});
    yaw = std::atan2(fz.x, fz.z);
    if (f >= 316 && f < 345 && g.notesOpen) { tgt = g.notesPanelPose().p; pitch = -0.40f; dist = 0.50f; return; }
    if (const Visitor* v = pottle(g)) { tgt = body(g, *v) + vec3(0, 0.03f, 0); pitch = -0.45f; dist = 0.42f; return; }
    tgt = g.boxPose.p; pitch = -0.6f; dist = 0.9f;
}

void cnoteTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    if (f == 0) {
        gSnail = speciesByKey("snail");
        g.visitors.onlyRing = 9;    // nobody else comes
        g.visitors.noLeaving = true;
    }
    if (f == 10) g.visitors.placeResident(gSnail, g.sim, {Game::kW * 0.50f, Game::kD * 0.58f}, 0.3f);
    Visitor* v = nullptr;
    for (Visitor& x : g.visitors.list) if (x.sp == gSnail && !x.gone) v = &x;
    if (v) { v->target = {v->p.x, v->p.z}; v->wait = 5; }   // it stands still for the camera
    in.hands[0] = HandInput{};
    in.hands[1] = HandInput{};
    if (f == 20) check(v != nullptr, "a Pottle lives in the garden");
    if (!v) return;
    const vec3 by = body(g, *v) + vec3(0.025f, 0.005f, 0.015f);
    // Hover: its name lights.
    if (f >= 40 && f < 95) tipAt(in, by, false);
    if (f == 88) { check(g.chover.sp == gSnail && g.chover.appear > 0.5f, "a fingertip lingering beside it lights its name"); shot = "hover"; }
    // Hold the trigger beside it: its page opens.
    if (f >= 100 && f < 180) tipAt(in, by, true);
    if (f == 150) check(g.cnote.sp == gSnail, "holding the trigger beside it opens its page");
    if (f == 176) shot = "page";
    if (f >= 180 && f < 186) tipAt(in, by + vec3(0, 0.10f, 0), false);
    if (f >= 190 && f < 200 && g.cnote.sp != kNoSpecies)
        poke(in, g.cnote.pose * Pose{vec3(Game::cnoteCloseAt().x, Game::cnoteCloseAt().y, 0.002f), quat()}, f - 190);
    if (f == 215) check(g.cnote.sp == kNoSpecies, "its close button shuts it");
    if (f >= 230 && f < 285) tipAt(in, by, true);
    if (f == 280) check(g.cnote.sp == gSnail, "a second hold opens it again");
    if (f >= 286 && f < 289) tipAt(in, by + vec3(0, 0.10f, 0), false);
    if (f >= 290 && f < 300 && g.cnote.sp != kNoSpecies)
        poke(in, g.cnote.pose * Pose{vec3(Game::cnoteMoreAt().x, Game::cnoteMoreAt().y, 0.002f), quat()}, f - 290);
    if (f == 315) check(g.notesOpen && g.notesFilter == gSnail && g.cnote.sp == kNoSpecies, "SEE ALL NOTES opens NOTES with only its notes");
    if (f == 335) shot = "notes_filtered";
    if (const MenuButton* nc = [&]() -> const MenuButton* { for (const MenuButton& b : g.menu) if (b.action == MenuButton::NotesClose) return &b; return nullptr; }();
        nc && f >= 345 && f < 355)
        poke(in, g.menuWorld(*nc), f - 345);
    if (f == 400) check(!g.notesOpen && g.notesFilter == kNoSpecies, "closing NOTES forgets the filter");
    // (2026-11-28, Justin: "if I tap on a creature I should see its status") A quick tap of the trigger at it opens its
    // page; another closes it.
    if (f >= 410 && f < 424) tipAt(in, by, true);
    if (f >= 424 && f < 436) tipAt(in, by, false);
    if (f == 436) check(g.cnote.sp == gSnail, "a quick tap of the trigger at it opens its page");
    if (f >= 440 && f < 454) tipAt(in, by, true);
    if (f >= 454 && f < 466) tipAt(in, by, false);
    if (f == 466) check(g.cnote.sp == kNoSpecies, "and another tap closes it");
    // (2026-11-22) A seed pinched and held out still beside it: it does nothing (they eat only from an open hand), so a
    // plaque says how to feed it from the hand, and holding a seed never opens its page.
    if (f >= 470 && f < 580) {
        tipAt(in, by + vec3(0.02f, -0.004f, 0.f), true);
        if (f == 470) g.pinchSeed[1] = 1;
    }
    if (f == 570) {
        check(g.director.plaqueOn() && g.director.plaqueId() == "hint.feed.palm", "a pinched seed held out beside it: a plaque says it eats from an open hand",
              g.director.plaqueOn() ? g.director.plaqueId() : std::string("no plaque"));
        check(g.cnote.sp == kNoSpecies, "and holding a seed beside it does not open its page");
        shot = "feed_palm";
    }
    if (f == 585) g.pinchSeed[1] = -1;
    if (f == kCNoteTestFrames - 2) LOGI("cnote test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
