// Platform-independent game logic. The platform (OpenXR on PICO, or the desktop preview) fills a
// FrameInput each frame, calls update() while the sim is idle, then steps the sim asynchronously.
#pragma once
#include <string>
#include "core/audio.h"
#include "core/jobs.h"
#include "core/math.h"
#include "sim/particles.h"
#include "sim/sandsim.h"
#include "sim/terrain.h"
#include "game/world.h"
#include "game/creatures.h"
#include "game/hands.h"
#include "game/hand_filter.h"
#include "game/press.h"
#include "game/visitors.h"
#include "game/ui.h"
#include "game/director.h"
#include "game/tutorial.h"
#include "game/progress.h"
#include "game/main_menu.h"
#include "game/plant_rig.h"

struct HandInput {
    bool valid = false;      // grip pose tracked
    Pose grip;
    bool aimValid = false;
    bool controllerSource = true; // synthetic controller inputs default to present
    Pose aim;
    float grab = 0;          // squeeze / grasp, 0..1
    float use = 0;           // trigger / pinch, 0..1
    bool primary = false;    // A / X
    bool secondary = false;  // B / Y
    bool menu = false;
    vec2 stick;              // thumbstick, -1..1 (x right, y up); zero without a controller
    // A tracked bare hand (no controller in it): the joints, straight from the headset. When
    // this is set the game works out pinch, grasp and the fingertip itself (see hands.h).
    bool bare = false;
    HandSkeleton skel;
};

enum class ScoopAction { FromPose, Carry, Dig, Pour };

enum class GroundMaterial { Sand, Snow, Dirt, Grass, TallGrass, Count };

struct FrameInput {
    double time = 0;
    float dt = 1.f / 72;
    Pose head;
    bool hasTrackedFloor = false;
    float trackingFloorY = 0.f;  // metres, in the same tracking space as head and joints
    Pose eyeAim;
    bool eyeAimValid = false;
    const Pose& selectionAim() const { return eyeAimValid ? eyeAim : head; }
    bool seatedPlacement = false;
    HandInput hands[2];  // 0 = left, 1 = right
    GroundMaterial groundMaterial = GroundMaterial::Dirt;
    ScoopAction scoop = ScoopAction::FromPose; // The desktop pointer explicitly starts a stroke or deposit.
};

struct Haptics {
    float amplitude[2] = {0, 0};
    float seconds[2] = {0, 0};
};

enum class Phase { Placing, Building, Playing, Menu };   // Menu: the garden journal, before anything else (main_menu.h)
// Sandbox: free play. Tide: waves roll in from the far wall; keep them off your castle.
enum class GameMode { Sandbox, Tide };

// A button the player pokes with a controller tip or a fingertip. Since the basket (docs/PLAYER_PATH_PLAN.md, 2026-11-18)
// there is no bench: the BASKET handle at the near-right corner opens a fan of page tabs over it (TOOLS, SEEDS, PROPS,
// GUIDE, PLACES, SETTINGS), shown only while it is open. GUIDE opens the cards, PROPS three props at a time, PLACES the
// board of places, SETTINGS the settings panel. None of them changes the scene by itself: that happens only on the PLACES
// board, after it has asked. The two small round arrows by the rim grips turn the garden a notch.
struct MenuButton {
    enum Action { Guide, AddProp, Places, Settings, TurnLeft, TurnRight, Basket, Tools, Seeds, Move, Wrist, Notes, NotesGuide, PropsMore, NotesClose, PropsFan, Visit } action;
    const char* label;
    Pose local;          // box-local, button face toward the player
    float hover = 0, flash = 0;
    float hold = 0;      // unused now that no bench button changes the scene (the drawing code still reads it)
    Press press;         // how far it is pushed in, and whether it has fired (game/press.h)
    bool active = false; // current choice (drawn lit)
    bool closed = false; // PLACES before Ring I is done: shown shut, and a press only says when it opens
    bool shown = true;   // a basket tab: only while the basket is open
    float r = 0;         // > 0: a round button of this radius (the basket's tabs, the turn arrows)
    // The wrist button (2026-11-20): it rides on a hand, not on the garden. world is set each frame (Game::updateWrist).
    bool onWrist = false;
    Pose world;
};

struct Tool {
    enum Kind { Scoop = 0, Bottle = 1, Bucket = 2, Rake = 3, Seeds = 4, Hoe = 5, Shears = 6, Sack = 7 } kind = Scoop;
    Pose pose;              // world
    Pose restLocal;         // its place on the rack, in the bench's frame (Game::dockLocal)
    float homeT = 0;        // seconds a put-down tool lies where it was left before it goes back to the rack
    int heldBy = -1;
    float holdBlend = 1;    // 0 just grabbed .. 1 settled in the hand
    // Bare hands hold a tool the way it was taken hold of: its pose in the fist's frame at the
    // moment of the grab (with the handle drawn into the fist).
    bool holdAsGrabbed = false;
    vec3 holdAt;            // the point of the tool (in its own space) that sits at the pinch or in the fist
    quat holdRot;           // how the tool was turned in the hand's frame when it was taken
    quat holdRotFrom;       // the scoop swings from this (as it was taken) to holdRot (the trowel hold) as holdBlend rises
    bool holdSwing = false;
    // In a bare hand a tool has some weight (it trails the hand a little, more when loaded) and
    // stops against ground it cannot cut: `blocked` is how deep the hand has pushed it past
    // that, and `lift` is how far it is drawn back out, so it rests on the ground and the hand
    // runs ahead of it.
    Pose follow;
    bool followOk = false;
    float blocked = 0, lift = 0;
    float fallVel = 0;
    float fitT = 9;         // seconds since a bare hand took it (the fit grip settles over the first half second)
    float fitSlow = 0;      // seconds the hand has been nearly still since (the fit is kept once it has come to rest)
    bool fitDone = true;    // the fit grip has settled: the tool is held as it is in the hand
    vec3 fitPrev{};
    float appear = 0;       // 0..1 pop-in scale
    float size = 1;         // 2026-11-19: small (kBasketSize) while it waits in the basket, full size once it is taken
    float highlight = 0;
    vec3 prevSim;           // previous working point in sim space (for push direction)
    bool prevValid = false;
    // Scoop
    float load = 0, loadMoist = 0, pourAccum = 0;
    float loadDirt = 0, loadSnow = 0;   // what the load is made of (sand is the rest)
    // Seed pouch: which seed. Sack: what it pours (0 sand, 1 snow, 2 soil).
    int species = 1;
    float scoopContact = 0, scoopRadius = 0;
    vec3 scoopContactAt{};
    float seedCool = 0;
    bool seedDispensing = false;
    float bedTouchAge = 0;
    vec2 bedTouchStart{};
    float snipCool = 0;     // shears: time to the next snip sound
    // Hoe: what it is carrying, the height it is grading to (steadied), and where its edge was.
    SandSim::Carry carry;
    float gradeY = 0, offGround = 9;
    bool gradeOk = false;
    vec3 edgeA, edgeB, edgeC;
    // Bottle
    float trigger = 0, sprayAccum = 0;
    // Bucket
    float stampCool = 0;
    bool liftLock = false;  // just stamped: the tower is still inside the mould until it's lifted clear
};

// The three hand fixes of 2026-11-17 (docs/GAMEPLAY_LOOP.md section 7). Each can be switched off to
// compare with how it was (debug.sandbox.* on the headset, see main_android.cpp; SANDBOX_ACTS on the desktop).
struct ActTuning {
    // 1. A bare hand holds the scoop like a trowel: whichever way it was picked up, the blade swings to
    // lie across the hand, out between thumb and index finger, trowelDeg from the fingers toward the
    // thumb, the bowl open toward the side of the hand that was up. Off: it stays pointing wherever it
    // pointed when it was taken (on the rack that is straight ahead, along the index finger).
    bool trowel = true;
    float trowelDeg = 62.f;   // (2026-11-22: 40 left the fingertips on the painted scoop's bowl; a fist reads as a trowel at 60-70)
    // The scoop starts to pour when it is tilted this far (degrees), a third of a quarter turn of the
    // wrist, and runs freely 50 degrees later. 0: as before (it starts at 66 degrees and runs freely at 110).
    float pourDeg = 30.f;
    // 2. A bare hand keeps hold of a tool while the middle and ring fingers are curled round it, however
    // it was picked up; the index finger is free for the trigger. It is put down by opening the whole
    // hand. Off: a tool taken by a pinch is dropped the moment finger and thumb part.
    bool freeIndex = true;
    // 3. Buttons sink with the fingertip, fire once at half travel and need the finger back out by
    // 15 mm before they fire again (game/press.h). Off: the old reading at one depth.
    bool sinkButtons = true;
    // 4. (2026-11-27, Justin: tools "don't magnetically fit in the hand in a way that is easy for someone to naturally
    // use ... consider the hand position of someone playing a game, their wrist and where their arms are facing".) The
    // fit grip: whatever way a tool was lying when it was taken, it eases into a working hold read from the hand as it
    // is now, with a little settle: the scoop, rake, hoe and shears out ahead of the hand, the handle diagonal in the palm
    // (out between thumb and index finger), the working end leaning down into the bed; the pouch, bag and bucket upright.
    // It is levelled for however the wrist happens to be turned, so a seated player's relaxed hand holds it ready to
    // work; then it moves with the hand, so tipping the wrist still pours. The rake's and hoe's teeth keep facing the
    // ground. The spray bottle keeps its own fit to the index finger. Off: as taken (and the scoop's trowel hold).
    bool fitGrip = true;
    float fitThumbDeg = 38.f;   // how far the fit grip turns a handle from the fingers toward the thumb
    void allOff() { trowel = false; pourDeg = 0; freeIndex = false; sinkButtons = false; fitGrip = false; }
};

