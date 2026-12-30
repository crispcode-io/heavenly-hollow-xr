#include "game/species.h"
#include <cstdlib>
#include <cstring>
#include "core/assets.h"
#include "core/log.h"

namespace {
std::vector<SpeciesDef> g_table;
bool g_loaded = false;

template <typename E>
E pick(const std::string& s, std::initializer_list<const char*> names, E fallback) {
    int k = 0;
    for (const char* n : names) {
        if (s == n) return E(k);
        ++k;
    }
    LOGW("Species: unknown rule '%s'", s.c_str());
    return fallback;
}

SpeciesDef parse(const std::vector<std::string>& f) {
    SpeciesDef d;
    d.key = f[0]; d.text = f[1]; d.file = f[2];
    d.ring = std::atoi(f[3].c_str());
    d.height = float(std::atof(f[4].c_str())) * 0.01f;
    d.speed = float(std::atof(f[5].c_str()));
    d.gait = pick<Gait>(f[6], {"walk", "hop", "slither", "fly"}, Gait::Walk);
    d.hover = float(std::atof(f[7].c_str()));
    d.shy = float(std::atof(f[8].c_str()));
    d.lure = pick<Lure>(f[9], {"none", "critter", "damp_soil", "soil_damp", "loose_seeds", "flowers", "flower_pair", "sick_plant",
                                "lawn_sunbell", "tall_seeds", "pond_reed", "bare_dirt", "night_bloom", "tree", "sapling", "tall_water",
                                "tall_stone", "two_tall", "dry_dirt_lawn", "pond_stones", "warm_sand", "shrub_bloom", "hut_residents",
                                "perch", "leaf_pile", "tree_pond", "trinkets", "hut", "residents", "flower_kinds", "pond_reed_clean",
                                "fenced_yard", "deep_pond", "damp_sand", "lawn_hut", "trees_leaves", "rock", "slope", "keepsake", "damp",
                                "roost_fruit", "trees_apart", "bank", "castle", "tall", "lawn", "hard", "seeds_water", "tall_hut",
                                "wilt_meadow", "big_fruit", "fruit_trees", "ledge_open", "big_pond", "shallows", "running", "lost_in_water",
                                "tall_edge", "big_pond_thirsty", "wallow_pond", "pond", "bamboo", "trees_row", "paddy", "faded_bed",
                                "dry_sand", "sand_by_water", "rock_in_water", "snow_water", "dry_lawn", "sand_sprouts", "snow",
                                "lanterns", "parasol", "after_rain", "cucumber", "troubles", "friends", "flower_gate", "young"}, Lure::None);
    d.lureArg = float(std::atof(f[10].c_str()));
    d.stay = pick<Stay>(f[11], {"none", "critter", "same", "shade", "soil", "hut", "flowers", "plants", "lawn", "tall", "pond",
                                "moonflowers", "tree", "reeds", "flower_kinds", "stone", "leaf_pile", "hollow", "perch", "perch_flowers",
                                "coop", "pond_lawn", "tree_lawn", "mud", "fold", "ledge", "hut_fence", "trough_hut", "castle_keep", "sand_bank",
                                "den", "den_bank", "log_water", "meadow_trees", "ledge_nest", "nest_water", "shallows", "sapling_pond", "bank",
                                "lotus", "deep_pond", "fruit_tree", "bamboo", "paddy", "thicket", "sand", "snow_water", "hut_log",
                                "stone_sand", "snow", "rock_in_water", "bridge", "stepping", "spring", "hut_lantern", "dish_stone",
                                "gate", "shrine", "scarred_tree"}, Stay::None);
    d.stayArg = float(std::atof(f[12].c_str()));
    // A keeper of light or a builder names its craft after a dot: "light.sun", "build.mow".
    const size_t dot = f[13].find('.');
    d.job = pick<Job>(f[13].substr(0, dot), {"none", "soil", "plant", "wildflowers", "grow", "gift_seed", "heal", "call", "water", "care",
                                             "light", "build"}, Job::None);
    if (dot != std::string::npos)
        d.craft = pick<Craft>(f[13].substr(dot + 1), {"none", "sun", "dawn", "bloom", "point", "recall", "pace", "perk", "dusk",
                                                      "silk", "prune", "mow", "terrace", "ferry", "paddy", "rebloom"}, Craft::None);
    d.jobArg = float(std::atof(f[14].c_str()));
    d.legacyMesh = std::atoi(f[15].c_str());
    d.model = f.size() > 16 ? std::atoi(f[16].c_str()) != 0 : true;
    d.when = f.size() > 17 ? pick<When>(f[17], {"any", "day", "dusk", "night", "rain", "grey", "dawn", "sunshower", "drought"}, When::Any) : When::Any;
    d.with = f.size() > 18 && f[18] != "-" ? f[18] : std::string();
    // Perching (2026-11-16): fliers sit on flowers and perches as insects unless the table says otherwise.
    d.perch = f.size() > 19 ? pick<Percher>(f[19], {"none", "bird", "climb", "insect"}, Percher::None) : Percher::None;
    if (d.gait == Gait::Fly && d.perch == Percher::None && !(f.size() > 19 && f[19] == "none")) d.perch = Percher::Insect;
    return d;
}

void builtIn() {
    const char* rows[][16] = {
        {"rabbit", "species.cloverbun", "cloverbun", "1", "5.8", "0.05", "hop", "0", "0.16", "lawn_sunbell", "120", "lawn", "120", "grow", "0.06", "0"},
        {"mouse", "species.pipmouse", "pipmouse", "1", "4.4", "0.06", "walk", "0", "0.2", "tall_seeds", "60", "tall", "60", "call", "0", "1"},
        {"toad", "species.croakle", "croakle", "1", "4.6", "0.035", "hop", "0", "0.14", "pond_reed", "40", "pond", "40", "heal", "0.12", "2"},
        {"snail", "species.pottle", "pottle", "1", "4.5", "0.01", "slither", "0", "0.12", "soil_damp", "80", "shade", "0", "plant", "0", "5"},
    };
    for (auto& r : rows) g_table.push_back(parse(std::vector<std::string>(r, r + 16)));
}
}  // namespace

