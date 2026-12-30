// Seated and direct interaction with landmarks in the current XR garden.
//
// (2026-11-27, Justin's playtest notes) Nothing floats in front of the player unless they ask for it. The menu opens from
// the palm-up wrist button (or a controller's menu button, or VISIT / MOVE on the tabletop's lantern-post menu), stands
// still where it opened, and closes again. Inside a visit the player walks in any direction by pinching and pushing the
// air (or the left stick), turns with the other hand (or the right stick), is taught both on the first visit, and uses
// the same tool set as the desktop cultivator: choose a tool in the Garden Kit, look at the ground and tap, or hold for
// more. Residents can be petted with a slow open-handed stroke toward them, or from their card.
#pragma once
#include "game/game.h"
#include "game/thumb_gesture.h"
#include "platform/desktop/mac_garden_input.h"   // the pointer tool set (portable; shared with the Mac game)

class GardenWalk {
  public:
    enum Stop { Table, Bed, Shelter, Pond, StopCount };
    enum Button { Map = StopCount, Sow, Water, Clear, Next, Place, Rest, DwellCare, Refit, CloseNote, Kit, Basket, Packets, Props, PreviousItem, NextItem, ChooseItem, Back, MoveGarden, BringHere, ShiftLeft, ShiftRight, Nearer, Farther, Raise, Lower, Done,
                  CloseMenu, Coach, Tools, Pet, Feed, MenuChip, ButtonCount };
    static constexpr float magnification = 8.f;
    void prepareGarden(Game& game);
    FrameInput update(Game& game, const FrameInput& raw, bool focused, const bool* tracked = nullptr);
    void loseFocus();
    void recenter(const Pose& change);
    Pose view(const Pose& tracked) const;
    Pose marker(int id) const;
    float scale() const { return stop == Table ? 1.f : magnification; }
    bool visible(int id) const;
    bool seedAvailable() const { return canPlant && !menuShown(); }
    float progress() const { return clampf(pressedFor / (owner == 2 ? dwellTime : pressTime), 0, 1); }
    bool blink() const { return transition > 0.f; }
    vec3 seedPosition(const Game& game) const;
    const HandSkeleton& shownHand(int h) const { return displayHands[h]; }
    // Something of the menu is up: its first page, the trail map, a Garden Kit page or Move Garden.
    bool menuShown() const { return menuOpen || open || kitPage != KitPage::Closed; }
    // Open the menu where the player is looking now (the wrist button, a controller's menu button, the tabletop's VISIT).
    void openMenu(const Pose& head, bool map = false);
    void closeMenu();

    enum class KitPage { Closed, Contents, Packets, Props, Position, Tools, Materials };
    KitPage kitPage = KitPage::Closed;
    int packet = int(SeedKind::Cucumber), item = 0, placingProp = -1;
    int aimedPlant = -1;
    bool aimedLantern = false, floorAvailable = false;
    std::string kitMessage;
    int aimedButton = -1;
    Species inspecting = kNoSpecies, aimedSpecies = kNoSpecies;
    vec3 aimedAt{};
    bool aimedSoil = false;
    Stop stop = Table;
    bool open = false, ready = false, planted = false, resting = false;
    bool menuOpen = false;           // the menu's first page
    int highlight = -1, seedHand = -1;
    float pressedFor = 0.f;
    vec2 bed{}, shelter{}, pond{};
    static constexpr float pressTime = .30f;   // a fingertip rests on a label this long (2026-11-27: .22 was quick)