class Game {
    friend class Tutorial;   // the lesson presses its intro card's buttons with the bench's press reader
public:
    // Box geometry (metres).
    // The plot is one of four sizes (see plotInfo). kW and kD are the current one; they change
    // only through setPlot() / resizePlot().
    static inline float kW = 0.72f, kD = 0.44f;
    static constexpr float kWallT = 0.025f, kWallH = 0.10f, kFloorT = 0.012f;
    struct PlotInfo { const char* name; float w, d; };
    static constexpr int kPlots = 5;       // the last one (GIANT) is experimental: not on the SIZE button
    static constexpr int kMenuPlots = 4;
    static const PlotInfo& plotInfo(int i);
    static const char* plotLabel(int i);   // the size's name in the current language
    int plot = 0;
    // Choose the plot size before init() (-1: the size last used with this save, else small).
    void setPlot(int i);
    // Change it while playing: the garden at the old size is saved, the near edge stays put.
    void resizePlot(int i);
    // Slabs with a sea are capped at this plot (large), which holds the frame rate. A huge beach
    // does not: the GPU and texture uploads hold it back, not the simulation. The garden
    // keeps whatever size it had. debug.sandbox.seacap overrides this for timing runs.
    static inline int kMaxSeaPlot = 2;
    int gardenPlot = -1;           // the garden's plot size while a capped slab is showing
    static constexpr float kCell = 0.0025f;
    static constexpr int kTools = 8;
    // The seed pouch and the sack show what they can hold as a row of dots over them; touching a
    // dot with the other hand chooses it.
    struct PickDot { vec3 p; Rgba colour; bool on; };
    std::vector<PickDot> picker;
    int pickerTool = -1;
    // The prop tray: poke PROP and a row of small models of every prop floats over the menu for a
    // while. Take one and you are holding a new prop of that kind. To put a prop away, carry it
    // off the edge of the plot and let go.
    struct TrayProp { Prop::Kind kind; vec3 p; float yaw; float hover = 0; };   // world space; hover: a hand can take it now
    // The seed tag (2026-11-20, Justin: it "was not clear which seed it was and how to switch to the new seed"): beside a
    // held pouch, the seed's picture and name, and a CHANGE button for the other hand (A still steps on with a
    // controller). A kind never chosen yet is marked NEW on the button.
    bool seedTagOn = false;
    Pose seedTagPose;              // world, facing the player
    int seedTagKind = -1;
    bool seedNewWaiting = false;   // an opened kind not yet tried
    Press seedChangePress;
    float seedChangeHover = 0, seedChangeFlash = 0;
    uint32_t seedsTried = 1;       // bit per SeedKind chosen at least once (grass from the start)
    static constexpr vec2 kSeedTag{0.150f, 0.040f};
    static constexpr vec2 kSeedChangeSize{0.058f, 0.024f};   // CHANGE SEED, a labelled button at the tag's right end
    static vec2 seedChangeAt() { return {kSeedTag.x * 0.5f - kSeedChangeSize.x * 0.5f - 0.004f, 0.f}; }
    // (2026-11-27, Justin: "you only move in 1 direction selecting a seed", and how to use the pouch and the ground bag
    // was not clear.) The tag is for both the pouch and the bag: the seed's or the ground's picture and name in the
    // middle, a large arrow at each end to step either way through what is open (a fingertip pokes it, the holding
    // hand's stick or A / X steps it with a controller), and how many there are. Under it, until the player has used
    // the tool well twice, three numbered steps with the one to do now lit, and for a seed what ground it wants.
    int tagTool = -1;              // Tool::Seeds or Tool::Sack while one is held and its tag is up, else -1
    int tagCount = 0, tagIndex = 0;   // how many choices, and which one this is
    int tagStep = 0;               // the step lit in the tips (1..3), 0 none
    bool tagTips = false;          // the tips show under the tag
    Press tagArrowPress[2];
    float tagArrowHover[2] = {0, 0}, tagArrowFlash[2] = {0, 0};
    bool tagStickArmed_ = true;
    int pouchTips = 0, sackTips = 0;   // times each was used well with the tips up (twice and they stop; kept in the .kit file)
    float sackPourFor_ = 0;
    int tagPlantedAt_ = -1;
    static constexpr vec2 kTag{0.170f, 0.046f};
    static constexpr float kTagArrowR = 0.017f;
    static vec2 tagArrowAt(int k) { return {k ? kTag.x * 0.5f + kTagArrowR + 0.004f : -kTag.x * 0.5f - kTagArrowR - 0.004f, 0.f}; }
    static constexpr vec2 kTagTips{0.236f, 0.066f};
    static vec2 tagTipsAt() { return {0.f, -kTag.y * 0.5f - 0.005f - kTagTips.y * 0.5f}; }
    void stepTag(Tool& t, int dir, const int* choice, int n);
    // (2026-11-20) The props stand on a slate shelf, each with its name; MORE shows the next three.
    Pose propShelfPose;            // world: the shelf's middle, facing the player
    static constexpr float kTrayReach = 0.060f;   // how near a pinch or a grip has to be to take a prop off the shelf
    int propPages = 1;
    std::vector<TrayProp> propTray;
    float propTrayT = 0;           // seconds the tray stays up
    // --- The prop shop (2026-11-27, Justin: "when pulling up props, we should have a props shop to select and buy") ---
    // PROPS in the basket's fan (or the Garden Kit) opens it beside the basket: the lantern points to spend, six props a
    // page on tiles of their own with their prices, arrows both ways and a close button. Touch a tile to choose it, then
    // BUY: it is paid for and set down on a free patch near the player, to be moved anywhere for free. A prop can still
    // be taken straight off its tile and set down in the garden (paid for as it lands). What the points cannot buy yet
    // stands dimmed with its price. It stays until closed, or until nobody has come near it for 45 s.
    bool shopOpen = false;
    int shopPick = -1;             // the chosen prop (a Prop::Kind), -1 none
    static constexpr int kShopPer = 6;
    Press shopTilePress[kShopPer], shopArrowPress[2], shopClosePress, shopBuyPress;
    float shopTileHover[kShopPer] = {}, shopArrowHover[2] = {}, shopCloseHover = 0, shopBuyHover = 0, shopBuyFlash = 0;
    std::string shopNote;          // what the last BUY did, or why it could not
    float shopNoteT = 0, shopIdle = 0;
    int shopBought = -1;           // the prop just bought (index into world.props): it glows a moment where it landed
    float shopBoughtT = 0;
    int shopKinds = 0;             // props on sale now (for the page count)
    static constexpr vec2 kShopSize{0.272f, 0.300f};
    static vec2 shopTileAt(int k) { return {(float(k % 3) - 1.f) * 0.084f, k < 3 ? 0.050f : -0.048f}; }
    static vec2 shopArrowAt(int k) { return {k ? 0.106f : -0.106f, -0.118f}; }
    static vec2 shopCloseAt() { return {kShopSize.x * 0.5f - 0.017f, kShopSize.y * 0.5f - 0.017f}; }
    static vec2 shopBuyAt() { return {0.f, -0.118f}; }
    static constexpr vec2 kShopTile{0.074f, 0.088f}, kShopBuy{0.110f, 0.032f};
    Pose shopWorld(vec2 c) const { return propShelfPose * Pose{vec3(c.x, c.y, 0.002f), quat()}; }
    bool buyProp(Prop::Kind kind, std::string* why = nullptr);   // pays and sets it down on a free patch near the player
    void openShop(bool open);
    // --- The settings panel ---
    // The gear on the bench opens it: a slate card standing over the bench, facing you, that moves round with the bench.
    // A heading and a close button, then one row per setting: its name on the left and its choices on the right, the
    // current one lit teal. A row with more than two choices is two lines tall: its name, then its choices under it.
    // Language, the plot size, moving the table and whether bare hands dig; with debugSun, the time skip too. A new
    // setting is a new row in buildSettings() and a case in applySetting() (the panel grows to fit, see
    // settingsLayout()). Pressing SETTINGS again also closes it.
    struct SettingChoice {
        const char* value;          // what choosing it sets (for Language: the language code)
        const char* textKey;        // its words: tr(textKey), or in textLang when that is set (a language's own name)
        const char* textLang = nullptr;
        vec2 c;                     // centre on the panel (metres, panel frame: +X right, +Y up, +Z toward you)
        bool on = false;
        float hover = 0, flash = 0;
        Press press;
    };
    struct SettingRow {
        enum Kind { Language, PlotSize, MoveTable, HandsDig, Lesson, DebugSun, BasketSide, Room, Narration } kind;
        const char* labelKey;       // the setting's name
        float y = 0;                // the centre line of its name on the panel
        std::vector<SettingChoice> choices;
        bool tall = false;          // its choices stand on a second line under its name
        float chipW = 0;            // the width its choices are drawn at
    };
    bool settingsOpen = false;
    float settingsAppear = 0;      // 0..1: it fades in and out
    Pose settingsPose;             // world: the panel's centre
    vec2 settingsSize;             // metres
    vec2 settingsCloseAt;          // the close button's centre on the panel
    float settingsCloseHover = 0, settingsCloseFlash = 0;
    Press settingsClosePress;
    std::vector<SettingRow> settingsRows;
    void openSettings(bool open);
    Pose settingsWorld(vec2 c) const { return settingsPose * Pose{vec3(c.x, c.y, 0), quat()}; }
    // The free time skip (the old SUN button) is a debug setting: with this on (debug.sandbox.sun 1, or --sun on the
    // desktop) the panel has one more row for it. skipTime() is the skip itself: on to the next of dawn, day,
    // afternoon, dusk and night.
    bool debugSun = false;
    void skipTime();
    void moveTable();             // the table (sand and all) follows a hand until it is set down again

    // --- The PLACES board ---
    // PLACES on the bench opens it, where the settings panel stands: the five places, the current one lit, and the
    // line that says the garden is kept. Choosing another place asks once (GO / STAY) before the plot is rebuilt.
    // On the Beach and the Island it also has TIDE. Until Ring I has been finished once (five lanterns) the bench
    // button is shown shut and the board does not open; away from the garden it always opens, so there is a way home.
    // debugPlaces (debug.sandbox.places 1, --places on the desktop) opens it regardless.
    struct PlaceChip {
        enum Kind { Place, Tide, Go, Stay } kind;
        Layout layout;              // Place: where it leads
        const char* textKey;
        vec2 c;                     // centre on the board (panel frame, as the settings panel)
        bool on = false;            // the place you are at; the tide running
        bool shown = true;          // TIDE only by the sea; GO and STAY only while it is asking
        float hover = 0, flash = 0;
        Press press;                // how far it is pushed in (game/press.h)
    };
    bool placesOpen = false;
    float placesAppear = 0;
    Pose placesPose;
    vec2 placesSize;
    vec2 placesCloseAt;
    float placesCloseHover = 0, placesCloseFlash = 0;
    Press placesClosePress;
    std::vector<PlaceChip> placeChips;
    int placesAsk = -1;           // the chip whose choice is waiting for GO or STAY (-1: not asking)
    std::string placesQuestion;   // what it is asking, in words
    float placesKeptY = 0, placesAskY = 0;   // where the "kept" line and the question are written
    bool debugPlaces = false;
    void openPlaces(bool open);
    bool placesAvailable() const {
        if (debugPlaces || layout != Layout::Garden) return true;
        return levelsOn ? progress.feature(Feature::PlacesBeach) : director.placesUnlocked;
    }
    Pose placesWorld(vec2 c) const { return placesPose * Pose{vec3(c.x, c.y, 0), quat()}; }
    // The language the player chose: switches the text at once and keeps the choice beside the garden save
    // (savePath + ".lang"), where the platform finds it at start-up (savedLanguage) and prefers it to the system's.
    void chooseLanguage(const std::string& lang);
    static std::string savedLanguage(const std::string& savePath);   // "" if none was saved

