#include "game/world.h"
#include <algorithm>
#include "core/log.h"
#include "sim/sandsim.h"

bool isGardenPlant(DecorKind k) { return k >= DecorKind::Sunbell && k <= DecorKind::CucumberVine; }

namespace {
inline float sstep(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
float fbm2(float x, float z) { return (valueNoise(x, z) - 0.5f) + 0.5f * (valueNoise(x * 2.1f + 5.f, z * 2.1f - 3.f) - 0.5f); }

// Top envelope of a triangle, rasterised over the cells it covers.
void rasterTop(vec3 a, vec3 b, vec3 c, int nx, int nz, float dx, std::vector<float>& top) {
    float mnx = std::min(a.x, std::min(b.x, c.x)), mxx = std::max(a.x, std::max(b.x, c.x));
    float mnz = std::min(a.z, std::min(b.z, c.z)), mxz = std::max(a.z, std::max(b.z, c.z));
    int i0 = std::max(0, int(std::floor(mnx / dx - 0.5f))), i1 = std::min(nx - 1, int(std::ceil(mxx / dx - 0.5f)));
    int j0 = std::max(0, int(std::floor(mnz / dx - 0.5f))), j1 = std::min(nz - 1, int(std::ceil(mxz / dx - 0.5f)));
    float den = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
    if (std::fabs(den) < 1e-12f) return;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float px = (i + 0.5f) * dx, pz = (j + 0.5f) * dx;
            float w0 = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) / den;
            float w1 = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) / den;
            float w2 = 1 - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
            float y = w0 * a.y + w1 * b.y + w2 * c.y;
            float& t = top[size_t(j) * nx + i];
            if (y > t) t = y;
        }
}

bool isLandPlant(DecorKind k) {
    return k == DecorKind::Grass || k == DecorKind::ShrubWhite || k == DecorKind::ShrubOrange || k == DecorKind::ShrubYellow || isGardenPlant(k);
}
// What this spot lacks for the plant (ground material and moisture): nothing, water, or the right ground. The wrong
// kind of ground is named before a lack of water, since water will not mend it.
PlantNeed lacks(const SandSim& sim, DecorKind k, float x, float z, bool germinating) {
    float dirt = sim.dirtAt(x, z), snow = sim.snowAt(x, z), m = sim.moistureAt(x, z);
    const PlantNeed ok = PlantNeed::None, ground = PlantNeed::Ground, water = PlantNeed::Water;
    switch (k) {
        case DecorKind::Sunbell: case DecorKind::BerryBush: case DecorKind::CucumberVine: case DecorKind::Moonflower: return !(dirt > 0.5f) ? ground : !(m > 0.12f) ? water : ok;
        case DecorKind::Oak: case DecorKind::Mulberry: case DecorKind::Chestnut: case DecorKind::Apple: case DecorKind::Parasol:
            return !(dirt > 0.45f && snow < 0.3f) ? ground : !(m > 0.10f) ? water : ok;
        case DecorKind::Cactus: return dirt < 0.35f && snow < 0.35f && (germinating || m < 0.85f) ? ok : ground;   // too wet is the wrong ground too
        case DecorKind::Frostbloom: return snow > 0.5f ? ok : ground;
        case DecorKind::Lotus: return sim.waterAt(x, z) > 0.003f ? ok : water;
        case DecorKind::Rice: { const float w = sim.waterAt(x, z); return !(dirt > 0.3f && w < 0.010f) ? ground : !(w > 0.0008f) ? water : ok; }
        case DecorKind::Bamboo: return !(dirt > 0.45f && snow < 0.3f) ? ground : !(m > 0.15f) ? water : ok;
        case DecorKind::Reed: return !(snow < 0.3f) ? ground : !(m > 0.5f) ? water : ok;
        default: return ok;
    }
}
// Does this spot suit the plant?
bool suits(const SandSim& sim, DecorKind k, float x, float z, bool germinating) { return lacks(sim, k, x, z, germinating) == PlantNeed::None; }
// Plants whose young stages are drawn here in code: all that grow from seed on land (the lotus and the rice come up
// through water as their own models).
bool stagedInCode(DecorKind k) { return isGardenPlant(k) && k != DecorKind::Lotus && k != DecorKind::Rice; }
// The first stage at which a kind is drawn with its model from the world kit: a tree and the bamboo from the sapling
// on, the moonflower from its bud; 99 for the kinds that are code meshes all the way.
int modelFromStage(DecorKind k) {
    if (k == DecorKind::Moonflower) return 2;
    if (k == DecorKind::Oak || k == DecorKind::Mulberry || k == DecorKind::Chestnut || k == DecorKind::Apple || k == DecorKind::Parasol || k == DecorKind::Bamboo) return 1;
    if (k == DecorKind::Lotus || k == DecorKind::Rice) return 0;
    return 99;
}
// A seed in ground that suits it shows a sprout once it has been there this long (seconds at the garden's pace; the
// mound over it shows at once). It becomes a plant at 5.
constexpr float kSproutAge = 1.0f;
// How high over the ground the marks float: the lowest tier that clears the plant.
constexpr float kMarkTierY[kMarkTiers] = {0.012f, 0.024f, 0.038f, 0.062f, 0.105f, 0.185f};
constexpr float kMarkTint = 1.6f;
bool isShell(DecorKind k) { return k == DecorKind::Shell || k == DecorKind::ShellPink || k == DecorKind::Starfish; }
Rgba decorColor(DecorKind k) {
    switch (k) {
        case DecorKind::Grass: return rgb(0.45f, 0.55f, 0.22f);
        case DecorKind::ShrubWhite: case DecorKind::ShrubOrange: case DecorKind::ShrubYellow: return rgb(0.25f, 0.40f, 0.15f);
        case DecorKind::Seagrass: return rgb(0.18f, 0.45f, 0.28f);
        case DecorKind::CoralPink: return rgb(0.95f, 0.60f, 0.55f);
        case DecorKind::CoralOrange: return rgb(0.95f, 0.60f, 0.30f);
        case DecorKind::Sunbell: return rgb(0.98f, 0.80f, 0.20f);
        case DecorKind::BerryBush: return rgb(0.25f, 0.42f, 0.16f);
        case DecorKind::Cactus: return rgb(0.24f, 0.50f, 0.26f);
        case DecorKind::Frostbloom: return rgb(0.70f, 0.88f, 1.0f);
        case DecorKind::Reed: return rgb(0.36f, 0.52f, 0.22f);
        case DecorKind::Oak: case DecorKind::Mulberry: case DecorKind::Chestnut: case DecorKind::Apple: return rgb(0.30f, 0.42f, 0.30f);
        case DecorKind::Moonflower: return rgb(0.88f, 0.90f, 0.96f);
        default: return rgb(0.95f, 0.88f, 0.76f);
    }
}
}  // namespace

