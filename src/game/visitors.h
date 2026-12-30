// The Nuvlets that come when the garden offers what they want (M1 of docs/game_loop, 2026-11-15).
//
// Every kind is in the species table (game/species.h). Its lure, measured from the real ground, plants and props,
// brings its wisp: a faint cool light that drifts in from the edge, mostly at dusk and in rain, and always within half
// a minute of the lure being met while you play. A wisp blooms into its body after half a minute of contentment, or at
// once when it eats from your hand. A bloomed guest whose home is there settles as a resident: its lantern lights, it
// keeps a home spot and does its job for the garden. Kindness (food from a still hand, slow strokes) builds trust; at
// full trust a resident is a friend that climbs onto a still hand, rides it, and does its job wherever it is set down.
// A resident whose home goes missing turns grey; grey for a whole day, it moves on.
//
// One of each kind. The Hollow opens ring by ring as lanterns are lit (one per resident; the Scuttlebug's burrow
// counts too). Nobody hunts anybody.
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "game/creature_asset.h"
#include "game/creatures.h"
#include "game/obstacles.h"
#include "game/species.h"

struct Visitor {
    // Watch: the Notice stage (docs/LEVELS.md section 3): its wisp waits just past the rim, looking in. Not a guest;
    // it crosses in (Arriving) once it may visit and its visit wants have held.
    enum State : uint8_t { Arriving, Wander, Idle, Eat, Flee, Leaving, Work, ToHand, OnHand, Watch };
    Species sp = 0;
    State state = Arriving;
    vec3 p{0, 0, 0};       // sim space
    float yaw = 0;         // facing: forward is local +Z
    vec2 target{0, 0};
    float t = 0, wait = 2;
    float hopPhase = 0, moving = 0;
    float trust = 0;
    int hand = -1;         // the hand whose seed it is coming for, or that it rides
    AnimState anim;        // body clip + eyelid layer
    float cheer = 0;       // > 0: a happy reaction is due
    float spirit = 1;      // 1 wandering light .. 0 bloomed
    float content = 0;     // seconds it has spent here with its lure met
    bool fed = false;      // a guest has eaten (a slice set down near it, or from a hand): it may settle (2026-11-19)
    bool blooming = false;
    float fresh = -1;      // seconds since it finished blooming, for 8 s (else -1): its newcomer beat, a pop, a ring of light, a look at you
    bool gone = false;
    // Life here.
    bool lanternPaid = false;  // follows this resident into and out of the Lantern House
    bool resident = false; // its home is here: its lantern is lit
    bool friendly = false; // full trust: it rides your hand and takes requests
    float settle = 0;      // seconds a bloomed guest has had its home here
    vec2 home{0, 0};
    float unmet = 0;       // seconds a resident's home has been missing
    float grey = 0;        // 0 .. 1: how far it has gone grey
    float jobIn = 20;      // seconds until it next does its job
    vec2 jobAt{0, 0};
    bool asked = false;    // set down by your hand: it works here now
    float petT = 0, petCool = 0;
    vec3 pickedAt{0, 0, 0};
    float handFor = 0;     // seconds a still hand has been held out to it (friends)
    // Company: they keep clear of each other, greet a neighbour now and then, and a fright spreads to those close by.
    float size = 1;
    float social = 4;
    float faceYaw = 0, faceFor = 0;
    float cheerIn = -1;
    float startle = -1;
    vec3 startleFrom{0, 0, 0};
    bool spook = false;    // tests: something frightens it now
    bool toRest = false;   // carried to the Lantern House: it goes in to sleep this frame
    bool fromHouse = false; // just taken out at a window: it won't go back in until the hand has left the house
    // Going round things (2026-11-16): the way it turned at the last tree or prop (+1 left, -1 right), kept a moment.
    int8_t side = 0;
    float sideFor = 0;
    // Stuck (it has stopped getting closer): a way round from Obstacles::route, walked to first.
    vec2 via{0, 0};
    bool viaOn = false;
    float viaRoom = 1;     // how tight a squeeze its way round allows
    vec2 lastTarget{-1, -1};
    float bestD = 1e9f, stallT = 0;
    // Perching: birds fly up, climbers climb, insects settle on flowers. A perched one is Idle (or Eat) up there; any
    // other state takes it down first (a hop or a short flight clear of what it sat on).
    bool perched = false;
    bool toPerch = false;  // a climber walking to the foot of its tree first
    int perch = -1;        // its spot in world.obstacles.perches (as of perchVer), or -1
    int perchVer = -1;
    vec3 perchAt{0, 0, 0};
    bool flying = false;   // in the air between the ground and a perch
    bool flyToPerch = false;
    vec3 flyFrom{0, 0, 0}, flyTo{0, 0, 0};
    float flyT = 0, flyLen = 1, flyArc = 0;
    State afterFly = Idle; // what it goes on with once it lands
    vec3 watchAt{0, 0, 0}; // Notice: its place on the rim's lip (sim space)
    float glide = 1;       // 0..1: on its way there from where it noticed the garden (flyFrom)
    float unhelped = 0;    // seconds a guest has waited for its meal or its home (3 min: it steps back to the rim)
    float settledFor = 1e9f;   // seconds since it settled here (the lantern's ceremony plays in the first two)
    vec2 afterTarget{0, 0};
};