    void init(JobPool* pool, bool havePlacement, const Pose& savedBox, GameMode mode = GameMode::Sandbox,
              Layout layout = Layout::Beach, uint32_t seed = 7);
    // Regenerates the layout (sand, rocks, plants, props) in place.
    void rebuildLayout(uint32_t seed);
    // Switches layout / mode and replays the build animation.
    void switchLayout(Layout l, GameMode m);
    std::vector<MenuButton> menu;
    // --- The basket (docs/PLAYER_PATH_PLAN.md step 5) ---
    // At the near-right corner of where the player stands (the left for left-handers), in the dock's frame. Poke its
    // handle: the page tabs fan out over it and the open page's things stand in it (three at most). It folds on a pickup,
    // a second poke or six quiet seconds. Out of the lesson, a tool shows only while it is held, lying where it was put
    // down, standing in the open basket's TOOLS page, or for 30 s after it was last used (the recent column).
    enum class Page { Tools, Seeds, Props };
    bool basketOpen = false;
    float basketAppear = 0;        // 0..1: the tabs fanning out
    float basketIdle = 0;          // seconds since a hand was near it while open
    Page basketPage = Page::Tools;
    int toolPage = 0, propPage = 0;   // which three of the tools / props the page shows
    bool basketLeft = false;       // left-handed: it stands at the left corner
    float toolRecent[kTools] = {}; // seconds a tool stays out after it was last held
    float toolNew[kTools] = {-1, -1, -1, -1, -1, -1, -1, -1};   // seconds since a level opened it (-1: not new): it stands in the basket and glows
    float toolUsedAt[kTools] = {}; // game time it was last held (the newest stand nearest)
    uint8_t lessonTools = 0;       // what the First Lantern puts out (a bit per tool) while it runs
    // --- Pictures instead of lists (docs/PLAYER_PATH_PLAN.md steps 3 and 5; game_kit.cpp) ---
    // A small Nuvlet model drawn anywhere, at rest: the guide's face, a wish card's, an arrival seal's. Filled each frame.
    struct Figure {
        Species sp;
        Pose pose;   // world, feet at pose.p, facing +Z
        float height;
        bool levelCard = false;
    };
    std::vector<Figure> figures;
    // Film and review (desktop, film.cpp SANDBOX_FILMSET): world models stood on the ground for a close look.
    // script > 0: a plant split into parts (plant_rig.h), living through that script (film.cpp filmLife) from time t0.
    // from, to: the seconds on that clock between which it is there at all (vis: its size then, popping in and out).
    struct FilmModel { int model; float x, z, yaw, h; float cy = 0, r = 0.05f; int script = 0; float t0 = 0, from = -1, to = 1e9f, vis = 1; PlantLife life; };   // x, z: sim space; h: metres tall; centre height and radius
    std::vector<FilmModel> filmModels;
    // The guide card: one Nuvlet (the nearest to ready, Visitors::guideKinds), its face and the pictures of what it
    // wants, ticked as the garden meets them; two arrows page through the three. GUIDE again shows the whole list.
    static constexpr float kGuideW = 0.150f, kGuideH = 0.175f;
    int guidePick = 0;
    Press guideArrowPress[2];
    float guideArrowHover[2] = {0, 0}, guideArrowFlash[2] = {0, 0};
    bool guideCardOn() const { return director.cardOpen(Card::Guide) && !visitors.guideFull && !visitors.guideKinds.empty(); }
    int guideKind() const { return visitors.guideKinds.empty() ? -1 : visitors.guideKinds[size_t(guidePick) % visitors.guideKinds.size()]; }
    // Card layout, in the card's frame (metres; +X right, +Y up, +Z toward the player). Shared by the wish card.
    static vec2 cardFace() { return {-0.036f, 0.006f}; }
    static vec2 cardArrow(int k) { return {k ? 0.058f : -0.058f, -0.074f}; }
    // A wish card: pinch the guide card's face to pull one out; carry it and let go to pin it (it stays with the table,
    // not the garden). One at a time. It folds to just the face while the head is low over the bed.
    struct WishCard { int sp = -1; Pose local; int hand = -1; float appear = 0, compact = 0, bright = 0; };
    WishCard wish;
    Pose wishPose() const { return tablePose * wish.local; }
    static constexpr float kWishScale = 0.72f;
    // Arrival seals: where a wisp comes in, a round seal with its face and what drew it rises over the spot, with a
    // trail of light to the wisp. Gone 4 s after it has been looked at (12 s at most).
    struct Seal { Species sp; vec3 at; float t = 0, seenFor = 0, alpha = 0; };   // at: sim space
    std::vector<Seal> seals;
    // The want bubble: lean in and look at a Nuvlet for a second, and pictures of what it wants rise over it.
    int bubbleVisitor = -1;        // index into visitors.list
    float bubbleLook = 0, bubbleShow = 0;
    void updateKit(const FrameInput& in, float dt);   // the guide card, the wish card, the seals, the bubble
    // --- The gardener's path (docs/LEVELS.md; progress.h) ---
    // Experience and gardener levels, and what each level opens. With levelsOn (the game; the desktop's "levels" script)
    // the basket, the seeds, the props, turning, lifting, PLACES and which Nuvlets may come all follow the level. Off
    // (the other desktop scripts, which test other things) everything is open, as before.
    Progress progress;
    bool pointerGardenTools = false; // Mac tool-belt gestures and unlocks. XR uses the physical blades.
    bool levelsOn = false;          // the gardener's path; the platforms switch it on for real play (tests leave it off)
    bool overgrown = false;        // this garden began overgrown (a new garden on the gardener's path)
    int cardLevelUps_ = 0;         // level-ups the card has been shown for
    bool levelsWanted_ = false, levelsWantedSet_ = false, progressPeeked_ = false;
    bool growPending_ = false;     // a growth due (it waits for free hands and no Nuvlet on a hand)
    int levelSeen_ = -1;           // the level as of the last progress update
    vec2 soilPourAt{-1, -1};       // where a scoop last poured soil (sim x, z), and when (game time)
    float soilPourT = -1e9f;
    static vec2 feedSpot(const Visitor& v);   // where a hungry guest's meal goes: beside it, on the player's side
    std::string feedLabel(const Visitor& v) const;   // what to do for it, or "" when it is not waiting for food
    std::string homeLabel(const Visitor& v) const;   // a fed guest whose home is not there yet: what it wants, else ""
    static vec2 homeSpot(const Visitor& v) { return {v.p.x - 0.034f, v.p.z + 0.026f}; }
    float cardT_ = -1;             // seconds the level-up card has been up (-1: none due)
    // A piece of mess let go off the plot: it shrinks away in a puff of soil and brass motes (sim space).
    struct Poof { vec3 at; float t; int model; float yaw, scale, grey; };
    std::vector<Poof> poofs;
    std::string traceLabel(Species s) const;   // the words under a waiting wisp's ring ("water this patch")
    bool traceLocked(Species s) const;         // what its ring asks for is not open yet
    std::string waitLabel(Species s) const;    // its want is met but it comes only at its time (night, dusk, rain): "WAITS FOR NIGHT"
    int traceShown() const;   // the one waiting wisp whose trace and sign show now (docs/LEVELS.md 3.1), or -1
    bool signsQuiet(bool showLevelCard = true) const;  // task signs wait behind a held piece of mess or a spatial level-up card
    std::string friendLabel(const Visitor& v) const;   // from level 5: the first resident not yet a friend, how to befriend it
    static std::string unlockName(const Unlock& u);
    // The garden grows to a bigger plot (docs/LEVELS.md section 7): everything on it is kept, the player's edge stays
    // where it is, and the new strip beyond comes in overgrown, with mess of its own. growT: seconds since (the ripple).
    void growGarden(int toPlot);
    float growT = -1;
    float seepClock_ = 0;
    float aliveClock_ = 0;
    float stoneIdle_ = 0;
    bool messTouched_ = false;
    float bottleIdle_ = 0;
    bool bottleUsed_ = false;
    vec2 giftAt_{0, 0};
    float giftT_ = -1;
    vec2 basinAt{-1, -1};   // the shallow basin uncovered at level 8 (the pond to dig at 9)
    bool pondSeen_ = false;
    vec4 grownFrom{0, 0, 0, 0};   // the old plot's rectangle in the new sim space (x0, z0, x1, z1): the new strip is outside it
    bool opened(Unlock::Type t, int id) const;       // open at this level (always, with levelsOn off)
    void updateProgress(float dt);
    void payDecorating(float dt);   // the XP for a new surface, water held, a new kind of prop and the first props (game_kit.cpp)
    void updateLevelCard(const FrameInput& in, float dt);
    // The level-up card (docs/LEVELS.md section 2.3): over the basket, what this level opened (up to four pictures) and,
    // smaller, what the next one opens. Shown for a few seconds after a level-up, once the hands are free.
    struct CardPic { Unlock u; vec2 c; float size; };
    std::vector<CardPic> levelPics, nextPics;
    Pose levelCardPose;
    float levelCardShow = 0;       // 0..1
    // The level dial (2026-11-27, Justin; small, 2026-11-28: the first plaque sat over the residents' lanterns and was
    // "much too big"): a little round dial beside NOTES on the lantern post, the garden's level in it and a ring of lights
    // filling toward the next. Looked at for a moment, a card over it gives the coins, the XP to go and each way to earn
    // more (new Nuvlets, residents, surfaces, water, props) with what it pays.
    static constexpr float kLevelDialR = 0.016f;
    static constexpr float kTabTop = 0.230f;   // MENU's first row of tabs over the table (above the plot's wall: the post is at its corner)
    static constexpr vec2 kLevelCard{0.172f, 0.086f};
    Pose levelDialLocal() const;
    Pose levelDialWorld() const { return dock() * levelDialLocal(); }
    Pose levelCardWorld() const;
    float levelDialLook = 0;       // 0..1: the card over the dial (opens while the dial is looked at)
    // Pinch a near corner of the garden and drag (2026-11-28, Justin: "rather than go in the menu and click move"): a
    // small brass knob at each of the two near corners; the table comes with the hand, and is kept where it is let go.
    int cornerDrag = -1;           // the hand dragging a corner (-1: none)
    int cornerDrag2 = -1;          // a second hand on the other corner (-1: none): the table follows both
    int cornerSide = 0;            // which: -1 left, +1 right
    float cornerHover[2] = {0, 0}; // 0..1, left and right: a free hand near that knob
    Pose cornerWorld(int side) const;
    float levelDialDwell_ = 0;
    float fanAway_ = 0, basketAway_ = 0, fanOpenFor_ = 0, grassClock_ = 0;
    bool fanInsidePrev_ = false;
    quat faceHeadLocal(vec3 atLocal) const;   // a turn about the vertical (dock frame) from there toward the eyes
    quat fanFaceLocal() const;                // the basket's fan, square to the player   // seconds the eyes have been off the basket's fan, and off MENU's tabs
    void buildMenu();              // the buttons on the post, the basket and the rim, where the layout has them now
    static const char* unlockPicture(const Unlock& u);   // its UI picture (a Nuvlet kind has none: its figure stands there)
    std::vector<Species> missed;   // kinds that came in while the player looked elsewhere: the guide opens on them
    // Kept beside the garden (savePath + ".kit"): the pinned wish card, the basket's side, whether Lantern Night has been.
    void saveKit() const;
    void loadKit();
    // --- Lantern Night (docs/GAMEPLAY_LOOP.md section 4; docs/PLAYER_PATH_PLAN.md step 7) ---
    // At the first dusk with 60 lanterns lit, a resident from each of the five rings in the Hollow (resting ones count)
    // and one legend settled, every lantern rises over the plot and the residents' lights gather; then the credits.
    // It happens once; the garden plays on after it.
    bool lanternNightDone = false;
    float finaleT = -1;            // seconds into it (-1: not happening)
    bool lanternNightReady(std::string* why = nullptr) const;
    void startLanternNight(const char* why);
    void updateFinale(float dt);
    Pose basketLocal() const;      // in the dock's frame
    Pose basketWorld() const { return dock() * basketLocal(); }
    void openBasket(bool open);
    static constexpr float kBasketSize = 0.48f;   // tools in the basket, as a share of their size in the hand (2026-11-20: 0.32 was too small to take)
    bool toolsFullSize = false;    // tests of how a tool sits in the hand: it waits in the basket at full size
    static constexpr float kButtonW = 0.062f, kButtonH = 0.030f;
    static constexpr float kTurnButtonW = 0.031f;   // the two turn arrows share one button's slot
    // The round settings gear stands in a narrow column of its own at the board's right end (the board is drawn that
    // much wider), level with the middle row.
    static constexpr float kSideColumnW = 0.037f;
    // The bench: the menu, the tool rack, the prop tray and the journal card sit along whichever
    // edge of the plot you are standing at, centred on you, and move round with you. Nothing is
    // further than a forearm from where you are. dockLocal is in the table's frame (tablePose, which
    // does not turn with the garden): origin just past the plot's outline in front of you, +X to
    // your right, +Z out toward you.
    Pose dockLocal;
    bool dockPinned = false;   // tests: the bench stays where it is while a script's camera films it
    Pose dock() const { return tablePose * dockLocal; }
    // The Lantern House stands at the right end of the bench, past the tools (world space); its twelve sleeping places are on three
    // shelves, four to a shelf, numbered from the top left (lanternHouseSlot), and its door is the middle of the front.
    Pose lanternHousePose() const { return dock() * Pose{vec3(0.64f, 0.0f, 0.02f), quat::axisAngle({0, 1, 0}, -0.45f)}; }
    vec3 lanternHouseSlot(int k) const;
    vec3 lanternHouseDoor() const;
    const HandSense& handSensed(int h) const { return handSense_[h]; }   // tests: where the animals feel each hand
    Pose menuWorld(const MenuButton& b) const { return b.onWrist ? b.world : dock() * b.local; }
    Pose toolHome(const Tool& t) const { return dock() * t.restLocal; }
    void update(const FrameInput& in, Haptics& out);   // sim must be idle
    void stepSim(float dt) { if (phase == Phase::Playing) sim.step(dt); }
    // The tracking origin moved (recenter): keep the sandbox on the same physical table.
    // newFromOld maps old-space coordinates into the new space.
    void applySpaceChange(const Pose& newFromOld) {
        setTable(newFromOld * tablePose);
        for (Tool& t : tools) t.pose = newFromOld * t.pose;
        placementSaved = true;
    }

