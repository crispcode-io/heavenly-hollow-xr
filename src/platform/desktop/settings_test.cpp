// "--script settings": the settings panel. A scripted fingertip pokes SETTINGS on the bench, picks 中文 on the
// Language row, checks that the bench, the journal card and the panel itself relabel in that same frame and that the
// choice is lit and kept, picks English again and checks everything is back, closes the panel with its close button,
// then opens and closes it with SETTINGS. Then the rows that came off the bench (2026-11-17): a plot size rebuilds the
// plot at that size, and MOVE THE TABLE starts placing. Each check logs an ok or FAILED line; stills of the bench and
// of the panel in both languages.
//
// (2026-11-20) First, before all that, the ways into the menu Justin could not find: the MENU button shows while the
// basket is shut, a tap of B opens and folds it, a bare left hand turned palm-up to the eyes shows a MENU button on its
// wrist that the other hand can poke, and the MOVE tab starts placing the table.
//
// Run with SANDBOX_SAVE=<file> to check the choice is saved (<file>.lang) and, on a second run, applied at start-up
// (and that --lang still beats it).
#include <cstdio>
#include <cstring>
#include <string>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"
#include "game/hands.h"
#include <cmath>

namespace {

int gOk = 0, gFailed = 0;
std::string gPrevLang, gStartLang;
bool gSwitchSeen[2] = {false, false};   // the frame the language changed was checked (to Chinese, back to English)

void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("settings test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}

const MenuButton* button(const Game& g, MenuButton::Action a) {
    for (const MenuButton& b : g.menu) if (b.action == a) return &b;
    return nullptr;
}

// A choice on the Language row by its value ("en", "zh-Hans").
const Game::SettingChoice* choice(const Game& g, const char* value) {
    for (const Game::SettingRow& r : g.settingsRows)
        if (r.kind == Game::SettingRow::Language)
            for (const Game::SettingChoice& c : r.choices) if (std::strcmp(c.value, value) == 0) return &c;
    return nullptr;
}

std::string savedFile(const Game& g) {
    if (g.savePath.empty()) return {};
    char buf[32] = {};
    if (FILE* f = std::fopen((g.savePath + ".lang").c_str(), "rb")) {
        if (std::fscanf(f, "%31s", buf) != 1) buf[0] = 0;
        std::fclose(f);
    }
    return buf;
}

// Is what the player reads in `lang` right now? The bench labels, the journal card's heading and the panel's heading
// and row names, compared with the string table.
void checkLabels(const Game& g, const char* lang, const char* when) {
    auto want = [&](const char* key) { const char* s = trIn(lang, key); return std::string(s ? s : "?"); };
    std::string bad;
    auto same = [&](const char* what, const std::string& got, const char* key) {
        if (got != want(key)) bad += std::string(what) + " \"" + got + "\" (want \"" + want(key) + "\") ";
    };
    const MenuButton* guide = button(g, MenuButton::Guide);
    const MenuButton* places = button(g, MenuButton::Places);
    const MenuButton* gear = button(g, MenuButton::Settings);
    same("GUIDE", guide ? guide->label : "", "bench.guide");
    same("PLACES", places ? places->label : "", "bench.places");
    same("SETTINGS", gear ? gear->label : "", "bench.settings");
    same("panel heading", tr("settings.title"), "settings.title");
    same("row name", tr("settings.language"), "settings.language");
    same("row name", tr("settings.handsdig"), "settings.handsdig");
    const std::string head = want("journal.title");
    if (g.journal.compare(0, head.size(), head) != 0) bad += "journal card \"" + g.journal.substr(0, g.journal.find('\n')) + "\" ";
    // And they really changed: the English and Chinese words differ for each of these.
    const char* other = std::strcmp(lang, "en") == 0 ? "zh-Hans" : "en";
    for (const char* k : {"bench.guide", "settings.title", "journal.title"})
        if (trIn(other, k) && want(k) == trIn(other, k)) bad += std::string(k) + " is the same in both languages ";
    char note[200];
    std::snprintf(note, sizeof(note), "%s: GUIDE \"%s\", SETTINGS \"%s\", heading \"%s\", row \"%s\"", when, guide ? guide->label : "-", gear ? gear->label : "-",
                  tr("settings.title"), tr("settings.language"));
    check(bad.empty(), (std::string("labels in ") + lang).c_str(), bad.empty() ? note : bad);
}

// Push a controller tip through the face of a button at `at` (world, face toward +Z) over ten frames, as the menu
// script does.
void poke(FrameInput& in, const Pose& at, int k) {
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at.transform({0, 0, 0.002f - 0.0015f * float(k)}), at.q};
    in.hands[1].grip = in.hands[1].aim;
}

// A bare left hand in front of the face, pinned where the head was when it was first raised (the test camera follows
// the wrist button, so a hand placed from the head each frame would run away from it): palm to the eyes, or to the floor.
vec3 gHandAt, gEyeAt;
bool gHandSet = false;
void bareLeft(FrameInput& in, bool palmUp) {
    if (!gHandSet) {
        vec3 fwd = in.head.q.rotate({0, 0, -1});
        fwd.y = 0;
        fwd = normalize(fwd);
        gEyeAt = in.head.p;
        gHandAt = in.head.p + fwd * 0.30f + vec3(0, -0.20f, 0);
        gHandSet = true;
    }
    quat q;
    if (palmUp) {
        // The back of the hand (+Y) away from the eyes.
        const vec3 v = normalize(gHandAt - gEyeAt);
        const vec3 axis = cross(vec3(0, 1, 0), v);
        const float sn = length(axis);
        q = sn > 1e-4f ? quat::axisAngle(axis / sn, std::acos(clampf(dot(vec3(0, 1, 0), v), -1.f, 1.f))) : quat();
    }
    const float curl[5] = {0.1f, 0.05f, 0.05f, 0.05f, 0.05f};
    HandInput& h = in.hands[0];
    h = HandInput{};
    h.valid = true;
    h.bare = true;
    h.skel = makeHand({gHandAt, q}, false, curl);
    h.grip = gripFromHand(h.skel, false);
}

// The menu's ways in, frames 0 .. kMenuFrames-1; the settings script runs after.
constexpr int kMenuFrames = 800;
vec3 gNotesWas;
int gSeedWas = -1;
Pose gPouchHand;
vec3 gWristSeen;

void menuStep(Game& g, int f, FrameInput& in, std::string& shot) {
    const MenuButton* handle = button(g, MenuButton::Basket);
    const MenuButton* wrist = button(g, MenuButton::Wrist);
    const MenuButton* move = button(g, MenuButton::Move);
    if (f == 0) {
        check(handle && wrist && move, "there is a MENU button, a wrist button and a MOVE tab");
        g.basketOpen = false;
    }
    if (!handle || !wrist || !move) return;
    if (f == 5) {
        check(handle->shown && !g.basketOpen, "the MENU button shows while the basket is shut");
        check(handle->label && std::string(handle->label) == tr("menu.open"), "it says MENU");
        shot = "menu_button";
    }
    // A short tap of B opens the menu; another folds it.
    in.hands[1] = HandInput{};
    if ((f >= 10 && f < 15) || (f >= 30 && f < 35)) in.hands[1].secondary = true;
    if (f == 22) check(g.basketOpen, "a tap of B opens the menu");
    if (f == 42) check(!g.basketOpen, "another tap folds it");
    // A tap of the menu button opens it too.
    if (f >= 44 && f < 48) in.hands[1].menu = true;
    if (f == 52) check(g.basketOpen && g.phase == Phase::Playing, "a tap of the menu button opens it (and does not move the table)");
    if (f == 54) g.openBasket(false);
    // A bare left hand turned palm-up shows the wrist button.
    if (f >= 60 && f < 150) bareLeft(in, true);
    if (f >= 150 && f < 175) bareLeft(in, false);
    if (f == 58) check(!wrist->shown, "no wrist button before a palm is turned up");
    if (f == 95) {
        check(wrist->shown && g.wristHand == 0, "a palm turned up to the eyes shows the wrist button", "hand " + std::to_string(g.wristHand));
        gWristSeen = g.menuWorld(*wrist).p;
        const float d = length(gWristSeen - g.handSkel[0].p[HJ_Wrist]);
        check(d < 0.06f, "it sits by that wrist", std::to_string(int(d * 1000)) + " mm");
    }
    if (f == 100) shot = "wrist_button";
    if (f >= 110 && f < 120) poke(in, g.menuWorld(*wrist), f - 110);
    if (f == 130) check(g.basketOpen, "poking the wrist button with the other hand opens the menu");
    if (f == 172) check(!wrist->shown, "turning the palm down hides it");
    // The MOVE tab, in the open menu, starts placing the table.
    if (f == 180) { g.openBasket(true); }
    if (f == 195) {
        check(move->shown, "the open menu has a MOVE tab");
        shot = "menu_open";
    }
    if (f >= 200 && f < 210) { g.basketIdle = 0; poke(in, g.menuWorld(*move), f - 200); }
    if (f == 220) check(g.phase == Phase::Placing && !g.basketOpen, "MOVE starts placing the table");
    // Put it back where it was for the settings script.
    if (f == 222) { g.phase = Phase::Building; g.buildT = 0; }
    if (f == 415) check(g.phase == Phase::Playing, "the garden is back for the settings script");
    // NOTES: alerts are kept, counted unread, shown new for a moment, listed when opened, read once closed.
    const MenuButton* notesB = button(g, MenuButton::Notes);
    if (f == 420) {
        check(notesB && notesB->shown, "there is a NOTES button");
        g.addNote("HUNGRY: SCOOP SOIL, POUR IT IN THE RING", "mood_hungry");
        g.addNote("TO STAY, POTTLE WANTS SHADE: SET THE UMBRELLA IN THE RING", "home_lantern");
        g.addNote("POTTLE BLOOMED", "ic_info");
    }
    if (!notesB) return;
    if (f == 425) check(g.notesUnread() == 3 && g.noteNewT > 0, "three notes, unread, the newest showing beside the button");
    if (f == 430) shot = "notes_new";
    if (f >= 440 && f < 450) poke(in, g.menuWorld(*notesB), f - 440);
    if (f == 465) check(g.notesOpen && g.notesTaught, "pressing NOTES opens the list");
    if (f == 475) shot = "notes_open";
    if (f >= 490 && f < 500) poke(in, g.menuWorld(*notesB), f - 490);
    if (f == 515) check(!g.notesOpen && g.notesUnread() == 0, "pressing it again closes it, and the notes are read");
    // The seed tag: hold the pouch, its tag names the seed, CHANGE steps to another.
    if (f >= 520 && f < 600) {
        if (f == 520) {
            vec3 fwd = in.head.q.rotate({0, 0, -1});
            fwd.y = 0;
            fwd = normalize(fwd);
            gPouchHand = {in.head.p + fwd * 0.32f + vec3(-0.06f, -0.20f, 0), in.head.q};
            g.tools[Tool::Seeds].heldBy = 0;
        }
        in.hands[0] = HandInput{};
        in.hands[0].valid = in.hands[0].aimValid = true;
        in.hands[0].grip = in.hands[0].aim = gPouchHand;
        in.hands[0].grab = 1.f;
    }
    if (f == 540) {
        check(g.seedTagOn && g.seedTagKind >= 0, "holding the pouch shows its seed tag", g.seedTagKind >= 0 ? tr(seedInfo(g.seedTagKind).name) : "none");
        gSeedWas = g.seedTagKind;
    }
    if (f == 545) shot = "seed_tag";
    if (f >= 550 && f < 560) poke(in, g.seedTagPose * Pose{vec3(Game::tagArrowAt(1).x, Game::tagArrowAt(1).y, 0.002f), quat()}, f - 550);
    if (f == 575) check(g.seedTagKind != gSeedWas && g.tools[Tool::Seeds].species == g.seedTagKind, "the tag's arrow picks another seed",
                        g.seedTagKind >= 0 ? tr(seedInfo(g.seedTagKind).name) : "none");
    if (f == 600) g.tools[Tool::Seeds].heldBy = -1;
    // (2026-11-22) NOTES can be carried and closed; the guide cards close with their own button.
    if (f >= 640 && f < 650) poke(in, g.menuWorld(*notesB), f - 640);
    if (f == 660) check(g.notesOpen, "NOTES opens again");
    if (f >= 665 && f < 702) {
        static vec3 start;
        if (f == 665) { start = g.notesPanelPose().p; gNotesWas = start; }
        in.hands[0] = HandInput{};
        in.hands[0].valid = true;
        in.hands[0].grab = f < 700 ? 1.f : 0.f;
        const float moved = f < 670 ? 0.f : std::min(0.05f, float(f - 670) * 0.0025f);
        in.hands[0].grip = {start + vec3(moved, 0, 0), quat()};
        in.hands[0].aim = in.hands[0].grip;
    }
    if (f == 692) check(g.notesDrag == 0 && std::fabs(g.notesPanelPose().p.x - (gNotesWas.x + 0.05f)) < 0.006f, "a grip on the list carries it",
                        std::to_string(int((g.notesPanelPose().p.x - gNotesWas.x) * 1000)) + " mm");
    if (f == 704) check(g.notesDrag < 0 && g.notesUserSet && std::fabs(g.notesPanelPose().p.x - (gNotesWas.x + 0.05f)) < 0.006f, "let go, it stays where it was put");
    if (const MenuButton* nc = button(g, MenuButton::NotesClose); nc && f >= 712 && f < 722) poke(in, g.menuWorld(*nc), f - 712);
    if (f == 735) check(!g.notesOpen, "its close button closes it");
    if (f == 738) g.director.pressGuide();
    if (f == 760) check(g.cardShow[int(Card::Guide)] > 0.5f && g.cardHalf[int(Card::Guide)].x > 0, "the guide card is open, its size known");
    if (f >= 762 && f < 772) poke(in, g.cardCloseAt(int(Card::Guide)), f - 762);
    if (f == 785) check(!g.director.cardOpen(Card::Guide) && !g.director.cardOpen(Card::Journal), "the card's close button closes the cards");
    if (f == 745) shot = "cards";
    if (f == 700) shot = "notes_carried";
    if (f == kMenuFrames - 5) check(g.phase == Phase::Playing, "still in the garden");
}

}  // namespace

