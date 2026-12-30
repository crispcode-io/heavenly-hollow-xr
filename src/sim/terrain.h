// Procedural layouts: the shape of the sand (and sea, rock, springs) a session starts from.
// Everything is in box-local sim space: x across (0..W), z away from the far wall (0..D, the player
// sits at z = D), y up from the box floor.
#pragma once
#include <cstdint>
#include <vector>
#include "core/math.h"

enum class Layout : uint8_t { Sandbox = 0, Beach = 1, Creek = 2, Island = 3, Garden = 4 };
constexpr int kLayoutCount = 5;
const char* layoutName(Layout l);

struct RockSpec {
    vec3 center;    // sim space; y = height of the rock's widest point
    vec3 radii;     // half-extents before noise
    float yaw = 0;
    uint32_t seed = 1;
};

struct Terrain {
    Layout layout = Layout::Sandbox;
    int nx = 0, nz = 0;
    float dx = 0.0025f;
    std::vector<float> surface;  // nx*nz solid top (sand over rock), >= rock
    std::vector<float> bare;     // surface before any castle (castle health baseline)
    std::vector<float> rock;     // nx*nz non-erodible floor (0 = box floor)
    std::vector<float> moist;    // nx*nz
    std::vector<uint8_t> sea;    // nx*nz, 1 = open sea (level held)
    // Ground materials (all optional; empty = plain sand). dirt + snow <= 1, sand is the rest.
    std::vector<float> dirt, snow;   // nx*nz fractions of the whole column
    std::vector<float> grass;        // nx*nz turf: 0 none, 0.5 lawn, 1 tall grass
    std::vector<float> water;        // nx*nz standing water at the start (ponds)
    bool seaOn = false;
    float seaLevel = 0;
    struct Spring { float x, z, rate; };
    std::vector<Spring> springs;
    std::vector<RockSpec> rocks;  // placed by the layout; meshed and rasterised by the world
    vec2 castleSpot{0, 0};        // where a Tide castle goes
    float seep = 1.f;             // how fast saturated ground drains (0 = clay subsoil: ponds stay)
    bool slab = false;            // diorama slab (cut-away sides) instead of a wooden sandbox

    float width() const { return nx * dx; }
    float depth() const { return nz * dx; }
    int at(int i, int j) const { return j * nx + i; }
    float sample(const std::vector<float>& a, float x, float z) const;
};

Terrain makeTerrain(Layout layout, int nx, int nz, float dx, uint32_t seed);
// A new garden on the gardener's path (docs/LEVELS.md section 4): overgrown and abandoned. Dry, lumpy soil with patches
// of tall weeds; no pond, no snow, no bed: everything the finished garden has is the player's to make.
Terrain makeOvergrown(int nx, int nz, float dx, uint32_t seed);
// A damp keep with a crenellated top on a low mound, raised on top of the current surface.
void addCastle(Terrain& t, vec2 c);
