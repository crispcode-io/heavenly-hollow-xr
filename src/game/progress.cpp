#include "game/progress.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "core/log.h"
#include "game/game.h"

// ---- the tables (docs/LEVELS.md section 6) ----
namespace {
// Tools, by Tool::Kind: Scoop, Bottle, Bucket, Rake, Seeds, Hoe, Shears, Sack.
constexpr int kToolLevel[Game::kTools] = {1, 2, 23, 6, 3, 19, 11, 23};
// Seeds, by SeedKind: Grass, Sunbell, Berry, Cactus, Frostbloom, Reed, Acorn, Mulberry, Chestnut, Moonflower, Apple,
// Lotus, Bamboo, Rice, Parasol.
constexpr int kSeedLevel[kSeedKinds] = {3, 5, 7, 33, 34, 9, 13, 15, 15, 16, 20, 28, 35, 35, 30, 100};
// Props, by Prop::Kind.
constexpr int kPropLevel[Prop::KindCount] = {
    4,    // Umbrella
    8,    // Ball
    32,   // Buoy
    32,   // Boat
    17,   // Torch
    18,   // Fence
    6,    // Hut (Bee and Sparrow live in one)
    11,   // Stone (Cricket)
    14,   // PondStones
    14,   // LeafPile
    15,   // NestBox
    15,   // Perch
    17,   // Trinket
    18,   // Coop
    18,   // Trough
    22,   // Ledge
    20,   // Keepsake
    25,   // HollowLog
    25,   // Nest
    25,   // Den
    20,   // Bridge (the legends' props come with the legends)
    20,   // SteppingStones
    20,   // Spring
    20,   // DishStone
    4,    // Cucumber (food)
    20,   // Gate
    20,   // Shrine
    20,   // ScarredTree
    100, 100, // harvested berries and apples
};
// Each kind's Notice level, by cast key.
struct KindLevel { const char* key; int level; };
constexpr KindLevel kKindLevel[] = {
    // Ring I: the clearing and first beds (docs/LEVELS.md section 6 and appendix A, draft 3)
    {"worm", 1}, {"snail", 3}, {"ant", 5}, {"sparrow", 5}, {"bee", 6}, {"mole", 6}, {"beetle", 7}, {"butterfly", 7}, {"crab", 8},
    {"rabbit", 9}, {"toad", 10},
    // Ring II: pond and meadow
    {"mouse", 11}, {"firefly", 11}, {"cricket", 11}, {"dragonfly", 12}, {"spider", 12}, {"marmot", 12}, {"mantis", 13}, {"gecko", 13},
    {"treefrog", 13}, {"newt", 14}, {"hedgehog", 14}, {"pigeon", 14}, {"owl", 15}, {"lizard", 15}, {"squirrel", 15},
    {"moth", 16}, {"cicada", 16}, {"kabuto", 16}, {"silkmoth", 17}, {"canary", 17}, {"fly", 17},
    // Ring III: farmyard
    {"chicken", 18}, {"crow", 18}, {"sheep", 18}, {"pig", 19}, {"duck", 19}, {"cat", 19}, {"cow", 20}, {"horse", 20},
    {"galago", 20}, {"dog", 21}, {"momonga", 21}, {"bat", 21}, {"goat", 22}, {"pony", 22}, {"beardie", 23},
    {"snake", 24}, {"goose", 24}, {"kingfisher", 24},
    // Ring IV: wild edge
    {"badger", 25}, {"raccoon", 25}, {"wolf", 26}, {"capybara", 26}, {"deer", 26}, {"fox", 27}, {"beaver", 27}, {"otter", 27},
    {"swan", 28}, {"elephant", 28}, {"heron", 28}, {"monkey", 29}, {"parrot", 29}, {"bear", 29}, {"croc", 30}, {"hippo", 30},
    {"lion", 30}, {"eagle", 31},
    // Ring V: far shores
    {"turtle", 32}, {"seal", 32}, {"camel", 33}, {"scorpion", 33}, {"skunk", 33}, {"mammoth", 34}, {"ptarmigan", 34},
    {"penguin", 34}, {"panda", 35}, {"crane", 35}, {"redpanda", 35}, {"pheasant", 36}, {"pangolin", 36},
    // The legends
    {"kappa", 20}, {"baku", 23}, {"shishi", 26}, {"tsuchinoko", 28}, {"phoenix", 30}, {"unicorn", 31}, {"qilin", 33},
    {"baize", 34}, {"raiju", 35}, {"dragon", 36}, {"haetae", 36},
};
// Kinds whose wisp waits at the edge until a later level, when its stay or meal opens (appendix A).
constexpr KindLevel kVisitLevel[] = {{"snail", 4}, {"sparrow", 6}, {"pig", 20}};
constexpr int kFeatureLevel[int(Feature::Count)] = {
    4,    // Turn: the rim grips and arrows
    3,    // Food: rich soil (3), the cucumber slice (4)
    9,    // Lift: both hands raise and tip the garden
    10,   // Helpers: the helpers page
    11,   // Night: night visitors
    12,   // Trouble1: wilting now and then (one scripted sick bed at 7)
    18,   // Requests: friends work where you point
    20,   // SecondOfKind
    20,   // LanternHouse (before the table fills)
    27,   // Dependencies
    13,   // Weather: rain and grey-sky wants (sunshower with Russet at 27, drought at 30)
    22,   // Trouble2: the gloom
    30,   // Trouble3: drought
    32,   // PlacesBeach
    34,   // PlacesIsland
    37,   // Arch
    38,   // LanternNight
};
constexpr int kPlotLevel[4] = {1, 8, 16, 25};
}  // namespace