    // --- Turning the garden (a lazy Susan on the table) ---
    // tablePose is where the plot was set down (box centre on its floor, yaw only); the garden turns
    // on it about the plot centre by `turn`: boxPose = tablePose * yaw(turn). The bench, the hint
    // and the sun belong to the table and stay put; the sand and everything on it turns. The
    // platform saves tablePose (placementSaved) and the game keeps `turn` beside the garden save.
    static constexpr float kNotch = kPi / 4;   // it settles every 45 degrees
    Pose tablePose;
    float turn = 0, turnVel = 0;     // radians, radians per second
    int rimGrip = -1;                // the hand holding the rim and turning it (-1: none)
    vec3 rimGripAt;                  // sim space: the point of the rim that hand holds
    float rimGlow = 0;               // 0..1: the rim's faint light while it is held
    void turnBy(int notches);        // the stick and the bench arrows: whole 45-degree steps
    void setTable(const Pose& p);    // sets tablePose (and so boxPose)
    // Half the size of the turned plot along the table's X and Z (its outline's bounding box).
    float turnedHalfX() const;
    float turnedHalfZ() const;
    float rimTop() const;            // height of the rim above the sand floor (the wall, or the stones round a slab)
    int turnTicks = 0, turnSnaps = 0, rimGrips = 0;   // counters, for tests and the log
    // Raise and tilt (2026-11-18, docs/PLAYER_PATH_PLAN.md step 4): with both hands on the rim, lifting raises the garden
    // up to 12 cm and tips its far side up toward the player by up to 15 degrees; let go and it eases back in 0.6 s.
    static constexpr float kMaxLift = 0.12f, kMaxTilt = 0.26f;
    int rimGrip2 = -1;               // the second hand on the rim (-1: none)
    float lift = 0, tilt = 0;        // metres, radians (about the dock's left-right axis)
    float liftFrom_ = 0;             // the hands' mean height when both took hold
    bool liftPrev_[2] = {false, false};   // the second hand's grab last frame
    int lifts = 0;                   // times the garden was raised (tests)
    int boops = 0;                   // fingertip touches a Nuvlet answered (game_kit.cpp; tests)
    void applyBox();                 // boxPose from tablePose, turn, lift and tilt

    // Box frames: boxPose is the box centre on its floor (sand y=0), yaw only.
    Pose simFrame() const { return boxPose * Pose{vec3(-kW * 0.5f, 0, -kD * 0.5f), quat()}; }
    vec3 worldToSim(const vec3& p) const { return simFrame().inverseTransform(p); }
    vec3 simToWorld(const vec3& p) const { return simFrame().transform(p); }
    quat worldToSimRot(const quat& q) const { return boxPose.q.conj() * q; }

