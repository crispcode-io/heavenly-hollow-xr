// Everything on the sand that isn't sand: boulders (meshed and baked into the sim's rock layer),
// vegetation and shells (instanced; they live and die with the sand under them), and props that
// sit on the sand or float on the water.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>
#include "core/math.h"
#include "game/meshes.h"
#include "game/obstacles.h"
#include "sim/particles.h"
#include "sim/terrain.h"

class SandSim;

enum class DecorKind : uint8_t {
    Grass, ShrubWhite, ShrubOrange, ShrubYellow, Seagrass, CoralPink, CoralOrange, Shell, ShellPink, Starfish,
    Sunbell, BerryBush, Cactus, Frostbloom, Reed,   // garden plants, grown from seed
    Oak, Mulberry, Chestnut, Moonflower,            // Ring II (2026-11-16): drawn from the world kit's models
    Apple,                                          // Ring III
    Lotus,                                          // Ring IV: grows in water, floats on it
    Bamboo, Rice,                                   // Ring V (rice grows in a flooded bed)
    Parasol,                                        // the phoenix's tree (legends)
    CucumberVine,
    Count
};

// Seeds: what the pouch drops. Each needs its own ground.
enum class SeedKind : uint8_t { Grass, Sunbell, Berry, Cactus, Frostbloom, Reed, Acorn, Mulberry, Chestnut, Moonflower, Apple, Lotus, Bamboo, Rice, Parasol, Cucumber, Count };
constexpr int kPhysicalSeedKinds = int(SeedKind::Cucumber); // Legacy packets in non-garden sandbox layouts.
constexpr int kSeedKinds = int(SeedKind::Count);
struct SeedInfo {
    const char* name;    // text keys (game/text.h)
    const char* needs;   // shown while the pouch is held
    DecorKind plant;
    Rgba colour;
};
const SeedInfo& seedInfo(int kind);

constexpr float kSeedRootsAfter = 120.f;   // seconds a seed set down loose on good ground lies before it takes root
struct PlantedSeed {
    float x, z;
    float restY;      // ground height where it came to rest
    float age = 0;    // seconds of good conditions while buried
    uint8_t kind = 0;
    bool buried = false;
    bool inHole = false;   // set down in a hole made for it: it takes twice as fast
    bool told = false;     // the game has marked the moment it was covered
};
constexpr int kDecorKinds = int(DecorKind::Count);
constexpr int kDecorVariants = 3;  // mesh variants per kind

// What a planted thing is waiting for, when it is not growing. Shown as a mark over it: a droplet, a moon, a cross.
enum class PlantNeed : uint8_t { None, Water, Light, Ground };
// How planted things are drawn. The instanced meshes are indexed [kind][draw]. For a plant kind, draws 0..2 are the
// grown plant's three variants and 3..5 its sprout, its leaves and its bud. One more "kind" after the plants holds the
// signs: draw 0 the mound over a seed in the ground, then the three need marks at each of kMarkTiers heights.
constexpr int kSignKind = kDecorKinds;
constexpr int kDecorBuckets = kDecorKinds + 1;
constexpr int kMarkTiers = 6;
constexpr int kDecorDraws = 1 + 3 * kMarkTiers;

struct Decor {
    float x, z;      // sim space
    float yaw, scale;
    float rootY;     // root anchor (the original planting depth for Mac crops)
    float fade;      // 1 alive .. 0 gone
    float tint;      // brightness variation
    uint8_t kind, variant;
    uint8_t state;   // 0 alive, 1 dying, 2 dead, 3 buried (shells: can be dug up again)
    uint8_t health = 0;   // planted things: 0 well, 1 blighted (game/visitors.cpp), 2 never wilts (the Croakle's dew)
    float grow = 1;  // 0 sprout .. 1 full size (planted things grow; scattered ones start grown)
};