const SeedInfo& seedInfo(int kind) {
    static const SeedInfo infos[kSeedKinds] = {
        {"seed.grass", "seed.grass.needs", DecorKind::Grass, rgb(0.55f, 0.75f, 0.25f)},
        {"seed.sunbell", "seed.sunbell.needs", DecorKind::Sunbell, rgb(0.98f, 0.80f, 0.20f)},
        {"seed.berry", "seed.berry.needs", DecorKind::BerryBush, rgb(0.85f, 0.18f, 0.25f)},
        {"seed.cactus", "seed.cactus.needs", DecorKind::Cactus, rgb(0.30f, 0.62f, 0.32f)},
        {"seed.frostbloom", "seed.frostbloom.needs", DecorKind::Frostbloom, rgb(0.70f, 0.88f, 1.0f)},
        {"seed.reed", "seed.reed.needs", DecorKind::Reed, rgb(0.45f, 0.30f, 0.16f)},
        {"seed.acorn", "seed.tree.needs", DecorKind::Oak, rgb(0.62f, 0.46f, 0.20f)},
        {"seed.mulberry", "seed.tree.needs", DecorKind::Mulberry, rgb(0.42f, 0.22f, 0.45f)},
        {"seed.chestnut", "seed.tree.needs", DecorKind::Chestnut, rgb(0.40f, 0.24f, 0.14f)},
        {"seed.moonflower", "seed.moonflower.needs", DecorKind::Moonflower, rgb(0.86f, 0.90f, 0.98f)},
        {"seed.apple", "seed.tree.needs", DecorKind::Apple, rgb(0.75f, 0.30f, 0.28f)},
        {"seed.lotus", "seed.lotus.needs", DecorKind::Lotus, rgb(0.90f, 0.72f, 0.78f)},
        {"seed.bamboo", "seed.bamboo.needs", DecorKind::Bamboo, rgb(0.55f, 0.75f, 0.45f)},
        {"seed.rice", "seed.rice.needs", DecorKind::Rice, rgb(0.85f, 0.78f, 0.55f)},
        {"seed.parasol", "seed.tree.needs", DecorKind::Parasol, rgb(0.85f, 0.60f, 0.25f)},
        {"seed.cucumber", "seed.cucumber.needs", DecorKind::CucumberVine, rgb(0.95f, 0.82f, 0.39f)},
    };
    return infos[kind < 0 || kind >= kSeedKinds ? 0 : kind];
}

float decorSway(DecorKind k) {
    switch (k) {
        case DecorKind::Grass: return 1.f;
        case DecorKind::ShrubWhite: case DecorKind::ShrubOrange: case DecorKind::ShrubYellow: case DecorKind::BerryBush: return 0.35f;
        case DecorKind::Seagrass: return 2.f;
        case DecorKind::Sunbell: case DecorKind::Frostbloom: return 0.7f;
        case DecorKind::Reed: return 0.9f;
        default: return 0.f;
    }
}

bool World::seedSuits(const SandSim& sim, int kind, float x, float z) const {
    return suits(sim, seedInfo(kind).plant, x, z, true);
}

PlantNeed World::plantNeedAt(const SandSim& sim, DecorKind kind, float x, float z) const {
    return lacks(sim, kind, x, z, false);
}

bool World::plantOccupies(float x, float z) const {
    for (const auto& s : seeds)
        if (std::hypot(s.x-x,s.z-z) < .012f) return true;
    for (const auto& d : decor)
        if (d.state == 0 && isGardenPlant(DecorKind(d.kind)) && std::hypot(d.x-x,d.z-z) < .012f) return true;
    return false;
}

bool World::canSowAt(const SandSim& sim, int seed, float x, float z) const {
    const DecorKind kind = seedInfo(seed).plant;
    if (!sim.inside(x,z)) return false;
    if (kind == DecorKind::Lotus || kind == DecorKind::Rice) return seedSuits(sim, seed, x, z);
    if (sim.waterAt(x,z) > .003f || sim.sandAt(x,z) <= sim.rockAt(x,z) + .001f) return false;
    if (kind != DecorKind::Frostbloom && sim.snowAt(x,z) > .5f) return false;
    if (kind == DecorKind::Reed || kind == DecorKind::Cactus) return lacks(sim,kind,x,z,false) == PlantNeed::None;
    return lacks(sim, kind, x, z, true) != PlantNeed::Ground;
}

Prop::Kind ripeProduce(const Decor& plant) {
    if (plant.state != 0 || plant.health == 1 || plantStage(plant) != 3) return Prop::KindCount;
    switch (DecorKind(plant.kind)) {
        case DecorKind::BerryBush: case DecorKind::Mulberry: return Prop::Berries;
        case DecorKind::Apple: return Prop::AppleFruit;
        case DecorKind::CucumberVine: return Prop::Cucumber;
        default: return Prop::KindCount;
    }
}

float World::decorBaseY(const SandSim& sim, const Decor& d) const {
    if (cropsGrowThroughCover && isGardenPlant(DecorKind(d.kind))) return sim.sandAt(d.x, d.z);
    return d.rootY;
}

void World::addSeed(const SandSim& sim, float x, float z, int kind, bool inHole, bool rootLater) {
    if (seeds.size() >= 240) seeds.erase(seeds.begin());
    PlantedSeed s;
    s.x = x; s.z = z;
    s.restY = sim.sandAt(x, z);
    s.kind = uint8_t(kind);
    s.inHole = inHole;
    if (rootLater && !inHole) s.age = -kSeedRootsAfter;
    seeds.push_back(s);
}

Prop World::previewProp(const SandSim& sim, Prop::Kind kind, float x, float z) const {
    Prop p{kind};
    x = clampf(x, 0.02f, sim.width() - 0.02f);
    z = clampf(z, 0.02f, sim.depth() - 0.02f);
    p.p = {x, sim.sandAt(x, z), z};
    p.q = quat();
    if (kind == Prop::Ball) { p.radius = 0.018f; p.p.y += p.radius; }
    if (kind == Prop::Buoy || kind == Prop::Boat) { p.floats = true; p.radius = kind == Prop::Boat ? 0.02f : 0.009f; p.anchor = {x, z}; }
    if (kind == Prop::Umbrella) p.tilt = 0.12f;
    if (kind == Prop::Trinket || kind == Prop::Keepsake) {   // each new one is the next of the set
        int n = 0;
        for (const Prop& q : props) n += q.kind == kind ? 1 : 0;
        p.variant = uint8_t(n % (kind == Prop::Trinket ? 4 : 3));
    }
    return p;
}

int World::addProp(const SandSim& sim, Prop::Kind kind, float x, float z) {
    props.push_back(previewProp(sim, kind, x, z));
    return int(props.size()) - 1;
}

void World::addPlant(const SandSim& sim, DecorKind kind, float x, float z, float grow) {
    Decor d;
    d.x = x; d.z = z;
    d.yaw = hash2(int(x * 9000), int(z * 9000)) * 6.283f;
    d.scale = 0.95f + 0.15f * hash2(int(x * 4000), int(z * 4000));
    d.rootY = sim.sandAt(x, z);
    d.fade = 1; d.tint = 1;
    d.kind = uint8_t(kind);
    d.variant = uint8_t(int(x * 1000 + z * 777) % kDecorVariants);
    d.state = 0;
    d.grow = clampf(grow, 0.06f, 1.f);
    decor.push_back(d);
    std::stable_sort(decor.begin(), decor.end(), [](const Decor& a, const Decor& b) { return a.kind < b.kind; });
    ++version;
}

bool isTree(DecorKind k) { return k == DecorKind::Oak || k == DecorKind::Mulberry || k == DecorKind::Chestnut || k == DecorKind::Apple || k == DecorKind::Parasol; }

