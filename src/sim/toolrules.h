// What each tool does to each kind of ground. These are the numbers to tune when a tool does not
// do what a person expects of it: they are looked up, not derived from the sand physics.
#pragma once
#include <array>

// The kinds of ground a tool can meet, read from what a cell is made of and how wet it is.
enum Ground : int { G_Sand, G_WetSand, G_Soil, G_Lawn, G_TallGrass, G_Snow, G_Count };

struct ToolRule {
    float cut;     // m/s: how fast the tool takes this ground down (it rests on what it has not cut yet)
    float level;   // 0..1: how firmly it evens the ground out (hoe: share of a hollow it fills; rake: pull toward level)
    float groove;  // m: depth of the lines it leaves (0: none)
    float turf;    // what it does to grass: 0 nothing, 0.5 cuts tall grass down to lawn, 1 strips it to bare soil
};

// Hoe: tills (SandSim::till). Chopped in and drawn along, it opens a furrow under the middle of its blade and heaps a
// ridge either side, strips turf to bare soil and leaves what it has worked loose. `groove` is the deepest furrow this
// ground lets it cut; `cut` is how fast the ground gives (lawn and tall grass are slow: you feel the turf).
//                                               cut    level  groove  turf
inline constexpr ToolRule kHoeRules[G_Count] = {
    /* dry sand   */ {0.50f, 1.0f, 0.010f, 0.f},
    /* wet sand   */ {0.38f, 1.0f, 0.012f, 0.f},
    /* soil       */ {0.26f, 1.0f, 0.012f, 0.f},
    /* lawn       */ {0.14f, 1.0f, 0.010f, 1.f},
    /* tall grass */ {0.09f, 1.0f, 0.008f, 1.f},
    /* snow       */ {0.70f, 1.0f, 0.012f, 0.f},
};

// Rake: levels and gathers, then combs. What stands proud of the ground under its head is drawn along with it and
// dropped into the hollows it passes (SandSim::grade with these rules), so ridges and heaps are pulled flat and a
// tilled bed is made smooth. It does not dig firm ground, and it slides over lawn.
inline constexpr ToolRule kRakeGradeRules[G_Count] = {
    /* dry sand   */ {0.30f, 1.0f, 0.f, 0.f},
    /* wet sand   */ {0.20f, 1.0f, 0.f, 0.f},
    /* soil       */ {0.16f, 1.0f, 0.f, 0.f},
    /* lawn       */ {0.00f, 0.0f, 0.f, 0.f},
    /* tall grass */ {0.00f, 0.0f, 0.f, 0.f},
    /* snow       */ {0.35f, 1.0f, 0.f, 0.f},
};

// ...and the lines it leaves behind it (SandSim::comb): shallow, one per tine. It thins tall grass to lawn.
inline constexpr ToolRule kRakeRules[G_Count] = {
    /* dry sand   */ {0.25f, 0.90f, 0.0026f, 0.f},
    /* wet sand   */ {0.18f, 0.70f, 0.0024f, 0.f},
    /* soil       */ {0.12f, 0.60f, 0.0022f, 0.f},
    /* lawn       */ {0.00f, 0.00f, 0.f, 0.f},
    /* tall grass */ {0.00f, 0.00f, 0.f, 0.5f},
    /* snow       */ {0.30f, 1.00f, 0.0034f, 0.f},
};

// Garden paths use a flat hoe blade and deeper, parallel rake grooves.
inline constexpr auto kFlatBlade = [] {
    auto rules = std::to_array(kHoeRules);
    for (auto& ground : rules) ground.groove = 0;
    return rules;
}();
inline constexpr auto kGardenGrooves = [] {
    auto rules = std::to_array(kRakeRules);
    for (auto& ground : rules) ground.groove *= 2.4f;
    return rules;
}();