    SandSim sim;
    World world;
    Creatures creatures;
    Visitors visitors;             // the other animals: they come when the garden offers what they want
    // Each kind's skinned model and clips (assets/creatures/<file>.nuv), indexed by species; ok() when it loaded.
    // Read the first time a kind is needed (creatureAsset), not at start: 92 kinds would be about 150 MB. The vector
    // is sized once, so the pointers into it stay valid for the renderer and the clip caches.
    mutable std::vector<CreatureAsset> speciesAssets;
    mutable std::vector<uint8_t> speciesTried_;
    std::vector<AnimState> critterAnim;   // the Scuttlebugs' clips when the crab's model is loaded (not saved)
    const CreatureAsset* creatureAsset(Species s) const;
    // The world kit's models (trees, stones, leaf pile, nest box, perch, moonflower, trinkets), indexed by WorldModel;
    // all read at start (about 9 MB). ok() when it loaded.
    std::vector<CreatureAsset> worldAssets;
    // --- Mood (Moonmist: rainy days and haunted nights) ---
    // The weather drifts between clear, overcast, drizzle and rain. Rain falls as real droplets that dampen the
    // ground; the sky, the dimness of the room and the sound follow it.
    struct Weather { int kind = 1; float overcast = 0.55f, rain = 0, changeIn = 45; };   // kind: 0 clear, 1 overcast, 2 drizzle, 3 rain
    Weather weather;
    int weatherForce = -1;          // >= 0: hold this kind (tests, debug.sandbox.weather)
    float nightAmount() const;      // 0 day .. 1 night
    // --- Branded UI (game/ui.h) ---
    UiAtlas uiAtlas;
    // Everything the game says to the player goes through the director (game/director.h): banners, the plaque and
    // whether a card is open. Systems report events to it; nothing else shows a message.
    Director director;
    // The First Lantern, the guided first ten minutes (game/tutorial.h). It starts by itself in a new garden; firstTen
    // (debug.sandbox.firstten 1, --firstten on the desktop) starts it whatever is saved; Settings replays it.
    Tutorial lesson;
    bool firstTen = false;
    bool gardenWasSaved = false;   // a saved garden was read at start (the lesson does not start by itself in one)
    // What the lesson lets out: the tools on the bench (a bit per tool; a tool not shown is not drawn and cannot be
    // taken) and, while trayLimited, only the props in trayOnly in the prop tray.
    uint8_t toolShown = 0xff;
    bool toolOut(int k) const { return (toolShown >> k) & 1; }
    bool trayLimited = false;
    std::vector<Prop::Kind> trayOnly;
    float cardShow[2] = {0, 0};     // 0..1: how far the guide and the journal have faded in (Card order)
    float titleAlpha = 1;           // the logo: shown while the table is being placed, fading as the garden builds
    Pose titlePose;
    bool titlePoseOk = false;
    Pose guidePose;                // the card that says who will come and what each one wants
    int handSeed[2] = {-1, -1};    // a seed resting on each open hand (-1 none): an offer to a creature
    std::string journal;           // the newest ring's kinds (met by name, unmet as a mark), then what is in the garden
    Pose journalPose;
    Terrain terrain;
    Layout layout = Layout::Beach;
    bool slab = false;             // diorama slab (coastal layouts) vs wooden sandbox
    float timeOfDay = 10.5f;       // hours; drives the sun, sky and night glow
    float daySpeed = 24.f / 720.f; // hours per second: a day lasts 12 minutes (nights pass faster); 0 = fixed
    Particles particles;
    ParticleBounds bounds;
    Phase phase = Phase::Placing;
    Pose boxPose;
    bool boxPlacedOnce = false;
    float buildT = 0;           // seconds into the build animation
    float wallRise = 0;         // 0..1
    float resetT = -1;          // >=0 while smoothing the sand
    Tool tools[kTools];
    static int propPrice(int kind);
    // Confirm a shop preview at a validated site. Roll the wallet and prop back together on save failure.
    bool purchaseProp(Prop::Kind kind, vec3 site);
    bool stocksProp(int kind) const;
    bool shopPending[2]{};
    bool pointerCarryingProp = false;
    int heldProp[2] = {-1, -1};    // index into world.props, per hand
    bool holding(int hand) const {
        for (const Tool& t : tools) if (t.heldBy == hand) return true;
        return heldProp[hand] >= 0;
    }
    // Bare hands (hand tracking): the joints as drawn and collided this frame, and what each hand is doing.
    HandSkeleton handSkel[2];
    bool handBare[2] = {false, false};
    HandPose handPose[2];
    // How bare hands are steadied before anything reads them (hand_filter.h). Set by the platform
    // (debug.sandbox.hand* on the headset); every part can be switched off to compare.
    HandTuning handTuning;
    ActTuning acts;                // the scoop's trowel hold, the free index finger, sinking buttons: each can be switched off
    float handTrack[2] = {0, 0};   // 1 seen by the tracker .. fading to 0 while a lost hand is held (for drawing it fading)
    // Gesture decisions read from bare hands, held steady with hysteresis and a short debounce.
    struct HandLatches {
        GestureLatch grab;      // picking up and letting go (grab past 0.6 / under 0.35)
        GestureLatch rim;       // the same, holding the rim to turn the garden
        GestureLatch fistHold;  // a tool held in the fist: the three fingers that hold it closed
        GestureLatch fist;      // a tool taken by a pinch passed into the closing fist
        GestureLatch closed;    // not a free hand (the animals ride and eat only from a free one)
        GestureLatch pinch;     // a seed held between finger and thumb
        GestureLatch palmUp;    // an open palm turned up catches a seed
        GestureLatch palmOver;  // turned over, the seed rolls off
        GestureLatch point;     // index out, the rest curled: pokes a hole even when hands don't dig
        GestureLatch offer;     // palm down, open: resting on the table to place it
        GestureLatch moving;    // not still (the animals wait for a still hand)
        float cap = 0, capT = 0;   // what a cupped hand can hold, kept through a brief dip
        void reset() {
            for (GestureLatch* l : {&grab, &rim, &fistHold, &fist, &closed, &pinch, &palmUp, &palmOver, &point, &offer, &moving}) l->reset();
        }
    };
    HandLatches handLatch[2];
    // What each hand let go of, and how its tracking went (for tests and the log).
    struct HandStats {
        int toolDrops = 0, propDrops = 0, seedDrops = 0, rimLets = 0;
        int handOvers = 0;           // tools taken by a pinch and then passed into the curled fingers
        int rodeOut = 0;             // tracking losses ridden out (held, then picked up again)
        int lost = 0;                // losses longer than the grace period (what it held was let go)
        float longestRideOut = 0;    // seconds
        float worstComeBack = 0;     // metres between the held hand and the real one on its return
    };
    HandStats handStats[2];
    // Sand carried in a cupped hand (m^3) and what it is made of.
    float handLoad[2] = {0, 0}, handLoadMoist[2] = {0, 0}, handLoadDirt[2] = {0, 0}, handLoadSnow[2] = {0, 0};
    float placeDwell = 0;          // 0..1: how long a hand has rested still where the table is to go
    int placeHand = -1;            // the one hand that is placing the table (-1: none held out yet)
    vec3 placeAt{0, 0, 0};         // where that hand is, on the table top (world): the glow spreads from here
    float placeFlash = 9;          // seconds since the table was anchored (the pulse that confirms it)
    // Bare hands leave the land alone unless this is on: they pick up, place, press buttons and
    // meet the animals, and only a deliberately pointed finger pokes a hole. Tools always dig.
    bool handsDig = false;
    SoundCues sound;               // what should be heard this frame (the platform hands it to the mixer)
    void hearSand(float level, vec3 simAt);   // sand being worked at a place: sets the level and what it sounds like
    void soundFrame(const FrameInput& in);    // the listener and what the music follows (game_sound.cpp)
    float handGripOff[2] = {0, 0}; // degrees between the runtime's grip pose and the one the joints give (for the log)
    bool handPoke[2] = {false, false};   // trigger held with an empty hand: the fingertip digs a small hole
    // One seed held between finger and thumb (or at a controller's tip): pinched from the mouth of the pouch the other
    // hand holds, off the other open palm, or up off the ground. Let go and it is set down where seedAim says: in the
    // hole under it if there is one (it lights up), otherwise it falls where it is. -1: none.
    int pinchSeed[2] = {-1, -1};
    vec3 pinchSeedAt[2];                 // world: where the held seed is
    std::string gardenHover;
    vec3 gardenHoverAt{};
    bool gardenHoverThirsty = false;
    struct SeedAim { bool valid = false, inHole = false, suits = false; vec3 p; };   // p: sim space
    SeedAim seedAim[2];
    struct SeedFlash { vec3 p; float t; };
    std::vector<SeedFlash> seedFlashes;  // a seed just covered in ground that suits it: a small glad light (sim space)
    // A hole a seed would settle in near (x, z): its bottom, if the ground a finger's width away stands above it all round.
    bool pokeSeedHole(float x, float z);
    bool seedHoleNear(float x, float z, float r, vec3& out) const;
    vec3 handTip[2];
    // The garden is saved here (empty = don't save). Set before init().
    std::string savePath;
    bool freshGarden = false;      // ignore the save and start a new garden
    static constexpr int kLanternReward = 10;
    static constexpr int kStarterCoins = 100;   // every garden's purse to start the shop with (2026-11-27, Justin)
    int lanternPoints = 0, lastLanternReward = 0;
    float lanternRewardAt = -100.f;
    bool saveGarden();
    void animateCritters(float dt);
    int hoverTool[2] = {-1, -1};
    int hoverPrev_[2] = {-1, -1};   // the tool each hand lit last frame (it keeps the hand's attention)
    vec3 hoverAt_[2];               // where that hand reaches from
    bool handValid[2] = {false, false};
    Pose handGrip[2];
    float handPress[2] = {0, 0};   // how deep an empty hand is in the sand (for the cursor)
    std::string hint;
    Pose hintPose;
    float hintAlpha = 0;
    float time = 0;
    bool placementSaved = false;   // set when the platform should persist boxPose
    float placeHold = 0;           // seconds the move button has been held
    // The menu, reachable from anywhere (2026-11-20, Justin found none): a tap of the controller's menu, B or Y button
    // opens or folds the basket menu (holding B / Y still moves the garden), and a bare hand turned palm-up toward the
    // eyes shows a small MENU button over its wrist for the other hand to poke.
    // NOTES (2026-11-20, docs/ux/2026-11-20): every alert the game puts up (a banner, a how-to, what a Nuvlet asks for)
    // is also written here, so it can be found again after it has gone. A round NOTES button stands at the plot's near
    // corner opposite the basket with a count of unread notes; a new note shows beside it for a few seconds; pressing
    // it opens the list (newest first) with a GUIDE button that opens the guide cards.
    struct Note { std::string text; std::string pic; float at = 0; Species who = kNoSpecies; bool unread = true; };
    std::vector<Note> notes;
    float noteNewT = 0;            // seconds the newest note still shows beside the button
    bool notesOpen = false;
    float notesAppear = 0;
    bool notesTaught = false;      // the player has opened NOTES once (the "kept here" hint stops)
    bool menuTaught = false;       // the menu has been opened once (the hint by MENU stops); both kept in the .kit file
    // --- The main menu: the garden journal (main_menu.h, main_menu.cpp; docs/ux/2026-11-22_main_menu) ---
    bool xrRestedInput = false;
    // The garden visits (game/garden_walk.h, XR only). VISIT on the lantern-post menu asks for the trail map; the visit
    // reads the ask and clears it. visitsOn: the platform has visits (VISIT shows). (MOVE is the hand placement again.)
    enum class WalkAsk { None, Map };
    WalkAsk walkAsk = WalkAsk::None;
    bool visitsOn = false;
    // What the visit's movement coach has seen the player do, a bit each (kept in the preferences).
    static constexpr uint8_t kWalkForward = 1, kWalkBack = 2, kWalkSide = 4, kWalkTurn = 8, kWalkAll = 15;
    uint8_t walkTaught = 0;
    void setWalkTaught(uint8_t bits) { if ((walkTaught | bits) != walkTaught) { walkTaught = uint8_t(walkTaught | bits); savePrefs(); } }
    bool dwellCare = false;
    bool seatedLayout = false;
    void seatTable(const Pose& head);
    // Where the table sits from the player (2026-11-27, Justin): the table's pose in the head's yaw frame (x right, y up,
    // z back), taken whenever the player sets it down. Kept in the preferences, so every launch and resume puts the table
    // back there from wherever the player is now, rather than where it once stood in the room.
    bool headAnchorSet = false;
    vec3 headAnchorP{};
    float headAnchorYaw = 0;
    void rememberHeadAnchor(const Pose& head);
    // Moves the table (and the tools resting on it) to the anchor from this head. Small differences are left alone unless
    // forced; with no anchor yet, a sensible table in front is kept as it is (and remembered), else it is seated in front.
    bool anchorTableToHead(const Pose& head, bool force = false);
    Pose headNow_{};                // the head as of the last update (where finishPlacing measures the anchor from)
    bool headFloorKnown_ = false;
    float headAboveFloor_ = 0;
    void setDwellCare(bool enabled) { dwellCare=enabled; savePrefs(); }
    void putPropAway(int index, vec3 releasePoint);
    void waterSeatedBed(vec2 bed);
    bool menuFirst = false;        // start in the journal (the platform sets it; scripted runs go straight to the garden)
    MainMenu mainMenu;
    static constexpr int kSlots = 3;   // gardens kept, each its own files: slotBase + "1.bin.*" ...
    std::string slotBase;          // "" : no slots, savePath alone (scripts, tests)
    int slot = 1;                  // the garden being played
    static std::string slotPath(const std::string& base, int k) { return base + std::to_string(k) + ".bin"; }
    static int migrateLegacySave(const std::string& base);    // garden.bin.* (and garden.bin.path.*) from before the journal become gardens
    static int lastSlotOf(const std::string& base);           // the garden played last (1 if none)
    // The language and the preferences are kept for every garden, beside them (garden.bin.lang, garden.bin.prefs).
    std::string langBase() const { return slotBase.empty() ? savePath : slotBase + ".bin"; }
    int musicLevel = 2, soundLevel = 2;   // 0 off, 1 soft, 2 full: the journal's settings (the platform applies them)
    static float levelGain(int l) { return l <= 0 ? 0.f : l == 1 ? 0.45f : 1.f; }
    // The cozy room (2026-11-22, docs/ux/2026-11-22_vr_room, option A): with passthrough off, the table stands in the
    // workroom behind Lantern Games, a window onto Warlok's harbour town behind it, Kuro on the sill (game_room.cpp).
    bool roomOn = false;            // WHERE YOU GARDEN: LANTERN GAMES (kept in the preferences)
    // NARRATION (2026-11-23, Justin: "we can turn it off but it should default to on if the step hasn't been played"):
    // Kuro speaks each line once per garden; off, he stays quiet and nothing counts as said, so a line not yet heard
    // still comes when it is turned on again (kept in the preferences).
    bool narrationOn = true;
    bool passthroughAvail = false;  // the headset can show the real room (the platform sets it)
    float roomAppear = 0;           // 0..1: the room's lights coming on
    Pose headNow;                   // the head this frame (Kuro looks back at it)
    // Once the garden is on the table (the table is placed, and the journal read, in the real room).
    bool roomShown() const { return (roomOn || !passthroughAvail) && (phase == Phase::Building || phase == Phase::Playing); }
    struct RoomLayout {
        float tw, td, top;              // the table as drawn: width, depth, its top (table frame)
        float hw, zFar, zBack;          // half the room's width, the window wall, the wall behind the player
        float winHalf, winB, winT;      // the window: half its width, its bottom (the sill's top) and its top
        float sillDepth;
        vec3 kuro;                      // where Kuro lies on the sill (table frame)
        vec3 lantern[2];                // the two lanterns hanging either side of the window (their middles)
    };
    RoomLayout roomLayout() const;
    struct SillCat {
        float look = 0;         // 0..1: his head turned to the player
        float gazeT = 0;        // seconds the player has been looking at him
        float blink = 0;        // 0..1: his eyes shut
        float blinkT = -1;      // seconds into a quick blink (-1: none)
        float nextBlink = 3;    // seconds to the next one
        float slow = 0;         // seconds left of a slow blink back at the player
        float groom = 0;        // seconds left of washing
        float nextGroom = 30;
        bool lookedBack = false;
    } sillCat;
    void updateRoom(const FrameInput& in, float dt);
    void setRoom(bool on);          // WHERE YOU GARDEN, chosen (and kept in the preferences)
    void setNarration(bool on);     // NARRATION, chosen (and kept in the preferences)