bool loadSpeciesTable() {
    if (g_loaded) return !g_table.empty();
    g_loaded = true;
    std::vector<uint8_t> bytes;
    if (loadAsset("creatures/species.txt", bytes)) {
        std::string s(bytes.begin(), bytes.end());
        size_t at = 0;
        while (at < s.size()) {
            size_t e = s.find('\n', at);
            if (e == std::string::npos) e = s.size();
            std::string line = s.substr(at, e - at);
            at = e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> f;
            size_t p = 0;
            while (true) {
                size_t t = line.find('\t', p);
                f.push_back(line.substr(p, t == std::string::npos ? std::string::npos : t - p));
                if (t == std::string::npos) break;
                p = t + 1;
            }
            if (f.size() < 16) { LOGW("Species: short line '%s'", line.c_str()); continue; }
            if (int(g_table.size()) < kMaxSpecies) g_table.push_back(parse(f));
        }
    }
    if (g_table.empty()) {
        LOGW("Species: creatures/species.txt not found; using the built-in kinds");
        builtIn();
    }
    LOGI("Species: %d kinds", int(g_table.size()));
    return true;
}

int speciesCount() { loadSpeciesTable(); return int(g_table.size()); }

const SpeciesDef& speciesDef(Species s) {
    loadSpeciesTable();
    static const SpeciesDef none;
    return s < g_table.size() ? g_table[s] : none;
}

Species speciesByKey(const char* key) {
    loadSpeciesTable();
    for (size_t k = 0; k < g_table.size(); ++k)
        if (g_table[k].key == key) return Species(k);
    return kNoSpecies;
}

int openRing(int lanterns) {
    return 1 + (lanterns >= 5) + (lanterns >= 15) + (lanterns >= 28) + (lanterns >= 42);
}