// What the garden offers, read every two seconds.
struct GardenReading {
    float lawn = 0, tall = 0, pond = 0, soil = 0, damp = 0, dampSoil = 0, sand = 0;   // m^2
    float soilFrac = 0;
    float looseFrac = 0;               // soil that is not dry crust (watered or dug)
    int looseSeeds = 0, flowers = 0, plants = 0, sick = 0, sunbells = 0, reeds = 0, huts = 0, shade = 0;
    bool flowerPair = false;
    // Ring II: the world kit and what stands near what.
    int trees[3] = {0, 0, 0};          // grown (past the sapling) oaks, mulberries, chestnuts
    int grownTrees = 0, saplings = 0, moonflowers = 0, flowerKinds = 0, stones = 0, pondStones = 0, leafPiles = 0;
    int nestBoxes = 0, perches = 0, trinkets = 0, lanternPosts = 0, shrubBlooms = 0, residents = 0;
    bool treeNearPond = false, twoTall = false, perchNearFlowers = false, stoneNearPond = false, leafPileUnderOak = false;
    float drySoil = 0;                 // m^2 of soil that is not damp
    // Ring III: the farmyard.
    int fences = 0, coops = 0, troughs = 0, ledges = 0, keepsakesBuried = 0, apples = 0, towers = 0;
    bool yard = false, fold = false, treeOnLawn = false, treesApart = false, deepPond = false, moat = false, bank = false;
    bool sandByPond = false, troughByHut = false, hutByFence = false;
    float mud = 0, dampSand = 0, steep = 0;   // m^2: soaked soil (a wallow), damp open sand, steep ground
    // Ring IV: the wild edge.
    int logs = 0, nests = 0, dens = 0, lotus = 0, thirsty = 0;
    bool seedsByWater = false, bigResident = false, nestByLedge = false, nestByWater = false, denOnHard = false, denByBank = false;
    bool logByWater = false, lostInWater = false, wallowByPond = false, meadowTrees = false, saplingPond = false, running = false;
    float hard = 0, shallows = 0, tallWest = 0;   // m^2: packed dry dirt nobody has dug, water 0.5-4 mm deep, tall grass on the west edge
    // Ring V: far shores.
    int bamboo = 0, rice = 0, young = 0;
    bool treesRow = false, rockInWater = false, stoneOnSand = false, snowByWater = false, sandByWaterDry = false, hutOrLog = false;
    float paddy = 0, dryLawn = 0, drySand = 0, snow = 0;   // m^2: flooded dirt, lawn gone dry, dry open sand, snow
    // The legends: their shrines and what summons them.
    int parasols = 0, stepping = 0, springs = 0, gates = 0, shrines = 0, scarredTrees = 0, friends = 0;
    bool bridgeOverWater = false, hutLantern = false, cucumberInWater = false, dishInWater = false, flowerByGate = false, afterRain = false;
};