    // Kuro, the poetic cat guide (2026-11-22, docs/kuro_guide/KURO_GUIDE_DESIGN.md, game_kuro.cpp):
    // sits on the far corner stone (diagonal from the basket) in passthrough, speaks calm Poe-inspired couplets
    // via assets/sound/kuro/*.ogg with matching parchment captions, and signs the Level 2-10 unlock card footers.
    struct KuroGuide {
        struct Pending {
            std::string key, text;
            float hold = 8.5f, wait = 0, maxWait = 20.f;
            int rank = 0;
            bool levelFooter = false;
            Species who = kNoSpecies;
        };
        std::string key, text;
        float show = 0, sit = 0, cornerAppear = 0;
        float t = 0, hold = 8.5f, quiet = 0, openGap = 0;
        int openStep = 0;
        bool levelFooter = false;
        Species who = kNoSpecies;
        Pose catPose, cardPose;
        float cardScale = 1.f;
        Press closePress;
        float closeHover = 0;
        std::vector<Pending> queue;
        std::vector<std::string> heard;
        std::string levelFooterKey, levelFooterText;
        int levelFooterFor = 0;
        bool loaded = false, dirty = false, loadedSaved = false;
        bool bigStoneWasPresent = false;
        int seenSettled = 0, seenFriends = 0, seenRested = 0, seenMovedOn = 0, seenLevelUps = 0;
        bool seenSick = false, seenWilt = false, seenNight = false, seenRain = false;
        bool seenLegends = false, seenTableFull = false, seenJournalFull = false;
        bool seenFirstLegend = false, hadLanternNight = false;
        bool bloomedSeen[kMaxSpecies] = {};
        float stuckT = 0, stuckCool = 0, saveIn = 4.f, playT = 0;
        int genericStuckIdx = 0;
        Layout lastLayout = Layout::Garden;
        bool active() const { return !key.empty(); }
        // His mouth follows his voice: the clip's loudness 30 times a second (tools/make_kuro_lipsync.py, <clip>.lip),
        // read against how long he has been speaking; 0 shut .. 1 wide open, smoothed (game_kuro.cpp).
        std::vector<uint8_t> lip;
        int lipFps = 30;
        float mouth = 0;
    } kuro;
    std::string kuroFile() const { return savePath.empty() ? std::string() : savePath + ".kuro"; }
    void updateKuro(const FrameInput& in, Haptics& out, float dt);
    void kuroSpeak(const char* key, int rank = 5, float maxWait = 20.f, Species who = kNoSpecies, bool immediate = false, bool onLevelCard = false);
    void kuroDismiss(bool skipOpening = false);
    void kuroLessonBeat(int beatIndex);
    void kuroReset();
    void kuroLoad();
    void kuroSave();
    // Kuro's body (2026-11-22, Justin: "let's try and get kuro fully animated and in"): his skinned model
    // (assets/creatures/kuro.nuv, made in art/creatures/anim/kuro) on his plank beside the garden, or on the sill in the
    // cozy room. He lies until he has something to say, sits up to say it (his jaw opening as loud as his voice is), turns his
    // head to the player while he talks or is looked at (and blinks back slowly), and washes now and then while nobody
    // watches. Without the file, his pictures and the sill stand-in are drawn as before (game_kuro_body.cpp).
    struct KuroBody {
        CreatureAsset asset;
        bool tried = false;
        AnimState anim;
        int lie = -1, lieToSit = -1, sit = -1, talk = -1, sitToLie = -1, groom = -1;   // body clips (-1: not in the file)
        int jawOpen = -1, blink = -1, blinkSlow = -1, sleepy = -1;                       // the jaw and the lids
        int neck = -1, head = -1, jaw = -1;                                              // bones
        enum State { Lying, Rising, Sitting, Washing, Lowering } state = Sitting;
        float stateT = 0, quietFor = 0, nextWash = 20.f;
        bool wantUpPrev = false, washNext = false;   // he had something to say last frame; up only to wash
        float look = 0, gazeT = 0, slow = 0;   // 0..1 turned to the player; how long he has been looked at; slow blink left
        bool lookedBack = false;
        float lookYaw = 0, lookPitch = 0;      // his face's turn to the player: yaw off the clip's, pitch (radians)
        float faceYaw = 0, facePitch = 0;      // where the clip has his face, followed slowly (the model's frame)
        float bodyYaw = 0;                     // which way he faces on his perch (world, about up)
        bool turning = false;                  // shifting round on his seat to face the player
        bool placed = false, inRoom = false;
        float floor = 0;                       // model units from the model's origin down to what he sits on (eased)
        Pose pose;                             // his feet on his perch, facing +Z (world)
        float scale = 0;                       // metres per model unit (0: not drawn)
        int skinVerts[96] = {}; int skinCount = 0;   // a few low vertices, to find what touches the perch in any pose
    } kuroBody;
    // Something is up to be read: a panel (SETTINGS, NOTES, PLACES), the guide or the journal card, a creature's page or
    // the level card. The headset draws the view at full detail meanwhile (main_android.cpp).
    bool uiReading() const;
    bool kuroModelShown() const { return kuroBody.asset.ok() && kuroBody.scale > 0.f && phase != Phase::Menu; }
    // His plank in passthrough on a garden slab (option D of docs/kuro_guide/options, Justin's pick): a weathered board on
    // the table along the outside of the plot's side away from the basket, clear of the ring of stones; he sits near its
    // far end. (With the wooden sandbox's walls, he sits on the far corner of the wall instead.) Table frame.
    struct KuroPlank { vec3 mid, seat; float yaw = 0, len = 0; };
    KuroPlank kuroPlank() const;
    mat4 kuroMatrix() const;       // his model to the world, as drawn
    void updateKuroBody(const FrameInput& in, float dt);
    // Petting Kuro (2026-11-27, Justin: "you should be able to pet Kuro the black cat and hear him purr or meow"). A free,
    // open hand stroked slowly over his back or head (or a controller's grip, or a held Mac click): he purrs, more the
    // longer it goes on, his eyes go sleepy and his head turns into the hand; a first stroke after a while gets a meow
    // of greeting, a fingertip on his nose a little "mrrp", and a long pet a contented meow when it ends. The petting hand
    // feels the purr. Only with his model in (game_kuro_body.cpp).
    struct KuroPet {
        float stroke = 0;          // seconds of stroking, held through brief pauses
        float purr = 0;            // 0..1, how loud he purrs
        float since = 99;          // seconds since he was last stroked
        float meowCool = 0, boopCool = 0, buzzT = 0;
        int hand = -1;             // the hand stroking him now
        vec3 handAt{};             // where it is (world)
        vec3 prev[2]{}, tipPrev[2]{};
        bool prevOk[2] = {false, false}, tipOk[2] = {false, false};
        int pets = 0, meows = 0, boops = 0;   // counted (tests, the log)
        bool long_ = false;        // this pet has gone on long enough to end in a contented meow
        vec3 head{}, body{};       // where his head and the middle of his back are (world), this frame
        float reach = 0;           // how near a hand has to be to touch him (his size)
    } kuroPet;
    void updateKuroPet(const FrameInput& in, Haptics& out, float dt);
    // The Mac's pointer strokes him too: a point over his back, moving in small circles (mac_garden_input.cpp).
    bool kuroUnder(const vec3& rayFrom, const vec3& rayDir, float& t) const;
    void openMainMenu();
    void readSlots();
    void resumeJournalGarden();
    bool playJournalGarden(int which, bool restart);
    void menuSetting(int row, int i);
    SlotInfo slotNow() const;      // the garden being played, summed up for its card in the journal
    int notesUnread() const { int n = 0; for (const Note& x : notes) n += x.unread ? 1 : 0; return n; }
    void addNote(const std::string& text, const char* pic, Species who = kNoSpecies);
    Pose notesLocal() const;       // the NOTES button, in the dock's frame
    Pose notesPanelLocal() const;  // the open list, in the dock's frame (where the player last put it, once moved)
    // (2026-11-22, Justin: no way to close it, and trying to move it opened the guide too.) The list has a close button,
    // and a pinch or a grip anywhere on it carries it; let go and it stays there, facing the player.
    Pose notesUser;                // where the player put it (dock frame)
    bool notesUserSet = false;
    int notesDrag = -1;            // the hand carrying it, or -1
    vec3 notesDragOff;             // the list's middle from the carrying hand, world
    float notesHandNear = 0;       // 0..1 a free hand is at the list (it shows it can be carried)
    bool notesGrabPrev_[2] = {false, false};
    // The guide and journal cards close with a button too; the renderer writes each card's half size as drawn, and the
    // close button sits in its top right corner.
    mutable vec2 cardHalf[2] = {{0, 0}, {0, 0}};   // [Card]
    Press cardClosePress[2];
    float cardCloseHover[2] = {0, 0}, cardCloseFlash[2] = {0, 0};
    Pose cardFrame(int c) const { return c == int(Card::Guide) ? guidePose : journalPose; }
    Pose cardCloseAt(int c) const { return cardFrame(c) * Pose{vec3(cardHalf[c].x - 0.013f, cardHalf[c].y - 0.013f, 0.003f), quat()}; }
    Pose notesPanelPose() const { return dock() * notesPanelLocal(); }
    static constexpr int kNotesShown = 5;
    static constexpr vec2 kNotesPanel{0.260f, 0.190f};
    // --- Notes on a creature (docs/ux/2026-11-22_creature_notes, option B, chosen by Justin: a page from the journal) ---
    // A fingertip (or a controller's tip) held still near a Nuvlet lights its name, and it looks up at the finger. A
    // pinch held beside it (a controller: the trigger held, its tip at it) opens its page beside it, turned to the
    // player, with a leader to its feet: who it is, how it is, what it wants (ticked as the garden meets it), its trust
    // and its last notes, a close button and SEE ALL NOTES. A quick pinch still does what it always did.
    struct CreatureNote {
        Species sp = kNoSpecies;     // whose page is open (kNoSpecies: none)
        vec3 at;                     // sim: where it was last seen (to find it again among its kind)
        Pose pose;                   // world: the page's middle, facing the player
        vec3 feet;                   // world: its feet, where the leader ends
        float appear = 0, away = 0;
        Press closePress, morePress, bodyPress;
        float bodyHover = 0, bodyTapped = -10;
        bool reading = false;
        vec3 readAt{};
        float closeHover = 0, closeFlash = 0, moreHover = 0, moreFlash = 0;
    };
    CreatureNote cnote;
    struct CreatureHover { Species sp = kNoSpecies; vec3 at; Pose tag; float t = 0, appear = 0; };
    CreatureHover chover;            // the name tag over the Nuvlet a fingertip lingers at
    Species notesFilter = kNoSpecies;   // NOTES lists only this Nuvlet's notes (SEE ALL NOTES on its page)
    static constexpr vec2 kCNote{0.118f, 0.1422f};   // the page (jr_leaf: 696 x 839), sized to read at arm's length
    static vec2 cnoteCloseAt() { return {kCNote.x * 0.5f - 0.0165f, kCNote.y * 0.5f - 0.0165f}; }
    static vec2 cnoteMoreAt() { return {0.f, -kCNote.y * 0.5f + 0.0155f}; }
    static constexpr vec2 kCNoteMoreHalf{0.040f, 0.0088f};
    int cnoteVisitor() const;        // the visitor whose page is open, -1 if gone
    // --- The basket (docs/ux/2026-11-22_basket, option A, chosen by Justin: the rising fan) ---
    // Reach into the basket and what can be used rises out of it into a fan above it, near full size, each with its
    // name; the one the task needs glows and bobs, one never taken wears NEW. Take one and it settles into the hand, and
    // the rest sink back. PROPS in the fan opens the prop shelf. MENU (the game's options: GUIDE, PLACES, SETTINGS,
    // MOVE) and NOTES hang on a lantern post at the other near corner. Until the basket has been used twice, it glows,
    // a ghost hand reaches into it, and a small slate says REACH INTO THE BASKET, then TAKE THE ... .
    bool fanOpen = false;
    float fanAppear = 0;           // 0..1 (the tools rise as it opens)
    float fanIdle = 0;             // seconds no hand has been near it
    float fanCool = 0;             // seconds before a hand still in the basket opens it again (after a take)
    uint8_t fanTools = 0;          // the tools in the fan (bit per Tool::Kind)
    int fanCount = 0;              // the fan's slots (its tools, then PROPS if it is there)
    int fanGlow = -1;              // the tool that glows and bobs (the task's, or a new one), -1 none
    uint8_t toolsTaken = 0;        // tools ever taken (bit per kind); the others wear NEW (kept in the .kit file)
    int basketTakes = 0;           // tools taken from the fan; twice and the basket's hints stop (kept in the .kit file)
    bool propShelfOn = false;      // the prop shelf is out (PROPS in the fan)
    float basketTeachA = 0;        // 0..1 the basket's hint and its glow
    std::string basketTeach;       // what the hint says ("" none)
    HandSkeleton basketGhost;      // the ghost hand that reaches into the basket
    float basketGhostA = 0;
    // In the fan every tool shows about the same size (its longest side some 9.5 cm): the scoop at 24 cm full size
    // shows small, the seed pouch at 5 cm a little larger. In the hand it grows (or shrinks) to its full size.
    static float fanSizeOf(int kind) {
        // scoop, bottle, bucket, rake, pouch, hoe, shears, sack: long tools ~10.5 cm, the rest 6 to 8 cm (set by eye)
        static const float k[kTools] = {0.38f, 0.45f, 0.80f, 0.55f, 1.30f, 0.55f, 0.55f, 0.55f};
        return kind >= 0 && kind < kTools ? k[kind] : 1.f;
    }
    Pose postLocal() const;        // the lantern post with MENU and NOTES (dock frame): the near corner opposite the basket
    vec3 fanSlotLocal(int i, int n) const;
    float fanSlotRoll(int i, int n) const;   // how far that slot's tool leans out along the arc (radians about the dock's z)   // a slot of the fan (dock frame)
    int wristHand = -1;            // the hand the wrist button rides on, or -1
    float wristAppear = 0;         // 0..1, how far it has faded in
    float menuBtnHeld_[2] = {0, 0};
    bool prevMenuBtn_[2] = {false, false};
    float palmUp_[2] = {0, 0};     // how long each hand has faced the eyes

