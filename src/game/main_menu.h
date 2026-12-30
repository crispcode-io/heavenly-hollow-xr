// The main menu (docs/ux/2026-11-22_main_menu, option B, chosen by Justin 2026-11-22): a hand-bound garden journal
// that floats in the player's room before anything else. The left page holds the logo; the right page CONTINUE (the
// one bright choice), NEW GARDEN, LOAD GARDEN and SETTINGS. A choice that needs a second decision turns the page:
// LOAD shows the three kept gardens, NEW asks which garden to start again when all three are in use (and then asks
// once more before it does), SETTINGS shows the settings. BACK turns the page back. Kuro lies on top of the spine.
//
// The game owns one (Game::mainMenu) and runs it in Phase::Menu (main_menu.cpp); the renderer draws it
// (renderer_menu.cpp). Everything here is laid out in metres on the pages, so the drawing and the presses agree.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"
#include "game/press.h"

// One kept garden. There are Game::kSlots, each a set of files of its own (garden1.bin.*, garden2.bin.*, ...), with
// a small summary beside them (.meta) that the journal reads without loading the garden.
struct SlotInfo {
    bool used = false;
    int level = 0;               // the gardener's level (0: a garden from before the path, with no level)
    int nuvlets = 0, lanterns = 0;
    int64_t played = 0;          // when it was last played, seconds since 1970 (0: not known)
    std::string waiting;         // the species key of whoever waits there ("" none)
};

enum class JPage : uint8_t { Main, Load, NewPick, Replace, Settings };

// Something on a page that can be pressed.
struct JLine {
    enum Act : uint8_t { Continue, New, Load, Settings, Back, Slot, Replace, Keep, Choice };
    Act act = Continue;
    int arg = 0;                 // Slot: which garden (1..3); Choice: row * 8 + choice
    int side = 1;                // 0 the left page, 1 the right
    vec2 c, half;                // on its page: centre and half size in metres (origin at the page's middle, +Y up)
    bool on = true;              // can be pressed (otherwise drawn faint)
    Press press;
    float hover = 0, flash = 0;
};

// The settings on the journal's settings page (rows of choices), in order.
enum class JSet : uint8_t { Language, Music, Sounds, Narration, Hands, Basket, Room, Count };

struct MainMenu {
    // The open book: each half (cover rim, page and half the spine), as drawn from jr_book_l / jr_book_r (728 x 885).
    static constexpr float kHalfW = 0.165f, kHalfH = 0.2006f;
    static constexpr float kLean = 0.16f;                       // radians each half leans in toward the reader
    static constexpr float kPageW = 0.128f, kPageH = 0.166f;   // the writing area of a page (inside the rim and spine)
    static constexpr float kSetTop = 0.075f, kSetStep = 0.0236f;  // SETTINGS: the first setting's line, the step between them
    static constexpr float kTurnTime = 0.62f, kCloseTime = 0.95f, kAppearTime = 0.7f;

    Pose book;                   // world: the middle of the spine; +X right, +Y up the pages, +Z out of them
    bool placed = false;
    bool confirmArmed[2] = {};
    float awayT = 0;             // seconds the player has looked well away (then it comes back in front of them)
    bool recentre = false;       // drifting back in front of them
    float appear = 0;            // 0..1 fading in
    JPage page = JPage::Main, from = JPage::Main;
    float turn = 1;              // 0..1 through a page turn (1: still)
    bool turnBack = false;       // the turn goes back (the leaf moves left to right)
    float close = 0;             // 0..1 the book closing on a choice (0: open)
    int pending = -1;            // what the closed book does: JLine::Act (Continue, Load, New), -1 none
    int pendingSlot = 0;
    int replaceSlot = 1;         // the garden the Replace page asks about
    std::vector<JLine> lines;    // the current page's lines (laid out when the page changes)
    SlotInfo slots[4];           // [1..3]; [0] unused
    int lastSlot = 1;            // the garden CONTINUE opens (the one the game booted into)
    bool anySaved() const { return slots[1].used || slots[2].used || slots[3].used; }
    int firstEmpty() const { for (int k = 1; k <= 3; ++k) if (!slots[k].used) return k; return 0; }

    // Where things are, in the world.
    Pose half(int side) const;   // a half page's middle; +X right along it, +Z out of the page
    Pose leaf(float angle) const;   // a leaf hinged at the spine: angle -kLean lies on the right half, kPi + kLean on the left
    float leafAngle() const;     // where the turning leaf is now
    float closeAngle() const;    // where the closing left half is now (kPi + kLean open .. -kLean shut)
    bool turning() const { return turn < 1.f; }
    bool busy() const { return turning() || close > 0 || appear < 0.6f; }

    // The lines a page has: the same for drawing and pressing (the drawing reads the words from the game).
    static void layout(JPage p, const SlotInfo* slots, bool anySaved, std::vector<JLine>& out);
    static bool goesDeeper(JPage from, JPage to);   // a turn forward (right to left) rather than back
};
