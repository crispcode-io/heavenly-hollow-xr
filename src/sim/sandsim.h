// Sand + water simulation on a 2.5D grid.
//
// State per cell (all in metres, box-local):
//   h     solid surface height above the box floor (sand on top of any rock)
//   rock  non-erodible floor under the sand (boulders, cliffs); 0 = the box floor
//   w     standing water depth
//   m     moisture of the top sand layer, 0 dry .. 1 saturated
//   s     sand suspended in the water (metres of sand)
//   foam  surface foam, 0..1 (made by fast, shallow, breaking flow; advected; decays)
//
// Sand: granular relaxation with a moisture-dependent angle of repose. Dry sand slides at ~32 deg,
// damp sand holds near-vertical walls (capillary cohesion), saturated sand liquefies (~15 deg).
// Water: virtual-pipes shallow water (Mei et al. 2007) with bed friction, erosion/deposition by a
// sediment-capacity model, semi-Lagrangian sediment advection, infiltration, seepage and wicking.
//
// The grid is split into 16x16 tiles. Only tiles that changed recently (sand) or hold water are
// simulated, so a resting sandbox costs almost nothing. Passes run on a JobPool.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "core/jobs.h"
#include "sim/toolrules.h"
#include "core/math.h"

struct Terrain;

struct CarveResult {
    float displaced = 0;   // m^3 removed from under the solid
    float collected = 0;   // m^3 that went into the tool
    float collectedMoist = 0;
    float collectedDirt = 0, collectedSnow = 0;  // material fractions of what was collected
    float resisted = 0;    // m^3 the ground refused to give up this call (firm dirt, turf)
    float blocked = 0;     // m: how far the solid is still under ground it could not cut (firm soil, rock, the floor)
};

class SandSim {
public:
    static constexpr int TS = 16;

    void init(int nx, int nz, float dx, JobPool* pool);
    // Loads a generated layout (see terrain.h): surface, rock, moisture, sea mask, springs.
    // The surface becomes the "target" for the build animation.
    void loadTerrain(const Terrain& t);
    // Fills the open sea to sea level (after the build animation, or a reset).
    void fillSea();
    // Sets h = target * k (build animation) and marks everything dirty.
    void applyBuildProgress(float k);
    // Moves the sand a fraction of the way back toward a smooth fresh surface (rake/reset).
    void relaxToward(float k);
    // Sand standing above the bare layout (before castles) within radius r of (x, z), in m^3.
    float sandAboveBeach(float x, float z, float r) const;
    // Pushes a wave in from the sea: volume m^3 this frame, spread along x, moving toward +z.
    void addWave(float volume, float speed, float phase);
    // Open sea: cells flagged in seaMask hold their water level at `level`, so backwash is
    // absorbed and the sea never drains.
    struct Sea { bool on = false; float level = 0.013f; } sea;
    struct Spring { float x, z, rate; };   // water source, m^3/s (creek heads)
    std::vector<Spring> springs;
    // Water slamming into a face higher than its surface throws spray up the wall. The sim takes
    // the water out of the cell and lists the splash; the game turns each into droplets.
    struct Splash { float x, y, z, dirX, dirZ, speed, volume; };
    std::vector<Splash> splashes;

    void step(float dt);

    // ---- queries / interaction (call only while the sim is idle) ----
    float width() const { return nx * dx; }
    float depth() const { return nz * dx; }
    bool inside(float x, float z) const { return x >= 0 && z >= 0 && x < width() && z < depth(); }
    float sandAt(float x, float z) const { return bilinear(h, x, z); }
    float waterAt(float x, float z) const { return bilinear(w, x, z); }
    float surfaceAt(float x, float z) const { return sandAt(x, z) + waterAt(x, z); }
    float moistureAt(float x, float z) const { return bilinear(m, x, z); }
    float rockAt(float x, float z) const { return bilinear(rock, x, z); }
    vec2 flowAt(float x, float z) const { return {bilinear(velx, x, z), bilinear(velz, x, z)}; }
    bool isSea(float x, float z) const;
    float dirtAt(float x, float z) const { return bilinear(dirt, x, z); }
    float snowAt(float x, float z) const { return bilinear(snow, x, z); }
    float grassAt(float x, float z) const { return bilinear(grass, x, z); }