const char* worldModelFile(int m) {
    static const char* files[kWorldModels] = {"oak", "mulberry", "chestnut", "sapling", "stone_flat", "stone_pond", "leafpile",
                                              "nestbox", "perch", "moonflower_bud", "moonflower_bloom", "trinket_marble",
                                              "trinket_bell", "trinket_button", "trinket_glass", "lanternhouse", "apple", "coop",
                                              "trough", "ledge", "keepsake_bone", "keepsake_yarn", "keepsake_key", "fence",
                                              "lotus", "hollowlog", "nest", "den", "bamboo", "rice",
                                              "parasol", "bridge", "steppingstones", "spring", "dishstone", "cucumber", "gate", "shrine",
                                              "scarredtree", "tool_scoop", "tool_bottle", "tool_bucket", "tool_rake", "tool_hoe",
                                              "tool_shears", "tool_pouch", "tool_sack"};
    return m >= 0 && m < kWorldModels ? files[m] : "";
}

float worldModelHeight(int m) {
    // The garden is 72 x 44 to 160 x 88 cm and Nuvlets are 3 to 11 cm: a grown oak stands about three owls tall.
    static const float h[kWorldModels] = {0.18f, 0.15f, 0.17f, 0.07f, 0.020f, 0.030f, 0.040f, 0.14f, 0.12f, 0.065f, 0.07f,
                                          0.006f, 0.020f, 0.005f, 0.012f, 0.17f,
                                          0.16f, 0.12f, 0.04f, 0.12f, 0.010f, 0.018f, 0.004f, 0.05f,
                                          0.06f, 0.05f, 0.035f, 0.06f, 0.16f, 0.06f,
                                          0.20f, 0.06f, 0.018f, 0.04f, 0.012f, 0.012f, 0.14f, 0.12f, 0.16f,
                                          0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};   // tools: fitted to their frames, not to a height
    return m >= 0 && m < kWorldModels ? h[m] : 0.f;
}

int propModel(const Prop& p) {
    switch (p.kind) {
        case Prop::Stone: return int(WorldModel::StoneFlat);
        case Prop::PondStones: return int(WorldModel::StonePond);
        case Prop::LeafPile: return int(WorldModel::LeafPile);
        case Prop::NestBox: return int(WorldModel::NestBox);
        case Prop::Perch: return int(WorldModel::Perch);
        case Prop::Trinket: return int(WorldModel::TrinketMarble) + (p.variant & 3);
        case Prop::Coop: return int(WorldModel::Coop);
        case Prop::Trough: return int(WorldModel::Trough);
        case Prop::Ledge: return int(WorldModel::Ledge);
        case Prop::Keepsake: return int(WorldModel::KeepsakeBone) + std::min(2, int(p.variant));
        case Prop::Fence: return int(WorldModel::Fence);
        case Prop::HollowLog: return int(WorldModel::HollowLog);
        case Prop::Nest: return int(WorldModel::Nest);
        case Prop::Den: return int(WorldModel::Den);
        case Prop::Bridge: return int(WorldModel::Bridge);
        case Prop::SteppingStones: return int(WorldModel::SteppingStones);
        case Prop::Spring: return int(WorldModel::Spring);
        case Prop::DishStone: return int(WorldModel::DishStone);
        case Prop::Cucumber: return int(WorldModel::Cucumber);
        case Prop::Gate: return int(WorldModel::Gate);
        case Prop::Shrine: return int(WorldModel::Shrine);
        case Prop::ScarredTree: return int(WorldModel::ScarredTree);
        default: return -1;
    }
}

int plantStage(const Decor& d) {
    const DecorKind k = DecorKind(d.kind);
    if (!isGardenPlant(k)) return 3;
    const float g = d.grow;
    if (isTree(k)) return g < 0.12f ? 0 : g < 0.5f ? 1 : g < 0.85f ? 2 : 3;
    return g < 0.25f ? 0 : g < 0.55f ? 1 : g < 0.85f ? 2 : 3;
}

int decorDraw(const Decor& d, float& scale) {
    const DecorKind k = DecorKind(d.kind);
    const int st = plantStage(d);
    scale = d.scale * (0.12f + 0.88f * d.grow);
    if (st >= 3 || !stagedInCode(k) || st >= modelFromStage(k)) return d.variant;
    // Within a stage it swells; at the end of it, it changes shape.
    static const float lo[2][4] = {{0.f, 0.25f, 0.55f, 0.85f}, {0.f, 0.12f, 0.5f, 0.85f}};
    const float* b = lo[isTree(k) ? 1 : 0];
    scale = d.scale * (0.8f + 0.4f * clampf((d.grow - b[st]) / (b[st + 1] - b[st]), 0.f, 1.f));
    return kDecorVariants + st;
}

MeshData makeDecorDrawMesh(int kind, int draw) {
    if (kind == kSignKind) {
        if (draw == 0) return makeSeedMound();
        const int n = draw - 1;
        return n < 3 * kMarkTiers ? makeNeedMark(1 + n / kMarkTiers, kMarkTierY[n % kMarkTiers]) : MeshData{};
    }
    const DecorKind k = DecorKind(kind);
    if (draw < kDecorVariants) return makeDecorMesh(k, draw);
    const int st = draw - kDecorVariants;
    if (st >= 3 || !stagedInCode(k) || st >= modelFromStage(k)) return {};
    switch (k) {
        case DecorKind::CucumberVine: return st == 0 ? makePlantStage(0, 0, rgb(.46f,.73f,.23f)) : makeCucumberVine(st, 0);
        case DecorKind::BerryBush: return makePlantStage(1, st, rgb(0.90f, 0.26f, 0.24f));
        case DecorKind::Cactus: return makePlantStage(2, st, rgb(0.98f, 0.45f, 0.62f));
        case DecorKind::Frostbloom: return makePlantStage(3, st, rgb(0.72f, 0.90f, 1.0f));
        case DecorKind::Reed: return makePlantStage(4, st, rgb(0.42f, 0.26f, 0.14f));
        case DecorKind::Bamboo: return makePlantStage(4, st, rgb(0.55f, 0.75f, 0.45f));
        case DecorKind::Moonflower: return makePlantStage(0, st, rgb(0.88f, 0.90f, 0.96f));
        default: return makePlantStage(0, st, k == DecorKind::Sunbell ? rgb(0.99f, 0.82f, 0.16f) : rgb(0.46f, 0.78f, 0.24f));
    }
}

namespace {
// How tall a planted thing stands now (for the mark over it).
float plantTop(const Decor& d) {
    float h = 0;
    if (decorModel(d, false, h) >= 0) return h;
    float sc;
    const int dr = decorDraw(d, sc);
    if (dr >= kDecorVariants) { static const float top[3] = {0.011f, 0.022f, 0.032f}; return top[dr - kDecorVariants] * sc; }
    switch (DecorKind(d.kind)) {
        case DecorKind::Sunbell: return 0.038f * sc;
        case DecorKind::Reed: return 0.060f * sc;
        case DecorKind::CucumberVine: return .036f * sc;
        case DecorKind::BerryBush: return 0.030f * sc;
        default: return 0.027f * sc;
    }
}
uint8_t markDraw(PlantNeed need, float top) {
    int tier = kMarkTiers - 1;
    for (int t = kMarkTiers - 1; t >= 0; --t)
        if (kMarkTierY[t] >= top + 0.002f) tier = t;
    return uint8_t(1 + (int(need) - 1) * kMarkTiers + tier);
}
}  // namespace