struct Prop {
    enum Kind : uint8_t { Umbrella, Ball, Buoy, Boat, Torch, Fence, Hut,
                          Stone, PondStones, LeafPile, NestBox, Perch, Trinket,   // the Ring II world kit (models)
                          Coop, Trough, Ledge, Keepsake,                          // Ring III
                          HollowLog, Nest, Den,                                   // Ring IV
                          Bridge, SteppingStones, Spring, DishStone, Cucumber, Gate, Shrine, ScarredTree,   // the legends
                          Berries, AppleFruit, KindCount } kind;
    uint8_t variant = 0;   // a trinket: marble, bell, button, sea glass; a keepsake: bone, yarn, key
    bool held = false;   // in a hand: the game moves it
    vec3 p;          // sim space
    vec3 v;          // velocity (floating / rolling props)
    float yaw = 0, tilt = 0, spin = 0;
    vec3 spinAxis{1, 0, 0};
    quat q;          // ball orientation
    bool floats = false;
    float radius = 0.01f;
    vec2 anchor{0, 0};   // floating props drift back toward where they were moored
};

class World {
public:
    // Builds rock meshes from the layout's specs and bakes them into t.rock / t.surface.
    // Call before SandSim::loadTerrain.
    void buildRocks(Terrain& t);
    // Scatters vegetation, shells and props over the loaded terrain.
    void populate(const SandSim& sim, const Terrain& t, uint32_t seed, bool castle, vec2 castleAt);
    void update(SandSim& sim, Particles& parts, float dt, float time, bool autoPlantHoles = false);
    void clear();
    // A seed has landed at (x, z).
    // rootLater: set down on ground that suits it, it lies loose kSeedRootsAfter, then takes root (World::update).
    void addSeed(const SandSim& sim, float x, float z, int kind, bool inHole = false, bool rootLater = false);
    int planted = 0;   // seeds that have been covered in ground that suits them (the game marks each one)
    vec2 plantedAt{0, 0};   // where the last of those lies
    bool seedSuits(const SandSim& sim, int kind, float x, float z) const;   // would this seed take here?
    // Adds a prop of the given kind standing at (x, z); returns its index.
    Prop previewProp(const SandSim& sim, Prop::Kind kind, float x, float z) const;
    int addProp(const SandSim& sim, Prop::Kind kind, float x, float z);
    // A planted thing already growing at (x, z), grow 0 .. 1 (scripts and tests: a grown oak without the wait).
    void addPlant(const SandSim& sim, DecorKind kind, float x, float z, float grow);
    std::vector<PlantedSeed> seeds;
    std::optional<PlantedSeed> carriedSeed; // saved at its pickup spot until the player places it
    vec3 carriedSeedPos{};
    PlantNeed plantNeedAt(const SandSim& sim, DecorKind kind, float x, float z) const;
    bool plantOccupies(float x, float z) const;
    bool canSowAt(const SandSim& sim, int seed, float x, float z) const;
    bool daylight = true;
    bool cropsGrowThroughCover = false;
    float decorBaseY(const SandSim& sim, const Decor& d) const;  // visible stem or object base
    // How fast seeds take and plants grow. 1 is the garden's pace (40 s from sprout to flower, 300 s for a tree), which
    // the Nuvlets' wants are timed against; the guided first ten minutes run at 3.
    float growRate = 1;
    // What each planted thing is waiting for (a PlantNeed), index for index with `decor`. Not saved: every update
    // works it out again, with the signs.
    std::vector<uint8_t> decorNeed;
    // What is drawn for seeds in the ground and for plants that are waiting: a mound where a seed lies buried, the
    // sprout it puts up within a second or so of being in ground that suits it (before it is a plant in `decor`), and
    // a mark over any seed or growing plant that lacks something. `kind` and `draw` choose the mesh (see above).
    struct Sign { float x, z, scale, tint; uint8_t kind, draw; };
    std::vector<Sign> signs;
    // A patch of full sun a keeper of light has brought (the Crow's wings): plants there grow twice as fast by day, and
    // grow at night too, and seeds there take twice as fast. Not saved: it lasts a few minutes.
    struct SunPatch { float x, z, r, left; };
    std::vector<SunPatch> sun;
    void addSun(float x, float z, float r, float seconds);
    float sunAt(float x, float z) const;   // 1 inside a patch, else 0
    // What creatures walk round and where flyers sit (game/obstacles.h), rebuilt in update() when the garden changes.
    Obstacles obstacles;
    int sprouted = 0;             // plants grown from seed so far (for hints and goals)

