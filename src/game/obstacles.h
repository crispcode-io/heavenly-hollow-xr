// What the Nuvlets walk round, and where the flyers and climbers sit (2026-11-16).
//
// Trees, the world kit's props, homes, bare rock, the plot's edge and the Lantern House (should it ever stand on the plot) become a
// distance field on a 1 cm grid over the plot: how far each point lies from the nearest thing a creature would bump
// into. A walker reads it a little way ahead and, if something is there, turns along its edge until the way is clear
// (it keeps turning the same way, so it doesn't dither). There are two fields: everything, for walkers, and only the
// tall things (trees, huts, nest boxes), for flyers, which pass over stones and fences. The field is rebuilt when the
// garden changes, at most four times a second, and costs one lookup a creature a frame between rebuilds.
//
// Perches are the places a bird, a climber or an insect can sit: the top of a perch, a nest box or hut roof, a fence or
// gate rail, a tree's boughs, a stone, the cup of a nest, a flower in bloom. Each world model's base and perch spots are
// measured once from its mesh when the models load (learnShapes), so a remodelled prop keeps working.
#pragma once
#include <cstdint>
#include <vector>
#include "core/math.h"

class SandSim;
class World;
struct CreatureAsset;

// One thing in the way: a disc on the ground (sim space) and how tall it stands.
struct Blocker { float x, z, r, top; };

enum class PerchKind : uint8_t { Top, Roof, Bough, Stone, Nest, Flower };
struct PerchSpot {
    vec3 p{0, 0, 0};        // where its feet go (sim space)
    vec2 base{0, 0};        // the middle of what it sits on ...
    float baseR = 0.01f;    // ... and how far out from there the ground is clear (to hop down onto)
    float maxH = 0.06f;     // the tallest creature it holds (m, standing)
    PerchKind kind = PerchKind::Top;
};

class Obstacles {
public:
    // Measures every world model's base and perch spots (call once the world models are loaded).
    static void learnShapes(const std::vector<CreatureAsset>& worldAssets);
    // Rebuilds the field and the perches when the garden has changed (and every two seconds, for rock laid bare).
    void update(const World& w, const SandSim& sim, float dt);
    void clear() { sig_ = 0; since_ = 1e9f; rockCells_.clear(); rockFor_ = -1; }
    // The Lantern House as a blocker, if it stands over the plot (it normally sits on the bench beside it).
    void setHouse(bool on, vec2 at, float r);
    // Metres from p to the nearest blocker (negative inside one); kReach when nothing is near.
    float clearance(vec2 p, bool tall) const;
    // Which way is out: the unit direction of steepest increase of clearance at p.
    vec2 gradient(vec2 p, bool tall) const;
    // Bends the unit walking direction dir round anything closer than `need` at `ahead` metres along it. side is the
    // way it turned last (+1 left, -1 right, 0 none yet); kept while it goes round. False if every way is shut.
    bool steer(vec2 p, vec2& dir, float need, float ahead, bool tall, int8_t& side) const;
    // p moved out to `need` from any blocker (a target picked inside a tree, a creature a prop was set down on).
    vec2 outside(vec2 p, float need, bool tall) const;
    // A way round for a creature that steering alone has left stuck (in a pocket, or between props too close to pass):
    // the farthest point along the shortest clear path to `to` that it can walk to straight. Breadth-first over the
    // grid near the two points (with `sim`, only ground a walker can stand on). Called only when one has stopped getting
    // closer, at most once a frame. If there is no way at its own width it squeezes through gaps about half as wide
    // (room says how much it allowed, for steering along it). False if there is no way through at all.
    bool route(vec2 from, vec2 to, float need, bool tall, const SandSim* sim, vec2& via, float* room = nullptr) const;
    bool ready() const { return gw_ > 0; }

    std::vector<Blocker> blockers;
    std::vector<PerchSpot> perches;
    int version = 0;          // bumps on every rebuild (perch indices change then)
    bool enabled = true;      // tests: off, creatures walk through everything as before (for comparing)
    int rebuilds = 0;
    float buildMs = 0;        // the last rebuild's cost
    static constexpr float kReach = 0.08f;   // distances further than this read as this
    static constexpr float kTall = 0.075f;   // things taller than this stand in a flyer's way

private:
    void rebuild(const World& w, const SandSim& sim);
    uint32_t signature(const World& w, const SandSim& sim) const;
    float sample(const std::vector<float>& f, float x, float z) const;
    int gw_ = 0, gh_ = 0;
    float W_ = 0, D_ = 0;
    std::vector<float> low_, tall_;
    // The field's cells that have boulder under them (the layout's rock never moves; only whether sand covers it),
    // as field cell and sim cell, and how many of them lie bare: rechecked every two seconds, rebuilt if it changes.
    std::vector<int> rockCells_;
    int rockFor_ = -1, bareRock_ = -1;
    int countBareRock(const SandSim& sim) const;
    uint32_t sig_ = 0;
    float since_ = 1e9f;
    bool houseOn_ = false;
    vec2 houseAt_{0, 0};
    float houseR_ = 0;
};