// A tree is a sprout, then a sapling for the rest of the first half of its growth, then the grown tree, which keeps
// filling out. (The sprout, and a moonflower's sprout and leaves, are code meshes: see decorDraw.)
int decorModel(const Decor& d, bool night, float& height) {
    const DecorKind k = DecorKind(d.kind);
    if (stagedInCode(k) && plantStage(d) < modelFromStage(k)) return -1;
    if (isTree(k)) {
        const int grown = k == DecorKind::Oak ? int(WorldModel::Oak) : k == DecorKind::Mulberry ? int(WorldModel::Mulberry)
                        : k == DecorKind::Apple ? int(WorldModel::Apple) : k == DecorKind::Parasol ? int(WorldModel::Parasol)
                        : int(WorldModel::Chestnut);
        if (d.grow < 0.5f) {
            height = worldModelHeight(int(WorldModel::Sapling)) * (0.3f + 0.7f * d.grow / 0.5f) * d.scale;
            return int(WorldModel::Sapling);
        }
        height = worldModelHeight(grown) * (0.55f + 0.45f * (d.grow - 0.5f) / 0.5f) * d.scale;
        return grown;
    }
    if (k == DecorKind::Bamboo || k == DecorKind::Rice) {
        const int m = k == DecorKind::Bamboo ? int(WorldModel::Bamboo) : int(WorldModel::Rice);
        height = worldModelHeight(m) * (0.25f + 0.75f * d.grow) * d.scale;
        return m;
    }
    if (k == DecorKind::Lotus) {
        height = worldModelHeight(int(WorldModel::Lotus)) * (0.3f + 0.7f * d.grow) * d.scale;
        return int(WorldModel::Lotus);
    }
    if (k == DecorKind::Moonflower) {
        const bool open = night && d.grow > 0.9f && d.health != 1;
        const int m = open ? int(WorldModel::MoonflowerBloom) : int(WorldModel::MoonflowerBud);
        height = worldModelHeight(m) * (0.2f + 0.8f * d.grow) * d.scale;
        return m;
    }
    return -1;
}

bool decorUnderwater(DecorKind k) { return k == DecorKind::Seagrass || k == DecorKind::CoralPink || k == DecorKind::CoralOrange; }

MeshData makeDecorMesh(DecorKind k, int v) {
    switch (k) {
        case DecorKind::Grass: return makeGrassClump(uint32_t(v + 1));
        case DecorKind::ShrubWhite: return makeShrub(uint32_t(v + 10), rgb(0.97f, 0.96f, 0.92f), 26);
        case DecorKind::ShrubOrange: return makeShrub(uint32_t(v + 13), rgb(0.98f, 0.60f, 0.16f), 22);
        case DecorKind::ShrubYellow: return makeShrub(uint32_t(v + 16), rgb(0.98f, 0.84f, 0.24f), 22);
        case DecorKind::Seagrass: return makeSeagrass(uint32_t(v + 20));
        case DecorKind::CoralPink: return makeCoral(uint32_t(v + 30), rgb(0.80f, 0.42f, 0.44f), rgb(1.0f, 0.74f, 0.66f));
        case DecorKind::CoralOrange: return makeCoral(uint32_t(v + 40), rgb(0.86f, 0.44f, 0.20f), rgb(1.0f, 0.72f, 0.40f));
        case DecorKind::Shell: return makeShell(rgb(0.95f, 0.88f, 0.76f));
        case DecorKind::ShellPink: return makeShell(rgb(0.96f, 0.70f, 0.64f));
        case DecorKind::Starfish: return makeStarfish(rgb(0.92f, 0.36f, 0.18f));
        case DecorKind::Sunbell: return makeFlower(uint32_t(v + 50), rgb(0.99f, 0.82f, 0.16f), rgb(0.55f, 0.30f, 0.10f), 0.030f + 0.004f * v, false);
        case DecorKind::CucumberVine: return makeCucumberVine(3, v);
        case DecorKind::BerryBush: return makeShrub(uint32_t(v + 60), rgb(0.88f, 0.14f, 0.22f), 18);
        case DecorKind::Cactus: return makeCactus(uint32_t(v + 70));
        case DecorKind::Frostbloom: return makeFlower(uint32_t(v + 80), rgb(0.72f, 0.90f, 1.0f), rgb(0.95f, 0.98f, 1.0f), 0.022f + 0.003f * v, true);
        case DecorKind::Reed: return makeReed(uint32_t(v + 90));
        default: return {};
    }
}

void World::clear() {
    decor.clear();
    props.clear();
    seeds.clear();
    carriedSeed.reset();
    signs.clear();
    decorNeed.clear();
    sun.clear();
    obstacles.clear();
    rockMesh = {};
    rocksChanged = true;
    ++version;
}

void World::buildRocks(Terrain& t) {
    rockMesh = {};
    std::vector<float> top(size_t(t.nx) * t.nz, -1.f);
    for (const RockSpec& s : t.rocks) {
        MeshData r = makeRock(s.seed, s.radii);
        quat q = quat::axisAngle({0, 1, 0}, s.yaw);
        uint32_t base = uint32_t(rockMesh.v.size());
        for (Vertex v : r.v) {
            vec3 p = q.rotate(vec3(v.px, v.py, v.pz)) + s.center;
            vec3 n = q.rotate(vec3(v.nx, v.ny, v.nz));
            v.px = p.x; v.py = p.y; v.pz = p.z;
            v.nx = n.x; v.ny = n.y; v.nz = n.z;
            rockMesh.v.push_back(v);
        }
        for (uint32_t i : r.i) rockMesh.i.push_back(base + i);
        // The sim's rock is the mesh pulled in a little, so the mesh always covers it.
        auto inset = [&](const Vertex& v) {
            vec3 p = q.rotate(vec3(v.px * 0.88f, v.py, v.pz * 0.88f)) + s.center;
            p.y -= 0.0015f;
            return p;
        };
        for (size_t k = 0; k < r.i.size(); k += 3)
            rasterTop(inset(r.v[r.i[k]]), inset(r.v[r.i[k + 1]]), inset(r.v[r.i[k + 2]]), t.nx, t.nz, t.dx, top);
    }
    for (size_t k = 0; k < top.size(); ++k) {
        if (top[k] <= 0) continue;
        t.rock[k] = std::max(t.rock[k], top[k]);
        t.surface[k] = std::max(t.surface[k], top[k]);
        t.bare[k] = std::max(t.bare[k], top[k]);
        if (top[k] > t.seaLevel - 0.003f) t.sea[k] = 0;
    }
    rocksChanged = true;
}