    std::vector<Decor> decor;     // sorted by kind
    std::vector<Prop> props;
    MeshData rockMesh;            // sim space
    bool rocksChanged = true;
    int version = 0;              // bumps when decor changes (instance re-upload)
    int alive = 0;

private:
    uint32_t seed_ = 1;
    std::vector<Sign> signsNext_;
};

// The four stages of a planted thing, told apart at a glance: 0 a sprout, 1 leaves (a tree: a sapling), 2 a bud (a
// tree: a young tree), 3 in flower or full grown. Read from Decor::grow; anything not grown from seed is 3.
int plantStage(const Decor& d);
Prop::Kind ripeProduce(const Decor& plant);
inline bool isProduce(int kind) { return kind == Prop::Cucumber || kind == Prop::Berries || kind == Prop::AppleFruit; }
// Which of its kind's meshes a planted thing is drawn with (see kDecorDraws), and how big.
int decorDraw(const Decor& d, float& scale);
// The mesh for [kind][draw]; empty where there is none (kinds drawn from the world kit's models).
MeshData makeDecorDrawMesh(int kind, int draw);

bool isTree(DecorKind k);
bool isGardenPlant(DecorKind k);
// The world kit's props (stones to keepsakes): they settle on the ground, drop if it is dug away, and stay put when
// sand is heaped over them (a keepsake can be buried).
inline bool isKitProp(int kind) { return kind >= Prop::Stone && kind < Prop::KindCount; }
// A stone or log of the overgrown start (docs/LEVELS.md section 4): carried off the plot it is cleared, and pays.
constexpr uint8_t kMessVariant = 9;
constexpr uint8_t kBigStoneVariant = 10;   // the biggest stone, near the player: the Earthworm is under it
constexpr uint8_t kChipVariant = 11;      // a small chip of stone, tucked beside a slab
inline bool isMess(uint8_t variant) { return variant == kMessVariant || variant == kBigStoneVariant || variant == kChipVariant; }
// How big a piece of mess is drawn (the big stone larger, chips small, slabs a little varied by where they lie).
inline float messScale(const Prop& p) {
    if (p.variant == kBigStoneVariant) return 1.55f;
    if (p.variant == kChipVariant) return 0.42f;
    if (p.kind == Prop::HollowLog) return 1.15f;
    const float h = std::fabs(std::sin(p.anchor.x * 913.f + p.anchor.y * 517.f));
    return 0.80f + 0.40f * h;
}
inline int messXp(const Prop& p) { return p.kind == Prop::HollowLog ? 15 : p.variant == kChipVariant ? 4 : 8; }
// The world kit's models (assets/world/<file>.nuv): Tripo props in the creature file format with one bone.
enum class WorldModel : uint8_t { Oak, Mulberry, Chestnut, Sapling, StoneFlat, StonePond, LeafPile, NestBox, Perch,
                                  MoonflowerBud, MoonflowerBloom, TrinketMarble, TrinketBell, TrinketButton, TrinketGlass,
                                  LanternHouse, Apple, Coop, Trough, Ledge, KeepsakeBone, KeepsakeYarn, KeepsakeKey, Fence,
                                  Lotus, HollowLog, Nest, Den, Bamboo, Rice,
                                  Parasol, Bridge, SteppingStones, Spring, DishStone, Cucumber, Gate, Shrine, ScarredTree,
                                  ToolScoop, ToolBottle, ToolBucket, ToolRake, ToolHoe, ToolShears, ToolPouch, ToolSack, Count };
constexpr int kWorldModels = int(WorldModel::Count);
const char* worldModelFile(int m);
float worldModelHeight(int m);   // metres: how tall the model stands in the garden (full grown, for a tree)
// The model a prop is drawn with, or -1 (code mesh).
int propModel(const Prop& p);
// A planted thing drawn with a model: which, and how tall now (trees go sapling -> grown); -1 if a code mesh.
int decorModel(const Decor& d, bool night, float& height);

// Mesh variant for a decor kind (used by the renderer).
MeshData makeDecorMesh(DecorKind k, int variant);
bool decorUnderwater(DecorKind k);
float decorSway(DecorKind k);
