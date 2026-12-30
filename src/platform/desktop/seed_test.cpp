// "--script seedsee": can you see that a seed is alive?
//
// Three scenes in the garden, with stills of each (seedsee_<name>.png) and checks in the log:
//   1. A table of plants set out by script at each of the four stages (sprout, leaves, bud, flower or grown), held
//      still: an oak, a berry bush, a sunbell, a frostbloom, a cactus and a reed, each on ground that suits it.
//   2. Plants and seeds that are waiting: sunbells and an oak on dry soil (a droplet over each), sunbells on sand (a
//      cross, and the plants dull), seeds buried in dry soil and in sand and one lying on sand, and plants and a seed
//      in good soil with nothing over them. Then night falls and the ones in good soil show a moon.
//   3. One sunbell seed, covered in good soil and left alone, at the garden's pace and then at three times it (the
//      pace of the guided first ten minutes). The log gives when its mound, its sprout and each stage showed. The
//      mound must show at once and the sprout within 3 s; at the garden's pace it must be full grown at 42.6 s, as it
//      was before any of this was drawn (5 s to become a plant, then 37.6 s of growing).
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/game.h"

namespace {
const int kStagesAt = 5, kNeedsAt = 140, kNightAt = 250, kRunAt = 420;
const int kRunFrames = 3200;                      // 44 s: a sunbell at the garden's pace
const int kFastAt = kRunAt + kRunFrames + 20;
const int kFastFrames = 1120;                     // 15.5 s: the same seed at three times the pace

struct Row { DecorKind kind; SeedKind seed; const char* name; float z; int ground; };   // ground: 0 soil, 1 snow, 2 dry sand, 3 wet sand
const Row kRows[6] = {
    {DecorKind::Oak, SeedKind::Acorn, "oak", 0.150f, 0},
    {DecorKind::BerryBush, SeedKind::Berry, "berry bush", 0.269f, 0},
    {DecorKind::Sunbell, SeedKind::Sunbell, "sunbell", 0.303f, 0},
    {DecorKind::Frostbloom, SeedKind::Frostbloom, "frostbloom", 0.337f, 1},
    {DecorKind::Cactus, SeedKind::Cactus, "cactus", 0.371f, 2},
    {DecorKind::Reed, SeedKind::Reed, "reed", 0.405f, 3},
};
const float kCols[4] = {0.360f, 0.410f, 0.460f, 0.510f};
const char* const kStageName[4] = {"sprout", "leaves", "bud", "flower"};

// One row's band of ground, made what the row's plant wants (moist < 0: as the ground kind says).
void setBand(SandSim& sim, float z, int ground, float moist = -1) {
    const float dx = sim.dx;
    for (int j = int((z - 0.017f) / dx); j <= int((z + 0.017f) / dx); ++j)
        for (int i = int(0.325f / dx); i <= int(0.545f / dx); ++i) {
            if (i < 1 || j < 1 || i >= sim.nx - 1 || j >= sim.nz - 1) continue;
            const int c = sim.idx(i, j);
            sim.grass[c] = 0;
            sim.dirt[c] = ground == 0 ? 1.f : 0.f;
            sim.snow[c] = ground == 1 ? 1.f : 0.f;
            sim.m[c] = moist >= 0 ? moist : ground == 0 ? 0.30f : ground == 1 ? 0.f : ground == 2 ? 0.05f : 0.80f;
        }
    sim.wakeRect(int(0.325f / dx), int((z - 0.017f) / dx), int(0.545f / dx), int((z + 0.017f) / dx));
    ++sim.grassVersion;
}

void clearPlants(Game& g) {
    g.world.decor.clear();
    g.world.seeds.clear();
    ++g.world.version;
}
void burySeed(Game& g, float x, float z, SeedKind kind) {
    g.world.addSeed(g.sim, x, z, int(kind));
    g.world.seeds.back().restY -= 0.004f;   // covered by 4 mm of earth
}
int countSigns(const World& w, int need) {   // need 0: mounds
    int n = 0;
    for (const World::Sign& s : w.signs)
        if (s.kind == kSignKind && (need == 0 ? s.draw == 0 : (s.draw >= 1 && (s.draw - 1) / kMarkTiers == need - 1))) ++n;
    return n;
}
int countSprouts(const World& w) {
    int n = 0;
    for (const World::Sign& s : w.signs) n += s.kind != kSignKind ? 1 : 0;
    return n;
}
void check(const char* what, bool ok, const std::string& detail) {
    LOGI("seedsee | %s | %s | %s", ok ? "PASS" : "FAIL", what, detail.c_str());
}
std::string fmt(const char* f, ...) {
    char buf[400];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

// The one seed that is watched as it grows.
struct Run {
    int start = 0;
    float rate = 1;
    float tMound = -1, tSprout = -1, tPlant = -1, tStage[4] = {-1, -1, -1, -1}, tGrown = -1;
    void begin(Game& g, int f, float growRate) {
        *this = Run{};
        start = f;
        rate = growRate;
        clearPlants(g);
        g.world.growRate = growRate;
        g.timeOfDay = 13.f;
        burySeed(g, 0.435f, 0.303f, SeedKind::Sunbell);
    }
    void watch(const Game& g, int f) {
        const float t = (f - start) / 72.f;
        if (tMound < 0 && countSigns(g.world, 0) > 0) tMound = t;
        if (tSprout < 0 && countSprouts(g.world) > 0) tSprout = t;
        for (const Decor& d : g.world.decor) {
            if (d.kind != uint8_t(DecorKind::Sunbell)) continue;
            if (tPlant < 0) tPlant = t;
            const int st = plantStage(d);
            for (int k = 0; k <= st; ++k)
                if (tStage[k] < 0) tStage[k] = t;
            if (tGrown < 0 && d.grow >= 1.f) tGrown = t;
        }
    }
    void report(const char* name) const {
        LOGI("seedsee | %s (growth x%.0f): mound at %.2f s, sprout at %.2f s, a plant at %.2f s, leaves at %.1f s, bud at %.1f s, flower at %.1f s, full grown at %.1f s",
             name, rate, tMound, tSprout, tPlant, tStage[1], tStage[2], tStage[3], tGrown);
    }
};
Run run;
}  // namespace

extern const int kSeedTestFrames = kFastAt + kFastFrames + 10;

// Frames on which the script writes to the ground itself (the sim must not be stepping).
bool seedTestWritesGround(int f) { return f == 0 || f == kNeedsAt; }

void seedTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    auto look = [&](float x, float z, float y, float p, float d) {
        tgt = g.simToWorld({x, g.sim.sandAt(x, z) + 0.015f, z});
        yaw = y; pitch = p; dist = d;
    };
    if (f < kStagesAt + 70) look(0.435f, 0.300f, 0.f, -0.90f, 0.42f);             // the whole table of stages
    else if (f < kStagesAt + 85) look(0.435f, 0.300f, 0.f, -0.70f, 0.21f);        // the berry bush, sunbell and frostbloom rows
    else if (f < kStagesAt + 100) look(0.435f, 0.385f, 0.f, -0.70f, 0.19f);       // the cactus and the reed
    else if (f < kStagesAt + 115) look(0.445f, 0.160f, 0.f, -0.50f, 0.40f);       // the oak
    else if (f < kRunAt) look(0.435f, 0.305f, 0.f, -0.74f, 0.26f);                // the waiting plants
    else look(0.435f, 0.303f, 0.25f, -0.62f, 0.11f);                              // one seed, close
}

void seedTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    in.hands[0] = in.hands[1] = HandInput{};
    SandSim& sim = g.sim;
    World& w = g.world;
    if (f == 0) {
        g.weatherForce = 0;
        g.timeOfDay = 13.f;
        g.creatures.nextArrivalIn = 1e9f;
        g.visitors.onlyRing = 99;   // nobody comes
        for (const Row& r : kRows) setBand(sim, r.z, r.ground);
        clearPlants(g);
        g.world.props.clear();   // the starter garden's fence, hut and lanterns: out of the pictures
    }
    // ---- 1. the four stages, held still ----
    if (f == kStagesAt) {
        w.growRate = 0;
        for (const Row& r : kRows) {
            const bool tree = r.kind == DecorKind::Oak;
            const float grow[4] = {tree ? 0.06f : 0.12f, tree ? 0.30f : 0.40f, tree ? 0.68f : 0.70f, 1.f};
            for (int k = 0; k < 4; ++k) w.addPlant(sim, r.kind, kCols[k], r.z, grow[k]);
        }
    }
    if (f == kStagesAt + 40) {
        // Each row's four plants must be at four different stages, and be drawn with four different meshes (or, from
        // the sapling on, the tree's models).
        int ok = 0;
        std::string detail;
        for (const Row& r : kRows) {
            int stages[4] = {-1, -1, -1, -1}, draws[4] = {-1, -1, -1, -1}, n = 0;
            float tall[4] = {0, 0, 0, 0};
            for (const Decor& d : w.decor)
                if (d.kind == uint8_t(r.kind) && n < 4) {
                    float sc, h = 0;
                    stages[n] = plantStage(d);
                    draws[n] = decorDraw(d, sc);
                    const int model = decorModel(d, false, h);
                    if (model >= 0) draws[n] = 100 + model;
                    tall[n] = model >= 0 ? h : sc;
                    ++n;
                }
            bool good = n == 4;
            for (int a = 0; a < 4 && good; ++a) good = stages[a] == a;
            int distinct = 0;
            for (int a = 0; a < 4; ++a) {
                bool seen = false;
                for (int b = 0; b < a; ++b) seen |= draws[b] == draws[a];
                distinct += seen ? 0 : 1;
            }
            ok += good ? 1 : 0;
            detail += fmt("%s%s: %d shapes", detail.empty() ? "" : ", ", r.name, distinct);
            if (distinct < 4) detail += fmt(" (its last two differ in size: %.1f and %.1f cm tall)", tall[2] * 100.f, tall[3] * 100.f);
        }
        check("four stages a kind", ok == 6, detail);
    }
    if (f == kStagesAt + 60) shot = "1_stages";
    if (f == kStagesAt + 80) shot = "2_stages_flowers";
    if (f == kStagesAt + 95) shot = "3_stages_cactus_reed";
    if (f == kStagesAt + 110) shot = "4_stages_oak";

    // ---- 2. plants and seeds that are waiting ----
    if (f == kNeedsAt) {
        clearPlants(g);
        w.growRate = 1;
        setBand(sim, kRows[1].z, 0, 0.02f);   // the second row is now dry soil
        for (int k = 0; k < 3; ++k) {
            w.addPlant(sim, DecorKind::Sunbell, kCols[k], kRows[2].z, 0.40f);   // good soil: growing
            w.addPlant(sim, DecorKind::Sunbell, kCols[k], kRows[1].z, 0.40f);   // dry soil
            w.addPlant(sim, DecorKind::Sunbell, kCols[k], kRows[4].z, 0.40f);   // sand
        }
        w.addPlant(sim, DecorKind::Oak, kCols[3], kRows[1].z - 0.004f, 0.30f);  // a sapling on dry soil
        burySeed(g, kCols[3], kRows[2].z, SeedKind::Sunbell);                   // a seed in good soil
        burySeed(g, kCols[3] + 0.028f, kRows[1].z + 0.008f, SeedKind::Sunbell); // one in dry soil
        burySeed(g, kCols[3], kRows[4].z, SeedKind::Sunbell);                   // one buried in sand
        w.addSeed(sim, kCols[3] + 0.028f, kRows[4].z, int(SeedKind::Sunbell));  // and one lying on sand
    }
    if (f == kNeedsAt + 90) {
        const int drops = countSigns(w, 1), moons = countSigns(w, 2), crosses = countSigns(w, 3), mounds = countSigns(w, 0), sprouts = countSprouts(w);
        check("by day: a droplet over what is too dry, a cross over what is in the wrong ground", drops == 5 && crosses == 5 && moons == 0,
              fmt("%d droplets (3 sunbells, the oak sapling and a seed on dry soil: 5), %d crosses (3 sunbells and 2 seeds on sand: 5), %d moons (0)", drops, crosses, moons));
        check("by day: a mound over each buried seed, a sprout where the soil is good", mounds == 3 && sprouts == 1,
              fmt("%d mounds (3), %d sprouts (1)", mounds, sprouts));
        int dull = 0;
        for (size_t i = 0; i < w.decor.size() && i < w.decorNeed.size(); ++i) dull += w.decorNeed[i] == uint8_t(PlantNeed::Ground) ? 1 : 0;
        check("plants in the wrong ground are drawn dull", dull == 3, fmt("%d plants (3)", dull));
        shot = "5_needs_day";
    }
    if (f == kNightAt) g.timeOfDay = 23.5f;
    if (f == kNightAt + 120) {
        const int drops = countSigns(w, 1), moons = countSigns(w, 2), crosses = countSigns(w, 3);
        // (A seed still takes at night, as it always has: the one in good soil is a sprout, with no moon.)
        check("by night: a moon over what would be growing by day", moons == 3 && drops == 5 && crosses == 5,
              fmt("%d moons (the 3 sunbells in good soil: 3), %d droplets (5), %d crosses (5)", moons, drops, crosses));
        shot = "6_needs_night";
    }

    // ---- 3. one seed, at the garden's pace and at three times it ----
    if (f == kRunAt) run.begin(g, f, 1.f);
    if (f > kRunAt && f < kRunAt + kRunFrames) {
        run.watch(g, f);
        const int t = f - kRunAt;
        if (t == 36) shot = "7_seed_mound";            // 0.5 s
        if (t == 180) shot = "8_seed_sprout";          // 2.5 s
        if (t == 72 * 18) shot = "9_seed_leaves";
        if (t == 72 * 31) shot = "10_seed_bud";
        if (t == 72 * 43 + 30) shot = "11_seed_flower";
    }
    if (f == kRunAt + kRunFrames) {
        run.report("one sunbell seed");
        check("the mound shows at once and the sprout within 3 s", run.tMound >= 0 && run.tMound <= 0.1f && run.tSprout >= 0 && run.tSprout <= 3.f,
              fmt("mound %.2f s, sprout %.2f s", run.tMound, run.tSprout));
        check("four stages in turn", run.tStage[1] > run.tSprout && run.tStage[2] > run.tStage[1] && run.tStage[3] > run.tStage[2] && run.tGrown > run.tStage[3],
              fmt("leaves %.1f s, bud %.1f s, flower %.1f s, grown %.1f s", run.tStage[1], run.tStage[2], run.tStage[3], run.tGrown));
        // Before: 5 s buried, then grow from 0.06 to 1 at 1/40 a second.
        const float before = 5.f + (1.f - 0.06f) * 40.f;
        check("timing at the garden's pace is unchanged", std::fabs(run.tPlant - 5.f) < 0.05f && std::fabs(run.tGrown - before) < 0.1f,
              fmt("a plant at %.2f s (5.00 before), full grown at %.2f s (%.2f before)", run.tPlant, run.tGrown, before));
    }
    if (f == kFastAt) run.begin(g, f, 3.f);
    if (f > kFastAt && f < kFastAt + kFastFrames) run.watch(g, f);
    if (f == kFastAt + kFastFrames) {
        run.report("the same seed in the guided start");
        check("at three times the pace it is three times as quick", run.tSprout <= 1.f && std::fabs(run.tGrown - (5.f + 0.94f * 40.f) / 3.f) < 0.1f,
              fmt("sprout %.2f s, flower %.1f s, full grown %.2f s (%.2f expected)", run.tSprout, run.tStage[3], run.tGrown, (5.f + 0.94f * 40.f) / 3.f));
        g.world.growRate = 1;
    }
}