    void deposit(float x, float z, float volume, float moisture, float dirtFrac = 0, float snowFrac = 0);
    // Grass seed: bare dirt within r sprouts turf (it needs water and daylight to grow on).
    void sowGrass(float x, float z, float r, float height = .08f);
    // (2026-11-28, Justin: "nice if the grass spread a bit slowly as it grew") Called about once a second with the
    // seconds since: short grass grows up to lawn in a minute and a half; a lawn's bare, damp dirt neighbours take now and
    // then (sooner when watered), so a lawn creeps out a few millimetres a minute. Not onto sand, snow or under water.
    bool growGrass(float step, uint32_t seed);
    // How firm the ground is to tools. Loose sand and snow give way at once; packed dirt and turf
    // only give kHardCut / (resistance - 1) metres a second. Set before carve() / rake().
    float carveDt = 1.f / 72;
    float carveBite = 1.f;   // tool sharpness: scoop 1, a blunt hand less
    bool daylight = true;    // grass only grows by day
    float seepScale = 1.f;   // from the layout: 0 = water never drains through the ground
    int grassVersion = 0;    // bumps when turf changes enough to redraw the tall-grass tufts
    int sandVersion = 0;     // bumps when the ground's shape changes enough to move a shadow
    void addWater(float x, float z, float volume, float vx, float vz, float impactSpeed);
    // Something solid (a hand) sweeping through the water at (vx, vz): the water within r is dragged along.
    void stir(float x, float z, float r, float vx, float vz, float dt);
    // --- tools that work by rule (see toolrules.h) ---
    Ground groundAt(int c) const;
    struct WorkResult {
        float cut = 0;       // m^3 taken off
        float filled = 0;    // m^3 put back into hollows
        float blocked = 0;   // m: how far the tool is still under ground it has not cut yet
    };
    // What a grading tool carries along: volume and what it is made of.
    struct Carry { float vol = 0, moist = 0, dirt = 0, snow = 0; };
    // Grade under a straight edge a-b (sim space; `half` is half its thickness on the ground): the
    // ground above the edge is taken down to it at the rule's speed and goes into `carry`; hollows
    // up to maxFill deep under it are filled from `carry`. Leaves the strip flat at the edge's height.
    WorkResult grade(vec3 a, vec3 b, float half, const ToolRule* rules, float dt, Carry& carry, float maxFill);
    // Comb with a rake head centred at `at` (y: the tine tips), lying along `axis` on the ground,
    // halfLen long each way: evens the ground under the head and leaves a line every `spacing`.
    WorkResult comb(vec3 at, vec2 axis, float halfLen, float half, float tineLen, float spacing, const ToolRule* rules, float dt);
    // Till with a hoe: its cutting edge runs a-b (sim space) and is `half` thick along its travel. Where the edge is
    // in the ground it opens a furrow under the middle of the blade, as deep as the blade is pushed in (up to
    // rule.groove), and heaps what it lifts into a ridge at each end. It strips turf and leaves the soil it has worked
    // loose. No ground is made or lost.
    WorkResult till(vec3 a, vec3 b, float half, const ToolRule* rules, float dt);
    // How much loose (dug, tilled or poured) ground lies on the firm ground here, in metres.
    float looseAt(float x, float z) const { return bilinear(h, x, z) - bilinear(native_, x, z); }
    // Shears at height y over (x, z): tall grass within r is cut down to lawn. Returns cells cut.
    int trimGrass(float x, float z, float r, float y);
    // zb: lower envelope of a solid over the cell rect [i0,i0+cw) x [j0,j0+ch), +inf where empty.
    // Where the earth it displaces lands (what is not collected): outside the solid's outline, in a band two
    // centimetres wide that starts at the nearest open ground to where it was cut; all round when the solid is pressed
    // straight down; mostly ahead of it, some down its flanks and little behind it when it is moving (pushDir, m/s);
    // never under it. `roof`, if given, is the lower envelope of the parts of the solid that do not cut (a hand's
    // palm and fingers hovering over the ground beside the ones that are in it): no earth lands under those either.
    CarveResult carve(const float* zb, int i0, int j0, int cw, int ch, float collectFrac, float collectCap,
                      vec2 pushDir, const float* roof = nullptr);
    // Tower mould: turns `volume` m^3 of sand into a tapered, crenellated tower standing on the
    // sand under the rim at (x, z). Returns the volume it used.
    float stampTower(float x, float z, float rimR, float topR, float maxH, float volume, float moisture,
                     float dirtFrac = 0, float snowFrac = 0);
    // Rake: each tine tip below the surface cuts a groove and heaps the sand to either side
    // (`across` is the unit direction perpendicular to the stroke). Returns m^3 moved.
    float rake(const vec3* tips, int n, vec2 across);
    void wakeRect(int i0, int j0, int i1, int j1);
    void wakeAll();
    // Whole-state dump for the saved garden (the same grid size is required to load).
    void saveState(FILE* f) const;
    bool loadState(FILE* f);

