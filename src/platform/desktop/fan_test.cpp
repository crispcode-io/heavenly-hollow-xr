// "--script fan": the basket's rising fan and the lantern post (docs/ux/2026-11-22_basket, option A). MENU and NOTES
// hang on the post at the corner opposite the basket; the basket teaches itself (its glow, the slate, the ghost hand);
// a hand inside the basket raises the fan; gripping a tool in the fan takes it (the fan folds, the take counts, NEW
// goes); PROPS in the fan brings the prop shelf; MENU opens its four tabs beside the post. Each check logs an ok or
// FAILED line; stills of the teaching, the fan, the shelf and the menu.
#include <cmath>
#include <string>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("fan test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
const MenuButton* button(const Game& g, MenuButton::Action a) {
    for (const MenuButton& b : g.menu) if (b.action == a) return &b;
    return nullptr;
}
void handAt(FrameInput& in, int h, vec3 at, float grab) {
    in.hands[h] = HandInput{};
    in.hands[h].valid = in.hands[h].aimValid = true;
    in.hands[h].grip = in.hands[h].aim = {at, quat()};
    in.hands[h].grab = grab;
}
void poke(FrameInput& in, const Pose& at, int k) {
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at.transform({0, 0, 0.004f - 0.0015f * float(k)}), at.q};
    in.hands[1].grip = in.hands[1].aim;
}
}  // namespace

extern const int kFanTestFrames = 520;

void fanTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const vec3 fz = g.dock().q.rotate({0, 0, 1});
    yaw = std::atan2(fz.x, fz.z);
    // From the player's seat: some 55 cm back from the plot's near edge and 35 cm above the table.
    if ((f >= 41 && f <= 46) || (f >= 121 && f <= 126) || (f >= 466 && f <= 471)) {
        tgt = g.dock().transform({0.f, 0.10f, -0.08f});
        pitch = -0.55f;
        dist = 0.68f;
        return;
    }
    if (f >= 430 && f < 486) { tgt = (g.dock() * g.postLocal()).transform({(g.basketLeft ? -1.f : 1.f) * 0.08f, 0.11f, 0.f}); pitch = -0.35f; dist = 0.55f; return; }
    tgt = g.basketWorld().transform({(g.basketLeft ? 1.f : -1.f) * 0.11f, 0.11f, 0.f});
    pitch = -0.30f;
    dist = 0.58f;
}

void fanTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    in.hands[0] = HandInput{};
    in.hands[1] = HandInput{};
    const MenuButton* menuB = button(g, MenuButton::Basket);
    const MenuButton* notesB = button(g, MenuButton::Notes);
    if (f == 10) {
        check(menuB && notesB && length(g.menuWorld(*menuB).p - g.basketWorld().p) > 0.40f, "MENU hangs on the post, far from the basket");
        check(menuB && notesB && length(g.menuWorld(*menuB).p - g.menuWorld(*notesB).p) < 0.07f, "NOTES hangs on the same post, under MENU");
        check(!button(g, MenuButton::Tools) && !button(g, MenuButton::Seeds) && !button(g, MenuButton::AddProp), "MENU no longer has TOOLS, SEEDS or PROPS");
    }
    if (f == 40) {
        check(!g.fanOpen && g.basketTeach == tr("basket.reach") && g.basketGhostA > 0.3f, "until it has been used, the basket says REACH INTO THE BASKET, with a ghost hand",
              g.basketTeach);
        shot = "teach";
    }
    if (f == 45) shot = "seat_teach";
    if (f == 125) shot = "seat_fan";
    if (f == 470) shot = "seat_menu";
    // A hand inside the basket raises the fan.
    const vec3 inside = g.basketWorld().transform({0.f, 0.05f, 0.f});
    if (f >= 50 && f < 130) handAt(in, 1, inside, 0.f);
    if (f == 70) check(g.fanOpen && g.fanCount >= 4 && (g.fanTools & (1 << Tool::Bottle)), "a hand in the basket raises the fan", std::to_string(g.fanCount) + " slots");
    if (f == 120) {
        check(std::fabs(g.tools[Tool::Bottle].size - Game::fanSizeOf(Tool::Bottle)) < 0.05f && g.toolOut(Tool::Bottle), "the tools stand in the fan, each at its fan size");
        check(g.basketTeach.rfind(std::string(tr("basket.take")).substr(0, 4), 0) == 0 || g.basketTeach == tr("basket.takeone"), "and the slate says what to take", g.basketTeach);
        shot = "fan";
    }
    // Grip the spray bottle in the fan: it is taken, the fan folds, the take counts.
    if (f >= 130 && f < 170) handAt(in, 1, g.tools[Tool::Bottle].pose.p, f >= 136 ? 1.f : 0.f);
    if (f == 160) check(g.tools[Tool::Bottle].heldBy == 1 && !g.fanOpen && g.basketTakes == 1 && (g.toolsTaken & (1 << Tool::Bottle)),
                        "gripping a tool in the fan takes it; the fan folds and the take counts");
    if (f >= 170 && f < 176) handAt(in, 1, g.basketWorld().transform({0.f, 0.30f, 0.15f}), 0.f);   // let go of it, away from the basket
    // PROPS in the fan brings the prop shelf.
    if (f >= 250 && f < 300) handAt(in, 0, inside, 0.f);
    const MenuButton* pf = button(g, MenuButton::PropsFan);
    if (f == 290) check(pf && pf->shown, "the fan has PROPS in its last slot");
    if (pf && f >= 300 && f < 310) { handAt(in, 0, inside, 0.f); poke(in, g.menuWorld(*pf), f - 300); }
    if (f == 330) { check(g.propShelfOn && !g.propTray.empty() && !g.fanOpen, "PROPS brings the prop shelf in the fan's place"); shot = "props"; }
    // MENU opens its four tabs beside the post.
    if (menuB && f >= 420 && f < 430) poke(in, g.menuWorld(*menuB), f - 420);
    if (f == 460) {
        int shown = 0;
        for (const MenuButton& b : g.menu)
            if ((b.action == MenuButton::Guide || b.action == MenuButton::Places || b.action == MenuButton::Settings || b.action == MenuButton::Move) && b.shown) ++shown;
        check(g.basketOpen && shown == 4, "MENU opens GUIDE, PLACES, SETTINGS and MOVE beside the post", std::to_string(shown));
        shot = "menu";
    }
    // Early in a garden only a few things are in the basket: they make a small crown over it (a still, no check). The
    // other tools lie hidden in the basket for the moment.
    static float sHome[Game::kTools];
    if (f == 480)
        for (int k = 3; k < Game::kTools; ++k) { sHome[k] = g.tools[k].homeT; if (g.tools[k].heldBy < 0) g.tools[k].homeT = 30.f; }
    if (f >= 480 && f < 512)
        for (int k = 3; k < Game::kTools; ++k) g.tools[k].appear = 0.f;   // (and out of sight)
    if (f >= 484 && f < 512) handAt(in, 0, inside, 0.f);
    if (f == 508) { shot = "small"; LOGI("fan test: a small fan of %d", g.fanCount); }
    if (f == 512)
        for (int k = 3; k < Game::kTools; ++k) g.tools[k].homeT = sHome[k];
    if (f == kFanTestFrames - 2) LOGI("fan test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
