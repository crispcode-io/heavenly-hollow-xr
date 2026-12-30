// "--script mainmenu", "mainmenu_full", "mainmenu_first": the main menu, the garden journal (game/main_menu.h).
//   mainmenu        two gardens kept, the third empty: the journal opens, SETTINGS turns the page and a setting
//                   changes, BACK turns it back, LOAD shows the three gardens, Garden 2 opens and grows on the table.
//   mainmenu_full   all three kept: NEW turns to "which garden starts again", KEEP IT turns back to the start, and
//                   starting Garden 3 again asks first, then clears it and grows a fresh garden.
//   mainmenu_first  nothing kept: the bright card says BEGIN YOUR GARDEN, LOAD is shut, and it begins Garden 1.
// The gardens are small files the script writes into the output folder before the game starts. A controller tip
// presses, the way the other scripts press buttons. Each check logs an ok or FAILED line; stills of each page, and
// one in the middle of a page turn.
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include "core/log.h"
#include "game/game.h"

namespace {
int gOk = 0, gFailed = 0;
std::string gScript;
int gPathSlot = -1;

void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("menu test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
const JLine* line(const Game& g, JLine::Act a, int arg = -1) {
    for (const JLine& l : g.mainMenu.lines)
        if (l.act == a && (arg < 0 || l.arg == arg)) return &l;
    return nullptr;
}
// A controller tip pushed through a line's face over ten frames (the face stands 2 mm off the page).
void pokeLine(Game& g, FrameInput& in, const JLine* l, int k) {
    if (!l) return;
    const Pose at = g.mainMenu.half(l->side) * Pose{vec3(l->c.x, l->c.y, 0.002f), quat()};
    in.hands[1] = HandInput{};
    in.hands[1].valid = in.hands[1].aimValid = true;
    in.hands[1].aim = {at.transform({0, 0, 0.004f - 0.0015f * float(k)}), at.q};
    in.hands[1].grip = in.hands[1].aim;
}
void writeMeta(const std::string& base, int k, int level, int nuvlets, int lanterns, const char* waiting, int daysAgo) {
    if (FILE* f = std::fopen((Game::slotPath(base, k) + ".meta").c_str(), "wb")) {
        std::fprintf(f, "meta 1\nlevel %d\nnuvlets %d\nlanterns %d\nplayed %lld\nwaiting %s\n", level, nuvlets, lanterns,
                     (long long)(std::time(nullptr) - daysAgo * 86400), waiting);
        std::fclose(f);
    }
}
bool there(const std::string& f) {
    if (FILE* x = std::fopen(f.c_str(), "rb")) { std::fclose(x); return true; }
    return false;
}
}  // namespace

extern const int kMenuTestFrames = 760;

// Before the game starts: the kept gardens, and where they are.
void menuTestSetup(const std::string& script, const std::string& outDir, Game& game) {
    gScript = script;
    const std::string base = outDir + "/garden";
    for (int k = 1; k <= Game::kSlots; ++k)
        for (const char* s : {"meta", "size", "kit", "progress", "director", "turn", "lesson", "kuro", "SMALL", "MEDIUM", "LARGE", "HUGE", "GIANT"})
            std::remove((Game::slotPath(base, k) + "." + s).c_str());
    std::remove((base + ".last").c_str());
    for (const char* f : {".bin.size", ".bin.MEDIUM", ".bin.path.size", ".bin.path.progress", ".bin.path.SMALL"}) std::remove((base + f).c_str());
    std::remove((base + ".bin.prefs").c_str());
    if (script == "mainmenu" || script == "mainmenu_full") {
        writeMeta(base, 1, 4, 6, 3, "snail", 0);
        writeMeta(base, 2, 2, 2, 1, "worm", 1);
    }
    if (script == "mainmenu_full") {
        writeMeta(base, 3, 7, 11, 6, "beetle", 5);
        // Garden 3's old Kuro file: the lines he said in it (2026-11-23: a garden started again kept these, so his
        // opening never played in it).
        if (FILE* x = std::fopen((Game::slotPath(base, 3) + ".kuro").c_str(), "wb")) {
            std::fputs("kuro 1\nheard kuro.open.1 kuro.open.2 kuro.open.3 kuro.level.1.more\n", x);
            std::fclose(x);
        }
    }
    if (script == "mainmenu_migrate") {
        // The headset before the journal: the one garden (garden.bin.*) and the gardener's path garden (garden.bin.path.*).
        for (const char* f : {".bin.size", ".bin.MEDIUM", ".bin.path.size", ".bin.path.progress", ".bin.path.SMALL"})
            if (FILE* x = std::fopen((base + f).c_str(), "wb")) { std::fputs("0", x); std::fclose(x); }
        gPathSlot = Game::migrateLegacySave(base);
    }
    game.slotBase = base;
    game.slot = Game::lastSlotOf(base);
    game.savePath = Game::slotPath(base, game.slot);
    game.menuFirst = true;
    LOGI("menu test: %s, gardens in %s", script.c_str(), base.c_str());
}

void menuTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    (void)f;
    if (g.phase == Phase::Menu) {
        // Standing still at the table, a little back from its near edge, looking down at the journal.
        const vec3 eye(0.f, 1.25f, 0.30f);
        yaw = 0;
        pitch = -0.38f;
        dist = 0.45f;
        const vec3 fwd(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
        tgt = eye + fwd * dist;
    } else {
        tgt = g.boxPose.p;
        yaw = 0;
        pitch = -0.62f;
        dist = 0.95f;
    }
}

void menuTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    const MainMenu& m = g.mainMenu;
    in.hands[0] = HandInput{};   // no stray hand near the book unless a step puts one there
    in.hands[1] = HandInput{};
    if (gScript == "mainmenu") {
        if (f == 2) {
            check(g.phase == Phase::Menu, "the game starts in the journal");
            check(m.slots[1].used && m.slots[2].used && !m.slots[3].used, "it knows which gardens are kept (1 and 2, not 3)");
            check(line(g, JLine::Continue) && line(g, JLine::New) && line(g, JLine::Load) && line(g, JLine::Settings),
                  "the right page has CONTINUE, NEW GARDEN, LOAD GARDEN and SETTINGS");
            check(line(g, JLine::Load) && line(g, JLine::Load)->on, "LOAD GARDEN is open (there are gardens to load)");
            check(m.slots[1].level == 4 && m.slots[1].lanterns == 3 && m.slots[1].waiting == "snail", "Garden 1's card reads from its summary",
                  "level " + std::to_string(m.slots[1].level));
        }
        if (f == 60) shot = "main";
        if (f >= 70 && f < 80) pokeLine(g, in, line(g, JLine::Settings), f - 70);
        if (f == 86) { check(m.page == JPage::Settings && m.turning() && !m.turnBack, "SETTINGS turns the page on"); shot = "turning"; }
        if (f == 130) { check(!m.turning(), "the turn settles"); shot = "settings"; }
        if (f >= 140 && f < 150) pokeLine(g, in, line(g, JLine::Choice, int(JSet::Music) * 8 + 1), f - 140);
        if (f == 160) check(g.musicLevel == 1, "MUSIC: SOFT is chosen", std::to_string(g.musicLevel));
        if (f >= 170 && f < 180) pokeLine(g, in, line(g, JLine::Back), f - 170);
        if (f == 186) check(m.page == JPage::Main && m.turnBack, "BACK turns the page back");
        if (f >= 240 && f < 250) pokeLine(g, in, line(g, JLine::Load), f - 240);
        if (f == 300) { check(m.page == JPage::Load && !m.turning(), "LOAD GARDEN shows the three gardens"); shot = "load"; }
        if (f >= 310 && f < 320) pokeLine(g, in, line(g, JLine::Slot, 2), f - 310);
        if (f == 325) check(m.close > 0 && m.pending == JLine::Load && m.pendingSlot == 2, "Garden 2 is chosen: the book closes");
        if (f == 340) shot = "closing";
        if (f == 420) {
            check(g.phase == Phase::Building || g.phase == Phase::Playing, "then the garden grows on the table", std::to_string(int(g.phase)));
            check(g.slot == 2 && g.savePath.size() > 11 && g.savePath.substr(g.savePath.size() - 11) == "garden2.bin", "and it is Garden 2", g.savePath);
        }
        if (f == 600) shot = "garden";
    } else if (gScript == "mainmenu_full") {
        if (f == 2) check(m.slots[1].used && m.slots[2].used && m.slots[3].used, "all three gardens are kept");
        if (f == 60) shot = "main";
        if (f >= 70 && f < 80) pokeLine(g, in, line(g, JLine::New), f - 70);
        if (f == 130) { check(m.page == JPage::NewPick, "NEW GARDEN with every garden in use asks which starts again"); shot = "newpick"; }
        if (f >= 140 && f < 150) pokeLine(g, in, line(g, JLine::Slot, 2), f - 140);
        if (f == 200) { check(m.page == JPage::Replace && m.replaceSlot == 2, "choosing Garden 2 asks once more"); shot = "replace"; }
        if (f >= 210 && f < 220) pokeLine(g, in, line(g, JLine::Keep), f - 210);
        if (f == 270) check(m.page == JPage::Main && g.phase == Phase::Menu, "KEEP IT turns back to the start, nothing cleared");
        if (f >= 280 && f < 290) pokeLine(g, in, line(g, JLine::New), f - 280);
        if (f >= 340 && f < 350) pokeLine(g, in, line(g, JLine::Slot, 3), f - 340);
        if (f >= 400 && f < 410) pokeLine(g, in, line(g, JLine::Replace), f - 400);
        if (f == 415) check(m.close > 0 && m.pending == JLine::New && m.pendingSlot == 3, "START AGAIN on Garden 3: the book closes");
        if (f == 520) {
            check(g.phase == Phase::Building || g.phase == Phase::Playing, "a fresh garden grows on the table");
            check(g.slot == 3 && !there(g.savePath + ".meta"), "it is Garden 3, its old summary gone", g.savePath);
            check(g.progress.level == 1 && !g.gardenWasSaved, "and it starts from the beginning", "level " + std::to_string(g.progress.level));
            bool old = false;
            for (const std::string& h : g.kuro.heard) old |= h == "kuro.open.2" || h == "kuro.open.3" || h == "kuro.level.1.more";
            check(!old, "Kuro has said nothing in it yet: the old garden's lines are forgotten", std::to_string(g.kuro.heard.size()) + " heard");
        }
        if (f == 740) {
            bool said = false;
            for (const std::string& h : g.kuro.heard) said |= h == "kuro.open.1";
            check(said, "and his opening begins in it (NARRATION is on by default)", g.kuro.active() ? g.kuro.key : std::string("quiet"));
        }
        if (f == 600) shot = "garden";
    } else if (gScript == "mainmenu_migrate") {
        if (f == 2) {
            check(m.slots[1].used && m.slots[2].used && !m.slots[3].used, "the garden from before is Garden 1, the path garden Garden 2");
            check(gPathSlot == 2, "the path garden's new home is reported", std::to_string(gPathSlot));
            check(!there(g.slotBase + ".bin.path.size") && there(Game::slotPath(g.slotBase, 2) + ".size"), "its files moved, not copied");
        }
    } else {   // mainmenu_first
        if (f == 2) {
            check(g.phase == Phase::Menu && !m.anySaved(), "the first time, the journal opens with nothing kept");
            check(line(g, JLine::Load) && !line(g, JLine::Load)->on, "LOAD GARDEN is shut");
        }
        if (f == 60) shot = "main";
        if (f >= 70 && f < 80) pokeLine(g, in, line(g, JLine::Continue), f - 70);
        if (f == 160) check((g.phase == Phase::Building || g.phase == Phase::Playing) && g.slot == 1, "BEGIN YOUR GARDEN grows Garden 1 on the table");
        if (f == 600) shot = "garden";
    }
    if (f == kMenuTestFrames - 2) LOGI("menu test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