class Visitors {
public:
    static constexpr int kMax = 24;   // the headset's budget for creatures on the table
    std::vector<Visitor> list;
    std::vector<uint8_t> lureMet, stayMet;   // per species, as last measured
    GardenReading reading;
    bool forageGarden = false; // Garden guests can find their meal anywhere on the plot
    std::string guide;     // the card: lanterns, the open kinds, what each wants, who is here
    // The guide's picture card (2026-11-18, docs/PLAYER_PATH_PLAN.md step 5): the next kinds to come, nearest to ready
    // first (up to three), as writeGuide ranks them for the short card.
    std::vector<int> guideKinds;
    bool guideFull = false;   // the whole list; otherwise the short card (who lives here, the next three to come)
    bool noLeaving = false; // tests: visitors stay even when a want goes unmet
    int onlyRing = 0;       // tests: only this ring's kinds may come (the ring tests keep the other rings out)
    int lanterns = 0, ring = 1;
    int critterHomes = 0;   // set by the game: Scuttlebugs with a burrow (their lanterns count too)
    // The Lantern House (2026-11-16): residents asleep on the bench, off the table. Their lanterns stay lit and their
    // homes are not needed while they sleep. One goes in when it is carried to the door on a hand; one comes out onto a
    // still hand held at its window (the first twelve have windows; the rest move up as places come free).
    std::vector<Visitor> resting;
    int rested = 0, woken = 0;   // counters for hints and tests
    bool tableFull() const { return int(list.size()) >= kMax; }
    bool restNow(size_t i);      // tests and the game: send list[i] (a resident) in to sleep
    bool wakeNow(size_t r, const SandSim& sim, vec2 at);   // tests: resting[r] back onto the table at at
    // Counters the game watches for banners, chimes and hints.
    int arrivals = 0, fedEvents = 0, blooms = 0, settled = 0, befriended = 0, movedOn = 0, jobsDone = 0, petted = 0;
    Species lastEventSp = kNoSpecies;
    // The welcome rules (2026-11-19, docs/PLAYER_PATH_PLAN.md step 8; before, every met want filled the garden at once):
    // a want has to hold lureHold seconds before its wisp is invited; one guest at a time; at least arrivalGap seconds
    // between arrivals (longer as lanterns light, halved at dusk); a guest blooms after bloomAfter seconds with what it
    // wants, has to eat once (needFood), and settles after settleAfter seconds with its home there.
    float lureHold = 45;
    float arrivalGap = 90;
    bool fastStart = true;  // the first two welcomes: 20 s hold, 60 s gap, 25 s bloom, 35 s settle (tests switch it off)
    bool needFood = true;
    bool troublesOn = true;     // random wilting (the gardener's path: from its level)
    bool keepSick = false;      // the scripted sick bed waits for the Ladybird (it does not die)
    bool crustCounts = false;   // the overgrown start: dry crust is not bare soil to a digger (the game sets it)
    bool soilFood = true;   // soil-eaters (the Earthworm) eat a scoop of soil poured beside them (the game opens it at the Food level)
    vec2 soilPourAt{-1, -1};   // the game's last scoop of soil, and how long ago
    float soilPourAge = 1e9f;
    bool oneGuest = true;
    float bloomAfter = 45;
    float settleAfter = 60; // seconds a bloomed, fed guest needs its home before it settles
    bool early() const { return fastStart && levelGate && lanterns < 2; }   // the gardener's path only
    float nextArrival = 0;  // seconds before the garden may invite anyone (the gap)
    std::vector<size_t> eaten;   // produce prop indices claimed this frame, removed after all visitors act
    std::vector<vec3> eatenSeeds;   // where guests ate a seed lying on the ground this frame: the game takes it
    bool guestHere() const;
    float greyAfter = 60, moveOnAfter = 720;
    static constexpr int kLegendLanterns = 20;   // the legends' ring (6) opens at twenty lanterns
    bool ringOpen(int r) const { return r >= 6 ? lanterns >= kLegendLanterns : r <= ring; }
    // The gardener's path (docs/LEVELS.md): with levelGate on, a kind may come once its level is reached (kindOpen, set
    // by the game from its Progress each frame) instead of when its ring's lanterns are lit.
    bool levelGate = false;
    std::vector<uint8_t> kindOpen;
    bool kindOpenNow(int k) const {
        if (levelGate) return size_t(k) < kindOpen.size() && kindOpen[size_t(k)];
        return ringOpen(speciesDef(Species(k)).ring);
    }
    // With levelGate: kindOpen is "may notice" (its level, and its notice want met); kindVisit is "may cross the rim"
    // (its visit level). Noticed kinds wait at the edge (Watch), at most maxWatch at once; a kind crosses only from there.
    std::vector<uint8_t> kindVisit;
    int maxWatch = 3;
    int preferKind = -1;    // the pinned wish card's kind: when it is ready it takes the next guest slot
    int notices = 0;        // (tests and the log)
    int noticeFromKind = -1;   // the next notice of this kind starts here (the Earthworm, from under the big stone)
    vec3 noticeFrom{0, 0, 0};
    bool visitOpenNow(int k) const {
        if (levelGate) return size_t(k) < kindVisit.size() && kindVisit[size_t(k)];
        return kindOpenNow(k);
    }
    int watching() const;
    Visitor* watcher(Species s);
    float droughtAfter = 180;   // seconds without rain before it is a drought (tests shorten it)   // a resident's missing home: grey after a minute, gone after a day
    int crowd = 0;          // the crowd benchmark: keep this many Pottles here
    int crowdMix = 0;       // the crowd benchmark: 0 all Pottles, 1 a mix of every kind with a model (one of each, then round again)
    int greetings = 0, frights = 0;
    // Perching and going round things (counters for tests and the log).
    int perchings = 0, hopDowns = 0, detours = 0, stuck = 0, routes = 0;
    float routeMsMax = 0, routeMsSum = 0;   // the slowest search for a way round so far, and all of them
    // The keepers of light and the builders (2026-11-16).
    bool callDawn = false;  // the Chicken has called the morning: the game moves the clock on to sunrise
    struct Mark { vec2 at; int who = -1; int plant = -1; float left = 0; };   // the Owl's silver drops
    std::vector<Mark> marks;
    std::vector<vec2> lined;   // homes the Silk Moth has lined (soft homes draw new residents sooner)
    int crafted[16] = {};      // light and build jobs done, by Craft
    float statMs = 0;
    void update(CritterCtx& c);
    int count(Species s) const;
    bool hasBody(Species s, const CritterCtx& c) const;
    void spawnNow(Species s, const SandSim& sim) { spawn(s, sim); }
    // A resident placed straight at home, bloomed (saved gardens, tests).
    Visitor* placeResident(Species s, const SandSim& sim, vec2 at, float trust);
    void clear();
    void writeGuide();
    void save(FILE* f) const;
    void load(FILE* f, const SandSim& sim);

private:
    void measure(CritterCtx& c);
    bool likes(Species s, const SandSim& sim, float x, float z) const;
    bool pick(Species s, const SandSim& sim, vec2 from, float within, vec2& out);
    void spawn(Species s, const SandSim& sim);
    void watch(Species s, const SandSim& sim);   // its wisp comes to wait just past the rim
    void updateOne(Visitor& v, CritterCtx& c);
    std::vector<vec2> soilMeals_;
    void seekMeal(Visitor& v, CritterCtx& c);
    void life(Visitor& v, CritterCtx& c);
    void doJob(Visitor& v, CritterCtx& c);
    bool craftHere(const Visitor& v) const;   // a craft done where it stands (or sits)
    bool craftTarget(Visitor& v, CritterCtx& c);   // where a craft is done: false if there is nothing to do
    void doCraft(Visitor& v, CritterCtx& c, bool& did);
    void glitter(CritterCtx& c, vec3 at, uint32_t rgb, int n);
    // Perching and flights.
    bool canPerchOn(const Visitor& v, const PerchSpot& s) const;
    int findPerch(const Visitor& v, CritterCtx& c, float within);
    bool goPerch(Visitor& v, CritterCtx& c, float within);   // up to a free perch near it (a climber walks to the foot first)
    int routeBudget_ = 0;   // ways round that may be worked out this frame
    int routeTick_ = 0;
    void flyTo(Visitor& v, vec3 to, bool toPerch, CritterCtx& c);
    void leavePerch(Visitor& v, CritterCtx& c, vec2 toward);
    void markPerches(CritterCtx& c);
    std::vector<uint8_t> perchTaken_;
    const Obstacles* obs_ = nullptr;   // the garden's, while update() runs (picks keep clear of trees and props)
    float handsAway_ = 0;
    float statClock_ = 0;   // seconds without a hand in the garden (the Oakling welcomes you back)
    void animate(Visitor& v, CritterCtx& c, bool walking, float speed);
    void spawnCrowd(const SandSim& sim);
    void meet(CritterCtx& c);
    void blight(CritterCtx& c);
    void buildGrid(const SandSim& sim);
    int nearby(float x, float z, float r, int* out, int cap) const;
    static constexpr float kGridCell = 0.06f;
    int gw_ = 0, gh_ = 0;
    std::vector<int> cellStart_, cellItems_, gridFill_;
    float spookIn_ = 5;
    int crowdNext_ = 0;   // crowdMix: the next kind to bring
    float dryFor_ = 0;   // seconds without rain (a drought after three minutes)
    float sinceRain_ = 1e9f;   // seconds since it last rained hard (the baku comes the night after a storm)
    float houseFor_[2] = {0, 0};   // seconds a still hand has been held at one Lantern House window
    int houseSlotFor_[2] = {-1, -1};
    bool fullNoted_ = false;
    float clock_ = 10;
    float clockAll_ = 0;          // seconds of garden time (turns at the rim)
    std::vector<float> watchedAt_;   // when each kind last began waiting at the rim (-1e9: never)
    std::vector<float> arriveIn_, lacking_;
    std::vector<uint8_t> wasMet_;
    bool wasNight_ = false;
    int dawns_ = 0;
    Rng rng_{4242};
};

// What a kind wants, as pictures (UI atlas sprite names: the NEEDS sheet's, a seed's or a prop's; docs/PLAYER_PATH_PLAN.md
// step 5): to come (its lure) or to stay. Up to three; returns how many. "need_unknown" when no picture fits yet.
int wantPictures(Species s, bool stay, const char* out[3]);
// What a guest eats to settle (docs/LEVELS.md section 8): rich soil, a seed lying on the ground, a slice, or berries.
enum class Meal : uint8_t { Soil, Seed, Slice, Berry };
Meal mealOf(Species s);
// The time of day or weather its wisp comes at, as a picture (tod_night, tod_sunset, tod_dawn), or nullptr for any time.
const char* whenPicture(Species s);
