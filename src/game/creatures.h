// Creatures that come to live on the slab. The land is the lure: a creature arrives when the
// ground offers what it wants, stays when it has a home, and learns to trust your hands.
//
// First resident: the Scuttlebug, a thumb-sized crab. It wants open sand to roam and a burrow in
// damp sand (it digs one itself, really carving the sim, or moves into a hole you made). It eats
// seeds: loose ones off the ground, or one offered on a still, open hand, which is how you win it
// over. Once it trusts you it climbs onto your hand and can be carried.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"

class SandSim;
class World;
class Particles;

struct Critter {
    enum State : uint8_t { Arriving, Wander, Idle, GoDig, Digging, GoHome, InBurrow, GoFood, Eating, GoHand, OnHand, Flee, Leaving };
    vec3 p{0, 0, 0};        // sim space
    float yaw = 0;          // body facing; it walks sideways
    State state = Arriving;
    float t = 0;            // seconds in this state
    vec2 target{0, 0};
    float trust = 0;        // 0 shy .. 1 trusts you
    float hunger = 0.7f;    // 0 full .. 1 hungry
    float legPhase = 0, moving = 0, clawUp = 0;
    float peek = 1;         // 1 out in the open .. 0 down its burrow
    float digTop = 0;       // surface height where a dig started
    float carried = 0, noHand = 0, think = 0;
    vec2 home{0, 0};
    int scares = 0;
    int hand = -1;          // hand it is approaching or riding
    bool hasHome = false, eatFromHand = false;
    uint8_t lanternPaid = 0; // occupies former tail padding in the saved Critter record
};
const char* critterStateName(Critter::State s);

// What a creature can tell about one of your hands.
struct HandSense {
    bool valid = false;
    bool free = false;      // not holding a tool or prop
    vec3 p{0, 0, 0};        // sim space
    vec3 v{0, 0, 0};
    float still = 0;        // seconds it has been (nearly) motionless
};

struct CritterCtx {
    SandSim* sim = nullptr;
    World* world = nullptr;
    Particles* parts = nullptr;
    float dt = 0, time = 0;
    bool night = false;
    HandSense hand[2];
    int* handSeed = nullptr;   // [2]: seed kind resting on each open hand, -1 none
    const std::vector<struct CreatureAsset>* assets = nullptr;   // per species: skinned model + clips (ok() if loaded)
    float hour = 12;           // time of day, hours
    bool arrivals = true;      // a Scuttlebug may wander in (the gardener's path: from its level, 2026-11-28)
    float rain = 0;            // 0 .. 1
    float overcast = 0;        // 0 .. 1 (a grey day is overcast without rain)
    // The Lantern House on the bench (sim space, outside the plot): its door, and the sleeping places on its shelves.
    bool house = false;
    vec3 houseDoor{0, 0, 0};
    static constexpr int kHouseSlots = 12;
    vec3 houseSlot[kHouseSlots];
};

class Creatures {
public:
    static constexpr int kMax = 8;   // hard cap (and the most a save may hold)
    int maxHere = 3;                 // how many this plot has room for (3 on the small one)
    std::vector<Critter> list;
    float nextArrivalIn = 25.f;     // seconds until the next visitor, once the land suits one
    // Needs, as last measured (for the journal).
    bool needSand = false, needBurrow = false;
    float sandArea = 0;             // m^2 of open sand
    void update(CritterCtx& c);
    std::string journal() const;
    void clear() { list.clear(); nextArrivalIn = 25.f; }

private:
    void updateOne(Critter& k, CritterCtx& c);
    float needClock_ = 10, lackSand_ = 0;
    Rng rng_{777};
};

// The needs reader: measurements of the real ground that creature needs are written in.
namespace needs {
// Open sand (mostly sand, not under water), in m^2.
float openSandArea(const SandSim& sim);
bool dampSand(const SandSim& sim, float x, float z);
// How far the ground at (x, z) lies below the ground 14 mm around it.
float pitDepth(const SandSim& sim, float x, float z);
// A pit at least minDepth deep in damp sand within maxDist of `near`.
bool findPit(const SandSim& sim, float minDepth, vec2 near, float maxDist, vec2& out);
// Can a small creature stand here? (not deep water, rock, snow or the slab's edge)
bool walkable(const SandSim& sim, float x, float z);
}  // namespace needs
