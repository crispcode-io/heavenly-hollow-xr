// Short-lived ballistic particles in box-local space: sand grains poured from the scoop, water
// droplets from the bottle, and decorative grains for the build animation. On landing they hand
// their volume to the heightfield (sand -> deposit, water -> addWater with momentum).
#pragma once
#include <cstdint>
#include <vector>
#include "core/math.h"

class SandSim;

enum class PKind : uint8_t { Sand, Water, Deco, Seed, Turf };

struct Particle {
    vec3 p, v;
    float vol;
    float moist;
    float size;
    float life;
    PKind kind;
    uint32_t rgba = 0;   // optional colour override (debris), 0 = by kind
    float dirt = 0, snow = 0;   // material of a sand-kind grain (sand is the rest)
    bool inHole = false;        // a plant seed aimed into a prepared depression
    uint8_t tag = 0;            // seeds: species
};

struct ParticleBounds {
    float wallThick = 0.025f, wallTop = 0.10f, tableY = -0.012f;
};

class Particles {
public:
    static constexpr int kMax = 9000;
    void spawn(const Particle& p) { if (int(list.size()) < kMax) list.push_back(p); }
    void update(float dt, SandSim& sim, const ParticleBounds& b);
    void clear() { list.clear(); }
    std::vector<Particle> list;
    int landedSand = 0, landedWater = 0;
    double lostSand = 0, lostWater = 0;   // m^3 that ended anywhere but on the plot (off its edge, or timed out); only ever grows
    struct Landed { float x, z; uint8_t tag; bool inHole; };
    std::vector<Landed> landedSeeds;   // seeds that touched down this update
};