void World::populate(const SandSim& sim, const Terrain& t, uint32_t seed, bool castle, vec2 castleAt) {
    seed_ = seed;
    decor.clear();
    props.clear();
    Rng rng(seed * 747796405u + 1);
    const float W = sim.width(), D = sim.depth(), sl = t.seaLevel;
    const float so = float(seed % 113) * 1.37f;
    const float cell = 0.005f;
    int gx = int(W / cell) + 1, gz = int(D / cell) + 1;
    std::vector<uint8_t> occ(size_t(gx) * gz, 0);
    auto free = [&](float x, float z, int r) {
        int ci = int(x / cell), cj = int(z / cell);
        for (int j = cj - r; j <= cj + r; ++j)
            for (int i = ci - r; i <= ci + r; ++i)
                if (i >= 0 && j >= 0 && i < gx && j < gz && occ[size_t(j) * gx + i]) return false;
        return true;
    };
    auto mark = [&](float x, float z, int r) {
        int ci = int(x / cell), cj = int(z / cell);
        for (int j = cj - r; j <= cj + r; ++j)
            for (int i = ci - r; i <= ci + r; ++i)
                if (i >= 0 && j >= 0 && i < gx && j < gz) occ[size_t(j) * gx + i] = 1;
    };
    auto onRock = [&](float x, float z) { return sim.rockAt(x, z) > 0.0005f && sim.sandAt(x, z) - sim.rockAt(x, z) < 0.004f; };
    auto nearCastle = [&](float x, float z) {
        return castle && (x - castleAt.x) * (x - castleAt.x) + (z - castleAt.y) * (z - castleAt.y) < 0.075f * 0.075f;
    };
    auto add = [&](DecorKind k, float x, float z, float s0, float s1) {
        Decor d;
        d.x = x; d.z = z;
        d.yaw = rng.range(0, 6.2832f);
        d.scale = rng.range(s0, s1);
        d.rootY = sim.sandAt(x, z);
        d.fade = 1;
        d.tint = rng.range(0.85f, 1.15f);
        d.kind = uint8_t(k);
        d.variant = uint8_t(rng.next() % kDecorVariants);
        d.state = 0;
        if (decorUnderwater(k)) {
            // Keep plants below the surface: size them to the water over them.
            float depth = sl - d.rootY;
            d.scale *= clampf(depth / (k == DecorKind::Seagrass ? 0.042f : 0.030f), 0.35f, 1.0f);
        }
        decor.push_back(d);
    };
    // rule: returns acceptance probability for a point.
    // Counts are for the small plot; bigger plots get proportionally more.
    const float areaK = (W * D) / (0.72f * 0.44f);
    auto scatter = [&](DecorKind k, int want, int tries, int space, float s0, float s1, auto rule) {
        int got = 0;
        want = int(want * areaK + 0.5f);
        tries = int(tries * areaK);
        for (int n = 0; n < tries && got < want; ++n) {
            float x = rng.range(0.004f, W - 0.004f), z = rng.range(0.004f, D - 0.004f);
            if (nearCastle(x, z) || onRock(x, z) || !free(x, z, space)) continue;
            float p = rule(x, z);
            if (p <= 0 || rng.uniform() > p) continue;
            add(k, x, z, s0, s1);
            mark(x, z, space);
            ++got;
        }
    };

    if (t.layout == Layout::Garden) {
        // A starter garden: one of each plant where it likes to live, a few props, shells by the pond.
        auto sandy = [&](float x, float z) { return sim.dirtAt(x, z) < 0.3f && sim.snowAt(x, z) < 0.3f; };
        auto lawn = [&](float x, float z) { float g = sim.grassAt(x, z); return g > 0.3f && g < 0.7f; };
        scatter(DecorKind::Shell, 4, 2000, 1, 0.8f, 1.1f, [&](float x, float z) { return sandy(x, z) ? 1.f : 0.f; });
        scatter(DecorKind::ShellPink, 3, 2000, 1, 0.8f, 1.1f, [&](float x, float z) { return sandy(x, z) ? 1.f : 0.f; });
        scatter(DecorKind::ShrubWhite, 3, 3000, 3, 0.7f, 1.0f, [&](float x, float z) { return lawn(x, z) && z < D * 0.5f ? 1.f : 0.f; });
        scatter(DecorKind::ShrubYellow, 2, 3000, 3, 0.7f, 1.0f, [&](float x, float z) { return lawn(x, z) && z < D * 0.5f ? 1.f : 0.f; });
        scatter(DecorKind::Reed, 5, 4000, 1, 0.8f, 1.1f, [&](float x, float z) {
            return sandy(x, z) && sim.moistureAt(x, z) > 0.7f && t.sample(t.water, x, z) < 0.004f ? 1.f : 0.f;
        });
        scatter(DecorKind::Cactus, 2, 3000, 2, 0.9f, 1.2f, [&](float x, float z) { return sandy(x, z) && sim.moistureAt(x, z) < 0.5f ? 1.f : 0.f; });
        scatter(DecorKind::Frostbloom, 3, 3000, 2, 0.9f, 1.2f, [&](float x, float z) { return sim.snowAt(x, z) > 0.8f ? 1.f : 0.f; });
        scatter(DecorKind::Sunbell, 3, 4000, 2, 0.9f, 1.2f, [&](float x, float z) {
            return sim.dirtAt(x, z) > 0.8f && sim.grassAt(x, z) < 0.05f && sim.moistureAt(x, z) > 0.2f && x > W * 0.6f ? 1.f : 0.f;
        });
        auto place = [&](Prop::Kind k, auto ok) {
            for (int n = 0; n < 4000; ++n) {
                float x = rng.range(0.06f, W - 0.06f), z = rng.range(0.05f, D - 0.05f);
                if (onRock(x, z) || !free(x, z, 3) || !ok(x, z)) continue;
                addProp(sim, k, x, z);
                mark(x, z, 3);
                return;
            }
        };
        place(Prop::Hut, [&](float x, float z) { return lawn(x, z) && x > W * 0.45f && z < D * 0.6f; });
        place(Prop::Umbrella, [&](float x, float z) { return sandy(x, z) && t.sample(t.water, x, z) <= 0 && sim.moistureAt(x, z) < 0.7f; });
        place(Prop::Ball, [&](float x, float z) { return lawn(x, z); });
        place(Prop::Torch, [&](float x, float z) { return lawn(x, z) && x < W * 0.45f; });
        place(Prop::Torch, [&](float x, float z) { return lawn(x, z) && x > W * 0.6f; });
        place(Prop::Fence, [&](float x, float z) { return lawn(x, z) && z > D * 0.62f && z < D * 0.68f && x > W * 0.5f && x < W * 0.66f; });
    } else if (!t.seaOn) {
        // Wooden sandbox: just a few treasures to dig up.
        scatter(DecorKind::Shell, 6, 400, 1, 0.9f, 1.2f, [&](float, float) { return 1.f; });
        scatter(DecorKind::ShellPink, 4, 400, 1, 0.9f, 1.2f, [&](float, float) { return 1.f; });
        scatter(DecorKind::Starfish, 2, 400, 2, 0.9f, 1.2f, [&](float, float) { return 1.f; });
    } else {
        auto above = [&](float x, float z) { return sim.sandAt(x, z) - sl; };
        auto dryish = [&](float x, float z) { return sim.moistureAt(x, z) < 0.6f; };
        // Vegetation keeps to the back of the beach, in patches with open sand between them.
        auto patch = [&](float x, float z, float ox, float oz, float lo, float hi) {
            return sstep(lo, hi, fbm2(x * 5.5f + ox, z * 5.5f + oz));
        };
        scatter(DecorKind::ShrubWhite, 14, 3000, 2, 0.6f, 0.95f, [&](float x, float z) {
            return dryish(x, z) ? sstep(0.022f, 0.03f, above(x, z)) * patch(x, z, so, 0, 0.12f, 0.3f) : 0.f;
        });
        scatter(DecorKind::ShrubOrange, 12, 3000, 2, 0.6f, 0.95f, [&](float x, float z) {
            return dryish(x, z) ? sstep(0.022f, 0.03f, above(x, z)) * patch(x, z, -so, 2, 0.12f, 0.3f) : 0.f;
        });
        scatter(DecorKind::ShrubYellow, 12, 3000, 2, 0.6f, 0.95f, [&](float x, float z) {
            return dryish(x, z) ? sstep(0.022f, 0.03f, above(x, z)) * patch(x, z, 7, -so, 0.12f, 0.3f) : 0.f;
        });
        scatter(DecorKind::Grass, 300, 12000, 0, 0.7f, 1.15f, [&](float x, float z) {
            return dryish(x, z) ? sstep(0.016f, 0.028f, above(x, z)) * patch(x, z, so * 0.5f, -1, 0.0f, 0.25f) : 0.f;
        });
        scatter(DecorKind::CoralPink, 70, 6000, 1, 0.9f, 1.7f, [&](float x, float z) {
            float d = -above(x, z);
            return sim.isSea(x, z) ? sstep(0.011f, 0.016f, d) * sstep(0.0f, 0.2f, fbm2(x * 9 + 3, z * 9 + so)) : 0.f;
        });
        scatter(DecorKind::CoralOrange, 60, 6000, 1, 0.9f, 1.7f, [&](float x, float z) {
            float d = -above(x, z);
            return sim.isSea(x, z) ? sstep(0.011f, 0.016f, d) * sstep(0.0f, 0.2f, fbm2(x * 9 - so, z * 9 + 4)) : 0.f;
        });
        scatter(DecorKind::Seagrass, 320, 8000, 0, 0.8f, 1.25f, [&](float x, float z) {
            float d = -above(x, z);
            return sstep(0.005f, 0.008f, d) * (1.f - sstep(0.02f, 0.024f, d)) * sstep(-0.1f, 0.2f, fbm2(x * 8 + so, z * 8 + 9));
        });
        scatter(DecorKind::Shell, 16, 3000, 1, 0.8f, 1.2f, [&](float x, float z) {
            float a = above(x, z);
            return a > -0.008f && a < 0.012f ? 1.f : 0.f;
        });
        scatter(DecorKind::ShellPink, 12, 3000, 1, 0.8f, 1.2f, [&](float x, float z) {
            float a = above(x, z);
            return a > -0.008f && a < 0.012f ? 1.f : 0.f;
        });
        scatter(DecorKind::Starfish, 5, 3000, 2, 0.9f, 1.2f, [&](float x, float z) {
            float a = above(x, z);
            return a > -0.012f && a < 0.004f ? 1.f : 0.f;
        });

        // Props.
        auto findSpot = [&](auto ok) -> vec2 {
            for (int n = 0; n < 4000; ++n) {
                float x = rng.range(0.07f, W - 0.07f), z = rng.range(0.06f, D - 0.06f);
                if (!nearCastle(x, z) && !onRock(x, z) && ok(x, z)) return {x, z};
            }
            return {-1, -1};
        };
        vec2 u = findSpot([&](float x, float z) {
            return above(x, z) > 0.022f && above(x, z) < 0.035f && sim.moistureAt(x, z) < 0.3f && free(x, z, 3);
        });
        if (u.x > 0) {
            Prop p{Prop::Umbrella};
            p.p = {u.x, sim.sandAt(u.x, u.y), u.y};
            p.yaw = rng.range(0, 6.28f);
            p.tilt = 0.12f;
            props.push_back(p);
            mark(u.x, u.y, 3);
        }
        vec2 b = findSpot([&](float x, float z) { return above(x, z) > 0.015f && free(x, z, 3); });
        if (b.x > 0) {
            Prop p{Prop::Ball};
            p.radius = 0.018f;
            p.p = {b.x, sim.sandAt(b.x, b.y) + p.radius, b.y};
            props.push_back(p);
        }
        vec2 by = findSpot([&](float x, float z) { return sim.isSea(x, z) && -above(x, z) > 0.013f; });
        if (by.x > 0) {
            Prop p{Prop::Buoy};
            p.floats = true;
            p.radius = 0.009f;
            p.p = {by.x, sl, by.y};
            p.anchor = by;
            props.push_back(p);
        }
        vec2 bt = findSpot([&](float x, float z) { return sim.isSea(x, z) && -above(x, z) > 0.015f; });
        if (bt.x > 0) {
            Prop p{Prop::Boat};
            p.floats = true;
            p.radius = 0.02f;
            p.p = {bt.x, sl, bt.y};
            p.anchor = bt;
            p.yaw = rng.range(0, 6.28f);
            props.push_back(p);
        }
        for (int k = 0; k < 2; ++k) {
            vec2 tc = findSpot([&](float x, float z) { return above(x, z) > 0.019f && sim.moistureAt(x, z) < 0.3f && free(x, z, 2); });
            if (tc.x < 0) continue;
            Prop p{Prop::Torch};
            p.p = {tc.x, sim.sandAt(tc.x, tc.y), tc.y};
            props.push_back(p);
            mark(tc.x, tc.y, 2);
        }
    }
    for (Prop& p : props) p.q = quat();
    std::stable_sort(decor.begin(), decor.end(), [](const Decor& a, const Decor& b) { return a.kind < b.kind; });
    alive = int(decor.size());
    ++version;
    LOGI("World: %zu decorations, %zu props, %zu rock triangles", decor.size(), props.size(), rockMesh.i.size() / 3);
}