// Total XP to reach each level (docs/LEVELS.md section 2.2): listed checkpoints, geometric steps between them, and a
// steady rise after 50.
int Progress::xpFor(int level) {
    struct Point { int level, xp; };
    static const Point kPoints[] = {{1, 0}, {2, 60}, {3, 140}, {4, 390}, {5, 760}, {6, 950}, {7, 1300}, {8, 1650}, {9, 2000}, {10, 2400},
                                    {11, 2900}, {12, 3400}, {15, 5300}, {20, 9200}, {25, 14000}, {32, 21500}, {38, 28500}, {50, 49000}};
    constexpr int n = int(sizeof(kPoints) / sizeof(kPoints[0]));
    if (level <= 1) return 0;
    if (level >= kPoints[n - 1].level) return kPoints[n - 1].xp + (level - kPoints[n - 1].level) * 2500;
    for (int k = 1; k < n; ++k)
        if (level <= kPoints[k].level) {
            const Point a = kPoints[k - 1], b = kPoints[k];
            if (level == b.level) return b.xp;
            const double t = double(level - a.level) / double(b.level - a.level);
            return int(std::lround(double(a.xp) * std::pow(double(b.xp) / double(std::max(a.xp, 1)), t)));
        }
    return kPoints[n - 1].xp;
}

float Progress::toNext() const {
    const int a = xpFor(level), b = xpFor(level + 1);
    return b > a ? clampf(float(xp - a) / float(b - a), 0.f, 1.f) : 1.f;
}

int Progress::toolLevel(int k, bool pointerGarden) {
    if (pointerGarden && (k == Tool::Hoe || k == Tool::Rake || k == Tool::Sack)) return kToolLevel[Tool::Seeds];
    return k >= 0 && k < Game::kTools ? kToolLevel[k] : 99;
}
int Progress::seedLevel(int k, bool pointerGarden) {
    if (pointerGarden && k >= 0 && k < kSeedKinds) return kToolLevel[Tool::Seeds];
    return k >= 0 && k < kSeedKinds ? kSeedLevel[k] : 99;
}
int Progress::propLevel(int k) { return k >= 0 && k < Prop::KindCount ? kPropLevel[k] : 99; }
int Progress::featureLevel(Feature f) { return int(f) < int(Feature::Count) ? kFeatureLevel[int(f)] : 99; }
int Progress::plotForLevel(int level) {
    int p = 0;
    for (int k = 0; k < 4; ++k) if (level >= kPlotLevel[k]) p = k;
    return p;
}
int Progress::kindLevel(Species s) {
    static std::vector<int> table;
    if (table.size() != size_t(speciesCount())) {
        table.assign(size_t(speciesCount()), 99);
        for (const KindLevel& kl : kKindLevel) {
            const Species sp = speciesByKey(kl.key);
            if (sp != kNoSpecies && sp < Species(table.size())) table[size_t(sp)] = kl.level;
        }
    }
    return s < Species(table.size()) ? table[size_t(s)] : 99;
}

int Progress::visitLevel(Species s) {
    int lv = kindLevel(s);
    for (const KindLevel& kl : kVisitLevel)
        if (speciesByKey(kl.key) == s) lv = std::max(lv, kl.level);
    return lv;
}

std::vector<Unlock> Progress::unlocksAt(int L, bool pointerGarden) {
    std::vector<Unlock> out;
    for (int k = 0; k < Game::kTools; ++k) if (toolLevel(k, pointerGarden) == L) out.push_back({Unlock::Tool, k});
    for (int k = 0; k < kSeedKinds; ++k) if (!pointerGarden && seedLevel(k) == L) out.push_back({Unlock::Seed, k});
    for (int k = 0; k < Prop::KindCount; ++k) if (kPropLevel[k] == L) out.push_back({Unlock::Prop, k});
    for (int k = 1; k < 4; ++k) if (kPlotLevel[k] == L) out.push_back({Unlock::Plot, k});
    for (int k = 0; k < int(Feature::Count); ++k) if (kFeatureLevel[k] == L) out.push_back({Unlock::Feature, k});
    for (int s = 0; s < speciesCount(); ++s) if (kindLevel(Species(s)) == L) out.push_back({Unlock::Kind, s});
    return out;
}

