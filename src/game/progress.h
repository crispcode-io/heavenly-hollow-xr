// The gardener's path (docs/LEVELS.md): experience, gardener levels and what each level opens. Data first: the level
// each tool, seed, prop, Nuvlet kind, plot size and mechanic opens at is a table in progress.cpp, so review passes can
// move things between levels without touching the systems that read it.
#pragma once
#include <bit>
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"
#include "game/species.h"

// What a level can open (the unlock card shows one picture per entry).
struct Unlock {
    enum Type : uint8_t { Tool, Seed, Prop, Kind, Plot, Feature } type;
    int id;          // Tool::Kind, SeedKind, Prop::Kind, Species, a plot size (0..3), or a Feature
};

// Mechanics that open by level.
enum class Feature : uint8_t { Turn, Food, Lift, Helpers, Night, Trouble1, Requests, SecondOfKind, LanternHouse, Dependencies,
                               Weather, Trouble2, Trouble3, PlacesBeach, PlacesIsland, Arch, LanternNight, Count };

class Progress {
public:
    int xp = 0, level = 1;
    // XP events: where they happened (world space) float up as small brass numbers.
    struct Pop { vec3 at; int amount; float t; };
    std::vector<Pop> pops;
    float levelUpT = -1;           // seconds since the last level-up (-1: none showing)
    int levelUps = 0;              // (tests)
    // Firsts, per kind (so each stage pays once).
    std::vector<uint8_t> noticed, visited, settled, befriended;
    std::vector<uint8_t> residentsOf;   // the most of each kind that have lived here at once (a second pays a little)
    uint32_t bloomedKinds = 0;     // seed kinds grown to bloom (a bit each)
    int sprouts = 0;               // sprouts that paid (the first 30)
    int messCleared = 0;
    int weedsPulled = 0;           // weed clumps pulled by hand (the first 25 pay)
    uint32_t beats = 0;            // one-time scripted beats done (1: the sick bed at level 7, 2: the first pond)
    bool onPath = false;             // this garden is on the gardener's path (it began overgrown); kept with it
    int seenFed = 0, seenJobs = 0;  // the visitors' counters when last looked at
    // Decorating pays too (2026-11-27, Justin): each ground surface laid from the bag once, the water held (three marks
    // over what the garden had when this began counting), each kind of prop set out once, and the first props set out.
    static constexpr int kSurfaceXp = 30, kPropKindXp = 30, kPropXp = 5, kPropsPaying = 20, kWaterMarks = 3;
    static constexpr int kWaterCm2[kWaterMarks] = {10, 40, 100}, kWaterXp[kWaterMarks] = {40, 60, 80};
    uint32_t surfacesLaid = 0;     // GroundMaterial bits
    uint32_t propKinds = 0;        // Prop::Kind bits set out in this garden
    int propsPaid = 0;             // props set out that paid (the first kPropsPaying)
    uint32_t waterMarks = 0;       // kWaterCm2 marks reached (bits)
    bool decorSeeded = false;      // what the garden had when decorating began to pay is counted (and paid nothing)
    int waterStartCm2 = 0;         // the water the garden held then
    // std::popcount, not __builtin_popcount: the Windows desktop build is MSVC, which has no such builtin.
    int surfacesCount() const { return std::popcount(surfacesLaid); }
    int waterCount() const { return std::popcount(waterMarks); }
    int propKindsCount() const { return std::popcount(propKinds); }

    static int xpFor(int level);   // total XP to reach `level`
    float toNext() const;          // 0..1 of the way to the next level

    // What opens when (progress.cpp's table).
    static int toolLevel(int toolKind, bool pointerGarden = false);
    static int seedLevel(int seedKind, bool pointerGarden = false);
    static int propLevel(int propKind);
    static int kindLevel(Species s);   // when it may notice
    static int visitLevel(Species s);  // when it may cross the rim (its stay and meal open; appendix A)
    static int featureLevel(Feature f);
    static int plotForLevel(int level);   // 0 small .. 3 huge
    bool tool(int k) const { return level >= toolLevel(k); }
    bool seed(int k) const { return level >= seedLevel(k); }
    bool prop(int k) const { return level >= propLevel(k); }
    bool kind(Species s) const { return level >= kindLevel(s); }
    bool visit(Species s) const { return level >= visitLevel(s); }
    bool feature(Feature f) const { return level >= featureLevel(f); }
    static std::vector<Unlock> unlocksAt(int level, bool pointerGarden = false);   // what that level opens (the card)

    void add(int amount, vec3 at, const char* why);   // returns nothing: a level-up shows by itself
    void update(float dt);
    void sized(int kinds);         // the per-kind arrays sized to the cast
    void save(const std::string& path) const;
    bool load(const std::string& path);
};