void World::addSun(float x, float z, float r, float seconds) {
    for (SunPatch& p : sun)
        if ((p.x - x) * (p.x - x) + (p.z - z) * (p.z - z) < 0.02f * 0.02f) { p.left = std::max(p.left, seconds); p.r = std::max(p.r, r); return; }
    if (sun.size() >= 16) sun.erase(sun.begin());
    sun.push_back({x, z, r, seconds});
}

float World::sunAt(float x, float z) const {
    for (const SunPatch& p : sun)
        if ((p.x - x) * (p.x - x) + (p.z - z) * (p.z - z) < p.r * p.r) return 1.f;
    return 0.f;
}

void World::update(SandSim& sim, Particles& parts, float dt, float time, bool autoPlantHoles) {
    bool changed = false;
    for (size_t k = 0; k < sun.size();) {
        sun[k].left -= dt;
        if (sun[k].left <= 0) sun.erase(sun.begin() + long(k)); else ++k;
    }
    // Seeds: buried in ground that suits them, they germinate after a few seconds.
    for (size_t k = 0; k < seeds.size();) {
        PlantedSeed& s = seeds[k];
        float h = sim.sandAt(s.x, s.z);
        if (h < s.restY) s.restY = h;                       // the ground under it was dug away: it drops
        // On the tabletop an unsuitable bed leaves the loose packet seed accessible, even as the ground settles.
        if (autoPlantHoles && !s.inHole && !canSowAt(sim,s.kind,s.x,s.z)) s.restY = h;
        // A seed set down on ground that suits it, but not into a hole made for it or under soil, lies loose a while first
        // (2026-11-28, Justin: the Ant's seeds planted themselves before it could come for them): a Nuvlet that eats
        // seeds can find it, and after kSeedRootsAfter it takes root where it lies (addSeed's rootLater: its `age` starts
        // that far below zero and counts up while it lies loose). A seed dropped loose on purpose stays loose.
        else if (autoPlantHoles && !s.inHole && !s.buried && s.age < 0) {
            s.age += dt;
            if (s.age >= 0) { s.inHole = true; s.age = 0; }
        }
        float cover = h - s.restY;
        const bool prepared = autoPlantHoles && s.inHole;
        s.buried = prepared || cover > 0.0025f;
        DecorKind plant = seedInfo(s.kind).plant;
        // A seed set in a hole made for it takes twice as fast, and loose (tilled or dug) ground helps any seed.
        const bool rooted = s.buried || plant == DecorKind::Lotus || plant == DecorKind::Rice;
        const bool good = rooted && (cropsGrowThroughCover || cover < .03f) && (prepared || suits(sim, plant, s.x, s.z, true));
        if (good && s.age < 0) s.age = 0;   // covered while it waited to root: it grows now
        if (good) s.age += dt * growRate * (s.inHole ? 2.f : 1.f) * (sim.looseAt(s.x, s.z) > 0.003f ? 1.5f : 1.f) * (1.f + sunAt(s.x, s.z));
        if (good && !s.told) { s.told = true; ++planted; plantedAt = {s.x, s.z}; }
        if (s.age > 5.f) {
            Decor d;
            d.x = s.x; d.z = s.z;
            d.yaw = float(k) * 2.4f + time;
            d.scale = 0.9f + 0.3f * hash2(int(s.x * 4000), int(s.z * 4000));
            // Dirt can settle after a pour. Keep a Mac crop rooted at the seed's resting depth.
            d.rootY = cropsGrowThroughCover ? s.restY : h;
            d.fade = 1;
            d.tint = 1;
            d.kind = uint8_t(plant);
            d.variant = uint8_t(int(s.x * 1000 + s.z * 777) % kDecorVariants);
            d.state = 0;
            d.grow = s.inHole ? 0.12f : 0.06f;
            decor.push_back(d);
            ++sprouted;
            seeds.erase(seeds.begin() + k);
            changed = true;
            continue;
        }
        ++k;
    }
    Rng rng(uint32_t(time * 1000.f) + 17);
    auto debris = [&](const Decor& d) {
        Rgba c = decorColor(DecorKind(d.kind));
        for (int k = 0; k < 6; ++k) {
            Particle p;
            p.p = {d.x + rng.range(-0.004f, 0.004f), sim.sandAt(d.x, d.z) + 0.004f, d.z + rng.range(-0.004f, 0.004f)};
            p.v = {rng.range(-0.15f, 0.15f), rng.range(0.15f, 0.45f), rng.range(-0.15f, 0.15f)};
            p.vol = 0; p.moist = 0;
            p.size = rng.range(0.0015f, 0.003f);
            p.life = 1.2f;
            p.kind = PKind::Deco;
            p.rgba = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
            parts.spawn(p);
        }
    };
    int live = 0;
    for (Decor& d : decor) {
        DecorKind k = DecorKind(d.kind);
        if (d.state == 2) continue;
        if (d.state == 1) {
            d.fade -= dt * 2.5f;
            if (d.fade <= 0) { d.fade = 0; d.state = 2; }
            changed = true;
            continue;
        }
        float h = sim.sandAt(d.x, d.z);
        const bool growsThroughCover = cropsGrowThroughCover && isGardenPlant(k);
        if (d.grow < 1.f && d.state == 0) {
            // Growing: by day, while the ground still suits it (a cactus grows slowly anywhere dry). A patch of full sun
            // (a keeper of light's) doubles it, and lets it grow at night.
            const float lit = sun.empty() ? 0.f : sunAt(d.x, d.z);
            if ((daylight || lit > 0) && suits(sim, k, d.x, d.z, false)) {
                d.grow = std::min(1.f, d.grow + dt * growRate * (daylight ? 1.f + lit : 1.f) / (k == DecorKind::Cactus ? 60.f : isTree(k) ? 300.f : 40.f));
                if (!growsThroughCover) d.rootY = h;
                changed = true;
            }
        }
        if (isShell(k)) {
            if (d.state == 3) {
                if (h < d.rootY + 0.0025f) { d.state = 0; changed = true; }
                d.fade = std::max(0.f, d.fade - dt * 4);
                continue;
            }
            if (d.fade < 1) { d.fade = std::min(1.f, d.fade + dt * 3); changed = true; }
            float w = sim.waterAt(d.x, d.z);
            vec2 f = sim.flowAt(d.x, d.z);
            float sp = std::sqrt(f.x * f.x + f.y * f.y);
            if (w > 0.002f && sp > 0.22f) {
                d.x = clampf(d.x + f.x * dt * 0.35f, 0.003f, sim.width() - 0.003f);
                d.z = clampf(d.z + f.y * dt * 0.35f, 0.003f, sim.depth() - 0.003f);
                d.yaw += dt * sp * 3.f;
                d.rootY = sim.sandAt(d.x, d.z);
                changed = true;
            }
            if (h < d.rootY) d.rootY = h;
            if (h > d.rootY + 0.0045f) { d.state = 3; changed = true; }
            ++live;
            continue;
        }
        bool die = false, uproot = false;
        if (isLandPlant(k)) {
            float bury = (k == DecorKind::Grass ? 0.016f : 0.012f) * std::max(d.grow, 0.3f);
            if (!growsThroughCover && h > d.rootY + bury * d.scale) die = true;
            if (h < d.rootY - 0.005f) uproot = true;
            float w = sim.waterAt(d.x, d.z);
            if (w > 0.003f) {
                vec2 f = sim.flowAt(d.x, d.z);
                if (f.x * f.x + f.y * f.y > 0.35f * 0.35f) uproot = true;
            }
        } else {
            if (h > d.rootY + 0.010f * d.scale) die = true;
            if (h < d.rootY - 0.008f) uproot = true;
        }
        if (die || uproot) {
            d.state = 1;
            if (uproot) debris(d);
            changed = true;
        } else {
            ++live;
        }
    }
    alive = live;

    // Seeds in the ground and plants that are waiting: what is drawn for them, and why each waiting plant waits.
    signsNext_.clear();
    for (const PlantedSeed& s : seeds) {
        const DecorKind plant = seedInfo(s.kind).plant;
        const bool inWater = plant == DecorKind::Lotus || plant == DecorKind::Rice;   // these take lying in water, not buried
        const float cover = sim.sandAt(s.x, s.z) - s.restY;
        PlantNeed lack = autoPlantHoles && s.inHole ? PlantNeed::None : lacks(sim, plant, s.x, s.z, true);
        if (!cropsGrowThroughCover && cover >= .03f) lack = PlantNeed::Ground;
        const bool taking = (s.buried || inWater) && lack == PlantNeed::None;
        if (s.buried) signsNext_.push_back({s.x, s.z, 1.f, lack == PlantNeed::None ? 1.f : 0.8f, uint8_t(kSignKind), 0});
        if (taking && !inWater && s.age >= kSproutAge)
            signsNext_.push_back({s.x, s.z, 0.6f + 0.25f * clampf((s.age - kSproutAge) / (5.f - kSproutAge), 0.f, 1.f), 1.f, uint8_t(plant), uint8_t(kDecorVariants)});
        if (lack != PlantNeed::None) signsNext_.push_back({s.x, s.z, 1.f, kMarkTint, uint8_t(kSignKind), markDraw(lack, 0.008f)});
    }
    decorNeed.assign(decor.size(), 0);
    if (growRate > 0)
        for (size_t i = 0; i < decor.size(); ++i) {
            const Decor& d = decor[i];
            const DecorKind k = DecorKind(d.kind);
            if (d.state != 0 || !isGardenPlant(k) || d.grow >= 1.f) continue;
            PlantNeed need = lacks(sim, k, d.x, d.z, false);
            // Asleep at night, unless a keeper of light has brought it a patch of sun (it grows there in the dark).
            if (need == PlantNeed::None && !daylight && (sun.empty() || sunAt(d.x, d.z) <= 0)) need = PlantNeed::Light;
            if (need == PlantNeed::None) continue;
            decorNeed[i] = uint8_t(need);
            signsNext_.push_back({d.x, d.z, 1.f, kMarkTint, uint8_t(kSignKind), markDraw(need, plantTop(d))});
        }
    bool same = signsNext_.size() == signs.size();
    for (size_t i = 0; same && i < signs.size(); ++i) {
        const Sign& a = signs[i];
        const Sign& b = signsNext_[i];
        same = a.x == b.x && a.z == b.z && a.scale == b.scale && a.tint == b.tint && a.kind == b.kind && a.draw == b.draw;
    }
    if (!same) { signs.swap(signsNext_); changed = true; }
    if (changed) ++version;

    // Props.
    const float W = sim.width(), D = sim.depth();
    for (Prop& p : props) {
        if (p.held) continue;
        float sand = sim.sandAt(clampf(p.p.x, 0, W), clampf(p.p.z, 0, D));
        float water = sim.waterAt(clampf(p.p.x, 0, W), clampf(p.p.z, 0, D));
        vec2 f = sim.flowAt(clampf(p.p.x, 0, W), clampf(p.p.z, 0, D));
        if (p.kind == Prop::Umbrella || p.kind == Prop::Torch || p.kind == Prop::Fence || p.kind == Prop::Hut) {
            // Planted: follows the sand; topples if the sand under it washes away.
            if (sand < p.p.y - 0.012f || (water > 0.004f && f.x * f.x + f.y * f.y > 0.16f)) p.tilt = std::min(1.45f, p.tilt + dt * 2.5f);
            if (p.tilt > 1.f) p.p.y += (sand - p.p.y) * std::min(1.f, dt * 8.f);  // fallen: lies on the sand
            continue;
        }
        if (isProduce(p.kind) && cropsGrowThroughCover) {
            p.p.y = sand + water;
            continue;
        }
        if (isKitProp(p.kind)) {
            if (sand < p.p.y) p.p.y += (sand - p.p.y) * std::min(1.f, dt * 8.f);   // settles; stays when heaped over
            continue;
        }
        if (p.floats) {
            if (water > 0.004f) {
                float target = sand + water - (p.kind == Prop::Boat ? 0.002f : 0.003f);
                p.p.y += (target - p.p.y) * std::min(1.f, dt * 6.f);
                float wx = std::sin(time * 0.31f + p.p.z * 40.f) * 0.004f, wz = std::cos(time * 0.27f + p.p.x * 40.f) * 0.004f;
                // Drift with the current, but a mooring line pulls it back home.
                float ax = (p.anchor.x - p.p.x) * 0.25f, az = (p.anchor.y - p.p.z) * 0.25f;
                p.v.x += (f.x * 0.6f + wx + ax - p.v.x) * std::min(1.f, dt * 1.5f);
                p.v.z += (f.y * 0.6f + wz + az - p.v.z) * std::min(1.f, dt * 1.5f);
                p.tilt = 0.06f * std::sin(time * 1.7f + p.p.x * 30.f);
            } else {
                p.p.y += (sand - p.p.y) * std::min(1.f, dt * 8.f);
                p.v.x *= 1.f - std::min(1.f, dt * 6.f);
                p.v.z *= 1.f - std::min(1.f, dt * 6.f);
                p.tilt += (0.35f - p.tilt) * std::min(1.f, dt * 3.f);
            }
            p.p.x += p.v.x * dt;
            p.p.z += p.v.z * dt;
            if (p.kind == Prop::Boat) {
                float sp = std::sqrt(p.v.x * p.v.x + p.v.z * p.v.z);
                if (sp > 0.005f) {
                    float want = std::atan2(-p.v.x, -p.v.z);
                    float dy = std::remainder(want - p.yaw, 6.2832f);
                    p.yaw += dy * std::min(1.f, dt * 1.2f);
                }
            } else {
                p.yaw += dt * 0.2f;
            }
        } else if (p.kind == Prop::Ball) {
            const float r = p.radius;
            p.v.y -= 9.81f * dt;
            float floor = sand + r;
            if (water > 0.003f) {
                float target = sand + water + r * 0.35f;
                if (p.p.y < target) {
                    p.v.y += (target - p.p.y) * 120.f * dt;
                    p.v.y *= 1.f - std::min(1.f, dt * 4.f);
                }
                p.v.x += (f.x * 0.8f - p.v.x) * std::min(1.f, dt * 2.f);
                p.v.z += (f.y * 0.8f - p.v.z) * std::min(1.f, dt * 2.f);
            }
            if (p.p.y <= floor) {
                p.p.y = floor;
                if (p.v.y < 0) p.v.y = -p.v.y * 0.25f;
                float e = 0.004f;
                float gx = (sim.sandAt(clampf(p.p.x + e, 0, W), p.p.z) - sim.sandAt(clampf(p.p.x - e, 0, W), p.p.z)) / (2 * e);
                float gz = (sim.sandAt(p.p.x, clampf(p.p.z + e, 0, D)) - sim.sandAt(p.p.x, clampf(p.p.z - e, 0, D))) / (2 * e);
                p.v.x -= gx * 9.81f * 0.7f * dt;
                p.v.z -= gz * 9.81f * 0.7f * dt;
                p.v.x *= 1.f - std::min(1.f, dt * 1.2f);
                p.v.z *= 1.f - std::min(1.f, dt * 1.2f);
                // Come to rest: no endless micro-bounces or creeping on near-level ground.
                if (std::fabs(p.v.y) < 0.06f) p.v.y = 0;
                if (p.v.x * p.v.x + p.v.z * p.v.z < 0.006f * 0.006f && gx * gx + gz * gz < 0.2f * 0.2f) p.v.x = p.v.z = 0;
            }
            p.p += p.v * dt;
            float sp = std::sqrt(p.v.x * p.v.x + p.v.z * p.v.z);
            if (sp > 1e-4f) {
                vec3 axis = normalize(vec3(p.v.z, 0, -p.v.x));
                p.q = normalize(quat::axisAngle(axis, sp * dt / r) * p.q);
            }
        }
        // Stay in the box.
        float r = p.radius;
        if (p.p.x < r) { p.p.x = r; p.v.x = std::fabs(p.v.x) * 0.4f; }
        if (p.p.x > W - r) { p.p.x = W - r; p.v.x = -std::fabs(p.v.x) * 0.4f; }
        if (p.p.z < r) { p.p.z = r; p.v.z = std::fabs(p.v.z) * 0.4f; }
        if (p.p.z > D - r) { p.p.z = D - r; p.v.z = -std::fabs(p.v.z) * 0.4f; }
    }
    obstacles.update(*this, sim, dt);
}