    // ---- data ----
    int nx = 0, nz = 0, px = 0, pz = 0, ntx = 0, ntz = 0;
    float dx = 0.0025f;
    std::vector<float> h, w, m, s;        // padded (nx+2)*(nz+2)
    std::vector<float> rock, foam;        // padded
    // Ground materials of the top layer: dirt and snow fractions (sand is the rest), and turf
    // (0 bare, 0.5 lawn, 1 tall grass; grows on dirt). They mix and move with the sand.
    std::vector<float> dirt, snow, grass; // padded
    std::vector<float> velx, velz;        // padded, water velocity (m/s), valid where there is water
    std::vector<uint8_t> seaMask;         // padded, 1 = open sea
    std::vector<uint8_t> shade;           // nx*nz*2: sun visibility, ambient occlusion
    std::vector<uint8_t> bandDirty;       // per tile row: needs upload to the GPU
    int waterBandMin = 0, waterBandMax = -1;  // tile rows holding water (for drawing)
    float totalWater() const;

    // stats
    int statActiveTiles = 0, statWaterTiles = 0, statSubsteps = 0, statTalusIters = 0;
    double statStepMs = 0, statTalusMs = 0, statWaterMs = 0, statShadeMs = 0;
    double statPassMs[3] = {0, 0, 0};   // the three water passes, summed over the last step's substeps
    double passMs_[3] = {0, 0, 0};
    float creepMin = 1e-6f;
    int tileChunk = 1;                   // tiles handed to a thread at a time
    int statShedTiles = 0;               // tiles where sand actually slid in the last relaxation pass
    struct CombCell { int c; float mid, k; };
    std::vector<CombCell> combCells_;
    std::vector<float> rowClock_, moistRowDt_;   // moisture update: time owed to each tile row
    std::vector<int> moistTiles_;
    int moistRow_ = 0;
    float moistCarry_ = 0;
    std::vector<uint8_t> tileShed_;       // per tile: some cell shed sand in this relaxation pass
    bool simd = true;                    // false = one cell at a time (the reference the fast path is checked against)
    float talusBudgetMs = 4.0f;  // stop relaxing early if a frame gets expensive

    int idx(int i, int j) const { return (j + 1) * px + (i + 1); }
    std::string debugAwake() const;
    // One character per tile: '.' idle, 'c' calm open sea (skipped), 'S' shore-band sea, 'w' holds
    // water, '+' simulated only as a neighbour of a water tile; capitals also have sand awake.
    std::string debugTileMap() const;
    std::string debugRing(float x, float z, float r0, float r1) const;  // water / flow / moisture in an annulus

private:
    float bilinear(const std::vector<float>& a, float x, float z) const;
    void buildTileLists();
    bool talusIteration();               // false when nothing moved (further passes would do nothing)
    void waterSubstep(float dt);
    void moistureTick(float dt);
    void updateShade();
    void forTiles(const std::vector<int>& tiles, const std::function<void(int ti, int tj, int tile)>& fn);
    void dilate(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) const;
    void listFrom(const std::vector<uint8_t>& flags, std::vector<int>& out) const;
    void wakeTile(int ti, int tj, int frames);

    JobPool* pool_ = nullptr;
    std::vector<float> h2_, m2_, s2_, foam2_, fl_, fr_, ft_, fb_, r_, tout_, lim_, target_, mtarget_, jitter_, base_;
    std::vector<float> dirt2_, snow2_, native_, baseDirt_, baseSnow_, pond_, tileGrassAcc_;
    float allowedCut(int c, float d) const;
    int grassTick_ = 0;
    std::vector<int> seaTiles_;          // sea tiles near the shore: always simulated
    std::vector<uint8_t> calm_;          // open-sea tiles far from land: held flat, not simulated
    std::vector<int> waveRow0_;          // per column: first simulated sea row (waves start there)
    int seaBandMin_ = 0, seaBandMax_ = -1;
    std::vector<float> tileTanDrop_, tileMoistAcc_, tileMaxDepth_;
    float maxDepth_ = 0.002f;
    std::vector<float> carveDist_;
    std::vector<std::vector<Splash>> tileSplash_;
    std::vector<uint8_t> wake_, waterTile_, wetTile_, prevWater2_;
    std::vector<uint8_t> setS_, setS2_, setW_, setW2_;
    std::vector<int> listS_, listS2_, listW2_;
    std::vector<float> tileChange_, tileMoistChange_;
    // What the eye could see change in a water tile this step, and what has built up unseen.
    std::vector<float> tileWaterDelta_, tileFoamMax_, tileSeenAcc_;
    std::vector<uint8_t> tileFoamWas_;
    std::vector<uint8_t> tileHasWater_, tileWet_, tileMoistWake_;
    float moistClock_ = 0;
    float time_ = 0;
};