    // The wrist button: a hand turned palm-up toward the eyes during a visit shows MENU just off its wrist.
    int chipHand = -1;
    float chipAppear = 0;
    Pose chipPose;
    // The movement coach (taught once; HOW TO MOVE on the menu brings it back). Bits: Game::kWalk*.
    bool coachOn = false;
    float coachT = 0, coachDone = 0;
    bool coachControllers = false;   // it shows the sticks (a controller was used) rather than the pinch
    HandSkeleton coachGhost;         // the ghost hand showing the pinch and push (tracking space)
    float coachGhostA = 0;
    // The tools, as the desktop cultivator uses them: chosen in the Garden Kit, worked where the player looks.
    MacGardenInput pointer;
    bool pointerActive = false;      // working the garden this frame (the cursor ring and the hint show)
    vec3 pointerCursor{};            // world: where the tool works
    std::string pointerHint;         // what a tap or a hold does here, in the headset's words
    bool pointerPouring = false;     // the scoop is tipping its load out (the renderer keeps its lip on the spot)
    int currentTool() const { return pointer.selectedTool; }   // 0 the hand, else Tool::Kind + 1
    // Petting from a distance: a slow, open-handed stroke toward a resident (or PET on its card).
    Species petting = kNoSpecies;
    float petFor = 0;
    // Walking: the push the player is giving now (physical metres per second, for the coach and the tests).
    vec3 walkVelocity{};
    int snapTurns = 0;
    Pose board;                      // where the menu stands (tracking space; its face toward the player)

  private:
    static constexpr float dwellTime = 1.15f;
    struct Selection {
        int button = -1;
        Species species = kNoSpecies;
        vec3 at{};
        bool soil = false, lantern = false;
        int plant = -1;
    };
    bool layout(int id, vec3& offset) const;
    Selection target(const Game& g, const Pose& aim, int button) const;
    void navigate(Game& g, const FrameInput& raw, float dt, const ThumbGesture::Result (&gesture)[2]);
    void moveBy(const Game& g, const Pose& head, vec3 gardenStep);
    void snapTurn(const Game& g, const Pose& head, int dir);
    void updateChip(const FrameInput& raw, float dt);
    void updateCoach(Game& g, const FrameInput& raw, float dt);
    void workGarden(Game& g, FrameInput& out, const FrameInput& raw, const ThumbGesture::Result (&gesture)[2], const bool* busy);
    void petFromAfar(Game& g, FrameInput& out, const FrameInput& raw, float dt);
    void syncTool();
    ThumbGesture thumbs[2];
    Selection latched[2];
    vec3 heading{0, 0, -1};
    quat turn;
    float walkSpeed = 0, trackingFloorY = 0;
    vec3 walkVel{};                  // garden-space velocity, eased
    int currentSlot = -1, currentPlot = -1, currentMess = -1, gazeLatch = -1;
    bool canPlant = false, canWater = false, hasPond = false, hasPottle = false, placing = false;
    bool confirmArmed[2] = {};
    bool basketOnArrival = false, pouchOpen = false;
    bool prevMenuBtn[2] = {}, turnArmed[2] = {true, true}, stickTurnArmed = true;
    float menuIdle = 0, awayFor = 0, chipHeld[2] = {};
    float coachSeen[4] = {};         // seconds spent doing each move (forward, back, sideways, turning)
    bool pointerDown = false, pointerTapQueued = false;
    Pose tapRay[2];                  // where each hand's tap was aimed as its fingertips met
    float petStroke = 0, petFlash = 0;
    vec3 petPalm[2]{};
    bool petPalmOk[2] = {};
    int toolBefore = -1;             // the tool the pointer had when the visit began (restored at the table)
    bool visitTools = false;         // the pointer set has taken over the tools (a visit in the garden)
    bool dwellShown_ = false;        // LOOK TO TEND is on (the care labels stay up at the bed)
    void cycleItem(const Game& game, int step);
    void placeProp(Game& game, vec3 at);
    void survey(const Game& game);
    void selectBed(const Game& game, bool next);
    void refreshCare(const Game& game);
    bool sow(Game& game, vec2 spot);
    void activate(Game& game, int id, FrameInput& out);
    vec3 physicalOrigin, gardenOrigin;
    HandSkeleton hands[2], displayHands[2];
    float transition = 0.f;
    int pending = -1, owner = -1;
    bool neutral[2] = {}, seedNeutral[2] = {};
    float lookedFor = 0.f, greetCooldown = 0.f;
    int attentionSource = -2; // -2 for none, -1 for the viewer, 0 or 1 for an offered hand
    vec3 previousPalm[2];
    bool palmTracked[2] = {};
    bool docked = false;
    void dock(const Pose& head);
    void shiftGarden(Game& game, const Pose& head, int id);
    void land(Game& game, Stop destination, const Pose& head);
    void leaveTools(Game& game);
    void cancel();
    void tend(Game& game, const FrameInput& raw);
};