void Progress::add(int amount, vec3 at, const char* why) {
    if (amount <= 0) return;
    xp += amount;
    if (!pops.empty() && pops.back().t < 1.0f && length(pops.back().at - at) < 0.12f) {
        pops.back().amount += amount;   // one number for one moment (docs/LEVELS.md section 3.1)
        pops.back().t = std::min(pops.back().t, 0.12f);
    } else {
        // One reward at a time (2026-11-19 polish): a new number waits until the one before it has been read (0.7 s),
        // so a moment that pays several ways shows them in turn rather than as a stack of chips. At most three wait.
        float t = 0;
        int waiting = 0;
        for (const Pop& p : pops) if (p.t < 0.7f) { t = std::min(t, p.t - 0.7f); ++waiting; }
        if (waiting >= 3) { pops.back().amount += amount; pops.back().at = at; }
        else pops.push_back({at, amount, t});
    }
    if (pops.size() > 12) pops.erase(pops.begin());
    LOGI("XP: +%d (%s), %d total, level %d", amount, why, xp, level);
    while (xp >= xpFor(level + 1) && level < 99) {
        ++level;
        ++levelUps;
        levelUpT = 0;
        LOGI("Level up: gardener level %d (%d XP); it opens %zu thing(s)", level, xp, unlocksAt(level).size());
    }
}

void Progress::update(float dt) {
    for (size_t k = 0; k < pops.size();) {
        pops[k].t += dt;
        if (pops[k].t > 1.6f) pops.erase(pops.begin() + long(k)); else ++k;
    }
    if (levelUpT >= 0) { levelUpT += dt; if (levelUpT > 9.f) levelUpT = -1; }
}

void Progress::sized(int kinds) {
    for (std::vector<uint8_t>* v : {&noticed, &visited, &settled, &befriended, &residentsOf})
        if (int(v->size()) != kinds) v->resize(size_t(kinds), 0);
}

void Progress::save(const std::string& path) const {
    if (path.empty()) return;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "progress 1\nxp %d\nlevel %d\nbloomed %u\nsprouts %d\nmess %d\nweeds %d\nbeats %u\npath %d\n", xp, level, bloomedKinds, sprouts, messCleared, weedsPulled, beats, onPath ? 1 : 0);
    if (decorSeeded)
        std::fprintf(f, "surfaces %u\npropkinds %u\npropspaid %d\nwatermarks %u\nwaterstart %d\n", surfacesLaid, propKinds, propsPaid, waterMarks, waterStartCm2);
    auto bits = [&](const char* name, const std::vector<uint8_t>& v) {
        std::fprintf(f, "%s", name);
        for (size_t s = 0; s < v.size(); ++s) if (v[s]) std::fprintf(f, " %s:%d", speciesDef(Species(s)).key.c_str(), int(v[s]));
        std::fprintf(f, "\n");
    };
    bits("noticed", noticed); bits("visited", visited); bits("settled", settled); bits("befriended", befriended); bits("residents", residentsOf);
    std::fclose(f);
}

bool Progress::load(const std::string& path) {
    FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "rb");
    if (!f) return false;
    sized(speciesCount());   // (before the per-kind lines: else each kind's firsts are dropped and paid again)
    char line[4096];
    while (std::fgets(line, sizeof(line), f)) {
        char key[32] = {};
        int off = 0;
        if (std::sscanf(line, "%31s%n", key, &off) != 1) continue;
        const std::string k = key;
        const char* rest = line + off;
        if (k == "xp") xp = std::atoi(rest);
        else if (k == "level") level = std::max(1, std::atoi(rest));
        else if (k == "bloomed") bloomedKinds = uint32_t(std::strtoul(rest, nullptr, 10));
        else if (k == "sprouts") sprouts = std::atoi(rest);
        else if (k == "mess") messCleared = std::atoi(rest);
        else if (k == "weeds") weedsPulled = std::atoi(rest);
        else if (k == "beats") beats = uint32_t(std::strtoul(rest, nullptr, 10));
        else if (k == "path") onPath = std::atoi(rest) != 0;
        else if (k == "surfaces") { surfacesLaid = uint32_t(std::strtoul(rest, nullptr, 10)); decorSeeded = true; }
        else if (k == "propkinds") propKinds = uint32_t(std::strtoul(rest, nullptr, 10));
        else if (k == "propspaid") propsPaid = std::atoi(rest);
        else if (k == "watermarks") waterMarks = uint32_t(std::strtoul(rest, nullptr, 10));
        else if (k == "waterstart") waterStartCm2 = std::atoi(rest);
        else {
            std::vector<uint8_t>* v = k == "noticed" ? &noticed : k == "visited" ? &visited : k == "settled" ? &settled : k == "befriended" ? &befriended
                                     : k == "residents" ? &residentsOf : nullptr;
            if (!v) continue;
            char tok[64];
            int n = 0;
            while (std::sscanf(rest, "%63s%n", tok, &n) == 1) {
                rest += n;
                char* colon = std::strchr(tok, ':');
                if (!colon) continue;
                *colon = 0;
                const Species s = speciesByKey(tok);
                if (s != kNoSpecies && s < Species(v->size())) (*v)[size_t(s)] = uint8_t(std::atoi(colon + 1));
            }
        }
    }
    std::fclose(f);
    // The level follows the XP (a table change may move it).
    level = 1;
    while (xp >= xpFor(level + 1) && level < 99) ++level;
    return true;
}
