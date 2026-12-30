// The Nuvlet species table (M1, 2026-11-15): every kind in the cast, read from assets/creatures/species.txt, which
// tools/make_species.py writes from art/recipe/cast.json and docs/game_loop/design.py (the game-loop walkthrough).
//
// A kind's ring says when the Hollow opens to it (lanterns: one per resident; rings at 0, 5, 15, 28 and 42). Its lure
// is what brings its wisp, its stay what makes it settle as a resident, its job what it does for the garden. Each is
// one of a small set of rules, measured from the real ground, plants and props (GardenReading). Kinds whose lure is
// "none" are not coded yet and never arrive.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

using Species = uint8_t;
constexpr Species kNoSpecies = 255;
constexpr int kMaxSpecies = 128;

enum class Gait : uint8_t { Walk, Hop, Slither, Fly };
enum class Lure : uint8_t { None, Critter, DampSoil, SoilDamp, LooseSeeds, Flowers, FlowerPair, SickPlant, LawnSunbell, TallSeeds, PondReed, BareDirt,
                            // Ring II (2026-11-16): trees, stones, leaf piles, perches, trinkets and the hut
                            NightBloom, Tree, Sapling, TallWater, TallStone, TwoTall, DryDirtLawn, PondStones, WarmSand, ShrubBloom,
                            HutResidents, Perch, LeafPile, TreePond, Trinkets, Hut, Residents, FlowerKinds, PondReedClean,
                            // Ring III: the farmyard
                            FencedYard, DeepPond, DampSand, LawnHut, TreesLeaves, Rock, Slope, Keepsake, Damp, RoostFruit,
                            TreesApart, Bank, Castle, Tall, Lawn,
                            // Ring IV: the wild edge
                            Hard, SeedsWater, TallHut, WiltMeadow, BigFruit, FruitTrees, LedgeOpen, BigPond, Shallows, Running,
                            LostInWater, TallEdge, BigPondThirsty, WallowPond, Pond,
                            // Ring V: far shores
                            Bamboo, TreesRow, Paddy, FadedBed, DrySand, SandByWaterDry, RockInWater, SnowWater, DryLawn,
                            SandSprouts, Snow,
                            // the legends
                            Lanterns, Parasol, AfterRain, Cucumber, Troubles, Friends, FlowerGate, Young };
enum class Stay : uint8_t { None, Critter, Same, Shade, Soil, Hut, Flowers, Plants, Lawn, Tall, Pond,
                            Moonflowers, Tree, Reeds, FlowerKinds, Stone, LeafPile, Hollow, Perch, PerchFlowers,
                            Coop, PondLawn, TreeLawn, Mud, Fold, Ledge, HutFence, TroughHut, CastleKeep, SandBank,
                            Den, DenBank, LogWater, MeadowTrees, LedgeNest, NestWater, ShallowsStay, SaplingPond, Bank, Lotus,
                            DeepPond, FruitTree,
                            BambooStay, PaddyStay, Thicket, Sand, SnowWaterStay, HutLog, StoneSand, SnowStay, RockWaterStay,
                            Bridge, Stepping, Spring, HutLantern, DishStone, Gate, Shrine, ScarredTree };
enum class Job : uint8_t { None, Soil, Plant, Wildflowers, Grow, GiftSeed, Heal, Call, Water, Care,
                           Light,    // keepers of time and light: move day and night, sun and shade; warn and recall
                           Build };  // builders: shape trees, lawns, terraces and nests; ferry and carry
// What a keeper of light or a builder does (its cast page's job, docs/cast/<id>.md). In the table: "light.sun".
enum class Craft : uint8_t { None,
    Sun,       // the Crow: where it perches and spreads its wings, that bed gets full sun (grows twice as fast, by night too)
    Dawn,      // the Chicken: its crow calls the sun up before the morning (the night ends at once)
    Bloom,     // the Glowmoth: night flowers it glides over open at once
    Point,     // the Owl: silver drops fall on the bed or resident that needs you most, and glitter till you help
    Recall,    // the Pigeon: every resident that has strayed follows its whistle home (even one leaving)
    Pace,      // the Cricket: everyone in earshot works in time with its song (their jobs come round now)
    Perk,      // the Oakling: beds round its tree perk up (they grow and the ground is damp), and when you come back
    Dusk,      // the Flying Squirrel: its glide tucks the garden in; night visitors come out early
    Silk,      // the Silk Moth: lines the nearest nest or home with silk; soft homes draw new residents sooner
    Prune,     // the Mantis: shapes the nearest tree, which grows a stage and keeps its shape (never wilts)
    Mow,       // the Sheep: crops rough tall grass into smooth lawn
    Terrace,   // the Donkey: lays a low terrace wall of packed soil across the slope
    Ferry,     // the Swan: carries a seed stranded where it can't take to ground across the water where it will
    Paddy,     // the Crane: dances a flooded bed into a neat green paddy of rice
    Rebloom };  // the Tragopan: nips the faded flowers off a bed and it blooms a second time
// How it gets up onto perches: not at all, flying (birds), climbing (tree climbers) or as an insect (flowers too).
enum class Percher : uint8_t { None, Bird, Climb, Insect };
// When its wisp may come (once settled, a resident stays at every hour).
enum class When : uint8_t { Any, Day, Dusk, Night, Rain, Grey, Dawn, Sunshower, Drought };

struct SpeciesDef {
    std::string key;        // cast id: "snail"
    std::string text;       // text key of its name: "species.pottle"; .lure and .stay are its guide lines
    std::string file;       // creature file: assets/creatures/<file>.nuv
    int ring = 1;           // 1..5, 6 = legends
    float height = 0.045f;  // m, standing
    float speed = 0.04f;    // m/s at a walk
    Gait gait = Gait::Walk;
    float hover = 0;        // m above the ground (fliers)
    float shy = 0.16f;      // m: a fast hand this close frightens it
    Lure lure = Lure::None;  float lureArg = 0;
    Stay stay = Stay::None;  float stayArg = 0;
    Job job = Job::None;     float jobArg = 0;
    Craft craft = Craft::None;   // light and build jobs: which
    Percher perch = Percher::None;
    When when = When::Any;
    std::string with;       // a kind that must live here first (the fox needs the Cloverbun), or empty
    int legacyMesh = -1;    // a procedural stand-in body (meshes.cpp makeVisitor), until its model exists
    bool model = false;     // assets/creatures/<file>.nuv exists; it is read the first time the kind is needed
};

// Loads the table (once). Without the file, a built-in table of the six older kinds keeps the game running.
bool loadSpeciesTable();
int speciesCount();
const SpeciesDef& speciesDef(Species s);
Species speciesByKey(const char* key);   // kNoSpecies if unknown
// The ring open at this many lanterns (1..5).
int openRing(int lanterns);