extern const int kSettingsTestFrames = 800 + kMenuFrames;

void settingsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    auto look = [&](vec3 at, float y, float p, float d) { tgt = at; yaw = y; pitch = p; dist = d; };
    if (f < kMenuFrames) {
        if (f >= 60 && f < 150 && g.wristHand >= 0) {
            for (const MenuButton& b : g.menu) if (b.action == MenuButton::Wrist) look(g.menuWorld(b).p, 0, -0.35f, 0.30f);
        } else if (f >= 520 && f < 600 && g.seedTagOn) {
            static vec3 pinned;   // fixed once seen: the tag turns to face the camera, so following it would chase itself
            static bool havePin = false;
            if (!havePin) { pinned = g.seedTagPose.p + vec3(-0.04f, -0.03f, 0); havePin = true; }
            const vec3 fz = g.dock().q.rotate({0, 0, 1});
            look(pinned, std::atan2(fz.x, fz.z), -0.35f, 0.30f);
        } else if (f >= 736) {
            const vec3 fz = g.dock().q.rotate({0, 0, 1});
            look(g.guidePose.p + vec3(0, -0.02f, 0), std::atan2(fz.x, fz.z), -0.35f, 0.55f);
        } else if (f >= 420) {
            const vec3 fz = g.dock().q.rotate({0, 0, 1});   // from where the player stands
            look(g.dock().transform(vec3(g.basketLeft ? 0.16f : -0.16f, 0.12f, 0.04f)), std::atan2(fz.x, fz.z), -0.45f, 0.50f);
        } else if (f >= 180) {
            look(g.basketWorld().transform(vec3(-0.10f, 0.15f, 0.0f)), 0, -0.45f, 0.55f);
        } else {
            look(g.basketWorld().transform(vec3(0, 0.06f, 0)), 0, -0.55f, 0.45f);
        }
        return;
    }
    f -= kMenuFrames;
    if (f >= 436 && f < 450 && !g.propTray.empty()) {
        const vec3 fz = g.dock().q.rotate({0, 0, 1});
        look(g.propShelfPose.p, std::atan2(fz.x, fz.z), -0.50f, 0.42f);
        return;
    }
    const bool panel = (f >= 95 && f < 175) || (f >= 195 && f < 245) || (f >= 300 && f < 330) || (f >= 462 && f < 500);
    if (panel) look(g.settingsPose.p, 0, -0.30f, 0.36f);
    else look(g.dock().transform(vec3(0.015f, 0.06f, 0.05f)), 0, -0.62f, 0.40f);
}

void settingsTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::string& langArg) {
    if (f < kMenuFrames) { menuStep(g, f, in, shot); return; }
    f -= kMenuFrames;
    const MenuButton* gear = button(g, MenuButton::Settings);
    // (2026-11-18) The settings gear is a basket tab: the basket is kept open here so it can be pressed.
    if (g.phase == Phase::Playing) { g.basketOpen = true; g.basketIdle = 0; }
    if (f == 0) {
        gPrevLang = gStartLang = language();
        const std::string saved = savedFile(g);
        LOGI("settings test: start language %s, saved \"%s\", --lang \"%s\"", language().c_str(), saved.c_str(), langArg.c_str());
        if (!langArg.empty()) check(language() == langArg, "--lang beats a saved choice", "saved \"" + saved + "\", running in " + language());
        else if (!saved.empty()) check(language() == saved, "the saved choice was applied at start-up", saved);
        check(gear != nullptr, "the bench has a SETTINGS button");
        check(!g.settingsOpen && g.settingsAppear == 0, "the panel starts closed");
    }
    if (!gear) return;
    // Every frame: when the language changes, everything must have relabelled in that same update.
    if (language() != gPrevLang) {
        const int which = language() == "en" ? 1 : 0;
        if (!gSwitchSeen[which]) {
            gSwitchSeen[which] = true;
            checkLabels(g, language().c_str(), "the frame it switched");
        }
        gPrevLang = language();
    }
    if (f == 30) shot = "bench";
    // Open it with the gear.
    if (f >= 60 && f < 70) poke(in, g.menuWorld(*gear), f - 60);
    if (f == 100) {
        check(g.settingsOpen, "SETTINGS opens the panel");
        check(gear->active, "SETTINGS is lit while the panel is open");
    }
    if (f == 110) shot = "panel_" + language();
    // English to Chinese (a no-op if it started in Chinese: then the labels are checked at f 150 instead).
    if (f == 125) checkLabels(g, language().c_str(), "before");
    if (const Game::SettingChoice* zh = choice(g, "zh-Hans"); zh && f >= 130 && f < 140) poke(in, g.settingsWorld(zh->c), f - 130);
    if (f == 150) {
        check(language() == "zh-Hans", "pressing 中文 switches to Chinese", language());
        const Game::SettingChoice *zh = choice(g, "zh-Hans"), *en = choice(g, "en");
        check(zh && en && zh->on && !en->on, "中文 is lit, English is not");
        checkLabels(g, "zh-Hans", "after pressing 中文");
        if (!g.savePath.empty()) check(savedFile(g) == "zh-Hans", "the choice was saved", g.savePath + ".lang: " + savedFile(g));
    }
    if (f == 165) shot = "panel_zh-Hans";
    if (f == 185) shot = "bench_zh-Hans";   // the camera is on the bench for a moment (see settingsTestCamera)
    // Back to English.
    if (const Game::SettingChoice* en = choice(g, "en"); en && f >= 200 && f < 210) poke(in, g.settingsWorld(en->c), f - 200);
    if (f == 220) {
        check(language() == "en", "pressing English switches back", language());
        const Game::SettingChoice *zh = choice(g, "zh-Hans"), *en = choice(g, "en");
        check(zh && en && en->on && !zh->on, "English is lit, 中文 is not");
        checkLabels(g, "en", "after pressing English");
        if (!g.savePath.empty()) check(savedFile(g) == "en", "the choice was saved", g.savePath + ".lang: " + savedFile(g));
    }
    if (f == 230) shot = "panel_en_again";
    // Close it with its close button.
    if (f >= 250 && f < 260) poke(in, g.settingsWorld(g.settingsCloseAt), f - 250);
    if (f == 275) check(!g.settingsOpen && !gear->active, "the close button closes the panel");
    if (f == 285) check(g.settingsAppear == 0, "and it has faded out");
    // The gear opens it and closes it again.
    if (f >= 290 && f < 300) poke(in, g.menuWorld(*gear), f - 290);
    if (f == 320) check(g.settingsOpen, "the gear opens it again");
    if (f >= 340 && f < 350) poke(in, g.menuWorld(*gear), f - 340);
    if (f == 370) check(!g.settingsOpen, "pressing the gear again closes it");
    // The prop tray and the panel take turns.
    if (f >= 380 && f < 390) poke(in, g.menuWorld(*gear), f - 380);
    // (2026-11-22) PROPS is in the basket's fan now: a hand in the basket raises it, then PROPS.
    if (f >= 396 && f < 410) {
        in.hands[1] = HandInput{};
        in.hands[1].valid = true;
        in.hands[1].grip = in.hands[1].aim = {g.basketWorld().transform({0.f, 0.05f, 0.f}), quat()};
    }
    if (const MenuButton* prop = button(g, MenuButton::PropsFan); prop && f >= 410 && f < 420) poke(in, g.menuWorld(*prop), f - 410);
    if (f == 440) check(g.propTrayT > 0 && !g.settingsOpen, "PROPS (in the basket's fan) closes the panel (they stand in the same place)");
    // (2026-11-27) In the garden PROPS opens the shop: six to a page, with arrows both ways.
    if (f == 444) check(!g.propTray.empty() && (g.shopOpen ? g.propTray.size() <= size_t(Game::kShopPer) : g.propTray.size() <= 3),
                        g.shopOpen ? "the props stand in the shop, six to a page at most" : "the props stand on the shelf, three at most");
    if (f == 446) shot = "props_shelf";
    // The rows that came off the bench: the plot size, and moving the table.
    auto rowOf = [&](Game::SettingRow::Kind kind) -> const Game::SettingRow* {
        for (const Game::SettingRow& r : g.settingsRows) if (r.kind == kind) return &r;
        return nullptr;
    };
    if (f >= 450 && f < 460) poke(in, g.menuWorld(*gear), f - 450);
    if (f == 470) shot = "panel_rows";
    if (const Game::SettingRow* size = rowOf(Game::SettingRow::PlotSize); size && size->choices.size() == 4) {
        if (f == 475) check(g.settingsOpen && g.plot == 0 && size->choices[0].on && !size->choices[2].on, "the plot size row shows the size you are on (SMALL)");
        if (f >= 480 && f < 490) poke(in, g.settingsWorld(size->choices[2].c), f - 480);
        if (f == 500) check(g.plot == 2 && g.phase == Phase::Building && !g.settingsOpen, "pressing LARGE rebuilds the plot at that size and shuts the panel",
                            Game::plotInfo(g.plot).name);
    } else if (f == 475) {
        check(false, "the panel has a plot size row with four sizes");
    }
    if (f >= 720 && f < 730) poke(in, g.menuWorld(*gear), f - 720);
    if (const Game::SettingRow* move = rowOf(Game::SettingRow::MoveTable); move && !move->choices.empty()) {
        if (f == 745) check(g.settingsOpen && g.phase == Phase::Playing, "the panel opens on the rebuilt plot");
        if (f >= 750 && f < 760) poke(in, g.settingsWorld(move->choices[0].c), f - 750);
        if (f == 770) check(g.phase == Phase::Placing && !g.settingsOpen, "MOVE THE TABLE starts placing the table again");
    } else if (f == 745) {
        check(false, "the panel has a MOVE THE TABLE row");
    }
    if (f == kSettingsTestFrames - kMenuFrames - 2) {
        check(gSwitchSeen[0] || gStartLang == "zh-Hans", "the switch to Chinese was checked in the frame it happened");
        check(gSwitchSeen[1], "the switch back to English was checked in the frame it happened");
        LOGI("settings test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
    }
}