    // Tide mode
    GameMode mode = GameMode::Sandbox;
    vec2 castle{0, 0};             // sim-space centre of the castle
    float castleHealth = 1;        // sand left in the castle vs. when it was built
    int waveNumber = 0;            // waves started so far
    int wavesSurvived = 0;
    float nextWaveIn = 0;          // seconds until the next wave
    float waveActive = 0;          // seconds of the current wave still rolling in
    bool gameOver = false;

private:
    void updatePlacing(const FrameInput& in, Haptics& out);
    void updateBuilding(const FrameInput& in, Haptics& out);
    void updatePlaying(const FrameInput& in, Haptics& out);
    void updateTool(Tool& t, const FrameInput& in, Haptics& out, float dt);
    void scoopCarve(Tool& t, float dt, Haptics& out);
    void scoopPour(Tool& t, float dt, bool finishLoad);
    void bottleSpray(Tool& t, float dt, Haptics& out);
    void bucketUpdate(Tool& t, float dt, Haptics& out);
    void rakeUpdate(Tool& t, float dt, Haptics& out);
    void bedToolContact(Tool& tool, vec3 point, bool touching, float dt);
    void hoeUpdate(Tool& t, float dt, Haptics& out);
    void shearsUpdate(Tool& t, float dt, float opening);
    void pourMaterial(Tool& tool, int material, vec3 mouth, vec3 direction, float open, float dt);
    void sackUpdate(Tool& t, const HandInput& hi, float dt);
    void updatePicker(const FrameInput& in);
    // A blade or a bar in the ground: carve under a row of points (sim space), `half` cells either side.
    CarveResult pressRoundSoil(vec3 center, float radius, vec2 push);
    CarveResult carvePoints(const vec3* pts, int n, int half, vec2 push);
    void catchSandInBucket();
    void seedsUpdate(Tool& t, const HandInput& hi, float dt);
    void setToolRests();
    bool loadGarden();
    void creditResidentLanterns();
    bool hasLanternWallet_ = false;
    bool tutorialLanternPaid_ = false;
    bool starterPurse_ = false;     // the garden has had its starting coins (kept in the wallet)
    void applyPlot(int i);
    std::string saveFile() const;
    float saveClock_ = 0;
    vec3 handPrevS_[2];
    bool handPrevOk_[2] = {false, false};
    HandSense handSense_[2];
    void senseHands(const FrameInput& in, float dt);
    void pinchSeeds(const FrameInput& in, float dt);
    bool prevPinch_[2] = {false, false};
    float seedGentle_[2] = {0, 0};   // seconds a hand stays gentle after setting a seed down (so it does not squash the hole)
    int seenPlanted_ = 0;
    int propCycle_ = 0;
    void updateMenu(const FrameInput& in, Haptics& out, float dt);
    void updateWrist(const FrameInput& in, float dt);   // where the wrist button is, and whether it shows
    void updateFan(const FrameInput& in, float dt);     // the basket's fan: opens, closes, what is in it, its hints
    // The journal (main_menu.cpp).
    void updateMainMenu(const FrameInput& in, Haptics& out, float dt);
    void menuPress(JLine& l);
    void menuTurnTo(JPage p);
    void menuChoose(int act, int k);
    void menuFinish();
    void switchSlot(int k, bool fresh);
    void clearSlot(int k) const;
    void writeSlotMeta() const;
    void writeLastSlot() const;
    void loadPrefs();
    void savePrefs() const;
    Phase menuNext_ = Phase::Building;   // where the game goes when the journal closes
    bool prefsBasket_ = false, prefsBasketSet_ = false;
    void updateNotes(const FrameInput& in, float dt);   // what is written into NOTES this frame; the list carried, closed
    void inspectGarden(const FrameInput& in);
    void updateCreatureNote(const FrameInput& in, Haptics& out, float dt);   // creature_note.cpp
    float cnPinch_[2] = {0, 0};      // seconds a pinch has been held beside one Nuvlet
    Species cnPinchSp_[2] = {kNoSpecies, kNoSpecies};
    bool cnFired_[2] = {false, false};   // this pinch has opened (or closed) a page already
    float cnTouchT_[2] = {0, 0};     // seconds a fingertip (a controller's trigger) has been on one Nuvlet: a tap opens its page
    Species cnTouchSp_[2] = {kNoSpecies, kNoSpecies};
    bool cnTouchPinched_[2] = {false, false};
    int noteBanner_ = -1;          // the director's banner serial last written down
    std::string notePlaque_;       // the how-to last written down
    std::string noteWant_[kMaxSpecies];   // what each kind last asked for, as written down
    int pokeSkip_ = -1;            // a hand pokeButton ignores (the one the wrist button rides on)
    void updateBasket(const FrameInput& in, float dt);   // game_kit.cpp
    bool wishPrevPinch_[2] = {false, false};
    bool guideWasOn_ = false;
    bool progressLoaded_ = false, progressCredited_ = false;
    int seenSprouted_ = -1;
    int16_t grownBase_[32] = {};   // grown plants of each kind when play began (the scene's own): they pay no first-bloom XP
    bool grownBaseSet_ = false;
    float surfacePour_[8] = {};     // seconds each ground material has poured from the bag (payDecorating)
    vec3 surfacePourAt_[8] = {};    // (world) where it last poured
    float decorClock_ = 0;
    int propsHigh_ = -1;            // the most props out at once this session (a prop carried and set back pays nothing)
    int waterHeldFor_ = 0;          // seconds the water has held over the next mark
    std::vector<float> boopCool_;   // per visitor (by index): seconds before it can be booped again
    float lowFor_ = 0;              // seconds the head has been low over the bed
    bool returnCue_ = false;        // a saved garden came back: its newest resident cheers once when it is in view
    uint8_t sealed_[kMaxSpecies] = {};   // this kind's arrival already has a seal (cleared when it leaves)
    void refreshText();   // the language changed: rebuild the text kept between frames (the bench, the guide, the journal)
    void buildSettings();
    void settingsLayout();
    void buildPlaces();
    void updatePlaces(const FrameInput& in, Haptics& out, float dt);
    void placeChosen(size_t chip);
    // The director's eyes and mouth in the game (game_director.cpp).
    void updateDirector(float dt);            // every frame: events in, the plaque and the cards out
    void watchEvents();                       // what the Nuvlets did this frame, reported by name
    void watchHowTos(float dt);               // what the player did with a tool, counted toward "learned"
    void offerPlaques(float dt, Haptics& out, bool anyBare);   // what a plaque could say this frame
    std::string journalCard() const;
    std::string directorFile() const { return savePath.empty() ? std::string() : savePath + ".director"; }
    // Patting with a flat bare hand (digging off): the level the ground is pressed to, taken when the pat begins.
    void groundLevel(std::vector<float>& out, int radius) const;
    std::vector<float> patLevel_[2];
    float patLast_[2] = {-9, -9};
    bool directorLoaded_ = false;
    float directorSaveIn_ = 5;
    float eventsQuiet_ = 3;                   // seconds after a plot is built in which nothing counts as news
    uint8_t wasHere_[kMaxSpecies] = {}, wasBloomed_[kMaxSpecies] = {}, wasResident_[kMaxSpecies] = {}, wasFriend_[kMaxSpecies] = {};
    int seenRing_ = 1, seenCritters_ = 0, seenRested_ = 0, seenWoken_ = 0;
    bool seenFull_ = false, seenLegends_ = false;
    // How-tos: what each tool was doing last frame.
    uint32_t wasHeld_ = 0;
    bool wasHeldProp_[2] = {false, false};
    float scoopPeak_ = 0, workT_[kTools] = {}, wasTrigger_ = 0, wasStamp_ = 0, wasSnip_ = 0, wasSeedCool_ = 0;
    int wasPlanted_ = 0, wasProps_ = 0;
    bool wasPinch_[2] = {false, false}, wasPropHeld_[2] = {false, false}, wasOffer_ = false;
    float heldFor_ = 0, emptyFor_ = 0, pouchNew_ = 0, sackNew_ = 0, lockedNote_ = 0;
    int pouchKind_ = -1, sackKind_ = -1;
    void updateSettings(const FrameInput& in, Haptics& out, float dt);
    void applySetting(const SettingRow& row, const SettingChoice& choice);
    // A flat button at `frame` (its centre, face toward +Z), `half` its half size: has a fingertip or a controller tip
    // just pressed it? True on the one frame it fires (game/press.h); `press` keeps how far it is pushed in and whether
    // it is still held, `hover` follows how close a tip is. Presses only from the front.
    bool pokeButton(const FrameInput& in, const Pose& frame, vec2 half, Press& press, float& hover, float dt) const;
    float handTouchLast_[2]{-10,-10}, handTouchAge_[2]{};
    float handCutDepth(int hand, float dt);
    void handPush(int h, const HandInput& hi, Haptics& out, float dt);
    // Bare hands.
    FrameInput conditionInput(const FrameInput& raw, float dt);
    void handContact(int h, const HandInput& hi, Haptics& out, float dt);
    void handSpill(int h, float dt);
    HandInput lastHand_[2];
    float handLost_[2] = {9, 9};
    HandFilter handFilter_[2];
    bool radiiModel_[2] = {false, false};   // this hand's runtime radii were placeholders: use a hand's from now on
    bool trigArmed_[2] = {false, false};
    // A bare hand's trigger counts only once its trigger finger has been seen straight (conditionInput). On the frame
    // a pinch takes a tool, `use` is still the pinch itself: without this the bottle squirted and the pouch dropped a
    // seed as they were picked up.
    bool triggerLive(int hand) const { return !(acts.freeIndex && handBare[hand] && !trigArmed_[hand]); }
    float wrapWait_[2] = {0, 0};   // seconds since finger and thumb parted on a pinched tool (the other fingers may be closing on it)
    vec3 skelPrevS_[2][kHandJoints];
    bool skelPrevOk_[2] = {false, false};
    float handPourAcc_[2] = {0, 0};
    vec3 placePrev_{0, 0, 0};
    float placeCool_ = 0, placeSpeed_ = 1, placeGone_ = 0;
    Pose placeGhost_;
    bool placeGhostOk_ = false;
    void placeByHand(const FrameInput& in, Haptics& out);
    void finishPlacing(int hand, Haptics& out, bool seated = false);
    bool pouchTap_ = false;
    void updatePropTray(const FrameInput& in, float dt);
    std::string gardenList() const;
    std::string gardenListCache_;
    float gardenListClock_ = 9;
    void updateDock(const FrameInput& in, float dt);
    float dockReach_ = 0;
    bool dockReachOk_ = false;
    // Turning.
    void updateTurn(const FrameInput& in, Haptics& out, float dt);
    bool rimGripStart(int h, const HandInput& hi, vec3& at) const;
    void updateCornerDrag(const FrameInput& in, Haptics& out, float dt);
    bool nearCorner(vec3 p, float r) const;
    vec3 cornerFrom_{}, corner2From_{};
    Pose cornerTable_{};
    float cornerYaw0_ = 0;
    bool cornerEngaged_ = false;
    bool cornerPrev_[2] = {false, false};
    vec3 rimGripPoint(int h, const HandInput& hi) const;
    void setTurn(float a);
    void saveTurn() const;
    float loadTurn() const;
    float turnGoal_ = 0;
    bool turnSnap_ = false;          // driving to turnGoal_ (stick, arrows)
    float gripPhi_ = 0, gripTarget_ = 0;
    bool rimPrevGrab_[2] = {false, false};
    bool rimByPinch_ = false;        // the rim was taken by a pinch (else in the fist)
    bool stickArmed_[2] = {true, true};
    int tickNotch_ = 0;
    bool tickArmed_ = false;
    bool turnSettled_ = true;
    int turnHand_ = -1;              // the hand to buzz at each notch
    void updateMood(float dt);
    float rainAcc_ = 0;
    Rng moodRng_{4099};
    int seenArrivals_ = 0, seenFed_ = 0, seenBlooms_ = 0, seenSettled_ = 0, seenFriends_ = 0, seenMovedOn_ = 0, seenJobs_ = 0, seenPets_ = 0;
    int seenTextVersion_ = -1;   // game/text.h textVersion() when the menu labels were made
    int dockSide_ = 0;
    float dockSideT_ = 0, dockAlong_ = 0;
    bool dockOk_ = false;
    Pose holdSmooth_[2];
    bool holdSmoothOk_[2] = {false, false};
    float hintYaw_ = 0;
    bool hintYawOk_ = false;
    void settleTool(Tool& t, float dt);
    void resetTools();
    void startTide();
    void updateTide(float dt, Haptics& out);
    Pose toolTarget(const Tool& t, const HandInput& hi) const;
    quat fitRotation(const Tool& t, int h, const HandInput& hi) const;   // the fit grip's working hold, in the world, now
    static constexpr float kFitEase = 0.24f, kFitSettle = 0.45f;
    float toolGrabDistance(const Tool& t, const vec3& p) const;
    void toolHandle(const Tool& t, vec3& a, vec3& b) const;
    void anchorTool(Tool& t, int h, const HandInput& hi, bool regrip = false);
    bool toolIn(int hand) const {
        for (const Tool& t : tools) if (t.heldBy == hand) return true;
        return false;
    }
    float toolFloorBlock(const Tool& t) const;
    // A few grains thrown up where something is working the ground (sim space; they carry no sand).
    void kickSand(vec3 at, vec3 vel, float amount);
    float fistT_[2] = {0, 0};
    // A bare hand takes things either between thumb and index finger (held at the pinch) or in the fist.
    bool holdPinch_[2] = {false, false};
    vec3 handPinchPt_[2];
    bool handPinchOk_[2] = {false, false};
    float handFist_[2] = {0, 0};
    vec3 holdAnchor(int h, const HandInput& hi) const { return holdPinch_[h] ? handPinchPt_[h] : hi.grip.p; }
    vec3 propHoldOff_[2];
    float propHoldYaw_[2] = {0, 0};

    JobPool* pool_ = nullptr;
    Rng rng_{1234};
    int placingHand_ = 1;
    bool prevUse_[2] = {false, false}, prevGrab_[2] = {false, false}, prevPrimary_[2] = {false, false};
    bool placeRelease_ = false;   // MOVE was pressed with a trigger: it lets go before the table can be set down
    float playTime_ = 0;
    int residentsSeen_ = -1;        // residents when last looked (-1: not yet): the first to move in is explained
    float residentTeachT_ = 0;      // seconds left of that explanation
    int residentKindAt_ = 0;        // pets and hand feeds when it began (one more ends it)
    bool firstGrab_ = false;
    float sinceGrab_ = 0;
    int lastGrabbedKind_ = 0;
    vec3 prevHandSim_[2];
    bool prevHandValid_[2] = {false, false};
    std::vector<float> zb_;
    std::vector<float> roof_;   // a bare hand's whole underside (handContact): earth it displaces does not land under it
    float castleV0_ = 1, healthClock_ = 0, waveSettle_ = 0, wavePhase_ = 0, settleT_ = 0;
    float swellT_ = 3.f, swellOn_ = 0;
    uint32_t seed_ = 7;
    void pushProps(vec3 simP, vec3 simV, float r);
};
