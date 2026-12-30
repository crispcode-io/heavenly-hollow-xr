#include "game/game.h"
#include <cstdio>
#include <cstring>
#include <limits>
#include <filesystem>
#include "core/assets.h"
#include "core/log.h"
#include "game/demo.h"   // quatFromBasis
#include "game/meshes.h"
#include "game/text.h"

namespace {
const float INF = std::numeric_limits<float>::infinity();
quat yawQuat(float a) { return quat::axisAngle({0, 1, 0}, a); }
float yawOf(const quat& q) {
    vec3 f = q.rotate({0, 0, -1});
    return std::atan2(-f.x, -f.z);
}
float easeOutBack(float t) {
    t = saturate(t);
    const float c1 = 1.70158f, c3 = c1 + 1;
    return 1 + c3 * std::pow(t - 1, 3.f) + c1 * std::pow(t - 1, 2.f);
}
float segDist(const vec3& p, const vec3& a, const vec3& b) {
    vec3 ab = b - a;
    float t = saturate(dot(p - a, ab) / std::max(dot(ab, ab), 1e-9f));
    return length(p - (a + ab * t));
}
}  // namespace

// The house model is 1 unit tall in its file (worldModelHeight scales it); the shelves sit at these fractions of its
// height, the four places on each spread across its width, a little in from the front edge.
vec3 Game::lanternHouseSlot(int k) const {
    const float h = worldModelHeight(int(WorldModel::LanternHouse));
    static const float shelfY[3] = {0.515f, 0.335f, 0.150f};   // measured from the model (top shelf first)
    const int row = std::min(2, k / 4), col = k % 4;
    const vec3 local = {(-0.21f + 0.14f * col) * h, shelfY[row] * h, 0.06f * h};
    return lanternHousePose().transform(local);
}

vec3 Game::lanternHouseDoor() const {
    const float h = worldModelHeight(int(WorldModel::LanternHouse));
    return lanternHousePose().transform({0, 0.35f * h, 0.04f});
}

const CreatureAsset* Game::creatureAsset(Species s) const {
    if (s >= speciesAssets.size()) return nullptr;
    if (!speciesTried_[s]) {
        speciesTried_[s] = 1;
        const SpeciesDef& d = speciesDef(s);
        std::vector<uint8_t> bytes;
        const std::string path = "creatures/" + d.file + ".nuv";
        if (d.model && loadAsset(path.c_str(), bytes) && speciesAssets[s].load(bytes))
            LOGI("Creature: loaded %s (%d KB, %d clips)", path.c_str(), int(bytes.size() / 1024), int(speciesAssets[s].clips.size()));
        else if (d.model)
            LOGW("Creature: %s is listed but did not load", path.c_str());
    }
    return speciesAssets[s].ok() ? &speciesAssets[s] : nullptr;
}

void Game::init(JobPool* pool, bool havePlacement, const Pose& savedBox, GameMode gameMode, Layout lay, uint32_t seed) {
    pool_ = pool;
    mode = gameMode;
    layout = lay;
    if (mode == GameMode::Tide && layout == Layout::Sandbox) layout = Layout::Beach;  // waves need a sea
    kW = plotInfo(plot).w; kD = plotInfo(plot).d;
    int nx = int(kW / kCell + 0.5f), nz = int(kD / kCell + 0.5f);
    if (!uiAtlas.ok()) {
        std::vector<uint8_t> bytes;
        if (loadAsset("ui/atlas.bin", bytes)) uiAtlas.load(bytes);
        else LOGW("UI: ui/atlas.bin not found (plain text UI)");
    }
    if (worldAssets.empty()) {
        worldAssets.resize(size_t(kWorldModels));
        int got = 0, equipmentLoaded = 0;
        for (int m = 0; m < kWorldModels; ++m) {
            std::vector<uint8_t> bytes;
            const auto model = WorldModel(m);
            if ((model == WorldModel::ToolScoop || model == WorldModel::ToolBottle ||
                model == WorldModel::ToolSack || model == WorldModel::ToolPouch || model == WorldModel::ToolRake || model == WorldModel::ToolHoe)) {
                const std::string file = std::string("mac/equipment/") + worldModelFile(m) + ".nuv";
                CreatureAsset equipment;
                if (loadAsset(file.c_str(), bytes) && equipment.load(bytes) && equipment.inToolGripSpace()) {
                    worldAssets[size_t(m)] = std::move(equipment);
                    ++equipmentLoaded;
                    ++got;
                    continue;
                }
                LOGW("Equipment: %s unavailable, using the world-kit model", file.c_str());
                bytes.clear();
            }
            const std::string path = std::string("world/") + worldModelFile(m) + ".nuv";
            if (loadAsset(path.c_str(), bytes) && worldAssets[size_t(m)].load(bytes)) ++got;
            else LOGW("World: %s did not load", path.c_str());
        }
        LOGI("Equipment: %d of 6 authored garden tools loaded", equipmentLoaded);
        LOGI("World: %d of %d world-kit models loaded", got, kWorldModels);
        Obstacles::learnShapes(worldAssets);   // their bases (walked round) and perch spots
    }
    if (speciesAssets.empty()) {
        // Every kind's model, where it has one; each file is read when the kind first comes (creatureAsset).
        speciesAssets.resize(size_t(speciesCount()));
        speciesTried_.assign(size_t(speciesCount()), 0);
        int models = 0;
        for (int s = 0; s < speciesCount(); ++s) models += speciesDef(Species(s)).model ? 1 : 0;
        LOGI("Creature: %d of %d kinds have a model", models, speciesCount());
    }
    sim.init(nx, nz, kCell, pool);
    rebuildLayout(seed);
    sim.applyBuildProgress(0);

    buildMenu();
    buildSettings();
    buildPlaces();
    tools[0].kind = Tool::Scoop;
    tools[1].kind = Tool::Bottle;
    tools[2].kind = Tool::Bucket;
    tools[3].kind = Tool::Rake;
    tools[4].kind = Tool::Seeds;
    tools[5].kind = Tool::Hoe;
    tools[6].kind = Tool::Shears;
    tools[7].kind = Tool::Sack;
    tools[Tool::Sack].species = layout == Layout::Garden ? int(GroundMaterial::Dirt) : int(GroundMaterial::Sand);
    setToolRests();

    loadPrefs();   // kept for every garden (main_menu.cpp); the basket's side there beats the garden's own
    loadKit();
    turn = turnGoal_ = loadTurn();
    turnVel = 0;
    tickNotch_ = int(std::lround(turn / kNotch));
    setTable(havePlacement ? savedBox : tablePose);
    if (havePlacement) {
        boxPlacedOnce = true;
        phase = Phase::Building;
        buildT = 0;
        resetTools();
    } else {
        phase = Phase::Placing;
    }
    LOGI("Game init: grid %dx%d (%d cells), placement %s", nx, nz, nx * nz, havePlacement ? "restored" : "needed");
    // The garden journal first (main_menu.h): the garden above is loaded and waits; the journal goes on to it.
    if (menuFirst) {
        menuNext_ = phase;
        phase = Phase::Menu;
        openMainMenu();
    }
}

void Game::rebuildLayout(uint32_t seed) {
    seed_ = seed;
    int nx = sim.nx, nz = sim.nz;
    heldProp[0] = heldProp[1] = -1;
    pointerCarryingProp = false;
    shopPending[0] = shopPending[1] = false;
    handSeed[0] = handSeed[1] = pinchSeed[0] = pinchSeed[1] = -1;
    creatures.clear(); visitors.clear();
    lanternPoints = lastLanternReward = 0;
    lanternRewardAt = -100.f;
    hasLanternWallet_ = tutorialLanternPaid_ = starterPurse_ = false;
    creatures.maxHere = std::max(3, std::min(Creatures::kMax, int(3 * (kW * kD) / (0.72f * 0.44f) + 0.5f)));
    // The gardener's path (docs/LEVELS.md): the platform asks for it (levelsOn as first set); a garden is on it if it is
    // new (it begins overgrown) or began so (Progress::path, kept beside it). Gardens from before keep playing as they
    // did, with nothing locked; other places never level.
    if (!levelsWantedSet_) { levelsWanted_ = levelsOn; levelsWantedSet_ = true; }
    const bool garden = layout == Layout::Garden;
    world.cropsGrowThroughCover = visitors.forageGarden = garden;
    bool saved = false;
    if (garden && !freshGarden && !savePath.empty())
        if (FILE* f = std::fopen(saveFile().c_str(), "rb")) { saved = true; std::fclose(f); }
    if (garden && levelsWanted_ && !freshGarden && !savePath.empty() && !progressPeeked_) { progress.load(savePath + ".progress"); progressPeeked_ = true; }
    const bool fresh = garden && levelsWanted_ && !saved && !progress.onPath;
    levelsOn = levelsWanted_ && garden && (fresh || progress.onPath);
    overgrown = levelsOn;
    if (fresh) progress.onPath = true;
    // A new path garden is overgrown with mess; a path garden on a size it has not been grown to yet is overgrown ground.
    terrain = garden && levelsOn && !saved ? makeOvergrown(nx, nz, kCell, seed) : makeTerrain(layout, nx, nz, kCell, garden ? 7u : seed);
    slab = terrain.slab;
    world.clear();
    world.buildRocks(terrain);
    castle = terrain.castleSpot;
    if (mode == GameMode::Tide) addCastle(terrain, castle);
    // The mess (docs/LEVELS.md section 4.1): grey slabs half sunk in the soil, chips tucked beside them, a rotten log at
    // the back right, and the big stone near the player (the Earthworm under it). Laid out first, so each piece sits in
    // a dent of its own that shows once it is lifted away.
    struct MessPiece { Prop::Kind kind; uint8_t variant; float x, z, dent, r; };
    std::vector<MessPiece> messList;
    if (fresh) {
        Rng mr(seed * 2246822519u + 11);
        const float W = terrain.width(), D = terrain.depth();
        messList.push_back({Prop::Stone, kBigStoneVariant, W * 0.44f, D - 0.090f, 0.0045f, 0.034f});
        messList.push_back({Prop::Stone, kMessVariant, W * 0.29f, D - 0.115f, 0.003f, 0.022f});
        messList.push_back({Prop::Stone, kMessVariant, W * 0.63f, D - 0.120f, 0.003f, 0.022f});
        const vec2 slabs[4] = {{W * 0.36f, D * 0.36f}, {W * 0.56f, D * 0.22f}, {W * 0.70f, D * 0.55f}, {W * 0.17f, D * 0.47f}};
        for (const vec2& s : slabs) {
            const float sx = s.x + mr.range(-0.02f, 0.02f), sz = s.y + mr.range(-0.02f, 0.02f);
            messList.push_back({Prop::Stone, kMessVariant, sx, sz, 0.003f, 0.022f});
            const int chips = 1 + int(mr.range(0.f, 1.99f));
            for (int c = 0; c < chips; ++c) {
                const float a = mr.range(0.f, 6.28f);
                messList.push_back({Prop::Stone, kChipVariant, sx + std::sin(a) * 0.032f, sz + std::cos(a) * 0.026f, 0.0015f, 0.011f});
            }
        }
        messList.push_back({Prop::HollowLog, kMessVariant, W * 0.80f, D * 0.23f, 0.0025f, 0.045f});
        for (const MessPiece& m : messList)
            for (int j = 0; j < terrain.nz; ++j)
                for (int i = 0; i < terrain.nx; ++i) {
                    const float x = (i + 0.5f) * terrain.dx, z = (j + 0.5f) * terrain.dx;
                    const float d2 = ((x - m.x) * (x - m.x) + (z - m.z) * (z - m.z)) / (m.r * m.r);
                    if (d2 > 1.f) continue;
                    const float k = (1.f - d2) * (1.f - d2);
                    const int c = terrain.at(i, j);
                    terrain.surface[c] = std::max(0.004f, terrain.surface[c] - m.dent * k);
                    terrain.bare[c] = terrain.surface[c];
                    terrain.grass[c] *= 1.f - k;   // nothing grows under a stone
                }
    }
    sim.loadTerrain(terrain);
    world.populate(sim, terrain, seed, mode == GameMode::Tide, castle);
    if (fresh) {
        world.props.clear();
        Rng mr(seed * 2654435761u + 7);
        const float W = sim.width(), D = sim.depth();
        for (const MessPiece& m : messList) {
            const float x = clampf(m.x, 0.03f, W - 0.03f), z = clampf(m.z, 0.03f, D - 0.03f);
            const int i = world.addProp(sim, m.kind, x, z);
            Prop& p = world.props[size_t(i)];
            p.variant = m.variant;
            p.anchor = {x, z};
            p.yaw = m.kind == Prop::HollowLog ? 2.6f : mr.range(0.f, 6.28f);   // the log's hollow end toward the player
            p.p.y -= m.variant == kChipVariant ? 0.0010f : 0.0015f;   // settled in
            if (m.variant == kBigStoneVariant) p.radius *= 1.5f;
            if (m.variant == kChipVariant) p.radius *= 0.6f;
        }
        LOGI("Garden: a new garden, overgrown: %zu pieces of mess to clear", world.props.size());
    }
    if (layout == Layout::Garden) loadGarden();
    bounds.wallThick = slab ? 0.f : kWallT;
    bounds.wallTop = slab ? -kFloorT : kWallH;
    bounds.tableY = -kFloorT;
    LOGI("Layout %s (seed %u): sea %s, %zu rocks, %zu springs", layoutName(layout), seed, terrain.seaOn ? "on" : "off",
         terrain.rocks.size(), terrain.springs.size());
}

// How far the turned plot's outline (walls included) reaches along the table direction n, over the
// strip |x - along| <= span across it (x measured along ax). Table frame, from the plot centre.
namespace {
float outlineReach(float W, float D, float turn, vec3 n, vec3 ax, float along, float span) {
    const float c = std::cos(turn), s = std::sin(turn);
    // The corners in the table frame (a yaw by `turn`), as (across, out) pairs.
    float px[8], py[8];
    int m = 0;
    const float cx[4] = {-W, W, W, -W}, cz[4] = {-D, -D, D, D};
    for (int k = 0; k < 4; ++k) {
        vec3 p = {c * cx[k] + s * cz[k], 0, -s * cx[k] + c * cz[k]};
        px[m] = dot(p, ax); py[m] = dot(p, n); ++m;
    }
    // Clip the quad to the strip (Sutherland-Hodgman, two edges), then take its furthest point.
    auto clip = [&](float edge, float sign) {
        float qx[8], qy[8];
        int r = 0;
        for (int k = 0; k < m; ++k) {
            int j = (k + 1) % m;
            float dk = sign * (px[k] - edge), dj = sign * (px[j] - edge);
            if (dk <= 0) { qx[r] = px[k]; qy[r] = py[k]; ++r; }
            if ((dk < 0) != (dj < 0) && dk != dj) {
                float t = dk / (dk - dj);
                qx[r] = px[k] + (px[j] - px[k]) * t; qy[r] = py[k] + (py[j] - py[k]) * t; ++r;
            }
        }
        m = r;
        for (int k = 0; k < r; ++k) { px[k] = qx[k]; py[k] = qy[k]; }
    };
    clip(along + span, 1.f);
    clip(along - span, -1.f);
    float best = 0;
    for (int k = 0; k < m; ++k) best = std::max(best, py[k]);
    return best;
}
}  // namespace

float Game::turnedHalfX() const { return std::fabs(std::cos(turn)) * kW * 0.5f + std::fabs(std::sin(turn)) * kD * 0.5f; }
float Game::turnedHalfZ() const { return std::fabs(std::sin(turn)) * kW * 0.5f + std::fabs(std::cos(turn)) * kD * 0.5f; }

void Game::setTable(const Pose& p) {
    tablePose = p;
    applyBox();
}

// The garden on the table: turned by `turn` about the plot's centre, raised by `lift` and tipped by `tilt` toward the
// player (the far side up), about the dock's left-right axis.
void Game::applyBox() {
    quat q = yawQuat(turn);
    if (tilt != 0.f) q = quat::axisAngle(dockLocal.q.rotate({1, 0, 0}), tilt) * q;
    boxPose = tablePose * Pose{vec3(0, lift, 0), q};
}

// Rest poses depend on the frame style: on the table beside a slab, on the sand in the wooden box.
// Which edge of the plot the player is at, and where along it: the bench goes there. It lives in
// the table's frame, so it stays with the player while the garden turns; it only draws back as a
// corner of the turned plot comes round toward it, and comes in again after.
void Game::updateDock(const FrameInput& in, float dt) {
    if (dockPinned && dockOk_) return;
    vec3 hl = tablePose.inverseTransform(in.head.p);
    const float wall = slab ? 0.f : kWallT;
    const float hx = turnedHalfX() + wall, hz = turnedHalfZ() + wall;
    const float out[4] = {hl.z - hz, hl.x - hx, -hl.z - hz, -hl.x - hx};   // near, right, far, left
    int best = 0;
    for (int s = 1; s < 4; ++s) if (out[s] > out[best]) best = s;
    if (!dockOk_) { dockSide_ = best; dockSideT_ = 0; }
    // Change sides only when the player has clearly gone round, and stayed there a moment.
    dockSideT_ = (best != dockSide_ && out[best] > out[dockSide_] + 0.12f) ? dockSideT_ + dt : 0.f;
    if (dockSideT_ > 0.8f) { dockSide_ = best; dockSideT_ = 0; dockOk_ = false; }
    quat q = yawQuat(dockSide_ * 0.5f * kPi);
    vec3 ax = q.rotate({1, 0, 0}), n = q.rotate({0, 0, 1});
    float halfLen = (dockSide_ & 1) ? hz - wall : hx - wall;
    float want = clampf(dot(hl, ax), -halfLen, halfLen);
    bool fresh = !dockOk_;
    if (!dockOk_) { dockAlong_ = want; dockOk_ = true; }
    // It keeps still while you lean and reach, and comes along once you have really moved.
    if (std::fabs(want - dockAlong_) > 0.14f) dockAlong_ += (want - dockAlong_) * std::min(1.f, dt * 2.5f);
    // Clear of the plot's outline: the board in the middle, the rack (which stands further out) to either side.
    const float hw = kW * 0.5f + wall, hd = kD * 0.5f + wall;
    float reach = std::max(outlineReach(hw, hd, turn, n, ax, dockAlong_, 0.17f), outlineReach(hw, hd, turn, n, ax, dockAlong_, 0.55f) - 0.03f);
    if (fresh || !dockReachOk_) dockReach_ = reach;
    dockReach_ += (reach - dockReach_) * std::min(1.f, dt * 8.f);
    dockReachOk_ = true;
    dockLocal = {n * dockReach_ + ax * dockAlong_, q};
}

// ---- turning the garden ----
// The garden is a lazy Susan on the table: close a hand on the rim and drag it round, or step it a
// notch with the thumbstick or the bench arrows. Let go and it drifts a little and settles into the
// nearest of the notches every 45 degrees.
namespace {
constexpr float kGripNotch = 0.35f;    // how much a held rim is drawn toward a notch (0 none .. <1)
constexpr float kNotchK = 45.f;        // the notch spring, 1/s^2 (about 1 Hz close to a notch)
constexpr float kTurnDrag = 5.5f;      // friction once let go, 1/s: a flick runs on a quarter of a radian or so
constexpr float kSnapW = 10.f;         // stick and arrows: a critically damped step, about half a second a notch
constexpr float kTurnMaxVel = 3.5f;    // rad/s
}  // namespace

float Game::rimTop() const {
    if (!slab) return kWallH;
    float sum = 0;
    for (int j = 0; j < 5; ++j)
        for (int i = 0; i < 7; ++i) sum += sim.sandAt(sim.width() * (i + 0.5f) / 7.f, sim.depth() * (j + 0.5f) / 5.f);
    return sum / 35.f;
}

// Where a hand closes: a fist round its middle, a pinch between finger and thumb.
vec3 Game::rimGripPoint(int h, const HandInput& hi) const {
    const bool pinchNow = handBare[h] && handPinchOk_[h] && handPose[h].pinch > handFist_[h];
    // Holding the rim, the way the hand took hold stays: the point does not jump between the
    // pinch and the fist as the two values cross.
    const bool pinch = h == rimGrip && handTuning.steady ? rimByPinch_ && handBare[h] && handPinchOk_[h] : pinchNow;
    if (pinch) return handPinchPt_[h];
    return handBare[h] ? handPose[h].palm : hi.grip.p;
}

// Can this hand take hold of the rim here? Only an empty hand, on the rim itself (not over the sand,
// where it would be digging), and only when nothing it could pick up is within reach.
// The corner knobs (2026-11-28): on top of the two near corners of the plot's rim (the basket and MENU's post stand
// beside the plot, a little back).
Pose Game::cornerWorld(int side) const {
    const Pose d = dock();
    const vec3 c = d.inverseTransform(tablePose.p);
    const float wall = slab ? 0.f : kWallT;
    const float half = ((dockSide_ & 1) ? turnedHalfZ() : turnedHalfX()) + wall;
    return {d.transform({c.x + float(side) * (half - 0.5f * wall), rimTop() + 0.008f, -0.5f * wall}), d.q};
}

bool Game::nearCorner(vec3 p, float r) const {
    return length(p - cornerWorld(-1).p) < r || length(p - cornerWorld(1).p) < r;
}

// A corner taken in one hand moves the table with the hand and turns it as the wrist turns (past a few degrees, so a
// plain drag does not twist it); both corners taken, the table follows both hands like a tray. It turns about the hand.
void Game::updateCornerDrag(const FrameInput& in, Haptics& out, float dt) {
    const bool can = phase == Phase::Playing && !pointerGardenTools && rimGrip < 0;
    auto point = [&](int h) { return handBare[h] ? handPinchPt_[h] : in.hands[h].grip.p; };
    auto handYaw = [&](int h) {
        vec3 f = handBare[h] ? handPose[h].fingers : in.hands[h].grip.q.rotate({0, 0, -1});
        f.y = 0;
        return length(f) > 0.2f ? std::atan2(f.x, f.z) : 0.f;
    };
    auto wrap = [](float a) { while (a > kPi) a -= 2.f * kPi; while (a < -kPi) a += 2.f * kPi; return a; };
    bool closed[2];
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        // (2026-11-28, Justin: "too sensitive, you really need to pinch them") A firm pinch of a bare hand (not a fist),
        // or a controller's grip button.
        closed[h] = hi.valid && (handBare[h] ? handPose[h].pinch > (cornerPrev_[h] ? 0.50f : 0.88f) && handPose[h].grasp < 0.65f
                                             : hi.grab > (cornerPrev_[h] ? 0.35f : 0.75f));
    }
    auto restart = [&]() {   // the hands' grip points and the table as they are now
        cornerEngaged_ = cornerDrag2 >= 0;   // one hand: nothing moves until the pinch has travelled 1.5 cm
        cornerTable_ = tablePose;
        if (cornerDrag >= 0) { cornerFrom_ = point(cornerDrag); cornerYaw0_ = handYaw(cornerDrag); }
        if (cornerDrag2 >= 0) corner2From_ = point(cornerDrag2);
    };
    // Letting go: the second hand alone carries on; the last one lets the table rest where it is.
    if (cornerDrag2 >= 0 && (!can || !closed[cornerDrag2])) { cornerDrag2 = -1; restart(); }
    if (cornerDrag >= 0 && (!can || !closed[cornerDrag])) {
        const int h = cornerDrag;
        if (cornerDrag2 >= 0) {
            cornerDrag = cornerDrag2;
            cornerDrag2 = -1;
            cornerSide = -cornerSide;
            restart();
        } else {
            cornerDrag = -1;
            placementSaved = true;
            rememberHeadAnchor(headNow_);
            ++sound.drop;
            LOGI("Table: let go of its %s corner", cornerSide < 0 ? "left" : "right");
        }
        out.amplitude[h] = std::max(out.amplitude[h], 0.4f);
        out.seconds[h] = 0.05f;
    }
    // Taking hold: a pinch or a fist at a knob (the other knob, for a second hand).
    float near[2] = {0, 0};
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        if (!can || h == cornerDrag || h == cornerDrag2 || !hi.valid || holding(h) || handLoad[h] > 1e-7f || pinchSeed[h] >= 0 || handSeed[h] >= 0) continue;
        const vec3 p = point(h);
        for (int side = -1; side <= 1; side += 2) {
            if (cornerDrag >= 0 && side == cornerSide) continue;
            const float d = length(p - cornerWorld(side).p);
            const int k = side > 0 ? 1 : 0;
            near[k] = std::max(near[k], smoothstep(0.08f, 0.03f, d));
            if (!closed[h] || cornerPrev_[h] || d > (handBare[h] ? 0.026f : 0.040f)) continue;
            if (cornerDrag < 0) { cornerDrag = h; cornerSide = side; }
            else cornerDrag2 = h;
            restart();
            ++sound.grab;
            out.amplitude[h] = std::max(out.amplitude[h], 0.5f);
            out.seconds[h] = 0.05f;
            LOGI("Table: %s hand took the %s corner%s", h ? "right" : "left", side < 0 ? "left" : "right", cornerDrag2 == h ? " (both hands)" : "");
            break;
        }
    }
    for (int h = 0; h < 2; ++h) cornerPrev_[h] = closed[h];
    // Moving: the table comes with the hand(s); what rests on it comes along.
    if (cornerDrag >= 0 && !cornerEngaged_ && length(point(cornerDrag) - cornerFrom_) > 0.015f) {
        cornerEngaged_ = true;   // from here, without a jump
        cornerFrom_ = point(cornerDrag);
        cornerYaw0_ = handYaw(cornerDrag);
        cornerTable_ = tablePose;
    }
    if (cornerDrag >= 0 && cornerEngaged_) {
        const vec3 a = point(cornerDrag);
        Pose next;
        if (cornerDrag2 >= 0) {
            const vec3 b = point(cornerDrag2);
            vec3 d0 = corner2From_ - cornerFrom_, d1 = b - a;
            d0.y = d1.y = 0;
            const float yaw = length(d0) > 0.05f && length(d1) > 0.05f ? wrap(std::atan2(d1.x, d1.z) - std::atan2(d0.x, d0.z)) : 0.f;
            const vec3 m0 = (cornerFrom_ + corner2From_) * 0.5f, m1 = (a + b) * 0.5f;
            const quat r = quat::axisAngle({0, 1, 0}, yaw);
            next = {m1 + r.rotate(cornerTable_.p - m0), normalize(r * cornerTable_.q)};
        } else {
            constexpr float kTwistDead = 8.f * kPi / 180.f;
            float yaw = wrap(handYaw(cornerDrag) - cornerYaw0_);
            yaw = yaw > kTwistDead ? yaw - kTwistDead : yaw < -kTwistDead ? yaw + kTwistDead : 0.f;
            const quat r = quat::axisAngle({0, 1, 0}, yaw);
            next = {a + r.rotate(cornerTable_.p - cornerFrom_), normalize(r * cornerTable_.q)};
        }
        const Pose change = next * tablePose.inverse();
        setTable(next);
        for (Tool& t : tools) if (t.heldBy < 0) t.pose = change * t.pose;
    }
    if (cornerDrag >= 0) near[cornerSide > 0 ? 1 : 0] = 1.f;
    if (cornerDrag2 >= 0) near[cornerSide > 0 ? 0 : 1] = 1.f;
    for (int k = 0; k < 2; ++k) cornerHover[k] += (near[k] - cornerHover[k]) * std::min(1.f, dt * 10.f);
}

bool Game::rimGripStart(int h, const HandInput& hi, vec3& at) const {
    if (!opened(Unlock::Feature, int(Feature::Turn))) return false;   // turning opens at level 4 (docs/LEVELS.md)
    if (cornerDrag >= 0 || nearCorner(rimGripPoint(h, hi), 0.05f)) return false;   // at a corner knob: that moves the table
    if (!hi.valid || holding(h) || handLoad[h] > 1e-7f || pinchSeed[h] >= 0 || handSeed[h] >= 0 || handPoke[h]) return false;
    const vec3 p = rimGripPoint(h, hi);
    const vec3 l = boxPose.inverseTransform(p);
    const float wall = slab ? 0.f : kWallT;
    const float ex = std::fabs(l.x) - kW * 0.5f, ez = std::fabs(l.z) - kD * 0.5f;
    const float o = (ex > 0 && ez > 0) ? std::sqrt(ex * ex + ez * ez) : std::max(ex, ez);   // past the edge of the sand
    if (o < -0.004f || o > wall + 0.07f) return false;
    if (l.y < -0.04f || l.y > rimTop() + 0.07f) return false;
    // (2026-11-19) A hand past the sand's edge is on the rim: only something right at its fingers stops it taking hold
    // (before, any tool within 8 cm or prop within 6 cm did, and turning was hard to start near a busy edge).
    const bool outside = o > 0.004f;
    if (length(p - basketWorld().transform({0, 0.06f, 0})) < 0.075f) return false;   // at the basket: reaching into it
    for (int k = 0; k < kTools; ++k) {
        const Tool& t = tools[k];
        if (t.heldBy >= 0 || !toolOut(k)) continue;
        if (toolGrabDistance(t, hi.grip.p) < (outside ? 0.03f : 0.08f)) return false;
        if (handBare[h] && toolGrabDistance(t, handPinchPt_[h]) < (outside ? 0.025f : 0.06f)) return false;
    }
    for (const TrayProp& tp : propTray) if (length(p - tp.p) < (outside ? 0.035f : 0.06f)) return false;
    const vec3 s = worldToSim(p);
    for (const Prop& q : world.props) if (!q.held && length(q.p - s) < (outside ? 0.022f : 0.06f)) return false;
    for (const MenuButton& b : menu) {
        if (!b.shown) continue;
        vec3 m = menuWorld(b).inverseTransform(p);
        const vec2 half = b.r > 0 ? vec2{b.r, b.r} : vec2{kButtonW * 0.5f, kButtonH * 0.5f};
        if (std::fabs(m.x) < half.x + 0.015f && std::fabs(m.y) < half.y + 0.015f && std::fabs(m.z) < 0.04f) return false;
    }
    at = p;
    return true;
}

void Game::turnBy(int notches) {
    const float base = turnSnap_ ? turnGoal_ : std::round(turn / kNotch) * kNotch;
    turnGoal_ = base + notches * kNotch;
    turnGoal_ = clampf(turnGoal_, turn - 3 * kNotch, turn + 3 * kNotch);   // a few presses queue up, not a dozen
    turnGoal_ = std::round(turnGoal_ / kNotch) * kNotch;
    turnSnap_ = true;
    turnSettled_ = false;
    ++turnSnaps;
}

// Turn the garden to `a`. Everything that lives in the garden's frame (sand, water, plants, props,
// animals, the seed aim and flashes, glows, mist) turns with it for free. What is in the room stays:
// grains and drops in the air keep their course, so in the garden's frame they turn back the other way.
// A tool lying on the plot is carried round with it.
void Game::setTurn(float a) {
    const float d = a - turn;
    if (d == 0.f) return;
    turnSettled_ = false;
    const float cx = sim.width() * 0.5f, cz = sim.depth() * 0.5f;
    const float c = std::cos(-d), s = std::sin(-d);
    auto spinV = [&](vec3& v) { float x = v.x, z = v.z; v.x = c * x + s * z; v.z = -s * x + c * z; };
    auto spinP = [&](vec3& p) { vec3 r = {p.x - cx, 0, p.z - cz}; spinV(r); p.x = cx + r.x; p.z = cz + r.z; };
    for (Particle& q : particles.list) { spinP(q.p); spinV(q.v); }
    // A hand held still while the garden turns is not a hand sweeping at the animals.
    for (int h = 0; h < 2; ++h) if (handPrevOk_[h]) spinP(handPrevS_[h]);
    const quat qd = yawQuat(d);
    for (Tool& t : tools) {
        if (t.heldBy >= 0 || t.homeT <= 0) continue;
        vec3 sp = worldToSim(t.pose.p);
        const float m = kWallT + 0.04f;
        if (sp.x < -m || sp.z < -m || sp.x > kW + m || sp.z > kD + m) continue;   // off the plot, on the table: it stays
        t.pose.p = boxPose.p + qd.rotate(t.pose.p - boxPose.p);
        t.pose.q = normalize(qd * t.pose.q);
    }
    turn = a;
    applyBox();
}

void Game::updateTurn(const FrameInput& in, Haptics& out, float dt) {
    const bool play = phase == Phase::Playing;
    // 1. The rim, held and dragged round like a turntable.
    int hover = -1;
    vec3 hoverAt;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        GestureLatch& rl = handLatch[h].rim;
        const bool rawGrab = hi.grab > (rimPrevGrab_[h] ? 0.35f : 0.6f);
        const bool grabbing = !hi.valid                        ? rl.quiet(rawGrab)
                              : handTuning.steady && handBare[h] ? rl.update(hi.grab > 0.6f, hi.grab <= 0.35f, 0.f, 0.05f, dt)
                                                               : rl.set(rawGrab);
        if (h == rimGrip) {
            const vec3 p = rimGripPoint(h, hi);
            const bool away = length(p - simToWorld(rimGripAt)) > 0.15f;   // the hand has slipped off it
            if (!play || !hi.valid || !grabbing || away) {
                ++handStats[h].rimLets;
                rimGrip = -1;
                turnVel = clampf(turnVel, -kTurnMaxVel, kTurnMaxVel);
                turnSettled_ = false;
                ++sound.drop;
                LOGI("Turn: let go of the rim at %.1f deg, %.2f rad/s", turn * 180.f / kPi, turnVel);
            }
        } else if (rimGrip < 0 && play && hi.valid) {
            vec3 at;
            const bool can = rimGripStart(h, hi, at);
            if (can && grabbing && !rimPrevGrab_[h]) {
                rimByPinch_ = handBare[h] && handPinchOk_[h] && handPose[h].pinch > handFist_[h];
                rimGrip = h;
                turnHand_ = h;
                rimGripAt = worldToSim(at);
                const vec3 l = tablePose.inverseTransform(at);
                gripPhi_ = std::atan2(l.x, l.z);
                gripTarget_ = turn;
                turnSnap_ = false;
                ++rimGrips;
                ++sound.grab;
                if (!handBare[h]) { out.amplitude[h] = std::max(out.amplitude[h], 0.4f); out.seconds[h] = 0.04f; }
                LOGI("Turn: %s hand took hold of the rim at %.1f deg", h ? "right" : "left", turn * 180.f / kPi);
            } else if (can && !grabbing && hover < 0) {
                hover = h;
                hoverAt = at;
            }
        }
        rimPrevGrab_[h] = grabbing;
    }
    // A second hand on the rim (both hands holding it): lifting raises and tips the garden toward the player.
    if (rimGrip >= 0 && play) {
        const int o = 1 - rimGrip;
        const HandInput& ho = in.hands[o];
        const bool oGrab = ho.valid && ho.grab > (liftPrev_[o] ? 0.35f : 0.6f);
        if (rimGrip2 == o && (!oGrab || !in.hands[rimGrip].valid)) {
            rimGrip2 = -1;
            LOGI("Turn: the second hand let go; the garden settles back (lift %.0f mm, tilt %.0f deg)", lift * 1000.f, tilt * 180.f / kPi);
        } else if (rimGrip2 < 0 && oGrab && !liftPrev_[o] && opened(Unlock::Feature, int(Feature::Lift))) {
            vec3 at;
            if (rimGripStart(o, ho, at)) {
                rimGrip2 = o;
                liftFrom_ = 0.5f * (rimGripPoint(rimGrip, in.hands[rimGrip]).y + rimGripPoint(o, ho).y) - lift;
                ++lifts;
                ++sound.grab;
                LOGI("Turn: both hands on the rim: lifting");
            }
        }
        liftPrev_[o] = oGrab;
    } else {
        rimGrip2 = -1;
        for (int h = 0; h < 2; ++h) liftPrev_[h] = in.hands[h].valid && in.hands[h].grab > 0.6f;
    }
    {
        float liftGoal = 0;
        if (rimGrip2 >= 0) {
            const float mean = 0.5f * (rimGripPoint(rimGrip, in.hands[rimGrip]).y + rimGripPoint(rimGrip2, in.hands[rimGrip2]).y);
            liftGoal = clampf(mean - liftFrom_, 0.f, kMaxLift);
        }
        const float was = lift;
        lift += (liftGoal - lift) * std::min(1.f, dt * (rimGrip2 >= 0 ? 14.f : 9.f));   // back down in about 0.6 s
        if (std::fabs(lift) < 1e-4f && liftGoal == 0.f) lift = 0;
        tilt = kMaxTilt * (lift / kMaxLift);
        if (lift != was) applyBox();
    }
    if (rimGrip >= 0 && rimGrip2 >= 0) {
        // Lifting, not turning: the garden keeps its heading while both hands hold it.
        const vec3 l = tablePose.inverseTransform(rimGripPoint(rimGrip, in.hands[rimGrip]));
        gripPhi_ = std::atan2(l.x, l.z);
        gripTarget_ = turn;
    } else if (rimGrip >= 0) {
        // The garden follows the hand round the plot's centre; near a notch it holds back a little.
        const vec3 p = rimGripPoint(rimGrip, in.hands[rimGrip]);
        const vec3 l = tablePose.inverseTransform(p);
        if (l.x * l.x + l.z * l.z > 0.02f * 0.02f) {
            float phi = std::atan2(l.x, l.z);
            gripTarget_ += std::remainder(phi - gripPhi_, 2 * kPi);
            gripPhi_ = phi;
        }
        const float shaped = gripTarget_ - kGripNotch * std::sin(8.f * gripTarget_) / 8.f;
        const float next = turn + (shaped - turn) * (1.f - std::exp(-dt * 25.f));
        turnVel += ((next - turn) / dt - turnVel) * std::min(1.f, dt * 12.f);
        setTurn(next);
    } else {
        // 2. The thumbstick: a notch for each push to the side.
        for (int h = 0; h < 2 && play; ++h) {
            const HandInput& hi = in.hands[h];
            if (!hi.valid || hi.bare) { stickArmed_[h] = true; continue; }
            const float x = hi.stick.x;
            if (stickArmed_[h] && std::fabs(x) > 0.7f && std::fabs(x) > std::fabs(hi.stick.y)) {
                stickArmed_[h] = false;
                turnHand_ = h;
                turnBy(x > 0 ? 1 : -1);
            } else if (std::fabs(x) < 0.3f) {
                stickArmed_[h] = true;
            }
        }
        // 3. Free: stepping to a notch, or drifting and settling into the nearest one.
        float a = turn, v = turnVel;
        if (turnSnap_) {
            v += (kSnapW * kSnapW * (turnGoal_ - a) - 2.f * kSnapW * v) * dt;
            a += v * dt;
            if (std::fabs(turnGoal_ - a) < 0.0015f && std::fabs(v) < 0.03f) { a = turnGoal_; v = 0; turnSnap_ = false; }
        } else if (!turnSettled_) {
            v += (-kNotchK * std::sin(8.f * a) / 8.f - kTurnDrag * v) * dt;
            v = clampf(v, -kTurnMaxVel, kTurnMaxVel);
            a += v * dt;
            const float near = std::round(a / kNotch) * kNotch;
            if (std::fabs(a - near) < 0.0015f && std::fabs(v) < 0.02f) { a = near; v = 0; }
        }
        turnVel = v;
        if (a != turn) setTurn(a);
        else if (!turnSettled_ && v == 0.f && !turnSnap_) {
            // At rest in a notch: remember it.
            turnSettled_ = true;
            turnVel = 0;
            saveTurn();
            placementSaved = true;
            LOGI("Turn: settled at %.0f deg", std::remainder(turn, 2 * kPi) * 180.f / kPi);
        }
    }
    // 4. A soft tick (and a buzz in a controller) each time it comes to a notch.
    const int nearN = int(std::lround(turn / kNotch));
    const float off = std::fabs(turn - nearN * kNotch);
    if (off > 0.21f) tickArmed_ = true;   // 12 degrees away: the next notch it meets will tick
    if (off < 0.012f && (tickArmed_ || nearN != tickNotch_)) {
        tickArmed_ = false;
        tickNotch_ = nearN;
        ++sound.click;
        ++turnTicks;
        if (turnHand_ >= 0 && !handBare[turnHand_]) {
            out.amplitude[turnHand_] = std::max(out.amplitude[turnHand_], 0.35f);
            out.seconds[turnHand_] = std::max(out.seconds[turnHand_], 0.03f);
        }
    }
    // 5. The rim's light: faint where a free hand could take hold, brighter while it is held.
    float glow = 0;
    if (rimGrip >= 0) glow = 1;
    else if (hover >= 0) { glow = 0.35f; rimGripAt = worldToSim(hoverAt); }
    rimGlow += (glow - rimGlow) * std::min(1.f, dt * (glow > rimGlow ? 10.f : 3.f));
}

void Game::saveTurn() const {
    if (savePath.empty()) return;
    if (FILE* f = std::fopen((savePath + ".turn").c_str(), "wb")) {
        std::fprintf(f, "%.5f\n", std::remainder(turn, 2 * kPi));
        std::fclose(f);
    }
}

float Game::loadTurn() const {
    if (savePath.empty() || freshGarden) return 0;
    float a = 0;
    if (FILE* f = std::fopen((savePath + ".turn").c_str(), "rb")) {
        if (std::fscanf(f, "%f", &a) != 1 || !std::isfinite(a) || std::fabs(a) > 7.f) a = 0;
        std::fclose(f);
    }
    return std::round(a / kNotch) * kNotch;
}

// The rack, in the bench's frame: the standing things (bottle, bucket, pouch, sack) to the left of
// the menu, the long-handled tools to the right, lying with their handles toward you.
void Game::setToolRests() {
    const float y = 0.035f;
    tools[1].restLocal = {vec3(-0.225f, 0.215f, 0.11f), quat()};
    tools[2].restLocal = {vec3(-0.315f, 0.06f, 0.11f), quat()};
    tools[4].restLocal = {vec3(-0.395f, 0.035f, 0.11f), quat()};
    tools[7].restLocal = {vec3(-0.485f, 0.035f, 0.11f), quat()};
    tools[0].restLocal = {vec3(0.225f, y, 0.235f), quat()};
    tools[3].restLocal = {vec3(0.325f, y + 0.03f, 0.19f), quat()};
    tools[5].restLocal = {vec3(0.425f, y + 0.045f, 0.19f), quat()};
    tools[6].restLocal = {vec3(0.505f, y, 0.16f), quat()};
    return;
    if (slab) {
        tools[0].restLocal = {vec3(kW * 0.5f + 0.07f, 0.04f, 0.13f), quat()};
        tools[1].restLocal = {vec3(-kW * 0.5f - 0.07f, 0.26f, 0.12f), quat()};
        tools[2].restLocal = {vec3(-kW * 0.5f - 0.07f, 0.06f, -0.09f), quat()};
        tools[3].restLocal = {vec3(kW * 0.5f + 0.07f, 0.06f, -0.04f), quat()};
        tools[4].restLocal = {vec3(-kW * 0.5f - 0.07f, 0.05f, 0.015f), quat()};
        // A second row further out: hoe and shears on the right, the sack on the left.
        tools[5].restLocal = {vec3(kW * 0.5f + 0.16f, 0.07f, -0.02f), quat()};
        tools[6].restLocal = {vec3(kW * 0.5f + 0.16f, 0.04f, 0.15f), quat()};
        tools[7].restLocal = {vec3(-kW * 0.5f - 0.17f, 0.05f, 0.06f), quat()};
    } else {
        tools[0].restLocal = {vec3(0.20f, 0.07f, 0.11f), quat::axisAngle({0, 1, 0}, 0.25f * kPi)};
        tools[1].restLocal = {vec3(0.29f, 0.26f, -0.14f), quat::axisAngle({0, 1, 0}, 0.5f * kPi)};
        tools[2].restLocal = {vec3(-0.28f, 0.10f, 0.14f), quat()};
        tools[3].restLocal = {vec3(-0.05f, 0.08f, -0.15f), quat::axisAngle({0, 1, 0}, 0.5f * kPi)};
        tools[4].restLocal = {vec3(0.05f, 0.10f, 0.14f), quat()};
        tools[5].restLocal = {vec3(kW * 0.5f + 0.10f, 0.07f, -0.02f), quat()};
        tools[6].restLocal = {vec3(kW * 0.5f + 0.10f, 0.04f, 0.15f), quat()};
        tools[7].restLocal = {vec3(-kW * 0.5f - 0.11f, 0.05f, 0.06f), quat()};
    }
}

// ---- plot sizes ----
const Game::PlotInfo& Game::plotInfo(int i) {
    // Multiples of 16 cells (4 cm). Small is forearm reach; large is a desk; huge is a dining table.
    // Giant is a floor-sized experiment for measuring where things break.
    static const PlotInfo sizes[kPlots] = {{"SMALL", 0.72f, 0.44f}, {"MEDIUM", 0.96f, 0.60f}, {"LARGE", 1.20f, 0.72f}, {"HUGE", 1.60f, 0.88f},
                                           {"GIANT", 2.40f, 1.20f}};
    return sizes[i < 0 ? 0 : (i >= kPlots ? kPlots - 1 : i)];
}
// The name shown under SIZE (PlotInfo::name stays English: it names the save files).
const char* Game::plotLabel(int i) {
    static const char* keys[kPlots] = {"plot.small", "plot.medium", "plot.large", "plot.huge", "plot.giant"};
    return tr(keys[i < 0 ? 0 : (i >= kPlots ? kPlots - 1 : i)]);
}

void Game::setPlot(int i) {
    if (i < 0) {
        i = 2;   // a new player starts on the large plot (a desk's worth)
        // The gardener's path starts small and grows (docs/LEVELS.md section 7), unless a large garden is already kept.
        if (levelsOn) {
            bool largeKept = false;
            if (!savePath.empty())
                if (FILE* f = std::fopen((savePath + "." + plotInfo(2).name).c_str(), "rb")) { largeKept = true; std::fclose(f); }
            if (!largeKept) i = 0;
        }
        if (!savePath.empty())
            if (FILE* f = std::fopen((savePath + ".size").c_str(), "rb")) {
                int c = std::fgetc(f);
                if (c >= '0' && c < '0' + kPlots) i = c - '0';
                std::fclose(f);
            }
    }
    plot = i < 0 ? 0 : (i >= kPlots ? kPlots - 1 : i);
    kW = plotInfo(plot).w; kD = plotInfo(plot).d;
}

// Sets the plot size and re-creates the sim grid (the caller regenerates the layout).
void Game::applyPlot(int i) {
    float oldHz = turnedHalfZ();
    plot = ((i % kPlots) + kPlots) % kPlots;
    kW = plotInfo(plot).w; kD = plotInfo(plot).d;
    // The near edge stays where it is on your table; the plot grows away from you.
    setTable({tablePose.p + tablePose.q.rotate({0, 0, -(turnedHalfZ() - oldHz)}), tablePose.q});
    placementSaved = true;
    for (Tool& t : tools) { t.heldBy = -1; t.load = 0; }
    sim.init(int(kW / kCell + 0.5f), int(kD / kCell + 0.5f), kCell, pool_);
    buildMenu();
}

void Game::resizePlot(int i) {
    saveGarden();
    i = ((i % kPlots) + kPlots) % kPlots;
    bool sea = layout == Layout::Beach || layout == Layout::Creek || layout == Layout::Island;
    if (sea && i > kMaxSeaPlot) i = 0;   // the SIZE button wraps early on slabs with a sea
    applyPlot(i);
    gameOver = false;
    rebuildLayout(seed_);
    buildMenu();
    setToolRests();
    particles.clear();
    sim.applyBuildProgress(0);
    resetTools();
    phase = Phase::Building;
    buildT = 0.3f;
    LOGI("Plot: %s, %.0f x %.0f cm, %d x %d cells", plotInfo(plot).name, kW * 100, kD * 100, sim.nx, sim.nz);
}

// Each plot size keeps its own garden.
// The Scuttlebugs keep their own fuller life (creatures.cpp); with the crab's model loaded, their states pick its clips.
void Game::animateCritters(float dt) {
    const CreatureAsset* a = creatureAsset(speciesByKey("crab"));
    critterAnim.resize(creatures.list.size());
    if (!a) return;
    const int move = a->clip("move"), idle = a->clip("idle"), happy = a->clip("happy"), sleep = a->clip("sleep"), blink = a->clip("blink");
    int sig = -1;
    for (int k = 0; k < int(a->clips.size()); ++k) {
        const std::string& n = a->clips[size_t(k)].name;
        if (n != "idle" && n != "move" && n != "happy" && n != "sleep" && n.rfind("blink", 0) != 0 && n.rfind("lids_", 0) != 0) { sig = k; break; }
    }
    for (size_t i = 0; i < creatures.list.size(); ++i) {
        const Critter& k = creatures.list[i];
        AnimState& s = critterAnim[i];
        if (s.seed == 1) s.seed = uint32_t(i * 7919 + 13) * 2654435761u | 1u;
        s.rate = 1;
        if (k.state == Critter::Digging || k.state == Critter::Eating) animPlay(s, sig >= 0 ? sig : idle, true, 0.3f);
        else if (k.state == Critter::OnHand) animPlay(s, happy >= 0 ? happy : idle, true, 0.3f);
        else if (k.moving > 0.3f) { animPlay(s, move, true, 0.25f); s.rate = clampf(k.moving * 1.2f, 0.6f, 2.f); }
        else if (nightAmount() > 0.6f && sleep >= 0) animPlay(s, sleep, true, 0.6f);
        else animPlay(s, idle, true, 0.4f);
        animAdvance(s, *a, dt, blink);
    }
}

std::string Game::saveFile() const { return savePath + "." + plotInfo(plot).name; }

// ---- the saved garden ----
namespace {
const uint32_t kSaveMagic = 0x32474253;  // "SBG2"
const uint32_t kWalletMagic = 0x31544C57; // WLT1, appended after the Lantern House
const uint32_t kWalletMagic2 = 0x32544C57; // WLT2: WLT1 and whether the starting coins were given
static_assert(sizeof(Critter) == offsetof(Critter, hasHome) + 4, "Keep the legacy critter save layout");
}
int Game::propPrice(int kind) {
    switch (kind) {
        case Prop::Stone: case Prop::LeafPile: return 3;
        case Prop::Fence: case Prop::Ball: case Prop::Trinket: return 5;
        case Prop::Umbrella: case Prop::Perch: case Prop::SteppingStones: return 6;
        case Prop::Hut: case Prop::Coop: case Prop::Bridge: case Prop::Den: return 15;
        case Prop::Gate: case Prop::Shrine: case Prop::Spring: return 20;
        default: return 10;
    }
}

bool Game::stocksProp(int kind) const {
    if (kind < 0 || kind >= Prop::KindCount || isProduce(kind) ||
        layout != Layout::Garden || phase != Phase::Playing || lesson.active()) return false;
    return kind == Prop::Stone || kind == Prop::Fence || kind == Prop::Torch || kind == Prop::Umbrella ||
           opened(Unlock::Prop, kind);
}

bool Game::purchaseProp(Prop::Kind kind, vec3 site) {
    const bool supply = kind == Prop::Cucumber && opened(Unlock::Prop, kind);
    const int cost = supply ? 0 : propPrice(kind);
    if ((!supply && !stocksProp(kind)) || world.props.size() >= 499 || cost > lanternPoints) return false;
    world.addProp(sim, kind, site.x, site.z);
    lanternPoints -= cost;
    if (cost && !savePath.empty() && !saveGarden()) {
        world.props.pop_back();
        lanternPoints += cost;
        return false;
    }
    ++world.version;
    sound.hit(SoundEv::Drop, simToWorld(site));
    return true;
}

void Game::creditResidentLanterns() {
    if (layout != Layout::Garden || phase != Phase::Playing) return;
    const bool showReward = hasLanternWallet_;
    hasLanternWallet_ = true;
    const int balanceBefore = lanternPoints;
    // The starting purse: once per garden, new or from before it (the shop has something to spend from the start).
    bool purse = false;
    if (!starterPurse_) {
        starterPurse_ = purse = true;
        lanternPoints += kStarterCoins;
        LOGI("Shop: %d starting coins in the purse (%d now)", kStarterCoins, lanternPoints);
    }
    const Species pottle = speciesByKey("snail");
    auto credit = [&](Visitor& v) {
        if (!v.resident || v.gone || v.state == Visitor::Leaving || v.lanternPaid) return;
        v.lanternPaid = true;
        if (lesson.active() && v.sp == pottle && tutorialLanternPaid_) return;
        if (v.sp == pottle) tutorialLanternPaid_ = true;
        lanternPoints += kLanternReward;
    };
    for (Visitor& v : visitors.list) credit(v);
    for (Visitor& v : visitors.resting) credit(v);
    for (Critter& c : creatures.list) {
        if (!c.hasHome || c.lanternPaid) continue;
        c.lanternPaid = 1;
        lanternPoints += kLanternReward;
    }
    if ((showReward || purse) && lanternPoints > balanceBefore) {
        lastLanternReward = lanternPoints - balanceBefore;
        lanternRewardAt = time;
    }
}

bool Game::saveGarden() {
    if (director.dirty && directorLoaded_) director.save(directorFile());   // what the player has met and learned (kept in any place)
    if (kuro.dirty && kuro.loaded) kuroSave();
    if (savePath.empty() || layout != Layout::Garden || phase != Phase::Playing) return false;
    const std::string file = saveFile();
    std::string tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    creditResidentLanterns();
    uint32_t hdr[5] = {kSaveMagic, uint32_t(sizeof(Decor)), uint32_t(sizeof(Prop)), uint32_t(sizeof(PlantedSeed)), uint32_t(sizeof(Critter))};
    std::fwrite(hdr, sizeof(hdr), 1, f);
    sim.saveState(f);
    std::vector<PlantedSeed> heldSeeds;
    if (world.carriedSeed) heldSeeds.push_back(*world.carriedSeed);
    if (!pointerGardenTools) {
        auto keepSeed = [&](int kind, vec3 pos) {
            if (kind < 0) return;
            const vec3 at = worldToSim(pos);
            PlantedSeed seed{};
            seed.x = clampf(at.x,.012f,sim.width()-.012f);
            seed.z = clampf(at.z,.012f,sim.depth()-.012f);
            seed.kind = uint8_t(kind);
            seed.restY = sim.sandAt(seed.x,seed.z);
            heldSeeds.push_back(seed);
        };
        for (int h=0; h<2; ++h) {
            keepSeed(pinchSeed[h],pinchSeedAt[h]);
            keepSeed(handSeed[h],handGrip[h].p);
        }
    }
    uint32_t n[3] = {uint32_t(world.decor.size()), uint32_t(world.props.size()), uint32_t(world.seeds.size() + heldSeeds.size())};
    for (int h = 0; h < 2; ++h) if (shopPending[h] && heldProp[h] >= 0) --n[1];
    std::fwrite(n, sizeof(n), 1, f);
    std::fwrite(world.decor.data(), sizeof(Decor), n[0], f);
    for (int i = 0; i < int(world.props.size()); ++i) {
        if ((shopPending[0] && heldProp[0] == i) || (shopPending[1] && heldProp[1] == i)) continue;
        std::fwrite(&world.props[size_t(i)],sizeof(Prop),1,f);
    }
    std::fwrite(world.seeds.data(), sizeof(PlantedSeed), world.seeds.size(), f);
    if (!heldSeeds.empty()) std::fwrite(heldSeeds.data(),sizeof(PlantedSeed),heldSeeds.size(),f);
    float misc[2] = {timeOfDay, float(world.sprouted)};
    std::fwrite(misc, sizeof(misc), 1, f);
    uint32_t nc = uint32_t(creatures.list.size());
    std::fwrite(&nc, sizeof(nc), 1, f);
    std::fwrite(creatures.list.data(), sizeof(Critter), nc, f);
    visitors.save(f);   // residents (M1): appended, so older saves still load
    if (hasLanternWallet_) {
        const uint32_t wallet[] = {kWalletMagic2, uint32_t(lanternPoints), uint32_t(tutorialLanternPaid_), uint32_t(starterPurse_)};
        std::fwrite(wallet, sizeof(wallet), 1, f);
    }
    const bool written = std::ferror(f) == 0;
    const bool closed = std::fclose(f) == 0;
    std::error_code error;
    if (written && closed) std::filesystem::rename(tmp, file, error);
    if (!written || !closed || error) {
        std::remove(tmp.c_str());
        LOGW("Garden: could not save %s", file.c_str());
        return false;
    }
    if (FILE* sf = std::fopen((savePath + ".size").c_str(), "wb")) { std::fputc('0' + plot, sf); std::fclose(sf); }
    saveKit();
    writeSlotMeta();   // its card in the journal (main_menu.cpp)
    return true;
}

bool Game::loadGarden() {
    if (savePath.empty() || freshGarden) return false;
    const std::string file = saveFile();
    FILE* f = std::fopen(file.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    uint32_t hdr[5], n[3];
    if (std::fread(hdr, sizeof(hdr), 1, f) == 1 && hdr[0] == kSaveMagic && hdr[1] == sizeof(Decor) && hdr[2] == sizeof(Prop) &&
        hdr[3] == sizeof(PlantedSeed) && hdr[4] == sizeof(Critter) && sim.loadState(f) && std::fread(n, sizeof(n), 1, f) == 1 && n[0] < 20000 && n[1] < 500 && n[2] < 1000) {
        std::vector<Decor> d(n[0]);
        std::vector<Prop> p(n[1]);
        std::vector<PlantedSeed> s(n[2]);
        float misc[2];
        if (std::fread(d.data(), sizeof(Decor), n[0], f) == n[0] && std::fread(p.data(), sizeof(Prop), n[1], f) == n[1] &&
            std::fread(s.data(), sizeof(PlantedSeed), n[2], f) == n[2] && std::fread(misc, sizeof(misc), 1, f) == 1) {
            for (Prop& q : p) q.held = false;
            gardenWasSaved = true;
            world.decor = d; world.props = p; world.seeds = s; world.carriedSeed.reset();
            world.sprouted = int(misc[1]);
            ++world.version;
            timeOfDay = misc[0];
            ok = true;
            // Residents come back too (whoever was riding a hand is set down at home).
            uint32_t nc = 0;
            if (std::fread(&nc, sizeof(nc), 1, f) == 1 && nc <= uint32_t(Creatures::kMax)) {
                std::vector<Critter> cl(nc);
                if (std::fread(cl.data(), sizeof(Critter), nc, f) == nc) {
                    for (Critter& k : cl) {
                        if (k.state == Critter::OnHand || k.state == Critter::GoHand || k.state == Critter::Eating) k.state = Critter::Idle;
                        k.hand = -1;
                    }
                    creatures.list = cl;
                    visitors.clear();
                    visitors.load(f, sim);
                    uint32_t wallet[3]{}, purse = 0;
                    hasLanternWallet_ = std::fread(wallet, sizeof(wallet), 1, f) == 1 && (wallet[0] == kWalletMagic || wallet[0] == kWalletMagic2) &&
                                        wallet[1] <= uint32_t(std::numeric_limits<int>::max()) && wallet[2] <= 1;
                    if (hasLanternWallet_ && wallet[0] == kWalletMagic2 && std::fread(&purse, sizeof(purse), 1, f) != 1) purse = 0;
                    if (hasLanternWallet_) {
                        lanternPoints = int(wallet[1]);
                        tutorialLanternPaid_ = wallet[2] != 0;
                        starterPurse_ = purse != 0;   // (a WLT1 wallet is from before the starting coins: it gets them once)
                        for (Visitor& v : visitors.list) v.lanternPaid = true;
                        for (Visitor& v : visitors.resting) v.lanternPaid = true;
                    } else {
                        // This byte was padding in older gardens. Their resident lanterns pay on the first playing tick.
                        for (Critter& c : creatures.list) c.lanternPaid = 0;
                    }
                }
            }
        }
    }
    std::fclose(f);
    LOGI("Garden %s from %s (%zu plants and decorations, %zu props, %zu residents)", ok ? "loaded" : "save unreadable, starting fresh",
         file.c_str(), world.decor.size(), world.props.size(), creatures.list.size());
    return ok;
}

void Game::buildMenu() {
    menu.clear();
    seenTextVersion_ = textVersion();
    // (2026-11-22, docs/ux/2026-11-22_basket) MENU, the game's options, hangs on a lantern post at the near corner
    // opposite the basket, over NOTES; its four tabs (GUIDE, PLACES, SETTINGS, MOVE) open beside the post, toward the
    // middle. The basket holds the things to use: a hand reaching in raises them (updateFan). Everything is in the
    // dock's frame.
    const Pose bl = basketLocal();
    const Pose pl = postLocal();
    const float toMid = basketLeft ? -1.f : 1.f;   // from the post toward the middle of the table
    const quat face = pl.q * quat::axisAngle({1, 0, 0}, -0.30f);
    MenuButton handle{MenuButton::Basket, tr("menu.open"), pl * Pose{vec3(0.f, 0.120f, 0.017f), quat::axisAngle({1, 0, 0}, -0.30f)}};
    handle.r = 0.021f;
    menu.push_back(handle);
    struct B { MenuButton::Action a; const char* l; };
    // (2026-11-27) VISIT, the way into the garden itself, joins them when the headset has garden visits; updateBasket
    // lays the shown tabs out two to a row each frame.
    const B bs[5] = {{MenuButton::Visit, tr("menu.visit")}, {MenuButton::Guide, tr("bench.guide")}, {MenuButton::Places, tr("bench.places")},
                     {MenuButton::Settings, tr("bench.settings")}, {MenuButton::Move, tr("menu.move")}};
    for (int k = 0; k < 5; ++k) {
        const int row = k / 2, col = k % 2;
        const vec3 at = pl.transform({toMid * (0.072f + 0.054f * float(col)), kTabTop - 0.056f * float(row), -0.004f});
        MenuButton m{bs[k].a, bs[k].l, {at, face}};
        m.r = 0.0175f;
        m.shown = false;
        menu.push_back(m);
    }
    // PROPS, the last slot of the basket's fan (placed each frame by updateFan).
    MenuButton pf{MenuButton::PropsFan, tr("bench.props"), {}};
    pf.r = 0.020f;
    pf.shown = false;
    menu.push_back(pf);
    // The turn arrows: low by the near rim, beside the grips (updateTurn), facing up toward the player.
    const quat up = quat::axisAngle({1, 0, 0}, -0.95f);
    MenuButton l{MenuButton::TurnLeft, "<", {vec3(-0.17f, 0.030f, 0.040f), up}}, r{MenuButton::TurnRight, ">", {vec3(0.17f, 0.030f, 0.040f), up}};
    l.r = r.r = 0.016f;
    menu.push_back(l);
    menu.push_back(r);
    // NOTES, at the plot's near corner opposite the basket, and its GUIDE button at the foot of the open list.
    MenuButton notesB{MenuButton::Notes, tr("notes.button"), notesLocal()};
    notesB.r = 0.020f;
    menu.push_back(notesB);
    {
        const Pose pl = notesPanelLocal();
        MenuButton ng{MenuButton::NotesGuide, tr("notes.guide"), pl * Pose{vec3(kNotesPanel.x * 0.5f - kButtonW * 0.625f - 0.010f, -kNotesPanel.y * 0.5f + kButtonH * 0.5f + 0.008f, 0.004f), quat()}};
        ng.r = 0;   // a labelled button: kButtonW x kButtonH
        ng.shown = false;
        menu.push_back(ng);
        MenuButton nc{MenuButton::NotesClose, "x", pl * Pose{vec3(kNotesPanel.x * 0.5f - 0.016f, kNotesPanel.y * 0.5f - 0.016f, 0.004f), quat()}};
        nc.r = 0.012f;
        nc.shown = false;
        menu.push_back(nc);
    }
    // MORE, at the far end of the prop shelf: the next three props.
    {
        const float side = basketLeft ? 1.f : -1.f;
        MenuButton more{MenuButton::PropsMore, tr("props.more"), Pose{bl.transform(vec3(side * 0.250f, 0.058f, -0.020f)) + vec3(side * 1.62f * 0.078f, 0.010f, 0.020f),
                                                                    quat::axisAngle({1, 0, 0}, -0.20f)}};
        more.r = 0.014f;
        more.shown = false;
        menu.push_back(more);
    }
    // The wrist button: shown only while a hand is turned palm-up toward the eyes (updateWrist).
    MenuButton w{MenuButton::Wrist, tr("menu.open"), {}};
    w.r = 0.016f;
    w.onWrist = true;
    w.shown = false;
    menu.push_back(w);
}

void Game::refreshText() {
    buildMenu();
    visitors.writeGuide();
    gardenListCache_ = gardenList();
    if (placesAsk >= 0) { placesAsk = -1; placesQuestion.clear(); }   // its question was in the old language
    if (kuro.active()) kuro.text = tr(kuro.key.c_str());
    if (!kuro.levelFooterKey.empty()) kuro.levelFooterText = tr(kuro.levelFooterKey.c_str());
}

// ---------------------------------------------------------------------------------------------
// The settings panel. Its rows are made once (their words are looked up by key when drawn, so a language switch needs
// nothing rebuilt here); settingsLayout() places the heading, the close button and each row's choices on the panel.

void Game::buildSettings() {
    settingsRows.clear();
    // Language: each language's name in that language, whatever the current one is.
    SettingRow lang{SettingRow::Language, "settings.language"};
    lang.choices.push_back({"en", "language.name", "en"});
    lang.choices.push_back({"zh-Hans", "language.name", "zh-Hans"});
    settingsRows.push_back(lang);
    for (const SettingChoice& c : lang.choices) trIn(c.textLang, c.textKey);   // read each language's file now, not on the first draw
    // The plot size (the old SIZE button): choosing one rebuilds the plot at that size; each size keeps its own garden.
    SettingRow size{SettingRow::PlotSize, "settings.size"};
    static const char* const kPlotKeys[kMenuPlots] = {"plot.small", "plot.medium", "plot.large", "plot.huge"};
    static const char* const kPlotValues[kMenuPlots] = {"0", "1", "2", "3"};
    for (int k = 0; k < kMenuPlots; ++k) size.choices.push_back({kPlotValues[k], kPlotKeys[k]});
    settingsRows.push_back(size);
    // Move the table (the old MOVE button).
    SettingRow move{SettingRow::MoveTable, "settings.move"};
    move.choices.push_back({"move", "settings.move.go"});
    settingsRows.push_back(move);
    // Bare hands dig (the old HANDS button): off unless chosen. Off, a pointed finger still pokes a seed hole and a
    // flat hand still pats soil smooth.
    SettingRow hands{SettingRow::HandsDig, "settings.handsdig"};
    hands.choices.push_back({"off", "settings.off"});
    hands.choices.push_back({"on", "settings.on"});
    settingsRows.push_back(hands);
    // Which corner the basket stands at (left-handed players move it to the left; 2026-11-18).
    SettingRow side{SettingRow::BasketSide, "settings.basket"};
    side.choices.push_back({"left", "settings.left"});
    side.choices.push_back({"right", "settings.right"});
    settingsRows.push_back(side);
    // Where you garden (2026-11-22): your own room (passthrough) or the workroom behind Lantern Games.
    SettingRow room{SettingRow::Room, "settings.room"};
    room.choices.push_back({"yours", "settings.room.yours"});
    room.choices.push_back({"lantern", "settings.room.lantern"});
    settingsRows.push_back(room);
    // Kuro's narration (2026-11-23): on unless turned off.
    SettingRow narr{SettingRow::Narration, "settings.narration"};
    narr.choices.push_back({"off", "settings.off"});
    narr.choices.push_back({"on", "settings.on"});
    settingsRows.push_back(narr);
    // The First Lantern: PLAY replays the lesson; while it runs the choice is STOP (free play, the guide open).
    SettingRow lessonRow{SettingRow::Lesson, "settings.lesson"};
    lessonRow.choices.push_back({"lesson", "settings.lesson.play"});
    settingsRows.push_back(lessonRow);
    // The free time skip (the old SUN button), for debugging only.
    if (debugSun) {
        SettingRow sun{SettingRow::DebugSun, "settings.sun"};
        sun.choices.push_back({"skip", "settings.sun.skip"});
        settingsRows.push_back(sun);
    }
    settingsLayout();
}

void Game::settingsLayout() {
    using namespace uiText;
    float h = 2 * kSetMargin + kSetHeadH;
    for (SettingRow& r : settingsRows) {
        r.tall = r.choices.size() > 2;
        h += r.tall ? kSetTallH : kSetRowH;
    }
    settingsSize = {kSetW, h};
    const float top = h * 0.5f - kSetMargin, room = kSetW - 2 * kSetMargin;
    settingsCloseAt = {kSetW * 0.5f - kSetMargin - kSetCloseW * 0.5f, top - 0.008f};
    float y = top - kSetHeadH;
    for (SettingRow& r : settingsRows) {
        const int n = int(r.choices.size());
        // A tall row: its name on the first line, its choices across the panel on the second.
        r.chipW = r.tall ? std::min(kSetChipW, (room - kSetChipGap * float(n - 1)) / float(n)) : kSetChipW;
        r.y = r.tall ? y - kSetRowH * 0.36f : y - kSetRowH * 0.5f;
        const float cy = r.tall ? y - kSetTallH + kSetChipH * 0.5f + 0.006f : r.y;
        // Choices right-aligned, the last one at the right margin.
        float x = kSetW * 0.5f - kSetMargin - r.chipW * 0.5f;
        for (int k = n - 1; k >= 0; --k) {
            r.choices[size_t(k)].c = {x, cy};
            x -= r.chipW + kSetChipGap;
        }
        y -= r.tall ? kSetTallH : kSetRowH;
    }
}

void Game::openSettings(bool open) {
    if (open == settingsOpen) return;
    settingsOpen = open;
    if (open) { propTrayT = 0; openPlaces(false); }   // they would stand in the same place
    LOGI("Settings: %s", open ? "opened" : "closed");
}

void Game::applySetting(const SettingRow& row, const SettingChoice& choice) {
    switch (row.kind) {
        case SettingRow::Language: chooseLanguage(choice.value); break;
        case SettingRow::PlotSize: {
            int k = choice.value[0] - '0';
            const bool sea = layout == Layout::Beach || layout == Layout::Creek || layout == Layout::Island;
            if (sea) k = std::min(k, kMaxSeaPlot);   // a slab with a sea goes no bigger than this
            if (k != plot) { openSettings(false); resizePlot(k); }
            break;
        }
        case SettingRow::MoveTable: openSettings(false); moveTable(); break;
        case SettingRow::HandsDig:
            handsDig = choice.value[1] == 'n';   // "on"
            savePrefs();
            LOGI("Settings: bare hands %s", handsDig ? "dig" : "leave the land alone (a pointed finger pokes, a flat hand pats)");
            break;
        case SettingRow::Lesson:
            openSettings(false);
            if (lesson.active()) lesson.skip(*this, "Settings: STOP");
            else lesson.begin(*this, "Settings: PLAY");
            break;
        case SettingRow::DebugSun: skipTime(); break;
        case SettingRow::BasketSide:
            basketLeft = choice.value[0] == 'l';
            prefsBasket_ = basketLeft;
            prefsBasketSet_ = true;
            savePrefs();
            buildMenu();
            saveKit();
            LOGI("Settings: the basket stands at the %s corner", basketLeft ? "left" : "right");
            break;
        case SettingRow::Room: setRoom(choice.value[0] == 'l'); break;
        case SettingRow::Narration: setNarration(choice.value[1] == 'n'); break;
    }
}

void Game::skipTime() {
    static const float kTimes[] = {7.0f, 10.5f, 14.0f, 18.4f, 21.5f};
    int k = 0;
    while (k < 5 && kTimes[k] <= timeOfDay + 0.01f) ++k;
    timeOfDay = kTimes[k % 5];
    LOGI("Debug: time skipped to %.1f h", timeOfDay);
}

void Game::moveTable() {
    for (Tool& t : tools) t.heldBy = -1;
    phase = Phase::Placing;
    placeRelease_ = true;   // the trigger that asked for it lets go before one can set the table down
    placeDwell = 0;
    placeHand = -1;
    placeCool_ = 1.0f;
}

void Game::chooseLanguage(const std::string& lang) {
    if (!setLanguage(lang)) return;
    refreshText();   // everything relabels this frame
    if (savePath.empty()) return;
    const std::string file = langBase() + ".lang";   // for every garden
    if (FILE* f = std::fopen(file.c_str(), "wb")) {
        std::fprintf(f, "%s\n", language().c_str());
        std::fclose(f);
        LOGI("Settings: language %s, kept in %s", language().c_str(), file.c_str());
    }
}

std::string Game::savedLanguage(const std::string& savePath) {
    if (savePath.empty()) return {};
    char buf[32] = {};
    if (FILE* f = std::fopen((savePath + ".lang").c_str(), "rb")) {
        if (std::fscanf(f, "%31s", buf) != 1) buf[0] = 0;
        std::fclose(f);
    }
    return buf;
}

bool Game::pokeButton(const FrameInput& in, const Pose& wp, vec2 half, Press& press, float& hover, float dt) const {
    float near = 0;
    PressTip tips[2];
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        if (!hi.valid || holding(h) || h == rimGrip || h == pokeSkip_) continue;
        vec3 l = wp.inverseTransform(hi.aimValid ? hi.aim.p : hi.grip.p);
        bool over = std::fabs(l.x) < half.x && std::fabs(l.y) < half.y;
        if (over && l.z < 0.03f && l.z > -0.02f) near = std::max(near, 1.f - std::max(0.f, l.z) / 0.03f);
        // A fingertip presses with its pad (the joint sits 9 mm inside it); a controller's tip is 4 mm deep.
        tips[h] = {true, l, handBare[h] ? 0.009f : 0.004f, handBare[h]};
    }
    const bool fired = press.update(tips, half, hover, dt, acts.sinkButtons);
    hover += (near - hover) * std::min(1.f, dt * 12.f);
    return fired;
}

void Game::updateSettings(const FrameInput& in, Haptics& out, float dt) {
    if (phase != Phase::Playing) settingsOpen = false;
    settingsAppear = settingsOpen ? std::min(1.f, settingsAppear + dt * 5.f) : std::max(0.f, settingsAppear - dt * 6.f);
    // Over the bench, a hand's width above the board, leaning back a little to face you.
    settingsPose = dock() * Pose{vec3(0.f, 0.205f, 0.02f), quat::axisAngle({1, 0, 0}, -0.25f)};
    settingsCloseFlash = std::max(0.f, settingsCloseFlash - dt * 3.f);
    for (SettingRow& r : settingsRows)
        for (SettingChoice& c : r.choices) {
            c.flash = std::max(0.f, c.flash - dt * 3.f);
            switch (r.kind) {
                case SettingRow::Language: c.on = language() == c.value; break;
                case SettingRow::PlotSize: c.on = c.value[0] - '0' == plot; break;
                case SettingRow::HandsDig: c.on = (c.value[1] == 'n') == handsDig; break;
                case SettingRow::BasketSide: c.on = (c.value[0] == 'l') == basketLeft; break;
                case SettingRow::Room: c.on = (c.value[0] == 'l') == roomOn; break;
                case SettingRow::Narration: c.on = (c.value[1] == 'n') == narrationOn; break;
                case SettingRow::MoveTable: case SettingRow::DebugSun: c.on = false; break;
                case SettingRow::Lesson: c.on = false; c.textKey = lesson.active() ? "settings.lesson.stop" : "settings.lesson.play"; break;
            }
        }
    if (!settingsOpen || settingsAppear < 0.5f) {
        settingsCloseHover = 0;
        for (SettingRow& r : settingsRows) for (SettingChoice& c : r.choices) c.hover = 0;
        return;
    }
    auto click = [&](const Pose& at) {
        sound.hit(SoundEv::Click, at.p);
        for (int h = 0; h < 2; ++h) { out.amplitude[h] = std::max(out.amplitude[h], 0.5f); out.seconds[h] = 0.05f; }
    };
    const float r = uiText::kSetCloseW * 0.5f + 0.003f;   // a little more than the round button, for a fingertip
    if (pokeButton(in, settingsWorld(settingsCloseAt), {r, r}, settingsClosePress, settingsCloseHover, dt)) {
        settingsCloseFlash = 1;
        click(settingsWorld(settingsCloseAt));
        openSettings(false);
        return;
    }
    for (SettingRow& row : settingsRows)
        for (SettingChoice& c : row.choices) {
            const Pose at = settingsWorld(c.c);
            if (!pokeButton(in, at, {row.chipW * 0.5f, uiText::kSetChipH * 0.5f}, c.press, c.hover, dt) || c.flash > 0) continue;
            c.flash = 1;
            click(at);
            LOGI("Settings: %s -> %s", row.labelKey, c.value);
            const SettingRow chosenRow = row;      // a choice may rebuild the rows (the plot size does)
            const SettingChoice chosen = c;
            applySetting(chosenRow, chosen);
            return;
        }
}

void Game::switchLayout(Layout l, GameMode m) {
    if (m == GameMode::Tide && (l == Layout::Sandbox || l == Layout::Garden)) l = Layout::Beach;
    saveGarden();   // leaving the garden: keep it
    // A slab with a sea opens no bigger than medium; going back to the garden restores its size.
    bool sea = l == Layout::Beach || l == Layout::Creek || l == Layout::Island;
    if (sea && plot > kMaxSeaPlot) {
        if (gardenPlot < 0) gardenPlot = plot;
        applyPlot(kMaxSeaPlot);
        LOGI("Plot: %s for a slab with a sea (the garden stays %s)", plotInfo(plot).name, plotInfo(gardenPlot).name);
    } else if (!sea && gardenPlot >= 0) {
        int back = gardenPlot;
        gardenPlot = -1;
        if (back != plot) applyPlot(back);
    }
    layout = l;
    mode = m;
    gameOver = false;
    rebuildLayout(seed_ + 1);
    for (Tool& t : tools) t.heldBy = -1;
    setToolRests();
    particles.clear();
    sim.applyBuildProgress(0);
    resetTools();
    phase = Phase::Building;
    buildT = 0.3f;
}

// ---------------------------------------------------------------------------------------------
// The PLACES board: the only way the plot is swapped for another place. Laid out once; what it shows (the place you
// are at, TIDE by the sea, the question) is set each frame in updatePlaces().
void Game::buildPlaces() {
    using namespace uiText;
    placeChips.clear();
    struct P { PlaceChip::Kind kind; Layout layout; const char* key; };
    const P ps[] = {{PlaceChip::Place, Layout::Garden, "place.garden"}, {PlaceChip::Place, Layout::Beach, "place.beach"},
                    {PlaceChip::Place, Layout::Creek, "place.creek"},   {PlaceChip::Place, Layout::Island, "place.island"},
                    {PlaceChip::Place, Layout::Sandbox, "place.sandbox"}, {PlaceChip::Tide, Layout::Beach, "place.tide"},
                    {PlaceChip::Go, Layout::Garden, "places.go"},       {PlaceChip::Stay, Layout::Garden, "places.stay"}};
    const float h = 2 * kSetMargin + kSetHeadH + kPlaceNoteH + 2 * (kPlaceChipH + kPlaceGap) + kPlaceAskH + kPlaceChipH;
    placesSize = {kSetW, h};
    const float top = h * 0.5f - kSetMargin;
    placesCloseAt = {kSetW * 0.5f - kSetMargin - kSetCloseW * 0.5f, top - 0.008f};
    float y = top - kSetHeadH;
    placesKeptY = y - kPlaceNoteH * 0.42f;
    y -= kPlaceNoteH;
    const float x0 = -(kPlaceChipW + kPlaceGap);
    int k = 0;
    for (const P& p : ps) {
        PlaceChip c{p.kind, p.layout, p.key};
        if (k < 6) c.c = {x0 + float(k % 3) * (kPlaceChipW + kPlaceGap), y - kPlaceChipH * 0.5f - float(k / 3) * (kPlaceChipH + kPlaceGap)};
        placeChips.push_back(c);
        ++k;
    }
    y -= 2 * (kPlaceChipH + kPlaceGap);
    placesAskY = y - kPlaceAskH * 0.5f;
    y -= kPlaceAskH;
    placeChips[6].c = {-(kPlaceChipW + kPlaceGap) * 0.5f, y - kPlaceChipH * 0.5f};
    placeChips[7].c = {(kPlaceChipW + kPlaceGap) * 0.5f, y - kPlaceChipH * 0.5f};
}

void Game::openPlaces(bool open) {
    if (open == placesOpen) return;
    placesOpen = open;
    placesAsk = -1;
    placesQuestion.clear();
    if (open) { propTrayT = 0; openSettings(false); }   // they would stand in the same place
    LOGI("Places: board %s", open ? "opened" : "closed");
}

// A place (or the tide) was chosen: say what is about to happen and wait for GO or STAY.
void Game::placeChosen(size_t chip) {
    const PlaceChip& c = placeChips[chip];
    if (c.kind == PlaceChip::Place && c.layout == layout) return;   // you are there
    placesAsk = int(chip);
    if (c.kind == PlaceChip::Tide) placesQuestion = tr(mode == GameMode::Tide ? "places.ask.tide.off" : "places.ask.tide.on");
    else placesQuestion = trf("places.ask", {tr(c.textKey)});
    LOGI("Places: asking before %s", c.textKey);
}

void Game::updatePlaces(const FrameInput& in, Haptics& out, float dt) {
    if (phase != Phase::Playing || !placesAvailable()) openPlaces(false);
    placesAppear = placesOpen ? std::min(1.f, placesAppear + dt * 5.f) : std::max(0.f, placesAppear - dt * 6.f);
    placesPose = dock() * Pose{vec3(0.f, 0.205f, 0.02f), quat::axisAngle({1, 0, 0}, -0.25f)};   // where the settings panel stands
    placesCloseFlash = std::max(0.f, placesCloseFlash - dt * 3.f);
    const bool tideHere = layout == Layout::Beach || layout == Layout::Island;   // TIDE: on the Beach and the Island only
    for (PlaceChip& c : placeChips) {
        c.flash = std::max(0.f, c.flash - dt * 3.f);
        switch (c.kind) {
            case PlaceChip::Place: c.on = c.layout == layout; c.shown = !(levelsOn && c.layout == Layout::Island && !progress.feature(Feature::PlacesIsland)); break;
            case PlaceChip::Tide: c.on = mode == GameMode::Tide; c.shown = tideHere; break;
            case PlaceChip::Go: case PlaceChip::Stay: c.on = false; c.shown = placesAsk >= 0; break;
        }
    }
    if (!placesOpen || placesAppear < 0.5f) {
        placesCloseHover = 0;
        for (PlaceChip& c : placeChips) c.hover = 0;
        return;
    }
    auto click = [&](const Pose& at) {
        sound.hit(SoundEv::Click, at.p);
        for (int h = 0; h < 2; ++h) { out.amplitude[h] = std::max(out.amplitude[h], 0.5f); out.seconds[h] = 0.05f; }
    };
    const float r = uiText::kSetCloseW * 0.5f + 0.003f;
    if (pokeButton(in, placesWorld(placesCloseAt), {r, r}, placesClosePress, placesCloseHover, dt) && placesCloseFlash <= 0) {
        placesCloseFlash = 1;
        click(placesWorld(placesCloseAt));
        openPlaces(false);
        return;
    }
    for (size_t k = 0; k < placeChips.size(); ++k) {
        PlaceChip& c = placeChips[k];
        if (!c.shown) { c.hover = 0; continue; }
        const Pose at = placesWorld(c.c);
        if (!pokeButton(in, at, {uiText::kPlaceChipW * 0.5f, uiText::kPlaceChipH * 0.5f}, c.press, c.hover, dt) || c.flash > 0) continue;
        c.flash = 1;
        click(at);
        if (c.kind == PlaceChip::Stay) {
            LOGI("Places: stayed");
            placesAsk = -1;
            placesQuestion.clear();
        } else if (c.kind == PlaceChip::Go) {
            if (placesAsk < 0) return;
            const PlaceChip chosen = placeChips[size_t(placesAsk)];
            openPlaces(false);
            if (chosen.kind == PlaceChip::Tide) {
                LOGI("Places: tide %s", mode == GameMode::Tide ? "off" : "on");
                switchLayout(layout, mode == GameMode::Tide ? GameMode::Sandbox : GameMode::Tide);
            } else {
                LOGI("Places: leaving %s for %s (the garden is kept)", layoutName(layout), layoutName(chosen.layout));
                // The tide keeps running from one shore to the next, and stops where there is no sea.
                const bool sea = chosen.layout == Layout::Beach || chosen.layout == Layout::Island;
                switchLayout(chosen.layout, sea ? mode : GameMode::Sandbox);
            }
        } else {
            placeChosen(k);
        }
        return;
    }
}

void Game::updateWrist(const FrameInput& in, float dt) {
    // Which hand, if any, is turned palm-up toward the eyes: empty, in front of the face, held there a moment.
    int best = -1;
    float bestFace = 0;
    vec3 wrist[2], palmOut[2], toWrist[2];
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        float face = 0;
        if (hi.valid && !holding(h) && h != rimGrip && h != rimGrip2) {
            if (handBare[h] && handSkel[h].valid) {
                palmOut[h] = handPose[h].palmOut;
                wrist[h] = handSkel[h].p[HJ_Wrist];
                toWrist[h] = -handPose[h].fingers;
            } else {
                // A controller: the palm faces +X of the grip in the left hand, -X in the right; the wrist is behind it.
                palmOut[h] = hi.grip.q.rotate({h == 0 ? 1.f : -1.f, 0, 0});
                toWrist[h] = hi.grip.q.rotate({0, 0, 1});
                wrist[h] = hi.grip.p + toWrist[h] * 0.06f;
            }
            const vec3 toEye = in.head.p - wrist[h];
            const float d = length(toEye);
            // Raised off the table: a palm cupped to scoop sand faces up too, but low over the plot.
            const bool raised = wrist[h].y > dock().p.y + 0.10f;
            if (raised && d > 0.12f && d < 0.70f) face = dot(palmOut[h], toEye / d);
        }
        const bool up = face > (wristHand == h ? 0.45f : 0.70f);
        palmUp_[h] = up ? palmUp_[h] + dt : 0.f;
        if (up && palmUp_[h] > 0.25f && face > bestFace) { bestFace = face; best = h; }
    }
    // Keep the hand it is on while that hand still qualifies; the other hand cannot take it over mid-poke.
    if (wristHand >= 0 && palmUp_[wristHand] > 0.25f) best = wristHand;
    if (phase != Phase::Playing || lesson.introShow > 0.01f) best = -1;
    if (best >= 0) wristHand = best;
    wristAppear = best >= 0 ? std::min(1.f, wristAppear + dt * 6.f) : std::max(0.f, wristAppear - dt * 5.f);
    if (wristAppear <= 0) wristHand = -1;
    for (MenuButton& b : menu) {
        if (b.action != MenuButton::Wrist) continue;
        b.shown = wristHand >= 0 && best >= 0 && wristAppear > 0.6f;
        if (wristHand < 0 || best < 0) continue;
        const int h = wristHand;
        // Just off the inner wrist, a little toward the elbow, its face to the eyes.
        const vec3 at = wrist[h] + palmOut[h] * 0.030f + toWrist[h] * 0.015f;
        const vec3 dir = normalize(in.head.p - at);
        const float yaw = std::atan2(dir.x, dir.z), pitch = -std::asin(clampf(dir.y, -1.f, 1.f));
        b.world = {at, quat::axisAngle({0, 1, 0}, yaw) * quat::axisAngle({1, 0, 0}, pitch)};
    }
}

void Game::updateMenu(const FrameInput& in, Haptics& out, float dt) {
    lockedNote_ = std::max(0.f, lockedNote_ - dt);
    for (MenuButton& b : menu) {
        b.closed = false;
        switch (b.action) {
            case MenuButton::Guide: b.active = director.cardOpen(Card::Guide) || director.cardOpen(Card::Journal); break;
            case MenuButton::AddProp: b.active = basketPage == Page::Props && propTrayT > 0; break;
            case MenuButton::Places: b.active = placesOpen; b.closed = !placesAvailable(); break;
            case MenuButton::Settings: b.active = settingsOpen; break;
            case MenuButton::TurnLeft: case MenuButton::TurnRight: b.active = false; break;
            case MenuButton::Basket: b.active = basketOpen; break;
            case MenuButton::Tools: b.active = basketPage == Page::Tools; break;
            case MenuButton::Seeds: b.active = basketPage == Page::Seeds; break;
            case MenuButton::Move: b.active = false; break;
            case MenuButton::Notes: b.active = notesOpen; break;
            case MenuButton::NotesGuide: b.active = false; break;
            case MenuButton::NotesClose: b.active = false; break;
            case MenuButton::PropsMore: b.active = false; break;
            case MenuButton::PropsFan: b.active = propShelfOn; break;
            case MenuButton::Wrist: b.active = basketOpen; break;
            case MenuButton::Visit: b.active = false; break;
        }
        b.flash = std::max(0.f, b.flash - dt * 3.f);
        b.hold = 0;
        if (!b.shown) { b.hover = 0; b.press = Press{}; continue; }
        // How a press is read (it sinks with the fingertip, fires once at half travel, and has to arrive
        // from the front) is all in pokeButton and game/press.h. No bench button changes the scene any
        // more (PLACES asks GO / STAY on its board), so none needs the old half-second hold.
        const vec2 half = b.r > 0 ? vec2{b.r, b.r} : vec2{kButtonW * 0.5f, kButtonH * 0.5f};
        pokeSkip_ = b.onWrist ? wristHand : -1;
        const bool pressed = pokeButton(in, menuWorld(b), half, b.press, b.hover, dt);
        pokeSkip_ = -1;
        if (pressed && b.flash <= 0) {
            b.flash = 1;
            sound.hit(SoundEv::Click, menuWorld(b).p);
            for (int h = 0; h < 2; ++h) { out.amplitude[h] = std::max(out.amplitude[h], 0.5f); out.seconds[h] = 0.05f; }
            switch (b.action) {
                case MenuButton::Guide:
                    director.pressGuide();   // the cards open only here: on the player's press
                    if (visitors.guideFull != director.guideFull) { visitors.guideFull = director.guideFull; visitors.writeGuide(); }
                    openBasket(false);
                    break;
                case MenuButton::AddProp:
                    // Three props at a time stand over the basket; pressing PROPS again shows the next three.
                    if (basketPage == Page::Props && propTrayT > 0) ++propPage;
                    basketPage = Page::Props;
                    openSettings(false);   // one surface at a time
                    openPlaces(false);
                    propTrayT = 20.f;
                    basketIdle = 0;
                    break;
                case MenuButton::Places:
                    if (b.closed) lockedNote_ = 5.f;   // shut: the plaque says when it opens
                    else { openBasket(false); openPlaces(!placesOpen); }
                    break;
                case MenuButton::Settings:
                    openBasket(false);
                    openSettings(!settingsOpen);
                    break;
                case MenuButton::Move:
                    openBasket(false);
                    // The table follows an open hand, palm down, and sets down where the hand rests (placeByHand). Where
                    // it sits from the player is kept (headAnchor), so it comes back there on every launch and resume.
                    moveTable();
                    break;
                case MenuButton::Visit:
                    openBasket(false);
                    walkAsk = WalkAsk::Map;
                    break;
                case MenuButton::Notes:
                    notesOpen = !notesOpen;
                    // (2026-11-28, Justin: "the notes are too small to read ... make the notes appear closer") It opens
                    // in front of the eyes, a forearm away and a little low, square to them.
                    if (notesOpen) {
                        vec3 ahead = in.head.q.rotate({0, 0, -1});
                        ahead.y = 0;
                        ahead = length(ahead) > 0.05f ? normalize(ahead) : dock().q.rotate({0, 0, -1});
                        const vec3 at = in.head.p + ahead * 0.42f + vec3(0, -0.10f, 0);
                        const quat q = quat::axisAngle({0, 1, 0}, std::atan2(-ahead.x, -ahead.z)) * quat::axisAngle({1, 0, 0}, -0.20f);
                        notesUser = dock().inverse() * Pose{at, q};
                        notesUserSet = true;
                    }
                    if (notesOpen) {
                        openBasket(false);
                        openSettings(false);
                        openPlaces(false);
                        if (!notesTaught) { notesTaught = true; saveKit(); }
                        noteNewT = 0;
                    } else {
                        for (Note& x : notes) x.unread = false;   // read once the list has been open
                    }
                    break;
                case MenuButton::PropsFan:
                    // The prop shelf comes out beside the basket in the fan's place (one surface at a time). In the
                    // garden it is the shop (openShop); elsewhere the free shelf, as before.
                    openSettings(false);
                    openPlaces(false);
                    basketPage = Page::Props;
                    propShelfOn = true;
                    propTrayT = 20.f;
                    fanOpen = false;
                    fanCool = 0.8f;
                    if (layout == Layout::Garden && !trayLimited && !lesson.active()) openShop(true);
                    break;
                case MenuButton::PropsMore:
                    ++propPage;
                    propTrayT = 20.f;
                    basketIdle = 0;
                    break;
                case MenuButton::NotesClose:
                    notesOpen = false;
                    for (Note& x : notes) x.unread = false;
                    break;
                case MenuButton::NotesGuide:
                    notesOpen = false;
                    for (Note& x : notes) x.unread = false;
                    if (!director.cardOpen(Card::Guide)) director.pressGuide();
                    if (visitors.guideFull != director.guideFull) { visitors.guideFull = director.guideFull; visitors.writeGuide(); }
                    break;
                case MenuButton::Wrist:
                case MenuButton::Basket:
                    openBasket(!basketOpen);
                    if (!basketOpen && !trayLimited) propTrayT = 0;
                    break;
                case MenuButton::Tools:
                    if (basketPage == Page::Tools) ++toolPage;   // again: the next three
                    basketPage = Page::Tools;
                    openSettings(false);
                    openPlaces(false);
                    if (!trayLimited) propTrayT = 0;
                    basketIdle = 0;
                    break;
                case MenuButton::Seeds:
                    basketPage = Page::Seeds;
                    openSettings(false);
                    openPlaces(false);
                    if (!trayLimited) propTrayT = 0;
                    basketIdle = 0;
                    break;
                case MenuButton::TurnLeft:
                case MenuButton::TurnRight:
                    turnHand_ = -1;
                    turnBy(b.action == MenuButton::TurnRight ? 1 : -1);
                    break;
            }
            LOGI("Bench: %s%s (layout %s, %s, %.1f h)", b.label, b.closed ? " (closed)" : "", layoutName(layout), mode == GameMode::Tide ? "tide" : "free", timeOfDay);
            break;
        }
    }
}

void Game::pushProps(vec3 c, vec3 v, float r) {
    for (Prop& p : world.props) {
        if (p.kind != Prop::Ball) continue;
        vec3 d = p.p - c;
        float dist = length(d), reach = r + p.radius;
        if (dist >= reach || dist < 1e-5f) continue;
        vec3 n = d / dist;
        p.p += n * (reach - dist);
        float vn = dot(v - p.v, n);
        if (vn > 0) p.v += n * (vn * 1.3f);
        p.v.y = std::max(p.v.y, 0.f);
    }
}

void Game::resetTools() {
    for (Tool& t : tools) {
        t.pose = toolHome(t);
        t.homeT = 0;
        t.heldBy = -1;
        t.fallVel = 0;
        t.appear = 0;
        t.load = 0;
        t.prevValid = false;
    }
}

// Bare hands arrive as joints. This turns them into what the rest of the game reads from a hand:
// where it is, whether it is closed (grab) and whether it is "pulling the trigger" (use). It also
// rides out the short dropouts hand tracking has, so a held tool is not dropped by one bad frame.
FrameInput Game::conditionInput(const FrameInput& raw, float dt) {
    FrameInput in = raw;
    const HandTuning& tune = handTuning;
    for (int h = 0; h < 2; ++h) {
        HandInput& hi = in.hands[h];
        HandStats& st = handStats[h];
        // 1. Steady the joints (hand_filter.h).
        const bool seen = hi.bare && hi.skel.valid;   // the tracker saw this bare hand this frame
        const bool filtering = tune.graceSec > 0 || tune.smooth;
        const bool controllerInHand = hi.skel.valid && !hi.bare;   // joints fine, but the input is a controller's
        bool graceOver = false;
        if (filtering && (seen || (handFilter_[h].active() && !controllerInHand))) {
            HandFilter& f = handFilter_[h];
            const HandSkeleton& s = f.step(seen ? &hi.skel : nullptr, dt, tune);
            if (f.rodeOut) {
                ++st.rodeOut;
                st.longestRideOut = std::max(st.longestRideOut, f.lastGap);
                st.worstComeBack = std::max(st.worstComeBack, f.lastJump);
                LOGI("Hands: %s hand back after %.0f ms, held through it (%d so far); came back %.0f mm from where it was held",
                     h ? "right" : "left", f.lastGap * 1000.f, st.rodeOut, f.lastJump * 1000.f);
            }
            if (f.letGo) {
                ++st.lost;
                graceOver = tune.graceSec > 0;
                if (graceOver) LOGI("Hands: %s hand lost for over %.0f ms: letting go (%d so far)", h ? "right" : "left", f.lastGap * 1000.f, st.lost);
            }
            if (s.valid) {
                // Seen, or held through a short loss. While it is held the runtime's own grip pose and
                // grab (a hand-interaction profile's, or a stale pose) are not this hand's: it stays bare.
                if (!seen) { hi.grab = 0; hi.use = 0; }
                hi.skel = s;
                hi.bare = true;
            }
        } else if (handFilter_[h].active()) {
            handFilter_[h].reset();   // a controller in the hand
        }
        handTrack[h] = filtering ? handFilter_[h].track() : (seen ? 1.f : 0.f);
        // 2. The radii, before anything reads them, and after the smoothing (a hand's are scaled to the
        // length of its bones, which should not tremble).
        if (tune.radii && hi.bare && hi.skel.valid) {
            const float palmR = hi.skel.r[HJ_Palm], tipR = hi.skel.r[HJ_IndexTip];
            if (fitHandRadii(hi.skel, true, radiiModel_[h]) && !radiiModel_[h]) {
                radiiModel_[h] = true;
                LOGI("Hands: the %s hand's radii are placeholders (palm %.1f mm, index tip %.1f mm): using a hand's from now on",
                     h ? "right" : "left", palmR * 1000.f, tipR * 1000.f);
            }
        }
        // The grace period was the hold: no second one below.
        if (graceOver) handLost_[h] = 9.f;

        bool bare = hi.bare && hi.skel.valid;
        if (bare) {
            // A bare hand is held by its joints, not by the runtime's grip pose (PICO's does not
            // sit in the fist the way OpenXR describes, so tools pointed the wrong way). Lightly
            // smoothed: the joints of a closed fist are partly hidden and jitter.
            Pose hold = holdFromHand(hi.skel, h == 1);
            if (hi.valid && seen) {
                quat d = hi.grip.q.conj() * hold.q;
                handGripOff[h] = 2.f * std::acos(clampf(std::fabs(d.w), 0.f, 1.f)) * 180.f / kPi;
            }
            if (holdSmoothOk_[h] && length(hold.p - holdSmooth_[h].p) < 0.15f) {
                float k = 1.f - std::exp(-dt * 35.f);
                holdSmooth_[h] = {lerp(holdSmooth_[h].p, hold.p, k), normalize(slerp(holdSmooth_[h].q, hold.q, k))};
            } else {
                holdSmooth_[h] = hold;
            }
            holdSmoothOk_[h] = true;
            hi.valid = true;
            hi.grip = holdSmooth_[h];
        } else if (hi.valid) {
            holdSmoothOk_[h] = false;
        }
        if (!hi.valid) {
            handLost_[h] += dt;
            if (handLost_[h] < 0.25f && lastHand_[h].valid) hi = lastHand_[h];   // hold the last pose briefly
            else { trigArmed_[h] = false; handLatch[h].reset(); }
            handBare[h] = hi.valid && hi.bare && hi.skel.valid;
            handSkel[h] = hi.skel;
            handSkel[h].valid = handBare[h];
            continue;
        }
        handLost_[h] = 0;
        if (bare) {
            if (!tune.radii) fitHandRadii(hi.skel, false);   // the sizes test alone, where it was before
            const float previousWrap = std::min(handPose[h].curl[2], handPose[h].curl[3]);
            HandPose hp = readHand(hi.skel, h == 1);
            handPose[h] = hp;
            hi.aimValid = true;
            hi.aim = {hi.skel.p[HJ_IndexTip], hi.grip.q};
            // Pinching (thumb and index finger) picks things up, and so does closing the whole
            // hand; opening lets go. A pointing hand (index out, the rest curled) is not a grab.
            handFist_[h] = std::min(hp.grasp, smoothstep(0.30f, 0.60f, hp.curl[1]));
            hi.grab = std::max(handFist_[h], hp.pinch);
            // Closing fingers around a sprayer neck is also a pickup, even with the index already
            // resting along the pump. A pointing hand passing the rack has no closing edge.
            const Tool& sprayer = tools[Tool::Bottle];
            if (acts.freeIndex && seen && lastHand_[h].bare && !holding(h) &&
                previousWrap <= .55f && std::min(hp.curl[2], hp.curl[3]) > .55f &&
                sprayer.heldBy < 0 && toolOut(Tool::Bottle) && sprayer.appear >= .5f &&
                toolGrabDistance(sprayer, hi.grip.p) < .065f) hi.grab = 1.f;
            {
                float k = handPinchOk_[h] && length(hp.pinchPoint - handPinchPt_[h]) < 0.15f ? 1.f - std::exp(-dt * 35.f) : 1.f;
                handPinchPt_[h] = lerp(handPinchPt_[h], hp.pinchPoint, k);
                handPinchOk_[h] = true;
            }
            GestureLatch& three = handLatch[h].fistHold;
            if (acts.freeIndex && toolIn(h)) {
                // (2026-11-17) However it was picked up, a tool stays in the hand while the middle and ring fingers
                // are curled round it: the index finger is free, and is the trigger. Finger and thumb held together
                // keep it as well (a light pinch, the other fingers open). It is put down by opening the whole hand.
                // The same scale as HandPose::grasp, without the little finger (the least well tracked).
                const float wrap = clampf(((hp.curl[2] + hp.curl[3]) * 0.5f - 0.30f) / 0.50f, 0.f, 1.f);
                const bool was = three.state;
                const bool wrapped = tune.steady ? three.update(wrap > 0.2f, wrap < 0.15f, 0.f, 0.f, dt) : three.set(wrap > 0.2f);
                if (wrapped != was) trigArmed_[h] = false;   // the trigger moves to the other finger: it has to be seen straight first
                hi.grab = std::max(holdPinch_[h] ? hp.pinch : hi.grab, wrapped ? 1.f : 0.f);
                // Finger and thumb parted while the other fingers are still on their way round it (curled past a
                // relaxed hand's, not yet closed): it is kept for a tenth of a second so they can arrive. 0.5 holds
                // the grab as it is, neither taking nor letting go.
                if (!holdPinch_[h] || wrapped || hp.pinch > 0.35f) wrapWait_[h] = 0;
                else if ((wrapWait_[h] += dt) < 0.10f && wrap > 0.08f) hi.grab = std::max(hi.grab, 0.5f);
                if (tools[Tool::Bottle].heldBy == h) {
                    // The thumb and middle fingers may close during pickup. Only the index operates the pump.
                    // Arm after a supported, relaxed index is observed, including after a tracking gap.
                    if (!wrapped || !seen) trigArmed_[h] = false;
                    else if (hp.curl[1] < .32f) trigArmed_[h] = true;
                    hi.use = trigArmed_[h] ? smoothstep(.32f, .68f, hp.curl[1]) : 0.f;
                } else if (wrapped || !holdPinch_[h]) {
                    if (hp.curl[1] < 0.30f) trigArmed_[h] = true;
                    hi.use = trigArmed_[h] ? smoothstep(0.45f, 0.80f, hp.curl[1]) : 0.f;
                } else {
                    // Only pinched: the index finger is busy, so the middle finger squeezes the trigger.
                    if (hp.curl[2] < 0.35f) trigArmed_[h] = true;
                    hi.use = trigArmed_[h] ? smoothstep(0.50f, 0.85f, hp.curl[2]) : 0.f;
                }
            } else if (holding(h) && holdPinch_[h]) {
                // Held between finger and thumb: part them and it drops. The index finger is busy
                // pinching, so the middle finger squeezes the trigger.
                hi.grab = hp.pinch;
                if (hp.curl[2] < 0.35f) trigArmed_[h] = true;
                hi.use = trigArmed_[h] ? smoothstep(0.50f, 0.85f, hp.curl[2]) : 0.f;
                three.reset();
            } else if (holding(h)) {
                // Holding a tool the index finger is the trigger, as on the real thing. It has to
                // be seen straight once first, so grabbing with a whole fist does not fire it.
                if (hp.curl[1] < 0.30f) trigArmed_[h] = true;
                hi.use = trigArmed_[h] ? smoothstep(0.45f, 0.80f, hp.curl[1]) : 0.f;
                // Three fingers hold it; the index is free for the trigger. Hysteresis only: the grab
                // decision after this is the one debounced (two debounces would add up).
                const bool held = tune.steady ? three.update(hp.grasp > 0.2f, hp.grasp < 0.15f, 0.f, 0.f, dt) : three.set(hp.grasp > 0.2f);
                hi.grab = std::max(hi.grab, held ? 1.f : 0.f);
            } else {
                trigArmed_[h] = false;
                hi.use = hp.pinch;
                three.reset();
            }
        }
        if (!bare) handPinchOk_[h] = false;
        handBare[h] = bare;
        handSkel[h] = hi.skel;
        handSkel[h].valid = bare;
        lastHand_[h] = hi;
    }
    return in;
}

void Game::update(const FrameInput& rawIn, Haptics& out) {
    float dt = clampf(rawIn.dt, 1e-4f, 1.f / 20);
    const FrameInput in = conditionInput(rawIn, dt);
    headNow_ = rawIn.head;
    headFloorKnown_ = rawIn.hasTrackedFloor;
    headAboveFloor_ = rawIn.head.p.y - rawIn.trackingFloorY;
    time += dt;
    // The day turns: nights pass two and a half times as fast as days.
    bool night = timeOfDay > 19.8f || timeOfDay < 5.2f;
    timeOfDay = std::fmod(timeOfDay + daySpeed * dt * (night ? 2.5f : 1.f) + 24.f, 24.f);
    sim.daylight = world.daylight = !night;
    sim.carveDt = dt;
    sim.carveBite = 1.f;
    sound.scrape = sound.pour = sound.spray = sound.water = 0;
    placeFlash += dt;
    if (seenTextVersion_ != textVersion()) refreshText();   // the language changed (G on the desktop, or a test)
    if (phase == Phase::Menu) { updateMainMenu(in, out, dt); return; }   // the journal, alone in the room
    updateMood(dt);
    updateCornerDrag(in, out, dt);   // a near corner pinched and dragged moves the table
    updateTurn(in, out, dt);
    updateDock(in, dt);
    updateRoom(in, dt);
    updateKuroBody(in, dt);   // Kuro's 3D body on his perch, when his model is in (game_kuro_body.cpp)
    updateKuroPet(in, out, dt);
    for (int h = 0; h < 2; ++h) {
        handValid[h] = in.hands[h].valid;
        handGrip[h] = in.hands[h].grip;
        if (handBare[h]) handGrip[h].p = handPose[h].palm;
        handPress[h] = 0;
    }
    switch (phase) {
        case Phase::Placing: updatePlacing(in, out); break;
        case Phase::Building: updateBuilding(in, out); break;
        case Phase::Playing: updatePlaying(in, out); break;
        case Phase::Menu: break;
    }
    if (phase != Phase::Placing) {
        // Spray thrown up walls by waves and jets: two droplets per splash, mass carried over.
        for (const SandSim::Splash& sp : sim.splashes) {
            for (int k = 0; k < 2; ++k) {
                Particle p;
                float up = sp.speed * rng_.range(0.6f, 1.1f), fwd = sp.speed * rng_.range(0.15f, 0.4f);
                p.p = {sp.x - sp.dirX * sim.dx * 0.3f, sp.y + 0.001f, sp.z - sp.dirZ * sim.dx * 0.3f};
                p.v = {sp.dirX * fwd + rng_.range(-0.08f, 0.08f), up, sp.dirZ * fwd + rng_.range(-0.08f, 0.08f)};
                p.vol = sp.volume * 0.5f;
                p.moist = 1;
                p.size = rng_.range(0.0015f, 0.0028f);
                p.life = 2.f;
                p.kind = PKind::Water;
                particles.spawn(p);
            }
        }
        if (!sim.splashes.empty()) sound.water = std::max(sound.water, clampf(sim.splashes.size() / 12.f, 0.15f, 1.f));
        sim.splashes.clear();
        if (phase == Phase::Playing) {
            catchSandInBucket();
            senseHands(in, dt);
            pinchSeeds(in, dt);
        }
        particles.update(dt, sim, bounds);
        sound.pour = std::max(sound.pour, clampf(particles.landedSand / 5.f, 0.f, 1.f));
        sound.water = std::max(sound.water, clampf(particles.landedWater / 25.f, 0.f, 0.8f));
        for (const Particles::Landed& s : particles.landedSeeds) {
            if (s.tag == uint8_t(SeedKind::Grass)) sim.sowGrass(s.x, s.z, 0.006f);
            else if (!pointerGardenTools && layout == Layout::Garden && !lesson.active() && s.inHole) {
                // In a hole made for it, it is planted; on good ground otherwise it lies loose a while (World::update).
                vec3 hole;
                const bool takes = !world.plantOccupies(s.x,s.z) && world.canSowAt(sim,s.tag,s.x,s.z);
                const bool plant = takes && seedHoleNear(s.x, s.z, 0.012f, hole);
                world.addSeed(sim,s.x,s.z,s.tag,plant,takes && !plant);
            } else world.addSeed(sim, s.x, s.z, s.tag, s.inHole);
        }
        if (phase == Phase::Playing) {
            world.update(sim, particles, dt, time, layout == Layout::Garden && !lesson.active());
            CritterCtx cc;
            cc.sim = &sim; cc.world = &world; cc.parts = &particles;
            cc.dt = dt; cc.time = time; cc.night = night;
            cc.hand[0] = handSense_[0]; cc.hand[1] = handSense_[1];
            cc.handSeed = handSeed;
            cc.assets = &speciesAssets;
            cc.hour = timeOfDay;
            cc.rain = weather.rain;
            cc.overcast = weather.overcast;
            cc.house = layout == Layout::Garden && !pointerGardenTools && basketOpen;
            // (2026-11-28, Justin: "the crabs have old code, they just appear") On the gardener's path the Scuttlebug comes
            // from its own level, like every other Nuvlet; what it needs shows on a "!" over it (renderer).
            cc.arrivals = !(levelsOn && layout == Layout::Garden) || opened(Unlock::Kind, int(speciesByKey("crab")));
            cc.houseDoor = worldToSim(lanternHouseDoor());
            for (int k = 0; k < CritterCtx::kHouseSlots; ++k) cc.houseSlot[k] = worldToSim(lanternHouseSlot(k));
            creatures.update(cc);
            int homes = 0;
            for (const Critter& k : creatures.list) homes += k.hasHome ? 1 : 0;
            visitors.critterHomes = homes;
            for (const Visitor& v : visitors.list) creatureAsset(v.sp);
    for (const Visitor& v : visitors.resting) creatureAsset(v.sp);   // read each newcomer's model once
            visitors.update(cc);
            // Seeds the guests ate from the ground are gone.
            for (const vec3& e : visitors.eatenSeeds)
                for (size_t k = 0; k < world.seeds.size(); ++k)
                    if (!world.seeds[k].buried && !world.seeds[k].inHole && world.seeds[k].x == e.x && world.seeds[k].z == e.z) {
                        world.seeds.erase(world.seeds.begin() + long(k));
                        break;
                    }
            // Remove claimed produce back to front so overlapping items and held-prop indices stay distinct.
            std::sort(visitors.eaten.rbegin(), visitors.eaten.rend());
            for (size_t k : visitors.eaten) {
                world.props.erase(world.props.begin() + long(k));
                ++world.version;
                for (int& held : heldProp) if (held > int(k)) --held;
            }
            if (visitors.callDawn) {   // the Chicken's crow calls the sun up
                visitors.callDawn = false;
                if (timeOfDay >= 3.f && timeOfDay < 7.f) timeOfDay = 7.f;
            }
            animateCritters(dt);
            gardenListClock_ += dt;
            if (gardenListClock_ > 0.5f) { gardenListClock_ = 0; gardenListCache_ = gardenList(); }
            journal = journalCard();
            journalPose = dock() * Pose{vec3(-0.36f, 0.36f, 0.10f), quat::axisAngle({0, 1, 0}, 0.30f) * quat::axisAngle({1, 0, 0}, -0.15f)};
        }
    }
    for (int h = 0; h < 2; ++h) {
        prevUse_[h] = in.hands[h].use > 0.75f;
        prevPrimary_[h] = in.hands[h].primary;
    }
    lesson.update(*this, in, dt);   // the First Lantern (game/tutorial.h): what the lesson shows, lets out and checks
    updateDirector(dt);   // the frame's events in; the banner, the plaque and the cards out
    updateKuro(in, out, dt);   // Kuro, the poetic cat guide: corner perch, parchment card, spoken narration
    soundFrame(in);
}

// ---------------------------------------------------------------------------------------------
void Game::updatePlacing(const FrameInput& in, Haptics& out) {
    if (in.seatedPlacement) {
        seatTable(in.head);
        finishPlacing(0,out,true);
        return;
    }
    for (int h = 0; h < 2; ++h)
        if (in.hands[h].valid && in.hands[h].use > 0.3f) placingHand_ = h;
    if (!in.hands[placingHand_].valid && in.hands[1 - placingHand_].valid) placingHand_ = 1 - placingHand_;
    const HandInput& hi = in.hands[placingHand_];

    vec3 headF = in.head.q.rotate({0, 0, -1});
    headF.y = 0;
    headF = normalize(headF);
    hintPose = {in.head.p + headF * 0.55f + vec3(0, -0.12f, 0), yawQuat(std::atan2(-headF.x, -headF.z)) * quat::axisAngle({1, 0, 0}, -0.2f)};
    hint = tr("hint.place.controller");
    placeCool_ = std::max(0.f, placeCool_ - in.dt);
    if (handBare[0] || handBare[1]) { placeByHand(in, out); return; }
    placeHand = -1;
    placeDwell = 0;
    hintAlpha = std::min(1.f, hintAlpha + in.dt * 3);
    if (!in.hands[placingHand_].valid) return;
    const HandInput& hb = in.hands[placingHand_];

    vec3 P = hb.aimValid ? hb.aim.p : hb.grip.p - vec3(0, 0.02f, 0);
    vec3 f = P - in.head.p;
    f.y = 0;
    if (length(f) < 0.05f) f = headF;
    f = normalize(f);
    vec3 c = P + f * (turnedHalfZ() + kWallT);
    setTable({vec3(c.x, P.y + kFloorT, c.z), yawQuat(std::atan2(-f.x, -f.z))});

    if (placeRelease_ && in.hands[0].use < 0.3f && in.hands[1].use < 0.3f) placeRelease_ = false;
    if (hb.use > 0.75f && !prevUse_[placingHand_] && !placeRelease_) {
        placeAt = {P.x, P.y, P.z};
        finishPlacing(placingHand_, out);
    }
}

void Game::seatTable(const Pose& head) {
    vec3 forward = head.q.rotate({0,0,-1});
    forward.y = 0;
    if (length(forward)<.05f) forward={0,0,-1};
    forward=normalize(forward);
    placeAt = head.p + forward*.24f - vec3{0,.23f,0};
    setTable({placeAt + forward*(turnedHalfZ()+kWallT), yawQuat(std::atan2(-forward.x,-forward.z))});
    placementSaved = true;
    if (!seatedLayout) { seatedLayout = true; buildMenu(); }   // MENU and NOTES stand on the post where it now is
    rememberHeadAnchor(head);   // (saves the preferences)
}

namespace {
// The head's yaw frame: at the eyes, turned the way the face points (level), -Z ahead.
Pose headYawFrame(const Pose& head) {
    vec3 f = head.q.rotate({0, 0, -1});
    f.y = 0;
    if (length(f) < .05f) f = head.q.rotate({0, 1, 0}) * -1.f;   // looking straight down: the top of the head points ahead
    f.y = 0;
    if (length(f) < .05f) f = {0, 0, -1};
    f = normalize(f);
    return {head.p, yawQuat(std::atan2(-f.x, -f.z))};
}
}  // namespace

void Game::rememberHeadAnchor(const Pose& head) {
    const Pose rel = headYawFrame(head).inverse() * tablePose;
    headAnchorP = rel.p;
    headAnchorYaw = yawOf(rel.q);
    headAnchorSet = true;
    LOGI("Table: kept %.2f m ahead, %.2f m aside and %.2f m below the eyes (turned %.0f deg)", -rel.p.z, rel.p.x, -rel.p.y,
         headAnchorYaw * 180.f / kPi);
    savePrefs();
}

bool Game::anchorTableToHead(const Pose& head, bool force) {
    const Pose frame = headYawFrame(head);
    if (!headAnchorSet) {
        // A table from before anchors: where it stands from the player now is kept if it is a sensible reach in front;
        // otherwise it comes to sit in front of them.
        const Pose rel = frame.inverse() * tablePose;
        const float yaw = yawOf(rel.q);
        // (Square in front: 2026-11-28 on the PICO an old table 38 cm aside and turned 49 degrees passed a looser test.)
        const bool sensible = rel.p.z < -.20f && rel.p.z > -1.00f && std::fabs(rel.p.x) < .20f && rel.p.y < -.05f && rel.p.y > -.80f &&
                              std::fabs(yaw) < kPi / 7;
        if (sensible) { rememberHeadAnchor(head); return false; }
        const Pose before = tablePose;
        seatTable(head);
        const Pose change = tablePose * before.inverse();
        setTable(before);
        applySpaceChange(change);
        LOGI("Table: brought in front of the player (it stood %.2f m away)", length(before.p - head.p));
        return true;
    }
    const Pose target = frame * Pose{headAnchorP, yawQuat(headAnchorYaw)};
    float turnAway = std::fabs(yawOf(target.q) - yawOf(tablePose.q));
    if (turnAway > kPi) turnAway = 2.f * kPi - turnAway;
    if (!force && length(target.p - tablePose.p) < .10f && turnAway < kPi / 12) return false;   // nobody moved: leave it be
    const float moved = length(target.p - tablePose.p);
    applySpaceChange(target * tablePose.inverse());
    LOGI("Table: set %.2f m ahead of the player again (moved %.2f m, turned %.0f deg)", -headAnchorP.z, moved, turnAway * 180.f / kPi);
    return true;
}

// The table is set down where boxPose has it.
void Game::finishPlacing(int hand, Haptics& out, bool seated) {
    // Seated or standing, from the head over a tracked floor (a chair puts the eyes under 1.4 m); the hand placement
    // otherwise keeps the layout the player had.
    if (!seated && headFloorKnown_) seated = headAboveFloor_ < 1.40f;
    else if (!seated && !headFloorKnown_) seated = seatedLayout;
    if (seatedLayout != seated) { seatedLayout = seated; buildMenu(); }   // MENU and NOTES follow the post
    rememberHeadAnchor(headNow_);   // where it sits from the player, for every launch and resume (saves the preferences)
    out.amplitude[hand] = 0.6f;
    out.seconds[hand] = 0.08f;
    placementSaved = true;
    placeFlash = 0;
    sound.hit(SoundEv::Thud, boxPose.p);
    hintAlpha = 0;
    resetTools();
    if (!boxPlacedOnce) {
        phase = Phase::Building;
        buildT = 0;
        particles.clear();
        sim.applyBuildProgress(0);
    } else {
        phase = Phase::Playing;
        for (Tool& t : tools) t.appear = 1;
        sim.wakeAll();
    }
    boxPlacedOnce = true;
    LOGI("Sandbox placed at (%.2f %.2f %.2f) yaw %.0f deg (garden turned %.0f deg on it)", tablePose.p.x, tablePose.p.y, tablePose.p.z,
         yawOf(tablePose.q) * 180 / kPi, turn * 180 / kPi);
}

// Placing with a bare hand. One hand does it: the first that is held out flat, palm down. The
// table's outline follows that hand and nothing else; a glow spreads from under it and closes in
// while it is held still, and when the glow has closed the table is anchored there.
void Game::placeByHand(const FrameInput& in, Haptics& out) {
    const float dt = in.dt;
    hint = tr(boxPlacedOnce ? "hint.place.hand.again" : "hint.place.hand.first");
    hintAlpha = std::min(1.f, hintAlpha + dt * 3);
    // A hand held out palm down and open, held steady through a noisy frame or two.
    bool offer[2];
    for (int h = 0; h < 2; ++h) {
        const HandPose& p = handPose[h];
        GestureLatch& ol = handLatch[h].offer;
        const bool can = handBare[h] && in.hands[h].valid;
        const bool raw = can && p.palmOut.y < -0.55f && p.grasp < 0.6f && p.pinch < 0.6f;
        offer[h] = !can                ? ol.quiet(false)
                   : handTuning.steady ? ol.update(raw, p.palmOut.y > -0.47f || p.grasp > 0.68f || p.pinch > 0.68f, 0.f, 0.06f, dt)
                                       : ol.set(raw);
    }
    auto offered = [&](int h) { return offer[h]; };
    if (placeHand >= 0 && !offered(placeHand)) {
        placeGone_ += dt;
        if (placeGone_ > 0.35f) placeHand = -1;   // taken away: the other hand, or this one again, may offer
    } else {
        placeGone_ = 0;
    }
    if (placeHand < 0 && placeCool_ <= 0)
        for (int h = 1; h >= 0; --h)
            if (offered(h)) { placeHand = h; placeDwell = 0; placeGhostOk_ = false; placeSpeed_ = 1; break; }
    if (placeHand < 0 || !offered(placeHand)) {
        placeDwell = std::max(0.f, placeDwell - dt * 2.f);
        return;
    }
    const HandInput& hb = in.hands[placeHand];
    const HandPose& hp = handPose[placeHand];
    // The table top is under the lowest part of the hand.
    float low = INF;
    for (int k = HJ_ThumbMeta; k < kHandJoints; ++k) low = std::min(low, hb.skel.p[k].y - std::max(hb.skel.r[k], 0.006f));
    vec3 at = {hp.palm.x, low, hp.palm.z};
    float speed = length(at - placePrev_) / std::max(dt, 1e-3f);
    placePrev_ = at;
    placeSpeed_ += (speed - placeSpeed_) * std::min(1.f, dt * 10.f);

    vec3 f = at - in.head.p;
    f.y = 0;
    if (length(f) < 0.05f) f = in.head.q.rotate({0, 0, -1});
    f.y = 0;
    f = normalize(f);
    vec3 c = at + f * (turnedHalfZ() + kWallT);
    Pose target = {vec3(c.x, at.y + kFloorT, c.z), yawQuat(std::atan2(-f.x, -f.z))};
    // The outline keeps up with a moving hand and steadies as the hand settles.
    if (!placeGhostOk_) { placeGhost_ = target; placeGhostOk_ = true; }
    float k = 1.f - std::exp(-dt * lerpf(14.f, 2.5f, placeDwell));
    placeGhost_ = {lerp(placeGhost_.p, target.p, k), normalize(slerp(placeGhost_.q, target.q, k))};
    setTable(placeGhost_);
    placeAt ={at.x, placeGhost_.p.y - kFloorT, at.z};

    bool still = placeSpeed_ < 0.025f;
    placeDwell = still ? placeDwell + dt / 1.4f : std::max(0.f, placeDwell - dt * 2.5f);
    if (placeDwell >= 1.f) {
        int hand = placeHand;
        placeDwell = 0;
        placeHand = -1;
        finishPlacing(hand, out);
    }
}

void Game::updateBuilding(const FrameInput& in, Haptics&) {
    float dt = in.dt;
    buildT += dt;
    hintAlpha = 0;
    wallRise = smoothstep(0.f, 0.7f, buildT);
    float fill = smoothstep(0.5f, 2.1f, buildT);
    if (buildT < 2.3f) sim.applyBuildProgress(fill);
    if (buildT > 0.35f && buildT < 2.0f) {
        int n = int(1400 * dt);
        for (int k = 0; k < n; ++k) {
            Particle p;
            p.p = {rng_.range(0.f, kW), rng_.range(0.20f, 0.42f), rng_.range(0.f, kD)};
            p.v = {rng_.range(-0.05f, 0.05f), rng_.range(-0.9f, -0.4f), rng_.range(-0.05f, 0.05f)};
            p.vol = 0; p.moist = 0.05f; p.size = rng_.range(0.0025f, 0.0045f); p.life = 1.2f;
            p.kind = PKind::Deco;
            particles.spawn(p);
        }
    }
    for (Tool& t : tools) {
        t.appear = easeOutBack((buildT - 1.9f) / 0.55f);
        settleTool(t, dt);
    }
    if (buildT >= 2.6f) {
        phase = Phase::Playing;
        wallRise = 1;
        sim.applyBuildProgress(1);
        sim.fillSea();
        sim.wakeAll();
        playTime_ = 0;
        if (mode == GameMode::Tide) startTide();
        LOGI("Sandbox built");
    }
}

void Game::updatePlaying(const FrameInput& in, Haptics& out) {
    float dt = clampf(in.dt, 1e-4f, 1.f / 20);
    playTime_ += dt;
    wallRise = 1;

    // A tap of the menu, B or Y button opens or folds the menu; holding B, Y or the menu button a second moves the
    // sandbox (the sand comes along).
    for (int h = 0; h < 2; ++h) {
        const bool down = in.hands[h].secondary || in.hands[h].menu;
        if (down) menuBtnHeld_[h] += dt;
        else {
            if (prevMenuBtn_[h] && menuBtnHeld_[h] < 0.45f) {
                openBasket(!basketOpen);
                if (!basketOpen && !trayLimited) propTrayT = 0;
                sound.hit(SoundEv::Click, basketWorld().p);
            }
            menuBtnHeld_[h] = 0;
        }
        prevMenuBtn_[h] = down;
    }
    bool moveHeld = in.hands[0].secondary || in.hands[1].secondary || in.hands[0].menu || in.hands[1].menu;
    placeHold = moveHeld ? placeHold + dt : 0;
    if (placeHold > 1.0f) {
        placeHold = 0;
        for (Tool& t : tools) t.heldBy = -1;
        phase = Phase::Placing;
        placeDwell = 0;
        placeHand = -1;
        placeCool_ = 1.0f;
        return;
    }
    // A / X smooths the sand back to fresh (Tide mode: rebuilds the beach after a loss).
    for (int h = 0; h < 2; ++h)
        if (in.hands[h].primary && !prevPrimary_[h]) {
            if (mode == GameMode::Sandbox && layout != Layout::Garden && tools[4].heldBy != h) resetT = 0;
            else if (gameOver) startTide();
        }
    if (resetT >= 0) {
        resetT += dt;
        sim.relaxToward(std::min(1.f, dt * 3.5f));
        for (Tool& t : tools) t.load *= (1 - std::min(1.f, dt * 3.5f));
        if (resetT > 1.2f) {
            resetT = -1;
            sim.fillSea();
            world.populate(sim, terrain, seed_, mode == GameMode::Tide, castle);
        }
    }
    // Free play by the sea: a gentle swell keeps the shoreline alive.
    if (mode == GameMode::Sandbox && sim.sea.on) {
        swellT_ -= dt;
        if (swellT_ <= 0) { swellOn_ = 1.2f; swellT_ = 6.f + rng_.range(0.f, 3.f); wavePhase_ = rng_.range(0, 6.28f); }
        if (swellOn_ > 0) {
            sim.addWave(1.6e-4f * dt / 1.2f, 0.6f, wavePhase_);
            swellOn_ -= dt;
        }
    }

    updateBasket(in, dt);   // which tools are out, and where they stand (game_kit.cpp)
    // Grab / release.
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        hoverTool[h] = -1;
        int held = -1;
        for (int k = 0; k < kTools; ++k)
            if (tools[k].heldBy == h) held = k;
        // A bare hand's grab is held through a brief dip (one noisy frame does not drop what it holds).
        HandLatches& hl = handLatch[h];
        const bool rawGrab = hi.grab > (prevGrab_[h] ? 0.35f : 0.6f);
        // (2026-11-27) A held tool is not dropped by a moment's relaxing of the fingers: the hand has to stay open a
        // little longer to put it down.
        bool grabbing = !hi.valid                        ? hl.grab.quiet(rawGrab)
                        : handTuning.steady && handBare[h] ? hl.grab.update(hi.grab > 0.6f, hi.grab <= 0.35f, 0.f, held >= 0 ? 0.12f : 0.05f, dt)
                                                         : hl.grab.set(rawGrab);
        if (pointerCarryingProp && h == 1 && heldProp[h] >= 0) { prevGrab_[h] = false; continue; }
        if (h == rimGrip || h == rimGrip2) { prevGrab_[h] = grabbing; continue; }   // holding the rim, turning or lifting the garden
        if (held >= 0 && grabbing && hi.valid && handBare[h] && holdPinch_[h] && (acts.freeIndex || (tools[held].kind != Tool::Rake && tools[held].kind != Tool::Hoe))) {
            // Picked up by a pinch, then the whole hand closes round it: from here it is held in
            // the fist (and the index finger is free for a trigger). It stays turned as it is.
            if (acts.freeIndex) {
                // (2026-11-17) The middle and ring fingers curling round it are enough; the index finger need not
                // close too. The tool stays exactly where it is in the hand: from here on it is carried by the
                // hand's own frame, not by the point between finger and thumb (which moves as the index does).
                hl.fist.quiet(hl.fistHold.state);
                fistT_[h] = hl.fistHold.state ? fistT_[h] + dt : 0.f;
                if (fistT_[h] > 0.10f) {
                    Tool& t = tools[held];
                    const Pose now = toolTarget(t, hi);
                    holdPinch_[h] = false;
                    t.holdAt = t.holdAt + now.q.conj().rotate(hi.grip.p - handPinchPt_[h]);
                    ++handStats[h].handOvers;
                }
            } else {
                const bool fist = handTuning.steady ? hl.fist.above(handFist_[h], 0.7f, 0.62f, 0.f, 0.04f, dt) : hl.fist.set(handFist_[h] > 0.7f);
                fistT_[h] = fist ? fistT_[h] + dt : 0.f;
                if (fistT_[h] > 0.18f) {
                    holdPinch_[h] = false;
                    anchorTool(tools[held], h, hi, true);
                    trigArmed_[h] = false;
                    ++handStats[h].handOvers;
                }
            }
        } else {
            hl.fist.reset();
        }
        if (held >= 0) {
            if (!grabbing || !hi.valid) {
                ++handStats[h].toolDrops;
                tools[held].heldBy = -1;
                tools[held].holdAsGrabbed = false;
                tools[held].followOk = false;
                tools[held].lift = 0;
                {
                    vec3 s = worldToSim(tools[held].pose.p);
                    tools[held].homeT = sim.inside(s.x, s.z) && s.y < sim.sandAt(s.x, s.z) + 0.12f ? 8.f : 0.35f;
                }
                sound.hit(SoundEv::Drop, tools[held].pose.p);
                tools[held].fallVel = 0;
                out.amplitude[h] = std::max(out.amplitude[h], 0.2f);
                out.seconds[h] = 0.03f;
            }
        } else if (hi.valid) {
            float best = 0.075f;
            const bool bareH = handBare[h];
            // A hand on the open NOTES list carries the list, not a tool that stands behind it (2026-11-22).
            bool onNotes = false;
            if (notesOpen && notesAppear > 0.5f)
                for (const vec3& pt : {hi.grip.p, bareH ? handPinchPt_[h] : hi.grip.p}) {
                    const vec3 l = notesPanelPose().inverseTransform(pt);
                    if (std::fabs(l.x) < kNotesPanel.x * 0.5f + 0.012f && std::fabs(l.y) < kNotesPanel.y * 0.5f + 0.012f && std::fabs(l.z) < 0.05f) onNotes = true;
                }
            const int wasHover = hoverPrev_[h];
            // (2026-11-28, Justin: "I tried to grab a seed pouch 3 times and each time I grabbed the hoe") Among the tools
            // in reach, the one the eyes are on is taken unless another is clearly nearer the hand (2.5 cm).
            const Pose gaze = in.eyeAimValid ? in.eyeAim : in.head;
            const vec3 gazeDir = gaze.q.rotate({0, 0, -1});
            for (int k = 0; k < kTools && !onNotes; ++k) {
                if (tools[k].heldBy >= 0 || !toolOut(k) || tools[k].appear < 0.5f) continue;   // only what is out (game_kit.cpp)
                // A pinch (or a controller's trigger) at the mouth is for the seed; a grip or a fist takes the pouch.
                const bool seedPinch = bareH ? handPose[h].pinch >= handFist_[h] : hi.use > 0.5f;
                if (k == Tool::Seeds && seedPinch && tools[k].species != int(SeedKind::Grass)) {
                    const vec3 tip = bareH ? handPinchPt_[h] : (hi.aimValid ? hi.aim.p : hi.grip.p);
                    if (length(tip - tools[k].pose.transform({0, 0.05f * tools[k].size, 0})) < 0.032f) continue;   // its seed, not the pouch
                }
                float d = toolGrabDistance(tools[k], hi.grip.p);
                // A bare hand also reaches with its pinch, which has to be closer (5.5 cm).
                if (bareH) d = std::min(d, toolGrabDistance(tools[k], handPinchPt_[h]) + 0.02f);
                // The one already lit keeps the hand's attention unless another is clearly nearer (1.5 cm): reaching
                // past a neighbour does not flicker between them.
                if (k == wasHover) d -= 0.015f;
                const vec3 toTool = tools[k].pose.p - gaze.p;
                if (length(toTool) > 0.05f)
                    d -= 0.025f * smoothstep(std::cos(14.f * kPi / 180.f), std::cos(4.f * kPi / 180.f), dot(normalize(toTool), gazeDir));
                if (d < best) { best = d; hoverTool[h] = k; }
            }
            hoverPrev_[h] = hoverTool[h];
            if (hoverTool[h] >= 0) hoverAt_[h] = bareH ? handPinchPt_[h] : hi.grip.p;
            if (hoverTool[h] >= 0 && grabbing && !prevGrab_[h]) {
                Tool& t = tools[hoverTool[h]];
                t.heldBy = h;
                t.holdBlend = 0;
                t.prevValid = false;
                t.holdAsGrabbed = handBare[h];
                t.followOk = false;
                t.gradeOk = false;
                t.lift = 0;
                fistT_[h] = 0;
                sound.hit(SoundEv::Grab, handGrip[h].p);
                if (t.holdAsGrabbed) {
                    holdPinch_[h] = handPose[h].pinch >= handFist_[h];
                    anchorTool(t, h, hi);
                    // Taken small from the basket: held by the same part of it as it grows to full size, and kept on
                    // its handle (2026-11-22: scaled up, a hold near a small tool's far end landed out on the scoop's
                    // bowl, and the fist closed round the bowl).
                    if (t.size > 0.01f && t.size < 0.999f) {
                        t.holdAt = t.holdAt * (1.f / t.size);
                        vec3 ha, hb;
                        toolHandle(t, ha, hb);
                        const vec3 ab = hb - ha;
                        const float along = dot(t.holdAt - ha, ab) / std::max(dot(ab, ab), 1e-8f);
                        vec3 off = t.holdAt - (ha + ab * along);   // how far off the handle's line it was held
                        if (length(off) > 0.012f) off = normalize(off) * 0.012f;
                        t.holdAt = ha + ab * clampf(along, 0.f, 1.f) + off;
                    }
                }
                out.amplitude[h] = 0.5f;
                out.seconds[h] = 0.04f;
                firstGrab_ = true;
                sinceGrab_ = 0;
                lastGrabbedKind_ = t.kind;
                if (!(toolsTaken & (1u << unsigned(t.kind)))) { toolsTaken |= uint8_t(1u << unsigned(t.kind)); saveKit(); }
                if (fanOpen && (fanTools & (1u << unsigned(t.kind)))) {
                    ++basketTakes;   // the basket's hints stop after two
                    fanOpen = false;
                    fanCool = 0.8f;
                    saveKit();
                    LOGI("Basket: %s taken from the fan (%d taken)", unlockName({Unlock::Tool, int(t.kind)}).c_str(), basketTakes);
                }
                if (basketOpen) openBasket(false);   // taken from the basket: it folds
            }
        }
        // Props: grab one to move it, let go to set it down.
        if (heldProp[h] >= 0 && heldProp[h] < int(world.props.size())) {
            Prop& p = world.props[heldProp[h]];
            static const float grabY[Prop::KindCount] = {0.06f, 0.f, 0.01f, 0.01f, 0.04f, 0.015f, 0.02f,
                                                         0.008f, 0.012f, 0.02f, 0.07f, 0.06f, 0.003f,
                                                         0.06f, 0.02f, 0.06f, 0.004f,
                                                         0.025f, 0.02f, 0.03f,
                                                         0.03f, 0.004f, 0.02f, 0.006f, 0.006f, 0.07f, 0.06f, 0.08f, 0.006f, 0.009f};
            if (!grabbing || !hi.valid) {
                if (shopPending[h]) {
                    const bool inside = sim.inside(p.p.x,p.p.z);
                    shopPending[h] = false;
                    const int price = propPrice(p.kind);
                    bool purchased = hi.valid && inside && lanternPoints >= price;
                    if (purchased) {
                        const Prop placed = world.previewProp(sim,p.kind,p.p.x,p.p.z);
                        p.p = placed.p; p.anchor = {p.p.x,p.p.z}; p.held = false; p.v = {};
                        lanternPoints -= price;
                        if (!savePath.empty() && !saveGarden()) {
                            lanternPoints += price;
                            purchased = false;
                        }
                    }
                    const int index = heldProp[h];
                    heldProp[h] = -1;
                    if (!purchased) {
                        world.props.erase(world.props.begin()+index);
                        if (heldProp[1-h] > index) --heldProp[1-h];
                    } else sound.hit(SoundEv::Drop,handGrip[h].p);
                    ++world.version;
                    prevGrab_[h] = grabbing;
                    continue;
                }
                ++handStats[h].propDrops;
                p.held = false;
                sound.hit(SoundEv::Drop, handGrip[h].p);
                p.v = {0, 0, 0};
                // Let go of well off the plot: it is put away.
                const float off = 0.05f;
                if (p.p.x < -off || p.p.z < -off || p.p.x > sim.width() + off || p.p.z > sim.depth() + off) {
                    putPropAway(heldProp[h], handGrip[h].p);
                    prevGrab_[h] = grabbing;
                    continue;
                }
                bool planted = p.kind == Prop::Umbrella || p.kind == Prop::Torch || p.kind == Prop::Fence || p.kind == Prop::Hut || isKitProp(p.kind);
                if (planted) p.p.y = sim.inside(p.p.x, p.p.z) ? sim.sandAt(p.p.x, p.p.z) : -kFloorT;
                p.tilt = p.kind == Prop::Umbrella ? 0.12f : 0.f;
                p.anchor = {p.p.x, p.p.z};
                heldProp[h] = -1;
                out.amplitude[h] = std::max(out.amplitude[h], 0.3f);
                out.seconds[h] = 0.03f;
            } else if (handBare[h]) {
                // A bare hand carries it as it was picked up: same place in the hand, same heading.
                p.p = worldToSim(holdAnchor(h, hi)) + propHoldOff_[h];
                p.yaw = yawOf(worldToSimRot(hi.grip.q)) + propHoldYaw_[h];
                p.tilt = 0;
            } else {
                p.p = worldToSim(hi.grip.p) - vec3(0, grabY[p.kind], 0);
                p.yaw = yawOf(worldToSimRot(hi.grip.q));
                p.tilt = 0;
            }
        } else if (held < 0 && hoverTool[h] < 0 && hi.valid && grabbing && !prevGrab_[h] && h != cornerDrag && h != cornerDrag2) {
            float best = 0.055f;
            int pick = -1;
            // A bare hand that pinches picks up with the pinch, and holds the thing right there.
            const bool pinchPick = handBare[h] && handPose[h].pinch >= handFist_[h];
            vec3 gs = worldToSim(pinchPick ? handPinchPt_[h] : hi.grip.p);
            // From the tray: a new prop of that kind, already in the hand.
            for (const TrayProp& tp : propTray) {
                if (length(simToWorld(gs) - tp.p) > kTrayReach) continue;
                const bool purchase = layout == Layout::Garden && !trayLimited && !lesson.active() && tp.kind != Prop::Cucumber;
                if (purchase && (!stocksProp(tp.kind) || lanternPoints < propPrice(tp.kind))) continue;
                shopPending[h] = purchase;
                int made = world.addProp(sim, tp.kind, gs.x, gs.z);
                world.props[made].p = gs - vec3(0, 0.015f, 0);
                world.props[made].held = true;
                heldProp[h] = made;
                holdPinch_[h] = pinchPick;
                propHoldOff_[h] = {0, -0.015f, 0};
                propHoldYaw_[h] = -yawOf(worldToSimRot(hi.grip.q));
                propTrayT = std::max(propTrayT, 8.f);
                sound.hit(SoundEv::Grab, handGrip[h].p);
                break;
            }
            if (heldProp[h] >= 0) { prevGrab_[h] = grabbing; continue; }
            for (int k = 0; k < int(world.props.size()); ++k) {
                const Prop& p = world.props[k];
                if (p.held) continue;
                float top = p.kind == Prop::Umbrella ? 0.12f : (p.kind == Prop::Torch ? 0.07f : 0.03f);
                float d = segDist(gs, p.p, p.p + vec3(0, top, 0));
                if (d < best) { best = d; pick = k; }
            }
            if (pick < 0 && !pointerGardenTools && layout == Layout::Garden && !lesson.active() && world.props.size() < 499) {
                Decor* crop = nullptr;
                for (Decor& plant : world.decor) {
                    if (ripeProduce(plant) == Prop::KindCount) continue;
                    float height = 0;
                    decorModel(plant,false,height);
                    vec3 base{plant.x,world.decorBaseY(sim,plant),plant.z};
                    const float distance = segDist(gs,base,base+vec3(0,std::max(height,.020f),0));
                    if (distance < best) { best = distance; crop = &plant; }
                }
                if (crop) {
                    pick = world.addProp(sim,ripeProduce(*crop),gs.x,gs.z);
                    world.props[size_t(pick)].p = gs;
                    crop->grow = .55f;
                    ++world.version;
                }
            }
            if (pick >= 0) {
                heldProp[h] = pick;
                world.props[pick].held = true;
                sound.hit(SoundEv::Grab, handGrip[h].p);
                holdPinch_[h] = pinchPick;
                propHoldOff_[h] = world.props[pick].p - gs;
                float off = length(propHoldOff_[h]);
                if (off > 0.07f) propHoldOff_[h] = propHoldOff_[h] * (0.07f / off);
                propHoldYaw_[h] = world.props[pick].yaw - yawOf(worldToSimRot(hi.grip.q));
                out.amplitude[h] = 0.5f;
                out.seconds[h] = 0.04f;
            } else if (overgrown && sim.inside(gs.x, gs.z) && gs.y < sim.sandAt(gs.x, gs.z) + 0.025f && sim.grassAt(gs.x, gs.z) > 0.5f) {
                // A weed clump pulled by hand (docs/LEVELS.md section 4.2): it comes up with a pop and a spray of soil.
                const int ci = int(gs.x / sim.dx), cj = int(gs.z / sim.dx), rc = int(0.013f / sim.dx) + 1;
                for (int j = std::max(0, cj - rc); j <= std::min(sim.nz - 1, cj + rc); ++j)
                    for (int i = std::max(0, ci - rc); i <= std::min(sim.nx - 1, ci + rc); ++i) {
                        const float ddx = (i + 0.5f) * sim.dx - gs.x, ddz = (j + 0.5f) * sim.dx - gs.z;
                        if (ddx * ddx + ddz * ddz < 0.013f * 0.013f) sim.grass[sim.idx(i, j)] = 0.f;
                    }
                ++sim.grassVersion;
                const vec3 at = {gs.x, sim.sandAt(gs.x, gs.z) + 0.004f, gs.z};
                for (int k = 0; k < 14; ++k) {
                    Particle q;
                    q.p = at + vec3(rng_.range(-0.006f, 0.006f), 0.f, rng_.range(-0.006f, 0.006f));
                    q.v = vec3(rng_.range(-0.10f, 0.10f), rng_.range(0.25f, 0.55f), rng_.range(-0.10f, 0.10f));
                    q.vol = 2e-7f; q.moist = 0.2f; q.dirt = 1.f; q.snow = 0.f;
                    q.size = rng_.range(0.003f, 0.0055f);
                    q.life = 2.0f;
                    q.kind = PKind::Sand;
                    particles.spawn(q);
                }
                sound.hit(SoundEv::Plop, handGrip[h].p);
                out.amplitude[h] = 0.6f;
                out.seconds[h] = 0.05f;
                if (levelsOn && overgrown && progress.weedsPulled < 25) {
                    ++progress.weedsPulled;
                    progress.add(2, simToWorld(at + vec3(0, 0.03f, 0)), "a weed pulled");
                }
                LOGI("Garden: a weed clump pulled at (%.2f %.2f)", gs.x, gs.z);
            }
        }
        prevGrab_[h] = grabbing;
    }

    for (Tool& t : tools) updateTool(t, in, out, dt);
    for (int h = 0; h < 2; ++h) {
        if (h == rimGrip || h == rimGrip2) {
            // On the rim, outside the sand: it touches nothing while it turns the garden.
            prevHandValid_[h] = false;
            skelPrevOk_[h] = false;
            handLatch[h].point.reset();
        } else if (!holding(h) && in.hands[h].valid && handBare[h]) {
            handContact(h, in.hands[h], out, dt);
            prevHandValid_[h] = false;
        } else if (!holding(h) && in.hands[h].valid) {
            handLatch[h].point.reset();
            skelPrevOk_[h] = false;
            vec3 before = prevHandValid_[h] ? prevHandSim_[h] : worldToSim(in.hands[h].grip.p);
            handPush(h, in.hands[h], out, dt);
            vec3 now = worldToSim(in.hands[h].grip.p + vec3(0, -0.012f, 0));
            pushProps(now, (now - before) / std::max(dt, 1e-3f), 0.03f);
        } else {
            prevHandValid_[h] = false;
            skelPrevOk_[h] = false;
            handLatch[h].point.reset();
        }
        handSpill(h, dt);
    }
    if (tools[0].heldBy >= 0 && tools[0].prevValid) pushProps(tools[0].prevSim, {0, 0, 0}, 0.035f);
    updatePicker(in);
    updatePropTray(in, dt);

    updateWrist(in, dt);
    updateNotes(in, dt);
    updateMenu(in, out, dt);
    updateKit(in, dt);      // the guide card, the wish card, arrival seals, the want bubble (game_kit.cpp)
    inspectGarden(in);
    updateCreatureNote(in, out, dt);   // a Nuvlet's name tag and its page (creature_note.cpp)
    updateFinale(dt);       // Lantern Night (game_kit.cpp)
    creditResidentLanterns();
    updateProgress(dt);     // experience and what the level opens (game_kit.cpp, progress.cpp)
    updateLevelCard(in, dt);
    updateSettings(in, out, dt);
    updatePlaces(in, out, dt);
    if (phase != Phase::Playing) return;  // a board or a setting restarts the build
    saveClock_ += dt;
    if (saveClock_ > 45.f) { saveClock_ = 0; saveGarden(); }

    // Hints.
    sinceGrab_ += dt;
    // The hint floats over the edge of the box opposite you, facing you, wherever you walk to.
    {
        // In the table's frame: it does not swing round while the garden turns.
        vec3 hl = tablePose.inverseTransform(in.head.p);
        hl.y = 0;
        if (length(hl) < 0.05f) hl = {0, 0, 1};
        vec3 away = normalize(hl) * -1.f;
        float yaw = std::atan2(-away.x, -away.z);   // the text's face (+Z) turned toward the player
        if (!hintYawOk_) { hintYaw_ = yaw; hintYawOk_ = true; }
        float dy = std::remainder(yaw - hintYaw_, 2 * kPi);
        hintYaw_ += dy * std::min(1.f, dt * 3.f);
        vec3 dir = {-std::sin(hintYaw_), 0, -std::cos(hintYaw_)};
        float r2 = std::min(turnedHalfX() / std::max(std::fabs(dir.x), 1e-3f), turnedHalfZ() / std::max(std::fabs(dir.z), 1e-3f)) + 0.03f;
        hintPose = tablePose * Pose{dir * r2 + vec3(0, 0.16f, 0), yawQuat(hintYaw_) * quat::axisAngle({1, 0, 0}, -0.25f)};   // 0.21 sat high enough to leave the view (2026-11-20 review)
    }
    // What the plaque says is the director's choice: offer what could be said (game_director.cpp); it picks one, or none.
    if (finaleT < 0) offerPlaques(dt, out, handBare[0] || handBare[1]);   // nothing to learn during Lantern Night
}

// ---------------------------------------------------------------------------------------------
// Tide mode
// ---------------------------------------------------------------------------------------------
namespace {
constexpr float kFirstWave = 20.f, kWaveInterval = 15.f, kWaveDuration = 1.4f;
constexpr float kKeepR = 0.032f;   // only the keep counts; sand slumped off it is lost
constexpr float kLostAt = 0.55f;
float waveVolume(int n) { return std::min(2.0e-3f * std::pow(1.45f, float(n - 1)), 9.0e-3f); }
float waveSpeed(int n) { return 1.0f + 0.12f * n; }
}  // namespace

void Game::startTide() {
    if (gameOver) {
        // Rebuild the beach and castle.
        rebuildLayout(seed_ + 1);
        sim.fillSea();
        particles.clear();
        resetTools();
        for (Tool& t : tools) t.appear = 1;
    }
    castleV0_ = std::max(1e-6f, sim.sandAboveBeach(castle.x, castle.y, kKeepR));
    castleHealth = 1;
    waveNumber = 0;
    wavesSurvived = 0;
    nextWaveIn = kFirstWave;
    waveActive = 0;
    waveSettle_ = 0;
    settleT_ = 0;
    gameOver = false;
    LOGI("Tide: castle %.0f ml, first wave in %.0f s", castleV0_ * 1e6f, kFirstWave);
}

void Game::updateTide(float dt, Haptics& out) {
    if (gameOver) {
        hint = trf(wavesSurvived == 1 ? "tide.lost.one" : "tide.lost.many", {std::to_string(wavesSurvived)});
        return;
    }
    if (waveActive > 0) {
        float n = float(waveNumber);
        sim.addWave(waveVolume(waveNumber) * dt / kWaveDuration, waveSpeed(waveNumber), wavePhase_ + n);
        waveActive -= dt;
        if (waveActive <= 0) waveSettle_ = 7.f;
    } else {
        nextWaveIn -= dt;
        if (nextWaveIn <= 0) {
            ++waveNumber;
            waveActive = kWaveDuration;
            wavePhase_ = rng_.range(0, 6.28f);
            nextWaveIn = kWaveInterval;
            for (int h = 0; h < 2; ++h) { out.amplitude[h] = std::max(out.amplitude[h], 0.35f); out.seconds[h] = 0.25f; }
            LOGI("Tide: wave %d (%.0f ml), castle at %.0f%%", waveNumber, waveVolume(waveNumber) * 1e6f, castleHealth * 100.f);
        }
    }
    if (waveSettle_ > 0) {
        waveSettle_ -= dt;
        if (waveSettle_ <= 0) wavesSurvived = waveNumber;
    }
    healthClock_ += dt;
    settleT_ += dt;
    if (settleT_ < 2.f) castleV0_ = std::max(1e-6f, sim.sandAboveBeach(castle.x, castle.y, kKeepR));  // let it settle first
    if (healthClock_ > 0.25f) {
        healthClock_ = 0;
        castleHealth = sim.sandAboveBeach(castle.x, castle.y, kKeepR) / castleV0_;
        if (castleHealth < kLostAt) {
            gameOver = true;
            LOGI("Tide: castle lost during wave %d, survived %d", waveNumber, wavesSurvived);
            for (int h = 0; h < 2; ++h) { out.amplitude[h] = 0.8f; out.seconds[h] = 0.4f; }
        }
    }
    int pct = int(std::min(castleHealth, 9.99f) * 100.f + 0.5f);
    const std::string next = std::to_string(int(std::ceil(nextWaveIn))), health = std::to_string(pct);
    if (waveActive > 0) hint = trf("tide.wave", {std::to_string(waveNumber), health});
    else if (waveNumber == 0) hint = trf("tide.first", {next, health});
    else hint = trf("tide.next", {std::to_string(waveNumber + 1), next, health});
}

// ---------------------------------------------------------------------------------------------
// Fix how a bare hand holds a tool, from where the two are now. Taken by a pinch it is held
// exactly at the pinch; taken in the fist, in the fist. It stays turned the way it is (toolTarget
// then turns the rake and the bucket as a hand would use them). Only its position gives, so the
// handle is in the fingers and not a few centimetres off.
void Game::anchorTool(Tool& t, int h, const HandInput& hi, bool regrip) {
    vec3 anchor = holdAnchor(h, hi);
    vec3 a, b;
    toolHandle(t, a, b);
    vec3 gl = t.pose.inverseTransform(anchor);
    vec3 ab = b - a;
    float u = clampf(dot(gl - a, ab) / std::max(dot(ab, ab), 1e-8f), 0.f, 1.f);
    vec3 onHandle = t.pose.transform(a + ab * u);
    vec3 d = anchor - onHandle;
    float dist = length(d);
    float keep = holdPinch_[h] ? (t.kind == Tool::Bucket ? 0.033f : (t.kind == Tool::Seeds ? 0.015f : 0.004f))
                               : (t.kind == Tool::Bucket ? 0.035f : (t.kind == Tool::Seeds ? 0.02f : 0.006f));
    Pose grabbed = t.pose;
    if (dist > keep) grabbed.p += d * ((dist - keep) / dist);
    t.holdAt = grabbed.inverseTransform(anchor);
    if (regrip && t.holdSwing) return;   // passed from the pinch into the fist: the trowel hold keeps its turn
    if (acts.fitGrip && t.kind != Tool::Bottle && hi.bare && hi.skel.valid) {
        // The fit grip: from the way it was lying, it eases into the working hold over a quarter of a second.
        t.holdRotFrom = hi.grip.q.conj() * grabbed.q;
        t.holdRot = hi.grip.q.conj() * fitRotation(t, h, hi);
        t.holdSwing = true;
        t.fitT = 0;
        t.fitSlow = 0;
        t.fitDone = false;
        t.fitPrev = hi.grip.p;
        return;
    }
    t.holdRot = hi.grip.q.conj() * grabbed.q;
    t.holdSwing = false;
    if (t.kind == Tool::Scoop && acts.trowel && !regrip) {
        // (2026-11-17) The scoop is held like a trowel. Whichever way it pointed when it was taken (on the rack,
        // straight ahead along the index finger), it swings about the point it is held by until the blade lies
        // across the hand and out between thumb and index finger: trowelDeg from the fingers toward the thumb,
        // in the plane of the palm (`across` points to the little finger on either hand, so the left hand
        // mirrors the right). The bowl opens toward whichever side of the hand was uppermost when it was taken:
        // the back of the hand for a hand that came down on it palm down, the thumb's side for a fist closed
        // on it thumb up (a trowel proper). So the same hand always holds it the same way: a flat hand, a level scoop.
        const HandPose& hp = handPose[h];
        const float a = acts.trowelDeg * kPi / 180.f;
        const vec3 blade = normalize(hp.fingers * std::cos(a) - hp.across * std::sin(a));
        const vec3 back = hp.palmOut * -1.f;
        const vec3 side = cross(back, blade);
        vec3 up = back;
        for (const vec3& c : {side, back * -1.f, side * -1.f})
            if (c.y > up.y + 0.02f) up = c;
        const vec3 zT = blade * -1.f;   // the tool's -Z runs out along the blade
        const quat q = normalize(quatFromBasis(cross(up, zT), up, zT));
        t.holdRotFrom = t.holdRot;
        t.holdRot = hi.grip.q.conj() * q;
        t.holdSwing = true;
    }
}

// How far a held tool has been pushed through something solid that is not sand: the floor of the
// box, rock, a wall, the table beside the box. Checked at the points of the tool that stick out.
float Game::toolFloorBlock(const Tool& t) const {
    using namespace ToolGeo;
    vec3 pts[6];
    int n = 0;
    switch (t.kind) {
        case Tool::Scoop:
            pts[n++] = {0, kBowlYc - kBowlR, kBowlFront}; pts[n++] = {0, kBowlYc - kBowlR, kBowlBack}; pts[n++] = {0, -kHandleR, 0.035f};
            break;
        case Tool::Rake:
            pts[n++] = {-kRakeTineDx * (kRakeTines - 1) * 0.5f, kRakeTineY, kRakeHeadZ}; pts[n++] = {kRakeTineDx * (kRakeTines - 1) * 0.5f, kRakeTineY, kRakeHeadZ};
            pts[n++] = {0, kRakeTineY, kRakeHeadZ}; pts[n++] = {0, -0.006f, 0.04f};
            break;
        case Tool::Bucket:
            pts[n++] = {kBucketRim, kBucketRimY, 0}; pts[n++] = {-kBucketRim, kBucketRimY, 0}; pts[n++] = {0, kBucketRimY, kBucketRim};
            pts[n++] = {0, kBucketRimY, -kBucketRim}; pts[n++] = {0, kBucketRimY - kBucketH, 0};
            break;
        case Tool::Bottle:
            pts[n++] = {0, kBottleBottom, 0}; pts[n++] = kNozzle;
            break;
        case Tool::Seeds:
            pts[n++] = {0, 0, 0}; pts[n++] = {0, 0.05f, 0};
            break;
        case Tool::Hoe:
            pts[n++] = {-kHoeBladeHalf, kHoeBladeY, kHoeBladeZ}; pts[n++] = {kHoeBladeHalf, kHoeBladeY, kHoeBladeZ}; pts[n++] = {0, -0.006f, 0.04f};
            break;
        case Tool::Shears:
            pts[n++] = {0, -0.004f, -0.125f}; pts[n++] = {0, -0.006f, 0.06f};
            break;
        case Tool::Sack:
            pts[n++] = {0, 0, 0}; pts[n++] = {0, 0.085f, 0};
            break;
    }
    float block = 0;
    for (int k = 0; k < n; ++k) {
        vec3 s = worldToSim(t.pose.transform(pts[k]));
        float floorY;
        if (sim.inside(s.x, s.z)) {
            floorY = sim.rock[sim.idx(int(s.x / sim.dx), int(s.z / sim.dx))];
        } else {
            bool onWall = !slab && s.x > -kWallT && s.z > -kWallT && s.x < kW + kWallT && s.z < kD + kWallT;
            floorY = onWall ? kWallH : -kFloorT;
        }
        block = std::max(block, floorY - s.y);
    }
    return block;
}

void Game::hearSand(float level, vec3 at) {
    level = clampf(level, 0.f, 1.f);
    if (level <= sound.scrape) return;
    sound.scrape = level;
    sound.place(SoundEv::Scrape, simToWorld(at));
    float x = clampf(at.x, 0.f, sim.width()), z = clampf(at.z, 0.f, sim.depth());
    // Wet sand and soil are dull and crunchy; dry sand and snow hiss.
    sound.grit = clampf(0.9f * sim.moistureAt(x, z) + 0.7f * sim.dirtAt(x, z) - 0.3f * sim.snowAt(x, z), 0.f, 1.f);
}

void Game::kickSand(vec3 at, vec3 vel, float amount) {
    if (!sim.inside(at.x, at.z) || sim.waterAt(at.x, at.z) > 0.002f) return;
    int n = int(amount);
    if (rng_.range(0.f, 1.f) < amount - n) ++n;
    n = std::min(n, 6);
    float surf = sim.sandAt(at.x, at.z);
    for (int k = 0; k < n; ++k) {
        Particle p;
        p.p = {at.x + rng_.range(-0.012f, 0.012f), surf + 0.002f, at.z + rng_.range(-0.012f, 0.012f)};
        // Thrown the way the tool is going, but never fast enough to land more than about 3 cm away.
        vec2 along = {vel.x * 0.45f, vel.z * 0.45f};
        const float al = std::sqrt(along.x * along.x + along.y * along.y);
        if (al > 0.18f) along = {along.x * 0.18f / al, along.y * 0.18f / al};
        p.v = {along.x + rng_.range(-0.10f, 0.10f), std::min(0.6f, rng_.range(0.25f, 0.50f) + 0.3f * std::fabs(vel.y)), along.y + rng_.range(-0.10f, 0.10f)};
        p.vol = 0;
        p.moist = sim.moistureAt(at.x, at.z);
        p.dirt = sim.dirtAt(at.x, at.z);
        p.snow = sim.snowAt(at.x, at.z);
        p.size = rng_.range(0.0014f, 0.0028f);
        p.life = rng_.range(0.45f, 0.85f);
        p.kind = PKind::Deco;
        particles.spawn(p);
    }
}

// The part of a tool a hand takes hold of, as a segment in the tool's own space.
void Game::toolHandle(const Tool& t, vec3& a, vec3& b) const {
    // (2026-11-22) The scoop is held by its handle alone: the painted scoop's bowl starts 7.5 cm in front of the
    // grip (its handle runs +4.5 .. -7.5 cm), and a hold anywhere on the old line (out to -16 cm) could close the fist
    // round the bowl. Grabbed by the bowl, it slides back into the hand by its handle.
    if (t.kind == Tool::Scoop) { a = {0, 0, 0.035f}; b = {0, 0.004f, -0.058f}; }
    else if (t.kind == Tool::Bucket) { a = {0, -0.02f, 0}; b = {0, 0.03f, 0}; }
    else if (t.kind == Tool::Rake || t.kind == Tool::Hoe) { a = {0, 0, 0.045f}; b = {0, 0, -0.065f}; }
    else if (t.kind == Tool::Shears) { a = {0, 0, 0.06f}; b = {0, 0, -0.02f}; }
    else if (t.kind == Tool::Seeds) { a = {0, 0, 0}; b = {0, 0.045f, 0}; }
    else if (t.kind == Tool::Sack) { a = {0, 0, 0}; b = {0, 0.075f, 0}; }
    else { a = {0, 0.025f, -0.02f}; b = {0, -0.17f, 0}; }
}

float Game::toolGrabDistance(const Tool& t, const vec3& p) const {
    vec3 a, b;
    toolHandle(t, a, b);
    a = a * t.size; b = b * t.size;   // a small tool in the basket has a small handle
    float d = segDist(p, t.pose.transform(a), t.pose.transform(b));
    return t.kind == Tool::Bucket ? std::max(0.f, d - 0.02f) : d;
}

quat Game::fitRotation(const Tool& t, int h, const HandInput& hi) const {
    (void)hi;
    const HandPose& hp = handPose[h];
    const vec3 up{0, 1, 0};
    // Where the hand points: along the fingers, turned some 38 degrees toward the thumb (a handle held as one holds a
    // trowel or a knife to work with lies diagonally in the palm and comes out between the thumb and the index finger).
    const float thumbward = acts.fitThumbDeg * kPi / 180.f;
    const vec3 d0 = normalize(hp.fingers * std::cos(thumbward) - hp.across * std::sin(thumbward));
    vec3 flat{d0.x, 0.f, d0.z};
    const float fl = length(flat);
    vec3 face = headNow.q.rotate({0, 0, -1});
    face.y = 0;
    face = length(face) > 1e-3f ? normalize(face) : vec3{0, 0, -1};
    // A hand pointing nearly straight up or down (still in the basket) says little about which way it will work: then
    // the way the player faces decides.
    const vec3 hdir = normalize(lerp(face, fl > 1e-3f ? flat * (1.f / fl) : face, smoothstep(0.25f, 0.6f, fl)));
    if (t.kind == Tool::Seeds || t.kind == Tool::Sack || t.kind == Tool::Bucket) {
        const vec3 zT = hdir * -1.f;   // upright, its front the way the hand points
        return normalize(quatFromBasis(cross(up, zT), up, zT));
    }
    // The rake, hoe and shears lean down into the bed from wherever the hand points (never flat, never straight down).
    // The scoop is carried level, as a flat hand holds it, so a full one does not spill; pointing the hand down digs.
    const float handEl = std::asin(clampf(d0.y, -1.f, 1.f));
    const float el = t.kind == Tool::Scoop ? clampf(handEl, -0.30f, 0.10f)
                   : clampf(handEl - (t.kind == Tool::Shears ? 18.f : 36.f) * kPi / 180.f, -1.15f, -0.22f);
    const vec3 D = hdir * std::cos(el) + up * std::sin(el);
    const vec3 U = normalize(up - D * dot(up, D));   // level: the scoop's bowl open to the sky, the rake's teeth down
    const vec3 zT = D * -1.f;
    return normalize(quatFromBasis(cross(U, zT), U, zT));
}

Pose Game::toolTarget(const Tool& t, const HandInput& hi) const {
    if (t.kind == Tool::Bottle && acts.freeIndex && hi.bare && hi.skel.valid) {
        const HandPose& hand = handPose[t.heldBy];
        // The pump sits on the thumb side. Base its pose on the knuckles, which stay put as
        // the index bends. Its working surface meets the first bend of the resting index.
        const vec3 up = hand.across * -1.f;
        const vec3 back = hand.fingers * -1.f;
        const quat rotation = normalize(quatFromBasis(cross(up, back), up, back));
        const vec3 knuckle = hi.skel.p[HJ_IndexProx];
        const float fingerLength = clampf(length(hi.skel.p[HJ_IndexInter] - knuckle), .027f, .055f);
        const vec3 contact = knuckle + (hand.fingers * .80f + hand.palmOut * .60f) * fingerLength;
        return {contact - rotation.rotate(ToolGeo::kBottleTriggerPad * t.size), rotation};
    }
    if (t.holdAsGrabbed && hi.bare && hi.skel.valid) {
        const int h = t.heldBy;
        const HandPose& hp = handPose[h];
        quat q = hi.grip.q * t.holdRot;
        const bool fit = acts.fitGrip && t.kind != Tool::Bottle;
        // The fit grip eases in with a little settle past its mark and back (easeOutBack); the old trowel hold swings
        // in over the first eighth of a second (anchorTool).
        if (fit && t.holdSwing && t.fitT < kFitEase) q = hi.grip.q * normalize(slerp(t.holdRotFrom, t.holdRot, easeOutBack(t.fitT / kFitEase)));
        else if (!fit && t.holdSwing && t.holdBlend < 1.f) q = hi.grip.q * normalize(slerp(t.holdRotFrom, t.holdRot, smoothstep(0.f, 1.f, t.holdBlend)));
        if (fit && (t.kind == Tool::Rake || t.kind == Tool::Hoe)) {
            // Its handle goes where the hand takes it; its teeth always face the ground (a seated wrist need not turn).
            const vec3 D = q.rotate({0, 0, -1});
            if (std::fabs(D.y) < 0.985f) {
                const vec3 U = normalize(vec3{0, 1, 0} - D * D.y);
                const vec3 zT = D * -1.f;
                q = normalize(quatFromBasis(cross(U, zT), U, zT));
            }
        } else if (t.kind == Tool::Rake || t.kind == Tool::Hoe) {
            // The rake (and the hoe) turns to work: tines toward whatever the palm faces (palm down, they point
            // at the ground). Pinched, it runs on out along the fingers; in a fist, out past the thumb.
            vec3 yT = hp.palmOut * -1.f;
            vec3 zT = (holdPinch_[h] ? hp.fingers : hp.across * -1.f) * -1.f;
            q = normalize(quatFromBasis(cross(yT, zT), yT, zT));
        } else if (t.kind == Tool::Bucket || t.kind == Tool::Sack || t.kind == Tool::Seeds) {
            // A wrist turns a quarter of the way round comfortably, not half. So the bucket tips
            // further than the hand does: a quarter turn of the hand has it upside down.
            vec3 c = q.rotate({0, 1, 0});
            float th = std::acos(clampf(c.y, -1.f, 1.f));
            vec3 axis = cross(vec3(0, 1, 0), c);
            if (th > 1e-3f && length(axis) > 1e-4f) {
                float tipped = std::min(th * (1.f + smoothstep(0.25f, 1.2f, th)), kPi);
                q = normalize(quat::axisAngle(normalize(axis), tipped - th) * q);
            }
        }
        vec3 grip = t.holdAt;
        if (acts.freeIndex && !holdPinch_[h]) {
            // Once a hand wraps, seat the shaft or bag in its palm regardless of where it was touched.
            if (t.kind == Tool::Scoop || t.kind == Tool::Rake || t.kind == Tool::Hoe) grip = {};
            if (t.kind == Tool::Seeds) grip = {0,.026f,0};
            if (t.kind == Tool::Sack) grip = {0,.044f,0};
        }
        return {holdAnchor(h, hi) - q.rotate(grip), q};
    }
    if (hi.bare && hi.skel.valid) {
        // In a bare fist. hi.grip is the fist's own frame: -Z out past the thumb, +Y toward the
        // wrist, so the fingers point along -Y.
        switch (t.kind) {
            // A handle through the fist, the working end out of the thumb side and angled toward
            // the fingers, the way a trowel sits diagonally across the palm.
            case Tool::Scoop:
            case Tool::Rake: return hi.grip * Pose{vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, -0.6f)};
            // The bottle's neck is in the fist: body below the little finger, sprayer above the
            // thumb, nozzle pointing where the fingers point; the index finger is on the trigger.
            case Tool::Bottle: return hi.grip * Pose{vec3(0, 0, 0.01f), quat::axisAngle({1, 0, 0}, -kPi * 0.5f)};
            // Held like a cup: open end at the thumb.
            case Tool::Bucket: return hi.grip * Pose{vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, -kPi * 0.5f)};
            // The pouch too, tipped so its mouth leans out over the index finger.
            case Tool::Seeds: return hi.grip * Pose{vec3(0, 0, 0.015f), quat::axisAngle({1, 0, 0}, -1.9f)};
        }
    }
    // Grip -Z points along the fist, which tilts up; pitch the scoop down so a relaxed wrist holds it level.
    Pose offset = {vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, -0.6f)};
    if (t.kind == Tool::Bottle && hi.aimValid) return {hi.grip.p, hi.aim.q};
    // The bucket sits in the palm, open end up while the hand is upright; turn the wrist to tip it over.
    if (t.kind == Tool::Bucket) return hi.grip * Pose{vec3(0, -0.005f, -0.045f), quat()};
    // The pouch is held tipped forward, mouth out past the knuckles.
    if (t.kind == Tool::Seeds || t.kind == Tool::Sack) return hi.grip * Pose{vec3(0, -0.01f, -0.03f), quat::axisAngle({1, 0, 0}, -1.25f)};
    return hi.grip * offset;
}

void Game::updateTool(Tool& t, const FrameInput& in, Haptics& out, float dt) {
    if (t.heldBy >= 0) {
        const HandInput& hi = in.hands[t.heldBy];
        if (hi.valid) {
            // The fit grip keeps reading the hand while the tool settles (the hand is still coming out of the basket),
            // then holds it as it is in the hand.
            if (t.holdAsGrabbed && acts.fitGrip && t.kind != Tool::Bottle && hi.bare && hi.skel.valid && !t.fitDone) {
                // ... until the hand has come to rest where it will work (it is levelled in that posture), and at most
                // a second and a half.
                t.fitT += dt;
                const float speed = length(hi.grip.p - t.fitPrev) / std::max(dt, 1e-3f);
                t.fitPrev = hi.grip.p;
                t.fitSlow = speed < 0.08f ? t.fitSlow + dt : 0.f;
                if ((t.fitT >= kFitSettle && t.fitSlow >= 0.15f) || t.fitT > 1.6f) t.fitDone = true;
                else t.holdRot = hi.grip.q.conj() * fitRotation(t, t.heldBy, hi);
            }
            Pose target = toolTarget(t, hi);
            t.holdBlend = std::min(1.f, t.holdBlend + dt / (t.holdAsGrabbed ? 0.12f : 0.20f));
            if (t.kind == Tool::Bottle && acts.freeIndex && hi.bare && hi.skel.valid && t.holdBlend >= 1.f) {
                t.pose = target;     // The joints are already filtered. Extra follow lag slides the lever off the finger.
                t.follow = target;
                t.followOk = true;
            } else if (t.holdAsGrabbed) {
                // A little weight: the tool trails the hand by a few hundredths of a second, more
                // with a load in it. That also takes the tremble out of the tracking.
                float load = t.kind == Tool::Scoop ? clampf(t.load / ToolGeo::kScoopCapacity, 0.f, 1.f)
                             : (t.kind == Tool::Bucket ? clampf(t.load / ToolGeo::kBucketCap, 0.f, 1.f) : 0.f);
                float k = 1.f - std::exp(-dt / (0.028f + 0.05f * load));
                if (!t.followOk) { t.follow = t.pose; t.followOk = true; }
                t.follow.p = lerp(t.follow.p, target.p, k);
                t.follow.q = normalize(slerp(t.follow.q, target.q, k));
                t.pose = t.follow;   // where the hand wants it: this is what digs
            } else {
                // From where it was taken into the grip over about a fifth of a second, eased (2026-11-20: a snap in three
                // frames read as clunky), then held exactly.
                float a = t.holdBlend >= 1 ? 1.f : 1.f - std::exp(-dt / 0.045f);
                t.pose.p = lerp(t.pose.p, target.p, a);
                t.pose.q = normalize(slerp(t.pose.q, target.q, a));
            }
        }
        t.appear = 1;
        t.blocked = 0;
        if (t.kind == Tool::Scoop) {
            if (in.scoop == ScoopAction::FromPose || in.scoop == ScoopAction::Dig) scoopCarve(t, dt, out);
            else t.prevValid = false;
        }
        if (t.kind == Tool::Bottle) {
            t.trigger = triggerLive(t.heldBy) ? hi.use : 0.f;
            bottleSpray(t, dt, out);
        }
        if (t.kind == Tool::Bucket) bucketUpdate(t, dt, out);
        if (t.kind == Tool::Seeds) seedsUpdate(t, hi, dt);
        if (t.kind == Tool::Rake && !pointerGardenTools) rakeUpdate(t, dt, out);
        if (t.kind == Tool::Hoe && !pointerGardenTools) hoeUpdate(t, dt, out);
        if (t.kind == Tool::Shears && (!pointerGardenTools || hi.use > 0)) shearsUpdate(t, dt, pointerGardenTools ? hi.use : 1.f);
        if (t.kind == Tool::Sack) {
            if (pointerGardenTools)
                pourMaterial(t, int(in.groundMaterial), worldToSim(t.pose.transform({0,.085f,0})), {0,-1,0}, hi.use, dt);
            else sackUpdate(t, hi, dt);
        }
        if (t.holdAsGrabbed && !(t.kind == Tool::Bottle && acts.freeIndex && hi.bare)) {
            // What the ground would not give, the tool does not take: it is drawn back up to
            // rest on firm soil, turf, rock or the floor, and sinks in only as fast as they cut.
            t.blocked = std::max(t.blocked, toolFloorBlock(t));
            float goal = clampf(t.blocked, 0.f, 0.07f);
            t.lift += (goal - t.lift) * std::min(1.f, dt * (goal > t.lift ? 40.f : 10.f));
            t.pose.p.y += t.lift;
        }
    } else {
        t.seedDispensing = false;
        t.bedTouchAge = t.scoopContact = 0;
        settleTool(t, dt);
        t.trigger = 0;
        t.prevValid = false;
    }
    if (t.kind == Tool::Scoop && (in.scoop == ScoopAction::FromPose || in.scoop == ScoopAction::Pour))
        scoopPour(t, dt, in.scoop == ScoopAction::Pour);
    bool hovered = hoverTool[0] == int(&t - tools) || hoverTool[1] == int(&t - tools);
    t.highlight += ((hovered ? 1.f : 0.f) - t.highlight) * std::min(1.f, dt * 12);
}

void Game::settleTool(Tool& t, float dt) {
    using namespace ToolGeo;
    // On the rack (or on its way back there): it keeps its place on the bench as the bench moves.
    t.homeT = std::max(0.f, t.homeT - dt);
    if (t.homeT <= 0) {
        Pose home = toolHome(t);
        // A tool a hand is reaching for leans out of its place toward that hand, up to a couple of centimetres: it
        // meets the fingers, and the one that will be taken is plain (2026-11-27: "magnetically fit in the hand").
        const int me = int(&t - tools);
        for (int h = 0; h < 2; ++h)
            if (hoverTool[h] == me) {
                vec3 d = hoverAt_[h] - home.p;
                const float m = length(d);
                if (m > 1e-4f) home.p += d * (std::min(0.022f, m * 0.35f) / m);
            }
        float k = std::min(1.f, dt * 7.f);
        t.pose.p = lerp(t.pose.p, home.p, k);
        t.pose.q = normalize(slerp(t.pose.q, home.q, k));
        t.fallVel = 0;
        // Out (game_kit.cpp): it rises into the basket; not out: it sinks into it and is gone.
        if (toolOut(int(&t - tools))) t.appear = std::min(1.f, t.appear + dt * 2.5f);
        else t.appear = std::max(0.f, t.appear - dt * 4.f);
        return;
    }
    vec3 sp = worldToSim(t.pose.p);
    vec3 lp = boxPose.inverseTransform(t.pose.p);
    auto support = [&](vec3 s) -> float {
        if (sim.inside(s.x, s.z)) return sim.sandAt(s.x, s.z);
        bool onWall = !slab && s.x > -kWallT && s.z > -kWallT && s.x < kW + kWallT && s.z < kD + kWallT;
        return onWall ? kWallH + 0.009f : -kFloorT;
    };
    float target;
    quat restQ = yawQuat(yawOf(t.pose.q));
    if (t.kind == Tool::Scoop) {
        vec3 bowl = worldToSim(t.pose.transform({0, 0, 0.5f * (kBowlBack + kBowlFront)}));
        target = std::max(support(sp) + kHandleR, support(bowl) + (kBowlR - kBowlYc)) ;
    } else if (t.kind == Tool::Seeds) {
        target = support(sp);
    } else if (t.kind == Tool::Bucket) {
        target = support(sp) + (kBucketH - kBucketRimY);
    } else if (t.kind == Tool::Rake) {
        vec3 head = worldToSim(t.pose.transform({0, 0, kRakeHeadZ}));
        target = std::max(support(sp) + 0.0075f, support(head) - kRakeTineY);
    } else if (t.kind == Tool::Hoe) {
        vec3 head = worldToSim(t.pose.transform({0, 0, kHoeBladeZ}));
        target = std::max(support(sp) + 0.0075f, support(head) - kHoeBladeY);
    } else if (t.kind == Tool::Shears) {
        target = support(sp) + 0.007f;
    } else if (t.kind == Tool::Sack) {
        target = support(sp);
    } else {
        target = support(sp) - kBottleBottom;
    }
    t.pose.q = slerp(t.pose.q, restQ, std::min(1.f, dt * 8));
    float y = sp.y;
    if (y > target + 1e-4f) {
        t.fallVel -= 9.81f * dt;
        y += t.fallVel * dt;
        if (y < target) { y = target; t.fallVel = 0; }
    } else {
        y = target;
        t.fallVel = 0;
    }
    sp.y = y;
    t.pose.p = simToWorld(sp);
    if (lp.x * lp.x + lp.z * lp.z > 1.0f || lp.y < -1.0f) {
        t.pose = toolHome(t);
        t.homeT = 0;
        t.appear = 0;
        t.load = 0;
    }
    t.appear = std::min(1.f, t.appear + dt * 2.5f);
}

// Rasterise the scoop's lower envelope (vertical rays vs. the half-cylinder bowl and back plate)
// and carve the sand under it. Upright bowls collect what they cut; the rest is bulldozed ahead.
void Game::scoopCarve(Tool& t, float dt, Haptics& out) {
    using namespace ToolGeo;
    vec3 ps = worldToSim(t.pose.p);
    quat qs = worldToSimRot(t.pose.q);
    vec3 center = ps + qs.rotate({0, kBowlYc - kBowlR * 0.5f, 0.5f * (kBowlBack + kBowlFront)});
    vec3 vel = t.prevValid ? (center - t.prevSim) / std::max(dt, 1e-4f) : vec3(0, 0, 0);
    t.prevSim = center;
    t.prevValid = true;

    vec3 mn(INF, INF, INF), mx(-INF, -INF, -INF);
    for (int k = 0; k < 8; ++k) {
        vec3 c = {(k & 1) ? kBowlR * 1.06f : -kBowlR * 1.06f, (k & 2) ? kBowlYc + 0.002f : kBowlYc - kBowlR,
                  (k & 4) ? kBowlBack : kBowlFront};
        vec3 w = ps + qs.rotate(c);
        mn = {std::min(mn.x, w.x), std::min(mn.y, w.y), std::min(mn.z, w.z)};
        mx = {std::max(mx.x, w.x), std::max(mx.y, w.y), std::max(mx.z, w.z)};
    }
    if (mx.x < 0 || mx.z < 0 || mn.x > sim.width() || mn.z > sim.depth()) { t.scoopContact = 0; return; }
    float hiSand = 0;
    for (int k = 0; k < 5; ++k) {
        float x = k == 4 ? 0.5f * (mn.x + mx.x) : ((k & 1) ? mx.x : mn.x);
        float z = k == 4 ? 0.5f * (mn.z + mx.z) : ((k & 2) ? mx.z : mn.z);
        hiSand = std::max(hiSand, sim.sandAt(x, z));
    }
    if (mn.y > hiSand + .004f) { t.scoopContact = 0; return; }
    const bool xrGarden = !pointerGardenTools && layout == Layout::Garden && !lesson.active();
    if (xrGarden) {
        t.scoopContact = std::min(1.f,t.scoopContact + dt);
        t.scoopRadius = lerpf(.012f,.060f,smoothstep(0.f,.85f,t.scoopContact));
        t.scoopContactAt = ps + qs.rotate({0,kBowlYc-kBowlR,kBowlFront+.009f});
    }

    const float dx = sim.dx;
    int i0 = int(std::floor(mn.x / dx)) - 10, i1 = int(std::ceil(mx.x / dx)) + 10;
    int j0 = int(std::floor(mn.z / dx)) - 10, j1 = int(std::ceil(mx.z / dx)) + 10;
    i0 = std::max(i0, -10); j0 = std::max(j0, -10);
    i1 = std::min(i1, sim.nx + 10); j1 = std::min(j1, sim.nz + 10);
    int cw = i1 - i0, ch = j1 - j0;
    if (cw <= 0 || ch <= 0 || cw * ch > 160 * 160) return;
    zb_.assign(size_t(cw) * ch, INF);

    quat qi = qs.conj();
    vec3 d = qi.rotate({0, 1, 0});
    const float R = kBowlR, yc = kBowlYc;
    float a = d.x * d.x + d.y * d.y;
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            const float x = (i0+ii+.5f)*dx, z = (j0+jj+.5f)*dx;
            if (xrGarden && std::hypot(x-t.scoopContactAt.x,z-t.scoopContactAt.z) > t.scoopRadius) continue;
            vec3 o = qi.rotate(vec3(x,0,z)-ps);
            float best = INF;
            if (a > 1e-6f) {
                float oy = o.y - yc;
                float b = 2 * (o.x * d.x + oy * d.y);
                float c = o.x * o.x + oy * oy - R * R;
                float disc = b * b - 4 * a * c;
                if (disc >= 0) {
                    float sq = std::sqrt(disc);
                    for (int s = -1; s <= 1; s += 2) {
                        float tt = (-b + s * sq) / (2 * a);
                        vec3 q = o + d * tt;
                        if (q.z <= kBowlBack && q.z >= kBowlFront && q.y <= yc + 1e-4f) best = std::min(best, tt);
                    }
                }
            }
            if (std::fabs(d.z) > 1e-6f) {
                float tt = (kBowlBack - o.z) / d.z;
                vec3 q = o + d * tt;
                if (q.x * q.x + (q.y - yc) * (q.y - yc) <= R * R && q.y <= yc) best = std::min(best, tt);
            }
            zb_[size_t(jj) * cw + ii] = best;
        }

    float upness = qs.rotate({0, 1, 0}).y;
    float collect = smoothstep(0.2f, 0.7f, upness);
    CarveResult r = sim.carve(zb_.data(), i0, j0, cw, ch, collect, kScoopCapacity - t.load, {vel.x, vel.z});
    t.blocked = std::max(t.blocked, r.blocked);
    hearSand(r.displaced / dt / 9e-5f + (r.resisted > 0 ? 0.25f : 0.f), center);
    if (r.displaced > 0) {
        float sp = length(vel);
        if (sp > 0.10f) kickSand(center + qs.rotate({0, 0, 0.5f * (kBowlFront - kBowlBack)}), vel, r.displaced / dt / 3e-5f * std::min(1.f, sp / 0.5f));
    }
    if (r.collected > 0) {
        float tot = t.load + r.collected;
        t.loadMoist = (t.loadMoist * t.load + r.collectedMoist * r.collected) / tot;
        t.loadDirt = (t.loadDirt * t.load + r.collectedDirt * r.collected) / tot;
        t.loadSnow = (t.loadSnow * t.load + r.collectedSnow * r.collected) / tot;
        t.load = tot;
    }
    // Firm ground pushes back: a hard buzz while the tool is being held off.
    if (r.resisted > 0 && t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], 0.35f + 0.55f * clampf(r.resisted / dt / 6e-5f, 0.f, 1.f));
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
    if (r.displaced > 0 && t.heldBy >= 0) {
        float amp = clampf(r.displaced / dt / 1.2e-4f, 0.f, 1.f) * 0.7f;
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], amp);
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
}

vec3 ToolGeo::lowestScoopRim(const quat& rotation) {
    vec3 lip(0, INF, 0);
    for (int k = 0; k < 15; ++k) {
        vec3 c;
        if (k < 7) {
            float th = kPi + kPi * k / 6;
            c = {kBowlR * 1.06f * std::cos(th), kBowlYc + kBowlR * std::sin(th), kBowlFront};
        } else {
            int s = k - 7;
            float side = (s & 1) ? 1.f : -1.f;
            c = {side * kBowlR, kBowlYc, kBowlBack + (kBowlFront - kBowlBack) * ((s >> 1) + 0.5f) / 4};
        }
        vec3 offset = rotation.rotate(c);
        if (offset.y < lip.y) lip = offset;
    }
    return lip;
}

void Game::scoopPour(Tool& t, float dt, bool finishLoad) {
    using namespace ToolGeo;
    if (t.load <= 1e-8f) { t.load = 0; return; }
    quat qs = worldToSimRot(t.pose.q);
    vec3 ps = worldToSim(t.pose.p);
    float upness = qs.rotate({0, 1, 0}).y;
    // (2026-11-17) It starts to pour at acts.pourDeg of tilt (30: a third of a quarter turn of the wrist, and about
    // where a heap of dry sand starts to slide) and runs freely 50 degrees further on. Before, it started at 66
    // degrees and ran freely at 110, which a wrist cannot reach without the elbow coming up.
    const bool early = acts.pourDeg > 0;
    const float a0 = acts.pourDeg * kPi / 180.f;
    float rate = early ? 3.0e-4f * smoothstep(std::cos(a0), std::cos(std::min(a0 + 50.f * kPi / 180.f, kPi)), upness)
                       : 3.0e-4f * smoothstep(0.40f, -0.35f, upness);
    if (rate <= 0) return;
    if (early) {
        // Digging at a slope, the rim is in the ground: nothing runs out past the sand it is buried in (with the
        // early pour it would leak away what the scoop is taking up). The front lip and the rim's four corners.
        vec3 low(0, INF, 0);
        for (const vec3& c : {vec3(0, kBowlYc - kBowlR, kBowlFront), vec3(kBowlR, kBowlYc, kBowlFront), vec3(-kBowlR, kBowlYc, kBowlFront),
                              vec3(kBowlR, kBowlYc, kBowlBack), vec3(-kBowlR, kBowlYc, kBowlBack)}) {
            const vec3 w = ps + qs.rotate(c);
            if (w.y < low.y) low = w;
        }
        if (sim.inside(low.x, low.z) && low.y < sim.sandAt(low.x, low.z) + 0.002f) return;
    }
    float amount = std::min(t.load, rate * dt);
    bool wet = t.loadMoist > 0.25f || t.loadDirt > 0.5f;   // damp sand and soil fall in clumps
    float pvol = wet ? 5e-7f : 1.6e-7f;
    t.pourAccum += amount / pvol;
    int n = std::min(int(t.pourAccum), 80);
    t.pourAccum -= n;
    t.load -= amount;
    // A click deposits the whole load, even a bite too small to form a standard clump.
    const float remainder = finishLoad && t.load <= 1e-8f ? t.pourAccum * pvol : 0.f;
    if (remainder > 0) t.pourAccum = 0;
    sound.pour = std::max(sound.pour, clampf(amount / dt / 1.5e-4f, 0.f, 1.f));
    sound.place(SoundEv::Pour, t.pose.p);

    // Pour from the lowest point of the rim.
    const vec3 lip = ps + lowestScoopRim(qs);
    const int count = n + (remainder > 0 ? 1 : 0);
    for (int k = 0; k < count; ++k) {
        Particle p;
        p.p = lip + vec3(rng_.range(-0.004f, 0.004f), rng_.range(-0.004f, 0.f), rng_.range(-0.004f, 0.004f));
        p.v = vec3(rng_.range(-0.04f, 0.04f), rng_.range(-0.15f, -0.02f), rng_.range(-0.04f, 0.04f));
        p.vol = k < n ? pvol : remainder;
        p.moist = t.loadMoist;
        p.dirt = t.loadDirt;
        p.snow = t.loadSnow;
        p.size = wet ? rng_.range(0.0045f, 0.0065f) : rng_.range(0.0025f, 0.0038f);
        p.life = 3.0f;
        p.kind = PKind::Sand;
        particles.spawn(p);
    }
    if (t.loadDirt > 0.3f && count > 0) { soilPourAt = {lip.x, lip.z}; soilPourT = time; }   // a scoop of soil: a meal for soil-eaters
}

void Game::putPropAway(int index, vec3 releasePoint) {
    const Prop& p = world.props[index];
    if (isMess(p.variant) && progress.messCleared < 40) { // a piece of the overgrown start, cleared
        ++progress.messCleared;
        // The number rises over the footprint it left (the player looks back at the garden), and the
        // piece shrinks away in a puff where it was let go.
        const float ax = clampf(p.anchor.x, 0.f, sim.width()), az = clampf(p.anchor.y, 0.f, sim.depth());
        progress.add(messXp(p), simToWorld({ax - 0.03f, sim.sandAt(ax, az) + 0.055f, az - 0.02f}),
                     "mess cleared"); // above and aside (what comes out of it stays in view)
        poofs.push_back({p.p, 0.f, propModel(p), p.yaw, messScale(p), p.kind == Prop::HollowLog ? 2.5f : 1.5f});
        sound.hit(SoundEv::Thud, releasePoint);
        sound.hit(SoundEv::Chime, simToWorld({ax, sim.sandAt(ax, az), az}));
        if (p.variant == kBigStoneVariant) {
            visitors.noticeFromKind = int(speciesByKey("worm"));
            visitors.noticeFrom = {ax, sim.sandAt(ax, az), az};
        }
    }
    int gone = index;
    world.props.erase(world.props.begin() + gone);
    ++world.version;
    for (int k = 0; k < 2; ++k) {
        if (heldProp[k] == gone)
            heldProp[k] = -1;
        else if (heldProp[k] > gone)
            --heldProp[k];
    }
}

void Game::waterSeatedBed(vec2 bed) {
    Tool spray = tools[Tool::Bottle];
    spray.heldBy = -1;
    spray.trigger = 1;
    spray.sprayAccum = 0;
    spray.pose.q = boxPose.q * quat::axisAngle({1, 0, 0}, -kPi / 2);
    const vec3 nozzle = simToWorld({bed.x, sim.sandAt(bed.x, bed.y) + .035f, bed.y});
    spray.pose.p = nozzle - spray.pose.q.rotate(ToolGeo::kNozzle * spray.size);
    Haptics silent;
    bottleSpray(spray, .06f, silent);
    bottleUsed_ = true;
}

void Game::bottleSpray(Tool& t, float dt, Haptics& out) {
    float tr = t.trigger;
    if (tr < 0.05f) { t.sprayAccum = 0; return; }
    float k = smoothstep(0.05f, 1.0f, tr);
    sound.spray = std::max(sound.spray, 0.35f + 0.65f * k);
    sound.place(SoundEv::Spray, t.pose.p);
    float flow = (0.12f + 0.88f * k * k) * 5.0e-5f;
    float rate = lerpf(500.f, 900.f, k);
    float pvol = flow / rate;
    float speed = lerpf(1.3f, 4.3f, k);
    float spread = lerpf(0.32f, 0.035f, k);

    vec3 nozzle = worldToSim(t.pose.transform(ToolGeo::kNozzle * t.size));
    vec3 dir = normalize(worldToSimRot(t.pose.q).rotate(normalize(vec3(0, -0.03f, -1))));
    vec3 u = normalize(cross(dir, std::fabs(dir.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
    vec3 v = cross(dir, u);
    t.sprayAccum += rate * dt;
    int n = std::min(int(t.sprayAccum), 60);
    t.sprayAccum -= n;
    for (int i = 0; i < n; ++i) {
        float phi = rng_.range(0, 2 * kPi), r = spread * std::sqrt(rng_.uniform());
        vec3 d = normalize(dir + u * (r * std::cos(phi)) + v * (r * std::sin(phi)));
        float sp = speed * rng_.range(0.88f, 1.12f);
        Particle p;
        p.v = d * sp;
        p.p = nozzle + p.v * (rng_.uniform() * dt);
        p.vol = pvol;
        p.moist = 1;
        p.size = lerpf(0.0014f, 0.0021f, k) * rng_.range(0.8f, 1.2f);
        p.life = 2.5f;
        p.kind = PKind::Water;
        particles.spawn(p);
    }
    if (t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], 0.10f + 0.25f * k);
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
}

CarveResult Game::pressRoundSoil(vec3 c, float r, vec2 push) {
    const float dx = sim.dx;
    int i0 = int(std::floor((c.x - r) / dx)) - 10, i1 = int(std::ceil((c.x + r) / dx)) + 10;
    int j0 = int(std::floor((c.z - r) / dx)) - 10, j1 = int(std::ceil((c.z + r) / dx)) + 10;
    int cw = i1 - i0, ch = j1 - j0;
    zb_.assign(size_t(cw) * ch, INF);
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            float x = (i0 + ii + 0.5f) * dx - c.x, z = (j0 + jj + 0.5f) * dx - c.z;
            float d2 = x * x + z * z;
            if (d2 < r * r) zb_[size_t(jj) * cw + ii] = c.y - std::sqrt(r * r - d2);
        }
    return sim.carve(zb_.data(), i0, j0, cw, ch, 0, 0, push);
}

// The pointed corner of a belt tool makes one small depression on release.
// Resolve the whole jab at once so even a click between frames works on firm soil.
bool Game::pokeSeedHole(float x, float z) {
    if (!sim.inside(x, z) || sim.waterAt(x, z) > .002f) return false;
    const float previousDt = sim.carveDt, previousBite = sim.carveBite;
    sim.carveDt = .18f;
    sim.carveBite = 6.f;
    const vec3 center{x, sim.sandAt(x, z) + .0028f, z};
    const auto cut = pressRoundSoil(center, .009f, {});
    sim.carveDt = previousDt;
    sim.carveBite = previousBite;
    if (cut.displaced > 0) sound.hit(SoundEv::Plop, simToWorld(center));
    vec3 hole;
    return cut.displaced > 0 && seedHoleNear(x, z, .012f, hole);
}

// An empty hand is a blunt pusher: you can shove, flatten and pat the sand directly.
float Game::handCutDepth(int h, float dt) {
    if (time-handTouchLast_[h] > dt*1.6f) handTouchAge_[h] = 0;
    handTouchLast_[h] = time;
    handTouchAge_[h] += dt;
    return dt*lerpf(.007f,.045f,smoothstep(0.f,.65f,handTouchAge_[h]));
}

void Game::handPush(int h, const HandInput& hi, Haptics& out, float dt) {
    // Trigger (or a pinch) turns the fingertip into a dibber: a small sharp poke, for seed holes.
    // Otherwise the whole hand is a blunt pusher, which barely dents firm ground.
    bool poke = hi.use > 0.5f && pinchSeed[h] < 0;   // not while that trigger is holding a seed
    handPoke[h] = poke;
    if (!poke && !handsDig) { prevHandValid_[h] = false; handPress[h] = 0; return; }
    if (!poke) {
        // An open hand is gentle around creatures: holding a seed out, or anywhere near one of
        // them, it doesn't shove the ground (or you'd bury what you are trying to befriend).
        bool gentle = handSeed[h] >= 0 || pinchSeed[h] >= 0 || seedGentle_[h] > 0;
        vec3 hs = worldToSim(hi.grip.p);
        for (const Critter& k : creatures.list) gentle |= length(k.p - hs) < 0.13f || (k.hand == h && k.state == Critter::OnHand);
        if (gentle) { prevHandValid_[h] = false; handPress[h] = 0; return; }
    }
    const float r = poke ? 0.008f : 0.030f;
    vec3 c = poke ? worldToSim(hi.aimValid ? hi.aim.p : hi.grip.p) : worldToSim(hi.grip.p + vec3(0, -0.012f, 0));
    handTip[h] = simToWorld(c);
    sim.carveBite = poke ? 1.6f : 0.35f;
    vec3 vel = prevHandValid_[h] ? (c - prevHandSim_[h]) / std::max(dt, 1e-3f) : vec3(0, 0, 0);
    prevHandSim_[h] = c;
    prevHandValid_[h] = true;
    if (c.x < -r || c.z < -r || c.x > sim.width() + r || c.z > sim.depth() + r) return;
    float sand = sim.sandAt(clampf(c.x, 0, sim.width()), clampf(c.z, 0, sim.depth()));
    handPress[h] = clampf((sand - (c.y - r)) / r, 0.f, 1.f);
    if (c.y - r > sand + 0.003f) return;
    if (!pointerGardenTools && layout == Layout::Garden && !lesson.active()) c.y = std::max(c.y,sand+r-handCutDepth(h,dt));
    CarveResult res = pressRoundSoil(c, r, {vel.x, vel.z});
    hearSand(res.displaced / std::max(dt, 1e-3f) / 8e-5f, c);
    if (res.displaced > 0 || res.resisted > 0) {
        float amp = clampf(res.displaced / std::max(dt, 1e-3f) / 1.0e-4f, 0.f, 1.f) * 0.5f;
        if (res.resisted > 0) amp = std::max(amp, 0.45f);
        out.amplitude[h] = std::max(out.amplitude[h], amp);
        out.seconds[h] = std::max(out.seconds[h], 0.04f);
    }
}


// ---------------------------------------------------------------------------------------------
// Bucket: a tower mould. Drag it through the sand (or pour sand into it) while it is upright,
// then turn it over onto the sand: the sand comes out as a crenellated tower.
// ---------------------------------------------------------------------------------------------
// A bare hand in the sand. Each bone is a capsule; where its underside is below the surface the
// sand is pushed out of the way, so a fingertip pokes a hole, spread fingers rake furrows and a
// flat palm pats things level. A small contact patch bites harder than a broad one (the same push
// on less area). An upturned hand scoops: it keeps some of what it digs, see handSpill().
void Game::handContact(int h, const HandInput& hi, Haptics& out, float dt) {
    const HandSkeleton& sk = hi.skel;
    const HandPose& hp = handPose[h];
    vec3 ps[kHandJoints], vel[kHandJoints];
    for (int k = 0; k < kHandJoints; ++k) {
        ps[k] = worldToSim(sk.p[k]);
        vel[k] = skelPrevOk_[h] ? (ps[k] - skelPrevS_[h][k]) / std::max(dt, 1e-3f) : vec3(0, 0, 0);
        skelPrevS_[h][k] = ps[k];
    }
    skelPrevOk_[h] = true;
    handPoke[h] = false;
    handTip[h] = sk.p[HJ_IndexTip];
    auto radius = [&](int j, bool palm) {
        float r = sk.r[j] > 0.003f && sk.r[j] < 0.04f ? sk.r[j] : 0.009f;
        return palm ? std::max(r, 0.011f) : r;
    };
    // The beach ball rolls away from fingertips and the palm.
    static const int kTouch[6] = {HJ_ThumbTip, HJ_IndexTip, HJ_MiddleTip, HJ_RingTip, HJ_LittleTip, HJ_Palm};
    for (int j : kTouch) pushProps(ps[j], vel[j], radius(j, j == HJ_Palm) + 0.004f);

    // Unless hands are set to dig, they leave the land as it is. The one exception is a finger
    // pointed on purpose (index out, the others curled), which still pokes a hole for a seed.
    const bool rawPoint = hp.curl[1] < 0.25f && hp.grasp > 0.5f;
    GestureLatch& pl = handLatch[h].point;
    const bool pointing = handTuning.steady ? pl.update(rawPoint, hp.curl[1] > 0.31f || hp.grasp < 0.44f, 0.f, 0.05f, dt) : pl.set(rawPoint);
    const bool fingerOnly = !handsDig;
    if (fingerOnly && !pointing) { handPress[h] = 0; }
    // An open hand is gentle around creatures: holding a seed out, or anywhere near one of them,
    // it doesn't shove the ground (or you'd bury what you are trying to befriend).
    bool gentle = handSeed[h] >= 0 || pinchSeed[h] >= 0 || seedGentle_[h] > 0;
    vec3 palmS = worldToSim(hp.palm);
    for (const Critter& k : creatures.list) gentle |= length(k.p - palmS) < 0.13f || (k.hand == h && k.state == Critter::OnHand);
    if (gentle) return;

    vec3 mn(INF, INF, INF), mx(-INF, -INF, -INF);
    for (int k = HJ_ThumbMeta; k < kHandJoints; ++k) {
        float r = radius(k, true);
        mn = {std::min(mn.x, ps[k].x - r), std::min(mn.y, ps[k].y - r), std::min(mn.z, ps[k].z - r)};
        mx = {std::max(mx.x, ps[k].x + r), std::max(mx.y, ps[k].y + r), std::max(mx.z, ps[k].z + r)};
    }
    if (mx.x < 0 || mx.z < 0 || mn.x > sim.width() || mn.z > sim.depth() || mn.y > 0.36f) return;
    const float dx = sim.dx;
    int i0 = std::max(int(std::floor(mn.x / dx)) - 10, -10), i1 = std::min(int(std::ceil(mx.x / dx)) + 10, sim.nx + 10);
    int j0 = std::max(int(std::floor(mn.z / dx)) - 10, -10), j1 = std::min(int(std::ceil(mx.z / dx)) + 10, sim.nz + 10);
    int cw = i1 - i0, ch = j1 - j0;
    if (cw <= 0 || ch <= 0 || cw * ch > 220 * 220) return;
    zb_.assign(size_t(cw) * ch, INF);
    roof_.assign(size_t(cw) * ch, INF);

    // With digging off, a flat hand held palm down still pats soil smooth: it presses level what stands proud under
    // it, and cannot push a hollow (the floor below).
    const bool pat = fingerOnly && !pointing && hp.palmOut.y < -0.6f && hp.grasp < 0.3f && hp.pinch < 0.5f;
    int contact = 0;
    vec3 csum(0, 0, 0);
    vec3 vsum(0, 0, 0);
    float vw = 0, wet = 0;
    vec3 wetV(0, 0, 0), wetP(0, 0, 0);
    for (const HandBone& b : kHandBoneList) {
        vec3 a = ps[b.a], c = ps[b.b];
        float ra = radius(b.a, b.palm), rb = radius(b.b, false);
        const bool digs = !fingerOnly || pat || (pointing && b.finger == 1 && !b.palm);
        float len = length(c - a);
        int n = std::min(12, std::max(2, int(std::ceil(len / (0.5f * std::min(ra, rb))))));
        int hits = 0;
        for (int s = 0; s <= n; ++s) {
            float t = float(s) / n;
            vec3 o = lerp(a, c, t);
            float r = lerpf(ra, rb, t);
            int ia = std::max(int(std::floor((o.x - r) / dx)), std::max(i0, 0)), ib = std::min(int(std::ceil((o.x + r) / dx)), std::min(i1, sim.nx) - 1);
            int ja = std::max(int(std::floor((o.z - r) / dx)), std::max(j0, 0)), jb = std::min(int(std::ceil((o.z + r) / dx)), std::min(j1, sim.nz) - 1);
            for (int j = ja; j <= jb; ++j)
                for (int i = ia; i <= ib; ++i) {
                    float x = (i + 0.5f) * dx - o.x, z = (j + 0.5f) * dx - o.z;
                    float d2 = x * x + z * z;
                    if (d2 >= r * r) continue;
                    float y = o.y - std::sqrt(r * r - d2);
                    int cell = sim.idx(i, j);
                    if (y < sim.h[cell] + sim.w[cell] && sim.w[cell] > 5e-4f && s == n) {
                        // In the water: remember where and how fast, to stir it.
                        wet += 1; wetV += (vel[b.a] + vel[b.b]) * 0.5f; wetP += o;
                    }
                    // The hand's shadow: where it is within a few millimetres of the ground, whether or not it digs there.
                    if (y < sim.h[cell] + 0.006f) {
                        float& rf = roof_[size_t(j - j0) * cw + (i - i0)];
                        if (y < rf) rf = y;
                    }
                    if (!digs || y > sim.h[cell] + 0.0005f) continue;   // not touching the sand here (or not allowed to move it)
                    float& zz = zb_[size_t(j - j0) * cw + (i - i0)];
                    if (zz == INF) ++contact;
                    if (y < zz) { zz = y; ++hits; }
                }
        }
        if (hits) { vsum += (vel[b.a] + vel[b.b]) * (0.5f * hits); vw += float(hits); csum += (a + c) * (0.5f * hits); }
    }
    // Sweeping a hand through water pushes it along.
    if (wet > 0) {
        vec3 v = wetV / wet, p = wetP / wet;
        float sp = std::sqrt(v.x * v.x + v.z * v.z);
        if (sp > 0.05f && sim.inside(p.x, p.z)) {
            sim.stir(p.x, p.z, 0.03f, v.x, v.z, dt);
            sound.water = std::max(sound.water, clampf(sp / 0.5f, 0.f, 1.f));
            sound.place(SoundEv::Water, simToWorld(p));
        }
    }
    if (!contact) return;
    if (!pointerGardenTools && layout == Layout::Garden && !lesson.active()) {
        const float depth = handCutDepth(h,dt);
        for (int j=0; j<ch; ++j) for (int i=0; i<cw; ++i) {
            const int x = i0+i, z = j0+j;
            if (x < 0 || z < 0 || x >= sim.nx || z >= sim.nz) continue;
            float& surface = zb_[size_t(j)*cw+i];
            surface = std::max(surface,sim.h[sim.idx(x,z)]-depth);
        }
    }
    if (pat) {
        // A pat only levels. As the hand comes down the level of the ground is taken (its height averaged over 4 cm
        // about each point), and the hand may press the ground down to that level and no lower: what stands proud is
        // pressed flat, and flat ground or a hollow is left as it is. Lift the hand and pat again and the level is
        // taken afresh, so a heap gets lower and wider with each pat, as it would.
        std::vector<float>& level = patLevel_[h];
        if (time - patLast_[h] > 0.25f || level.size() != sim.h.size()) groundLevel(level, 8);
        patLast_[h] = time;
        for (int j = std::max(j0, 0); j < std::min(j1, sim.nz); ++j)
            for (int i = std::max(i0, 0); i < std::min(i1, sim.nx); ++i) {
                float& zz = zb_[size_t(j - j0) * cw + (i - i0)];
                if (zz != INF) zz = std::max(zz, level[size_t(sim.idx(i, j))]);
            }
    }

    float area = contact * dx * dx;
    handPress[h] = clampf(area / 2.5e-3f, 0.f, 1.f);
    sim.carveBite = 0.35f + 1.25f * (1.f - smoothstep(1.5e-4f, 2.5e-3f, area));
    vec3 v = vw > 0 ? vsum / vw : vec3(0, 0, 0);
    // An upturned hand keeps part of what it digs.
    float collect = handsDig ? 0.8f * smoothstep(0.15f, 0.6f, hp.palmOut.y) : 0.f;
    float room = std::max(0.f, 6.0e-5f * (0.35f + 0.65f * hp.cup) - handLoad[h]);
    CarveResult res = sim.carve(zb_.data(), i0, j0, cw, ch, collect, room, {v.x, v.z}, roof_.data());
    hearSand(res.displaced / std::max(dt, 1e-3f) / 7e-5f, vw > 0 ? csum / vw : palmS);
    if (res.displaced > 0 && vw > 0) {
        float sp = length(v);
        if (sp > 0.12f) kickSand(csum / vw, v, res.displaced / dt / 3e-5f * std::min(1.f, sp / 0.5f));
    }
    if (res.collected > 0) {
        float tot = handLoad[h] + res.collected;
        handLoadMoist[h] = (handLoadMoist[h] * handLoad[h] + res.collectedMoist * res.collected) / tot;
        handLoadDirt[h] = (handLoadDirt[h] * handLoad[h] + res.collectedDirt * res.collected) / tot;
        handLoadSnow[h] = (handLoadSnow[h] * handLoad[h] + res.collectedSnow * res.collected) / tot;
        handLoad[h] = tot;
    }
    (void)out;
}

// Sand held in a cupped hand. How much the hand can hold depends on how it is held: palm up and
// fingers curved together holds a small handful, a flat palm less, a tilted or opened hand none.
// Whatever is over that runs off the lowest edge of the hand as falling grains.
void Game::handSpill(int h, float dt) {
    float cap = 0;
    const HandPose& hp = handPose[h];
    if (handBare[h] && !holding(h))
        cap = 6.0e-5f * (0.35f + 0.65f * hp.cup) * smoothstep(0.25f, 0.75f, hp.palmOut.y) * (1.f - smoothstep(0.6f, 0.9f, hp.grasp));
    if (handTuning.steady) {
        // A dip in how well the hand is cupped that lasts a few frames (a finger's tremble) spills
        // nothing: what it can hold only falls once it has stayed lower for 60 ms.
        HandLatches& hl = handLatch[h];
        if (cap >= hl.cap) { hl.cap = cap; hl.capT = 0; }
        else if ((hl.capT += dt) < 0.06f) cap = hl.cap;
        else hl.cap = cap;
    }
    if (handLoad[h] <= 1e-9f) { handLoad[h] = 0; return; }
    float over = handLoad[h] - cap;
    if (over <= 0) return;
    float amount = std::min(over, 2.5e-4f * dt);
    bool wet = handLoadMoist[h] > 0.25f || handLoadDirt[h] > 0.5f;
    float pvol = wet ? 5e-7f : 1.6e-7f;
    handPourAcc_[h] += amount / pvol;
    int n = std::min(int(handPourAcc_[h]), 80);
    handPourAcc_[h] -= n;
    handLoad[h] -= amount;
    sound.pour = std::max(sound.pour, clampf(amount / dt / 1.5e-4f, 0.f, 1.f));
    sound.place(SoundEv::Pour, handGrip[h].p);
    // The lowest edge of the hand, in sim space (a lost hand drops it where it last was).
    vec3 lip = worldToSim(handGrip[h].p);
    if (handBare[h]) {
        const HandSkeleton& sk = handSkel[h];
        vec3 cands[7] = {sk.p[HJ_IndexTip], sk.p[HJ_MiddleTip], sk.p[HJ_RingTip], sk.p[HJ_LittleTip], sk.p[HJ_Wrist],
                         hp.palm + hp.across * 0.04f, hp.palm - hp.across * 0.04f};
        vec3 low = cands[0];
        for (const vec3& c : cands) if (c.y < low.y) low = c;
        lip = worldToSim(lerp(hp.palm, low, 0.8f));
    }
    for (int k = 0; k < n; ++k) {
        Particle p;
        p.p = lip + vec3(rng_.range(-0.006f, 0.006f), rng_.range(0.f, 0.004f), rng_.range(-0.006f, 0.006f));
        p.v = vec3(rng_.range(-0.04f, 0.04f), rng_.range(-0.15f, -0.02f), rng_.range(-0.04f, 0.04f));
        p.vol = pvol;
        p.moist = handLoadMoist[h];
        p.dirt = handLoadDirt[h];
        p.snow = handLoadSnow[h];
        p.size = wet ? rng_.range(0.0045f, 0.0065f) : rng_.range(0.0025f, 0.0038f);
        p.life = 3.0f;
        p.kind = PKind::Sand;
        particles.spawn(p);
    }
}

void Game::catchSandInBucket() {
    using namespace ToolGeo;
    Tool& t = tools[2];
    if (t.appear < 0.5f || t.load >= kBucketCap) return;
    quat qs = worldToSimRot(t.pose.q);
    if (qs.rotate({0, 1, 0}).y < 0.5f) return;
    vec3 ps = worldToSim(t.pose.p);
    quat qi = qs.conj();
    for (Particle& p : particles.list) {
        if (p.kind != PKind::Sand || p.life <= 0) continue;
        vec3 l = qi.rotate(p.p - ps);
        if (l.x * l.x + l.z * l.z > kBucketTop * kBucketTop || l.y < kBucketRimY - kBucketH || l.y > kBucketRimY) continue;
        float add = std::min(p.vol, kBucketCap - t.load);
        float tot = std::max(t.load + add, 1e-12f);
        t.loadDirt = (t.loadDirt * t.load + p.dirt * add) / tot;
        t.loadSnow = (t.loadSnow * t.load + p.snow * add) / tot;
        t.loadMoist = (t.loadMoist * t.load + p.moist * add) / std::max(t.load + add, 1e-12f);
        t.load += add;
        p.life = 0;
    }
}

void Game::bucketUpdate(Tool& t, float dt, Haptics& out) {
    using namespace ToolGeo;
    t.stampCool = std::max(0.f, t.stampCool - dt);
    vec3 ps = worldToSim(t.pose.p);
    quat qs = worldToSimRot(t.pose.q);
    float up = qs.rotate({0, 1, 0}).y;
    vec3 rim = ps + qs.rotate({0, kBucketRimY, 0});
    vec3 vel = t.prevValid ? (ps - t.prevSim) / std::max(dt, 1e-4f) : vec3(0, 0, 0);
    t.prevSim = ps;
    t.prevValid = true;

    // Turned over with the rim on the sand: out comes a tower.
    if (up < -0.6f && t.stampCool <= 0 && sim.inside(rim.x, rim.z) && rim.y <= sim.sandAt(rim.x, rim.z) + 0.004f) {
        if (t.load > 0.2f * kBucketCap) {
            float used = sim.stampTower(rim.x, rim.z, kBucketRim, kBucketTop, kBucketH, t.load, std::max(t.loadMoist, 0.05f),
                                        t.loadDirt, t.loadSnow);
            LOGI("Bucket: tower of %.0f ml (moisture %.2f)", used * 1e6f, t.loadMoist);
            sound.hit(SoundEv::Thud, simToWorld(rim));
            // What the tower did not take (a few millilitres, when the mould was brim full) stays in the bucket.
            t.load = t.load - used > 0.02f * kBucketCap ? t.load - used : 0.f;
            t.stampCool = 0.8f;
            t.liftLock = true;
            if (t.heldBy >= 0) { out.amplitude[t.heldBy] = 0.9f; out.seconds[t.heldBy] = 0.09f; }
            for (int k = 0; k < 40; ++k) {
                float a = rng_.range(0, 6.28f);
                Particle p;
                p.p = {rim.x + std::cos(a) * kBucketRim, sim.sandAt(rim.x, rim.z) + 0.002f, rim.z + std::sin(a) * kBucketRim};
                p.v = {std::cos(a) * rng_.range(0.05f, 0.25f), rng_.range(0.1f, 0.35f), std::sin(a) * rng_.range(0.05f, 0.25f)};
                p.vol = 0; p.moist = t.loadMoist; p.size = rng_.range(0.0015f, 0.003f); p.life = 0.8f;
                p.kind = PKind::Deco;
                particles.spawn(p);
            }
            return;
        }
    }

    // Otherwise the bucket is a solid: rasterise its lower envelope (vertical lines against the
    // closed cylinder) and carve. Upright, what it cuts goes in.
    vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
    for (int k = 0; k < 8; ++k) {
        vec3 c = {(k & 1) ? kBucketRim : -kBucketRim, (k & 2) ? kBucketRimY : kBucketRimY - kBucketH, (k & 4) ? kBucketRim : -kBucketRim};
        vec3 w = ps + qs.rotate(c);
        mn = {std::min(mn.x, w.x), std::min(mn.y, w.y), std::min(mn.z, w.z)};
        mx = {std::max(mx.x, w.x), std::max(mx.y, w.y), std::max(mx.z, w.z)};
    }
    if (mx.x < 0 || mx.z < 0 || mn.x > sim.width() || mn.z > sim.depth()) return;
    float under = sim.sandAt(clampf(ps.x, 0, sim.width()), clampf(ps.z, 0, sim.depth()));
    if (t.liftLock) {
        if (mn.y > under + 0.004f || t.heldBy < 0) t.liftLock = false;
        else return;
    }
    if (mn.y > under + 0.03f) return;
    const float dx = sim.dx;
    int i0 = int(std::floor(mn.x / dx)) - 10, i1 = int(std::ceil(mx.x / dx)) + 10;
    int j0 = int(std::floor(mn.z / dx)) - 10, j1 = int(std::ceil(mx.z / dx)) + 10;
    int cw = i1 - i0, ch = j1 - j0;
    if (cw <= 0 || ch <= 0 || cw * ch > 160 * 160) return;
    zb_.assign(size_t(cw) * ch, INF);
    quat qi = qs.conj();
    vec3 d = qi.rotate({0, 1, 0});
    const float R = 0.5f * (kBucketRim + kBucketTop), y0 = kBucketRimY - kBucketH, y1 = kBucketRimY;
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            vec3 o = qi.rotate(vec3((i0 + ii + 0.5f) * dx, 0, (j0 + jj + 0.5f) * dx) - ps);
            // Interval of t (= sim y) inside the side wall...
            float lo = -INF, hi = INF;
            float a = d.x * d.x + d.z * d.z, b = 2 * (o.x * d.x + o.z * d.z), c = o.x * o.x + o.z * o.z - R * R;
            if (a > 1e-8f) {
                float disc = b * b - 4 * a * c;
                if (disc < 0) continue;
                float sq = std::sqrt(disc);
                lo = (-b - sq) / (2 * a); hi = (-b + sq) / (2 * a);
            } else if (c > 0) continue;
            // ...and between the two ends.
            if (std::fabs(d.y) > 1e-6f) {
                float ta = (y0 - o.y) / d.y, tb = (y1 - o.y) / d.y;
                lo = std::max(lo, std::min(ta, tb)); hi = std::min(hi, std::max(ta, tb));
            } else if (o.y < y0 || o.y > y1) continue;
            if (lo <= hi) zb_[size_t(jj) * cw + ii] = lo;
        }
    float collect = smoothstep(0.2f, 0.6f, up);
    sim.carveBite = 0.8f;
    CarveResult r = sim.carve(zb_.data(), i0, j0, cw, ch, collect, kBucketCap - t.load, {vel.x, vel.z});
    t.blocked = std::max(t.blocked, r.blocked);
    hearSand(r.displaced / dt / 9e-5f, ps);
    if (r.collected > 0) {
        float tot = t.load + r.collected;
        t.loadMoist = (t.loadMoist * t.load + r.collectedMoist * r.collected) / tot;
        t.loadDirt = (t.loadDirt * t.load + r.collectedDirt * r.collected) / tot;
        t.loadSnow = (t.loadSnow * t.load + r.collectedSnow * r.collected) / tot;
        t.load = tot;
    }
    // Firm ground pushes back: a hard buzz while the tool is being held off.
    if (r.resisted > 0 && t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], 0.35f + 0.55f * clampf(r.resisted / dt / 6e-5f, 0.f, 1.f));
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
    if (r.displaced > 0 && t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], clampf(r.displaced / dt / 1.2e-4f, 0.f, 1.f) * 0.6f);
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
}

// Rake: seven tines cut parallel grooves and heap the sand between them.
void Game::bedToolContact(Tool& t, vec3 point, bool touching, float dt) {
    if (touching) {
        if (t.bedTouchAge <= 0) t.bedTouchStart = {point.x,point.z};
        t.bedTouchAge += dt;
        if (std::hypot(point.x-t.bedTouchStart.x,point.z-t.bedTouchStart.y) > .007f) t.bedTouchAge = 1.f;
    } else {
        if (t.bedTouchAge > 0 && t.bedTouchAge < .24f) pokeSeedHole(t.bedTouchStart.x,t.bedTouchStart.y);
        t.bedTouchAge = 0;
    }
}

void Game::rakeUpdate(Tool& t, float dt, Haptics& out) {
    using namespace ToolGeo;
    vec3 head = worldToSim(t.pose.transform({0, kRakeTineY, kRakeHeadZ}));
    vec3 vel = t.prevValid ? (head - t.prevSim) / std::max(dt, 1e-4f) : vec3(0, 0, 0);
    t.prevSim = head;
    t.prevValid = true;
    vec3 tips[kRakeTines];
    for (int k = 0; k < kRakeTines; ++k)
        tips[k] = worldToSim(t.pose.transform({(k - (kRakeTines - 1) * 0.5f) * kRakeTineDx, kRakeTineY, kRakeHeadZ - 0.003f}));
    vec2 across;
    float sp = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    if (sp > 0.01f) across = {-vel.z / sp, vel.x / sp};
    else {
        vec3 ax = worldToSimRot(t.pose.q).rotate({1, 0, 0});
        float l = std::sqrt(ax.x * ax.x + ax.z * ax.z) + 1e-6f;
        across = {ax.x / l, ax.z / l};
    }
    // The rake combs by rule (toolrules.h): under its head the ground is evened out and a line is
    // left for each tine. The head lies along the line of the tines; everything it passed over
    // since last frame is combed.
    vec2 axis = {tips[kRakeTines - 1].x - tips[0].x, tips[kRakeTines - 1].z - tips[0].z};
    float al = std::sqrt(axis.x * axis.x + axis.y * axis.y);
    axis = al > 1e-5f ? vec2{axis.x / al, axis.y / al} : across;
    // First it levels and gathers. The level is the lie of the land under the tines; what stands proud of that is
    // drawn along with the head and dropped into the hollows it passes, so a ridge or a heap is pulled out flat.
    float lvl = 0;
    int nl = 0;
    for (int k = 0; k < kRakeTines; ++k)
        if (sim.inside(tips[k].x, tips[k].z)) { lvl += sim.sandAt(tips[k].x, tips[k].z); ++nl; }
    const bool down = nl >= 4 && head.y < lvl / std::max(nl, 1) + 0.004f;
    vec3 ga = tips[0], gb = tips[kRakeTines - 1];
    if (layout == Layout::Garden && !lesson.active()) bedToolContact(t,head,down,dt);
    if (down) ga.y = gb.y = lvl / nl + 0.0012f;
    if (!t.gradeOk) { t.edgeA = head; t.edgeB = ga; t.edgeC = gb; t.gradeOk = true; }
    float gone = length(head - t.edgeA);
    int steps = std::min(8, std::max(1, int(std::ceil(gone / 0.005f))));
    float moved = 0;
    if (down) {
        for (int s = 1; s <= steps; ++s) {
            float f = float(s) / steps;
            SandSim::WorkResult r = sim.grade(lerp(t.edgeB, ga, f), lerp(t.edgeC, gb, f), sim.dx * 1.2f, kRakeGradeRules, dt / steps, t.carry, 0.012f);
            moved += r.cut + r.filled;
        }
        // On the overgrown start the tines break the dry crust where they pass: loosened soil (the Mudpup's want).
        if (overgrown)
            for (int q = 0; q <= 8; ++q) {
                const vec3 at = lerp(ga, gb, float(q) / 8.f);
                const int ci = int(at.x / sim.dx), cj = int(at.z / sim.dx);
                for (int j = cj - 2; j <= cj + 2; ++j)
                    for (int i = ci - 2; i <= ci + 2; ++i)
                        if (i >= 0 && j >= 0 && i < sim.nx && j < sim.nz) { float& m = sim.m[sim.idx(i, j)]; m = std::max(m, 0.13f); }
            }
        // It holds a little against its tines; the rest rolls on ahead of it.
        const float kRakeCarry = 1.2e-5f;
        if (t.carry.vol > kRakeCarry) {
            vec3 ahead = sp > 0.02f ? vec3(vel.x / sp, 0, vel.z / sp) : vec3(0, 0, 0);
            vec3 at = lerp(ga, gb, rng_.range(0.1f, 0.9f)) + ahead * 0.012f;
            if (sim.inside(at.x, at.z)) {
                sim.deposit(at.x, at.z, t.carry.vol - kRakeCarry, t.carry.moist, t.carry.dirt, t.carry.snow);
                t.carry.vol = kRakeCarry;
            }
        }
    } else if (t.carry.vol > 0 && sim.inside(head.x, head.z)) {
        sim.deposit(head.x, head.z, t.carry.vol, t.carry.moist, t.carry.dirt, t.carry.snow);   // lifted: what it held drops
        t.carry.vol = 0;
    }
    t.edgeB = ga; t.edgeC = gb;
    for (int s = 1; s <= steps; ++s) {
        SandSim::WorkResult r = sim.comb(lerp(t.edgeA, head, float(s) / steps), axis, 0.5f * al + 0.004f, 0.0065f, -kRakeTineY - 0.004f,
                                         kRakeTineDx, layout == Layout::Garden ? kGardenGrooves.data() : kRakeRules, dt / steps);
        moved += r.cut;
        if (s == steps) t.blocked = std::max(t.blocked, r.blocked);
    }
    t.edgeA = head;
    // Tall grass under the head is thinned to lawn.
    if (sim.inside(head.x, head.z) && sim.grassAt(head.x, head.z) > 0.55f) sim.trimGrass(head.x, head.z, 0.5f * al, head.y);
    hearSand(moved / dt / 1.6e-5f * 0.8f, head);
    if (moved > 0 && sp > 0.08f) kickSand(head, vel, moved / dt / 8e-6f * std::min(1.f, sp / 0.4f));
    if (moved > 0 && t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], clampf(moved / dt / 2e-5f, 0.f, 1.f) * 0.4f);
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.04f);
    }
}


// Seed pouch: trigger drops a seed from the mouth (grass seed sprinkles), A / X picks the next kind.
CarveResult Game::carvePoints(const vec3* pts, int n, int half, vec2 push) {
    const float dx = sim.dx;
    vec3 mn(INF, INF, INF), mx(-INF, -INF, -INF);
    for (int k = 0; k < n; ++k) {
        mn = {std::min(mn.x, pts[k].x), std::min(mn.y, pts[k].y), std::min(mn.z, pts[k].z)};
        mx = {std::max(mx.x, pts[k].x), std::max(mx.y, pts[k].y), std::max(mx.z, pts[k].z)};
    }
    if (mx.x < 0 || mx.z < 0 || mn.x > sim.width() || mn.z > sim.depth() || mn.y > 0.36f) return {};
    int i0 = std::max(int(std::floor(mn.x / dx)) - 10 - half, -10), i1 = std::min(int(std::ceil(mx.x / dx)) + 10 + half, sim.nx + 10);
    int j0 = std::max(int(std::floor(mn.z / dx)) - 10 - half, -10), j1 = std::min(int(std::ceil(mx.z / dx)) + 10 + half, sim.nz + 10);
    int cw = i1 - i0, ch = j1 - j0;
    if (cw <= 0 || ch <= 0 || cw * ch > 200 * 200) return {};
    zb_.assign(size_t(cw) * ch, INF);
    for (int k = 0; k < n; ++k) {
        int ci = int(std::floor(pts[k].x / dx)), cj = int(std::floor(pts[k].z / dx));
        for (int dj = -half; dj <= half; ++dj)
            for (int di = -half; di <= half; ++di) {
                int i = ci + di - i0, j = cj + dj - j0;
                if (i < 0 || j < 0 || i >= cw || j >= ch) continue;
                float& z = zb_[size_t(j) * cw + i];
                if (pts[k].y < z) z = pts[k].y;
            }
    }
    return sim.carve(zb_.data(), i0, j0, cw, ch, 0, 0, push);
}

// The hoe tills. Chop it in and draw it toward you: it opens a furrow with a ridge either side, strips the turf and
// leaves the soil loose, which is where a seed takes best. The rake is what makes a bed flat again.
void Game::hoeUpdate(Tool& t, float dt, Haptics& out) {
    using namespace ToolGeo;
    vec3 mid = worldToSim(t.pose.transform({0, kHoeBladeY, kHoeBladeZ}));
    vec3 vel = t.prevValid ? (mid - t.prevSim) / std::max(dt, 1e-4f) : vec3(0, 0, 0);
    t.prevSim = mid;
    t.prevValid = true;
    vec3 a = worldToSim(t.pose.transform({-kHoeBladeHalf, kHoeBladeY, kHoeBladeZ}));
    vec3 b = worldToSim(t.pose.transform({kHoeBladeHalf, kHoeBladeY, kHoeBladeZ}));
    // Is the edge at the ground? (Near enough to cut it, or to fill a hollow under it.)
    float surf = sim.inside(mid.x, mid.z) ? sim.sandAt(mid.x, mid.z) : -1.f;
    bool atGround = surf >= 0 && mid.y < surf + 0.012f;
    if (layout == Layout::Garden && !lesson.active()) bedToolContact(t,mid,atGround,dt);
    t.offGround = atGround ? 0.f : t.offGround + dt;
    if (!atGround) {
        t.gradeOk = false;
        // Lifted clear: what it was carrying falls off the blade.
        if (t.carry.vol > 0 && t.offGround > 0.15f) {
            float amount = std::min(t.carry.vol, 2.0e-4f * dt);
            const float pvol = 4.0e-7f;
            t.pourAccum += amount / pvol;
            int n = std::min(int(t.pourAccum), 14);
            t.pourAccum -= n;
            t.carry.vol -= amount;
            for (int k = 0; k < n; ++k) {
                Particle p;
                p.p = lerp(a, b, rng_.range(0.f, 1.f)) + vec3(0, 0.002f, 0);
                p.v = {rng_.range(-0.05f, 0.05f), rng_.range(-0.1f, 0.f), rng_.range(-0.05f, 0.05f)};
                p.vol = pvol; p.moist = t.carry.moist; p.dirt = t.carry.dirt; p.snow = t.carry.snow;
                p.size = rng_.range(0.003f, 0.0045f);
                p.life = 3.f;
                p.kind = PKind::Sand;
                particles.spawn(p);
            }
        }
        return;
    }
    // Everything the edge swept over since last frame is tilled, not just where it is now. How deep the furrow goes
    // is how far the hand pushes the blade in (the ground sets the limit, and firm ground gives slowly).
    if (!t.gradeOk) { t.gradeOk = true; t.edgeA = a; t.edgeB = b; }
    float moved = std::max(length(a - t.edgeA), length(b - t.edgeB));
    int steps = std::min(8, std::max(1, int(std::ceil(moved / (sim.dx * 0.9f)))));
    SandSim::WorkResult tot;
    for (int s = 1; s <= steps; ++s) {
        float f = float(s) / steps;
        vec3 left = lerp(t.edgeA,a,f), right = lerp(t.edgeB,b,f);
        const bool flatten = layout == Layout::Garden && !lesson.active();
        if (flatten) left.y = right.y = -sim.dx;
        SandSim::WorkResult r = sim.till(left,right,flatten ? .020f : sim.dx*1.6f,
                                         flatten ? kFlatBlade.data() : kHoeRules,dt/steps);
        tot.cut += r.cut;
        tot.blocked = s == steps ? r.blocked : tot.blocked;
    }
    t.edgeA = a; t.edgeB = b;
    t.blocked = std::max(t.blocked, tot.blocked);
    hearSand((tot.cut + tot.filled) / dt / 6e-5f + (tot.blocked > 0.002f ? 0.3f : 0.f), mid);
    float sp = length(vel);
    if (tot.cut > 0 && sp > 0.10f) kickSand(mid, vel, tot.cut / dt / 2.5e-5f * std::min(1.f, sp / 0.5f));
    if ((tot.cut > 0 || tot.blocked > 0.002f) && t.heldBy >= 0) {
        out.amplitude[t.heldBy] = std::max(out.amplitude[t.heldBy], tot.blocked > 0.002f ? 0.6f : clampf(tot.cut / dt / 8e-5f, 0.f, 1.f) * 0.6f);
        out.seconds[t.heldBy] = std::max(out.seconds[t.heldBy], 0.05f);
    }
}

// Shears: tall grass under the blades is cut down to lawn, with a snip and a few clippings.
void Game::shearsUpdate(Tool& t, float dt, float opening) {
    t.snipCool = std::max(0.f, t.snipCool - dt);
    int cut = 0;
    vec3 at;
    for (float z : {-0.045f, -0.075f, -0.105f}) {
        vec3 p = worldToSim(t.pose.transform({0, 0, z}));
        int c = sim.inside(p.x, p.z) ? sim.trimGrass(p.x, p.z, 0.024f * opening, p.y) : 0;
        if (c) at = p;
        cut += c;
    }
    if (cut == 0) return;
    if (t.snipCool <= 0) { sound.hit(SoundEv::Click, t.pose.p); t.snipCool = 0.13f; }
    for (int k = 0; k < std::min(cut / 6 + 1, 5); ++k) {
        Particle p;
        p.p = {at.x + rng_.range(-0.015f, 0.015f), sim.sandAt(at.x, at.z) + 0.012f, at.z + rng_.range(-0.015f, 0.015f)};
        p.v = {rng_.range(-0.15f, 0.15f), rng_.range(0.15f, 0.45f), rng_.range(-0.15f, 0.15f)};
        p.vol = 0; p.moist = 0;
        p.size = rng_.range(0.0015f, 0.0026f);
        p.life = rng_.range(0.5f, 0.9f);
        p.kind = PKind::Deco;
        p.rgba = 0xff000000u | (uint32_t(70) << 16) | (uint32_t(150 + rng_.range(0, 40)) << 8) | uint32_t(60);   // green clippings
        particles.spawn(p);
    }
}

// The sack never runs out: tip it (or pull the trigger) and it pours sand, snow or soil.
void Game::sackUpdate(Tool& t, const HandInput& hi, float dt) {
    float upY = t.pose.q.rotate({0, 1, 0}).y;
    float open = std::max(hi.bare ? 0.f : (hi.use > 0.6f ? 1.f : 0.f), smoothstep(-0.15f, -0.75f, upY));
    pourMaterial(t, t.species, worldToSim(t.pose.transform({0, .085f, 0})),
                 worldToSimRot(t.pose.q).rotate({0, 1, 0}), open, dt);
}

void Game::pourMaterial(Tool& t, int material, vec3 mouth, vec3 dir, float open, float dt) {
    if (open <= 0) { t.pourAccum = 0; return; }
    if (material >= 0 && material < 8) { surfacePour_[material] += dt * std::min(1.f, open * 1.5f); surfacePourAt_[material] = simToWorld(mouth); }
    const float pvol = 4.0e-7f;
    t.pourAccum += 7.0e-5f * open * dt / pvol;
    int n = std::min(int(t.pourAccum), 14);
    t.pourAccum -= n;
    for (int k = 0; k < n; ++k) {
        Particle p;
        p.p = mouth + vec3(rng_.range(-0.008f, 0.008f), rng_.range(-0.004f, 0.004f), rng_.range(-0.008f, 0.008f));
        p.v = dir * rng_.range(0.05f, 0.25f) + vec3(rng_.range(-0.04f, 0.04f), 0, rng_.range(-0.04f, 0.04f));
        p.vol = pvol;
        p.moist = material == 2 ? 0.30f : 0.04f;
        p.dirt = material == 2 ? 1.f : 0.f;
        p.snow = material == 1 ? 1.f : 0.f;
        p.size = rng_.range(0.0030f, 0.0046f);
        p.life = 3.f;
        p.kind = PKind::Sand;
        if (material == int(GroundMaterial::Grass) || material == int(GroundMaterial::TallGrass)) {
            p.kind = PKind::Turf;
            p.vol = 0;
            p.tag = material == int(GroundMaterial::TallGrass);
            p.rgba = p.tag ? 0xff34834a : 0xff56ad80;
            p.size *= .65f;
        }
        particles.spawn(p);
    }
    sound.pour = std::max(sound.pour, 0.5f * open);
    sound.place(SoundEv::Pour, t.pose.p);
}

void Game::stepTag(Tool& t, int dir, const int* choice, int n) {
    if (n <= 1) return;
    int at = 0;
    for (int q = 0; q < n; ++q) if (choice[q] == t.species) at = q;
    const int next = choice[((at + dir) % n + n) % n];
    t.species = next;
    if (t.kind == Tool::Seeds) {
        seedsTried |= 1u << unsigned(next);
        seedTagKind = next;
        LOGI("Seeds: changed to %s", tr(seedInfo(next).name));
    }
    sound.hit(SoundEv::Click, t.pose.p);
}

// The tag beside a held pouch or ground bag: what it holds, arrows both ways, and the steps of using it.
void Game::updatePicker(const FrameInput& in) {
    picker.clear();
    pickerTool = -1;
    seedTagOn = false;
    tagTool = -1;
    tagTips = false;
    tagStep = 0;
    for (int k : {4, 7})
        if (tools[k].heldBy >= 0) { pickerTool = k; break; }
    if (pickerTool < 0) { sackPourFor_ = 0; tagPlantedAt_ = -1; return; }
    Tool& t = tools[pickerTool];
    // Only what the level has opened (docs/LEVELS.md): seeds by kind; the sack's sand at 24, snow at 34, soil always.
    int choice[kSeedKinds + 8], n = 0;
    if (t.kind == Tool::Seeds) {
        for (int k = layout == Layout::Garden && !lesson.active() ? 1 : 0; k < (layout == Layout::Garden ? kSeedKinds : kPhysicalSeedKinds); ++k) if (opened(Unlock::Seed, k)) choice[n++] = k;
    } else {
        choice[n++] = 2;
        choice[n++] = 0;
        if (layout == Layout::Garden || opened(Unlock::Feature, int(Feature::PlacesIsland))) choice[n++] = 1;
        if (layout == Layout::Garden) {
            choice[n++] = int(GroundMaterial::Grass);
            choice[n++] = int(GroundMaterial::TallGrass);
        }
    }
    if (n == 0) return;
    bool ok = false;
    for (int q = 0; q < n; ++q) ok = ok || choice[q] == t.species;
    if (!ok) t.species = choice[0];
    const int hand = t.heldBy;
    // A controller: A / X steps on, the holding hand's stick steps either way.
    if (in.hands[hand].primary && !prevPrimary_[hand]) stepTag(t, 1, choice, n);
    const float sx = in.hands[hand].stick.x;
    if (tagStickArmed_ && std::fabs(sx) > 0.65f) { stepTag(t, sx > 0 ? 1 : -1, choice, n); tagStickArmed_ = false; }
    if (std::fabs(sx) < 0.30f) tagStickArmed_ = true;
    // The tag stands beside the tool, toward the other hand, square to the player and leaned back a little.
    vec3 toHead = in.head.p - t.pose.p;
    toHead.y = 0;
    toHead = length(toHead) > 0.01f ? normalize(toHead) : vec3(0, 0, 1);
    const vec3 right = cross(vec3(0, 1, 0), toHead);
    const float toward = t.heldBy == 0 ? 1.f : -1.f;
    const vec3 at = t.pose.p + vec3(0, 0.075f, 0) + right * (toward * 0.115f);
    seedTagPose = {at, quat::axisAngle({0, 1, 0}, std::atan2(toHead.x, toHead.z)) * quat::axisAngle({1, 0, 0}, -0.25f)};
    seedTagOn = true;
    tagTool = t.kind;
    tagCount = n;
    tagIndex = 0;
    for (int q = 0; q < n; ++q) if (choice[q] == t.species) tagIndex = q;
    if (t.kind == Tool::Seeds) {
        seedsTried |= 1u << unsigned(t.species);
        seedTagKind = t.species;
        seedNewWaiting = false;
        for (int q = 0; q < n; ++q) seedNewWaiting = seedNewWaiting || !(seedsTried & (1u << unsigned(choice[q])));
    }
    // The arrows: big, at the tag's ends, poked by the other hand's fingertip (or a controller's tip).
    for (int k = 0; k < 2; ++k) {
        tagArrowFlash[k] = std::max(0.f, tagArrowFlash[k] - in.dt * 3.f);
        const vec2 c = tagArrowAt(k);
        if (n > 1 && pokeButton(in, seedTagPose * Pose{vec3(c.x, c.y, 0.002f), quat()}, vec2{kTagArrowR + 0.004f, kTagArrowR + 0.006f},
                                tagArrowPress[k], tagArrowHover[k], in.dt) && tagArrowFlash[k] <= 0) {
            tagArrowFlash[k] = 1;
            stepTag(t, k ? 1 : -1, choice, n);
        }
    }
    // The steps, until the tool has been used well twice: for the pouch, a seed taken (pinched from its mouth, or tipped
    // out) and then set down on ground it likes; for the bag, tipped over the bed to pour, then set upright to stop.
    const int other = 1 - hand;
    if (t.kind == Tool::Seeds) {
        const bool carrying = pinchSeed[other] >= 0 || pinchSeed[hand] >= 0;
        tagStep = carrying ? 3 : 2;
        int planted = 0;
        for (const PlantedSeed& sd : world.seeds) planted += sd.inHole || sd.buried ? 1 : 0;
        if (tagPlantedAt_ >= 0 && planted > tagPlantedAt_ && pouchTips < 2) { ++pouchTips; saveKit(); LOGI("Seeds: planted with the tips up (%d)", pouchTips); }
        tagPlantedAt_ = planted;
        tagTips = pouchTips < 2 && !lesson.active();
    } else {
        const bool pouring = t.pourAccum > 0.f || sound.pour > 0.05f;
        if (pouring) sackPourFor_ += in.dt;
        else {
            if (sackPourFor_ > 1.f && sackTips < 2) { ++sackTips; saveKit(); LOGI("Sack: poured with the tips up (%d)", sackTips); }
            sackPourFor_ = 0;
        }
        tagStep = pouring ? 3 : 2;
        tagTips = sackTips < 2 && !lesson.active();
    }
}

void Game::openShop(bool open) {
    if (open == shopOpen) return;
    shopOpen = open;
    shopIdle = 0;
    shopPick = -1;
    shopNote.clear();
    if (open) {
        propShelfOn = true;
        propTrayT = std::max(propTrayT, 30.f);
        basketPage = Page::Props;
        openSettings(false);
        openPlaces(false);
        fanOpen = false;
        fanCool = 0.8f;
    } else {
        propShelfOn = false;
        propTrayT = 0;
    }
    LOGI("Shop: %s (%d points)", open ? "opened" : "closed", lanternPoints);
}

bool Game::buyProp(Prop::Kind kind, std::string* why) {
    const bool supply = kind == Prop::Cucumber && opened(Unlock::Prop, kind);
    if (!supply && !stocksProp(kind)) { if (why) *why = tr("shop.notyet"); return false; }
    const int cost = supply ? 0 : propPrice(kind);
    if (cost > lanternPoints) { if (why) *why = trf("shop.short", {std::to_string(cost - lanternPoints)}); return false; }
    if (world.props.size() >= 499) { if (why) *why = tr("walk.shopfull"); return false; }
    // A free patch a hand's reach in from the player's edge: dry, clear of props, plants and Nuvlets, nearest the middle.
    const vec3 want = worldToSim(dock().transform({0.f, 0.f, -0.07f}));
    vec3 best{};
    float bestD = 1e9f;
    const float margin = 0.030f;
    for (float z = margin; z < sim.depth() - margin; z += 0.010f)
        for (float x = margin; x < sim.width() - margin; x += 0.010f) {
            const float d = std::hypot(x - want.x, z - want.z);
            if (d >= bestD || sim.waterAt(x, z) > 0.002f || world.plantOccupies(x, z)) continue;
            bool clear = true;
            for (const Prop& p : world.props) if (std::hypot(p.p.x - x, p.p.z - z) < std::max(0.045f, p.radius + 0.025f)) { clear = false; break; }
            for (size_t i = 0; clear && i < visitors.list.size(); ++i)
                if (!visitors.list[i].gone && std::hypot(visitors.list[i].p.x - x, visitors.list[i].p.z - z) < 0.040f) clear = false;
            for (const PlantedSeed& sd : world.seeds) if (clear && std::hypot(sd.x - x, sd.z - z) < 0.025f) clear = false;
            if (!clear) continue;
            bestD = d;
            best = {x, sim.sandAt(x, z), z};
        }
    if (bestD > 1e8f) { if (why) *why = tr("walk.shopfull"); return false; }
    if (!purchaseProp(kind, best)) { if (why) *why = tr("walk.shopretry"); return false; }
    shopBought = int(world.props.size()) - 1;
    shopBoughtT = 3.f;
    LOGI("Shop: bought %s for %d (%d left)", unlockName({Unlock::Prop, int(kind)}).c_str(), cost, lanternPoints);
    return true;
}

void Game::updatePropTray(const FrameInput& in, float dt) {
    propTray.clear();
    propTrayT = std::max(0.f, propTrayT - dt);
    shopNoteT = std::max(0.f, shopNoteT - dt);
    shopBoughtT = std::max(0.f, shopBoughtT - dt);
    shopBuyFlash = std::max(0.f, shopBuyFlash - dt * 3.f);
    if (shopBoughtT <= 0) shopBought = -1;
    const bool canShop = layout == Layout::Garden && !trayLimited && !lesson.active() && phase == Phase::Playing;
    if (shopOpen && !canShop) openShop(false);
    if (shopOpen) {
        // ---- The shop ----
        propTrayT = std::max(propTrayT, 1.f);
        propShelfOn = true;
        static const Prop::Kind order[] = {Prop::Stone, Prop::Fence, Prop::Torch, Prop::Umbrella, Prop::LeafPile, Prop::Ball, Prop::Trinket,
                                           Prop::Perch, Prop::SteppingStones, Prop::NestBox, Prop::PondStones, Prop::Hut, Prop::Coop,
                                           Prop::Trough, Prop::Ledge, Prop::Keepsake, Prop::HollowLog, Prop::Nest, Prop::Den, Prop::Bridge,
                                           Prop::Spring, Prop::DishStone, Prop::Gate, Prop::Shrine, Prop::ScarredTree, Prop::Boat, Prop::Buoy,
                                           Prop::Cucumber};
        Prop::Kind kinds[Prop::KindCount];
        int n = 0;
        for (Prop::Kind k : order) {
            const bool supply = k == Prop::Cucumber && opened(Unlock::Prop, k);
            if ((stocksProp(k) || supply) && n < Prop::KindCount) kinds[n++] = k;
        }
        shopKinds = n;
        propPages = std::max(1, (n + kShopPer - 1) / kShopPer);
        propPage = ((propPage % propPages) + propPages) % propPages;
        const int first = propPage * kShopPer, m = std::max(0, std::min(kShopPer, n - first));
        // Out past the basket, on the table at the player's side: some 45 cm from a seated player's eyes (a seated table
        // is only a forearm away, and a board in front would stand in their face and hide the garden), within an arm's
        // reach, turned toward them and leaned back to face their eyes.
        const float out = basketLeft ? -1.f : 1.f;   // away from the middle, on the basket's side
        // (2026-11-28) Over the basket, now beside the plot: a little in from it and above, turned in toward the player.
        const vec3 bl = basketLocal().p, local{bl.x - out * 0.080f, 0.190f, bl.z - 0.010f};
        propShelfPose = {dock().transform(local), dock().q * faceHeadLocal(local) * quat::axisAngle({1, 0, 0}, -0.40f)};   // square to the eyes
        const vec3 fwd = propShelfPose.q.rotate({0, 0, 1});
        for (int k = 0; k < m; ++k) {
            const vec2 c = shopTileAt(k);
            TrayProp tp{kinds[first + k], shopWorld({c.x, c.y - 0.034f}).p + fwd * 0.022f, 0.35f * std::sin(time * 0.8f + float(k))};
            for (int h = 0; h < 2; ++h) {
                if (!in.hands[h].valid || holding(h)) continue;
                const vec3 hp = handBare[h] ? handPinchPt_[h] : in.hands[h].grip.p;
                if (length(hp - tp.p) < kTrayReach) tp.hover = 1;
            }
            propTray.push_back(tp);
        }
        // Touch a tile to choose what is on it; the arrows page both ways; BUY buys the chosen one; x closes.
        for (int k = 0; k < kShopPer; ++k) {
            if (k >= m) { shopTilePress[k] = Press{}; shopTileHover[k] = 0; continue; }
            const vec2 c = shopTileAt(k);
            if (pokeButton(in, shopWorld(c), {kShopTile.x * 0.5f, kShopTile.y * 0.5f}, shopTilePress[k], shopTileHover[k], dt)) {
                shopPick = propTray[size_t(k)].kind;
                shopNote.clear();
                sound.hit(SoundEv::Click, shopWorld(c).p);
            }
        }
        for (int a = 0; a < 2; ++a)
            if (propPages > 1 && pokeButton(in, shopWorld(shopArrowAt(a)), {0.017f, 0.017f}, shopArrowPress[a], shopArrowHover[a], dt)) {
                propPage += a ? 1 : -1;
                sound.hit(SoundEv::Click, shopWorld(shopArrowAt(a)).p);
            }
        if (pokeButton(in, shopWorld(shopCloseAt()), {0.014f, 0.014f}, shopClosePress, shopCloseHover, dt)) {
            sound.hit(SoundEv::Click, shopWorld(shopCloseAt()).p);
            openShop(false);
            return;
        }
        if (shopPick >= 0 && pokeButton(in, shopWorld(shopBuyAt()), {kShopBuy.x * 0.5f, kShopBuy.y * 0.5f}, shopBuyPress, shopBuyHover, dt)) {
            std::string why;
            shopBuyFlash = 1;
            if (buyProp(Prop::Kind(shopPick), &why)) {
                shopNote = trf("shop.bought", {unlockName({Unlock::Prop, shopPick})});
                sound.hit(SoundEv::Chime, shopWorld(shopBuyAt()).p);
            } else {
                shopNote = why;
                sound.hit(SoundEv::Thud, shopWorld(shopBuyAt()).p);
            }
            shopNoteT = 6.f;
        }
        // It stays while a hand is near it, and folds away after 45 quiet seconds.
        bool near = false;
        for (int h = 0; h < 2; ++h)
            if (in.hands[h].valid && length(in.hands[h].grip.p - propShelfPose.p) < 0.30f) near = true;
        shopIdle = near ? 0.f : shopIdle + dt;
        if (shopIdle > 45.f) openShop(false);
        return;
    }
    if (propTrayT <= 0) { propShelfOn = false; return; }
    static const Prop::Kind kinds[] = {Prop::Hut, Prop::Fence, Prop::Torch, Prop::Umbrella, Prop::Ball, Prop::Boat, Prop::Buoy,
                                       Prop::Stone, Prop::PondStones, Prop::LeafPile, Prop::NestBox, Prop::Perch, Prop::Trinket,
                                       Prop::Coop, Prop::Trough, Prop::Ledge, Prop::Keepsake,
                                       Prop::HollowLog, Prop::Nest, Prop::Den,
                                       Prop::Bridge, Prop::SteppingStones, Prop::Spring, Prop::DishStone, Prop::Cucumber, Prop::Gate,
                                       Prop::Shrine, Prop::ScarredTree};
    int n = int(sizeof(kinds) / sizeof(kinds[0]));
    if (!trayLimited && !propShelfOn) { propTrayT = 0; return; }
    Prop::Kind openKinds[Prop::KindCount];
    if (!trayLimited) {
        int m = 0;
        for (int k = 0; k < n; ++k) {
            const bool supply = kinds[k] == Prop::Cucumber && opened(Unlock::Prop,kinds[k]);
            if (layout == Layout::Garden ? stocksProp(kinds[k]) || supply : opened(Unlock::Prop,kinds[k]))
                openKinds[m++] = kinds[k];
        }
        n = m;
    }
    // The lesson lets out one prop at a time (and none between).
    Prop::Kind only[Prop::KindCount];
    const Prop::Kind* from = trayLimited ? kinds : openKinds;
    if (trayLimited) {
        n = 0;
        for (Prop::Kind k : trayOnly) if (n < Prop::KindCount) only[n++] = k;
        from = only;
        if (n == 0) { propTrayT = 0; return; }
    }
    // (2026-11-18) Three at a time, floating in a row over the basket; PROPS again shows the next three.
    int first = 0, m = n;
    if (!trayLimited) {
        const int pages = (n + 2) / 3;
        propPage = pages ? propPage % pages : 0;
        first = propPage * 3;
        m = std::min(3, n - first);
    }
    // Beside the basket, toward the player's middle, clear of the tools standing in it, each on its own tile of a slate
    // shelf with its name under it (2026-11-20: they floated small and unlabelled, and players could not tell how to
    // take one). A hand close enough to take one lights it.
    const Pose bw = basketWorld();
    const float side = basketLeft ? 1.f : -1.f;
    propPages = trayLimited ? 1 : std::max(1, (n + 2) / 3);
    // The shelf faces the player square on (the basket itself is turned toward the middle), a little leaned back.
    propShelfPose = {bw.transform(vec3(side * 0.250f, 0.058f, -0.020f)), dock().q * quat::axisAngle({1, 0, 0}, -0.20f)};
    for (int k = 0; k < m; ++k) {
        const float x = (float(k) - 0.5f * float(m - 1)) * 0.078f * side;   // centred, however many there are
        TrayProp tp{from[first + k], propShelfPose.transform(vec3(x, 0.f, 0.032f)), 0.35f * std::sin(time * 0.8f + float(k))};
        for (int h = 0; h < 2; ++h) {
            if (!in.hands[h].valid || holding(h)) continue;
            const vec3 at = handBare[h] ? handPinchPt_[h] : in.hands[h].grip.p;
            if (length(at - tp.p) < kTrayReach) tp.hover = 1;
        }
        propTray.push_back(tp);
    }
    if (propTray.empty()) return;
    n = int(propTray.size());
    // It stays while a hand is at it.
    for (int h = 0; h < 2; ++h)
        if (in.hands[h].valid && length(in.hands[h].grip.p - propTray[n / 2].p) < 0.25f) propTrayT = std::max(propTrayT, 4.f);
}

// What is in the garden, for the journal card.
std::string Game::gardenList() const {
    std::string s = std::string("\n\n") + tr("journal.garden") + "\n";
    // Items run on, wrapped so the card stays narrow (28 columns; a CJK character counts two). The separator's
    // trailing spaces are left off where a line wraps.
    const std::string sep = tr("journal.sep");
    const std::string sepHead = sep.substr(0, sep.find_last_not_of(' ') + 1), sepTail = sep.substr(sepHead.size());
    auto item = [&](int count, const char* name, bool& first) {
        if (count <= 0) return;
        const std::string it = trf("journal.item", {std::to_string(count), name});
        if (!first) s += sepHead;
        if (!first && textColumns(s.substr(s.rfind('\n') + 1)) + textColumns(it) > 28) s += "\n  ";
        else if (!first) s += sepTail;
        s += it;
        first = false;
    };
    {
        bool first = true;
        s += tr("journal.residents");
        item(int(creatures.list.size()), tr(creatures.list.size() == 1 ? "species.scuttlebug" : "species.scuttlebug.many"), first);
        if (first) s += tr("journal.noneyet");
    }
    {
        bool first = true;
        s += "\n";
        s += tr("journal.plants");
        for (int k = 1; k < kSeedKinds; ++k) {
            int count = 0;
            for (const Decor& d : world.decor) count += d.kind == uint8_t(seedInfo(k).plant) ? 1 : 0;
            item(count, tr(seedInfo(k).name), first);
        }
        if (!world.seeds.empty()) item(int(world.seeds.size()), tr(world.seeds.size() == 1 ? "journal.seeds.one" : "journal.seeds.many"), first);
        if (first) s += tr("journal.noneyet");
    }
    {
        static const char* names[Prop::KindCount] = {"prop.umbrella", "prop.ball", "prop.buoy", "prop.boat", "prop.torch", "prop.fence", "prop.hut",
                                                     "prop.stone", "prop.pondstones", "prop.leafpile", "prop.nestbox", "prop.perch", "prop.trinket",
                                                     "prop.coop", "prop.trough", "prop.ledge", "prop.keepsake",
                                                     "prop.hollowlog", "prop.nest", "prop.den",
                                                     "prop.bridge", "prop.stepping", "prop.spring", "prop.dishstone", "prop.cucumber", "prop.gate",
                                                     "prop.shrine", "prop.scarredtree", "prop.berries", "prop.applefruit"};
        int counts[Prop::KindCount] = {};
        for (const Prop& p : world.props) ++counts[p.kind];
        bool first = true;
        s += "\n";
        s += tr("journal.props");
        for (int k = 0; k < Prop::KindCount; ++k) item(counts[k], tr(names[k]), first);
        if (first) s += tr("journal.none");
    }
    return s;
}

void Game::seedsUpdate(Tool& t, const HandInput& hi, float dt) {
    t.seedCool = std::max(0.f, t.seedCool - dt);
    // In a bare hand, tipping the pouch mouth-down shakes seeds out as well.
    bool tipped = handBare[t.heldBy] && t.pose.q.rotate({0, 1, 0}).y < -0.25f;
    const bool open = (hi.use >= .6f && triggerLive(t.heldBy)) || tipped;
    const bool tabletop = layout == Layout::Garden && !lesson.active();
    if (!open) { t.seedDispensing = false; return; }
    if (tabletop ? t.seedDispensing : t.seedCool > 0) return;
    t.seedDispensing = true;
    bool grass = t.species == int(SeedKind::Grass);
    if (!grass) sound.hit(SoundEv::Plop, t.pose.p);
    t.seedCool = grass ? 0.04f : 0.45f;
    vec3 mouth = worldToSim(t.pose.transform({0, 0.05f, 0}));
    int n = grass ? 2 : 1;
    for (int k = 0; k < n; ++k) {
        Particle p;
        p.p = mouth + vec3(rng_.range(-0.002f, 0.002f), 0, rng_.range(-0.002f, 0.002f));
        float sp = grass ? 0.12f : 0.01f;
        p.v = {rng_.range(-sp, sp), -0.05f, rng_.range(-sp, sp)};
        p.vol = 0; p.moist = 0;
        p.size = grass ? .0009f : tabletop ? .0075f : .0017f;
        if (tabletop && !grass && sim.inside(p.p.x,p.p.z) && p.p.y < sim.surfaceAt(p.p.x,p.p.z) + .10f)
            p.inHole = world.canSowAt(sim,t.species,p.p.x,p.p.z);
        p.life = 3.f;
        p.kind = PKind::Seed;
        p.tag = uint8_t(t.species);
        Rgba c = seedInfo(t.species).colour;
        p.rgba = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
        particles.spawn(p);
    }
}


bool Game::seedHoleNear(float x, float z, float r, vec3& out) const {
    if (!sim.inside(x, z)) return false;
    const float dx = sim.dx;
    const int ci = int(x / dx), cj = int(z / dx), R = int(r / dx) + 1;
    float low = 1e9f;
    int bi = -1, bj = -1;
    for (int j = cj - R; j <= cj + R; ++j)
        for (int i = ci - R; i <= ci + R; ++i) {
            if (i < 3 || j < 3 || i >= sim.nx - 3 || j >= sim.nz - 3) continue;
            float ex = (i + 0.5f) * dx - x, ez = (j + 0.5f) * dx - z;
            if (ex * ex + ez * ez > r * r) continue;
            float hh = sim.h[sim.idx(i, j)];
            if (hh < low) { low = hh; bi = i; bj = j; }
        }
    if (bi < 0) return false;
    const float bx = (bi + 0.5f) * dx, bz = (bj + 0.5f) * dx;
    if (sim.waterAt(bx, bz) > 0.002f) return false;
    float ring = 0;
    int n = 0, higher = 0;
    for (int k = 0; k < 8; ++k) {
        float a = k * kPi * 0.25f, sx = bx + std::cos(a) * 0.011f, sz = bz + std::sin(a) * 0.011f;
        if (!sim.inside(sx, sz)) continue;
        float hr = sim.sandAt(sx, sz);
        ring += hr; ++n;
        higher += hr > low + 0.002f ? 1 : 0;
    }
    if (n < 6 || higher < 6 || ring / n - low < 0.0035f) return false;
    out = {bx, low, bz};
    return true;
}

// One seed at a time, where you mean it to go. With the pouch in one hand, pinch at its mouth with the other (a
// controller: trigger) and a single seed comes away between finger and thumb. Carry it over the ground: a hole under
// it lights up, green if that ground suits the seed. Let go and it is set down in the hole; with no hole it falls
// where it is. A seed can also be pinched off the other open palm, or back up off the ground to try again.
void Game::pinchSeeds(const FrameInput& in, float dt) {
    for (size_t k = 0; k < seedFlashes.size();) {
        seedFlashes[k].t += dt;
        if (seedFlashes[k].t > 1.3f) seedFlashes.erase(seedFlashes.begin() + k);
        else ++k;
    }
    if (world.planted != seenPlanted_) {
        seenPlanted_ = world.planted;
        float px = world.plantedAt.x, pz = world.plantedAt.y;
        seedFlashes.push_back({{px, sim.sandAt(px, pz) + 0.004f, pz}, 0.f});
        sound.hit(SoundEv::Click, simToWorld({px, sim.sandAt(px, pz), pz}));
    }
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        seedAim[h] = {};
        seedGentle_[h] = std::max(0.f, seedGentle_[h] - dt);
        if (!hi.valid) { prevPinch_[h] = false; handLatch[h].pinch.reset(); continue; }   // out of sight: it keeps what it holds
        const bool bare = handBare[h];
        const bool rawPinch = bare ? handPose[h].pinch > (prevPinch_[h] ? 0.45f : 0.75f) : hi.use > (prevPinch_[h] ? 0.3f : 0.6f);
        GestureLatch& pl = handLatch[h].pinch;
        const bool pinching = handTuning.steady && bare ? pl.update(handPose[h].pinch > 0.75f, handPose[h].pinch <= 0.45f, 0.f, 0.05f, dt) : pl.set(rawPinch);
        const vec3 tipW = bare ? handPose[h].pinchPoint : (hi.aimValid ? hi.aim.p : hi.grip.p);
        pinchSeedAt[h] = tipW;
        const vec3 s = worldToSim(tipW);
        if (pinchSeed[h] < 0) {
            if (pinching && !prevPinch_[h] && !holding(h) && (hoverTool[h] < 0 || hoverTool[h] == Tool::Seeds) && h != rimGrip) {
                const Tool& pouch = tools[4];
                const vec3 mouth = pouch.pose.transform({0, 0.05f * pouch.size, 0});
                // The seed dish (2026-11-18): a seed sits at the open pouch's mouth whether it is held in the other hand or
                // standing in the basket; pinching it there takes it.
                const bool lying = pouch.heldBy < 0 && toolOut(Tool::Seeds) && pouch.appear > 0.5f;
                if ((lying || (pouch.heldBy >= 0 && pouch.heldBy != h)) && pouch.species != int(SeedKind::Grass) && length(tipW - mouth) < 0.05f) {
                    pinchSeed[h] = pouch.species;
                } else if (handSeed[1 - h] >= 0 && length(tipW - handGrip[1 - h].p) < 0.055f) {
                    pinchSeed[h] = handSeed[1 - h];
                    handSeed[1 - h] = -1;
                } else {
                    for (size_t k = 0; k < world.seeds.size(); ++k) {
                        const PlantedSeed& ps = world.seeds[k];
                        float ex = ps.x - s.x, ez = ps.z - s.z;
                        if (ps.buried || ps.inHole || ex * ex + ez * ez > .016f*.016f || std::fabs(s.y - sim.surfaceAt(ps.x,ps.z)) > .033f) continue;
                        pinchSeed[h] = ps.kind;
                        world.seeds.erase(world.seeds.begin() + k);
                        break;
                    }
                }
                if (pinchSeed[h] >= 0) sound.hit(SoundEv::Click, tipW);
            }
        } else {
            const int kind = pinchSeed[h];
            if (sim.inside(s.x, s.z)) {
                float ground = sim.surfaceAt(s.x, s.z);
                if (s.y < ground + 0.10f) {
                    SeedAim a;
                    a.valid = true;
                    vec3 hole;
                    if (seedHoleNear(s.x, s.z, 0.020f, hole)) { a.inHole = true; a.p = hole; }
                    else a.p = {s.x, ground, s.z};
                    a.suits = layout == Layout::Garden && !lesson.active()
                        ? world.canSowAt(sim,kind,a.p.x,a.p.z) && !world.plantOccupies(a.p.x,a.p.z)
                        : world.seedSuits(sim,kind,a.p.x,a.p.z);
                    seedAim[h] = a;
                }
            }
            if (!pinching) {
                ++handStats[h].seedDrops;
                const SeedAim& a = seedAim[h];
                if (a.valid && (layout == Layout::Garden && !lesson.active() ? a.suits : a.inHole) && s.y < a.p.y + .07f) {
                    // Set down in a hole made for it: planted. On good ground without one: it lies loose a couple of
                    // minutes first (a seed-eater can come for it), then takes root (World::update).
                    const bool planted = a.inHole || lesson.active();
                    world.addSeed(sim, a.p.x, a.p.z, kind, planted, !planted);
                    sound.hit(SoundEv::Plop, simToWorld(a.p));
                } else {
                    Particle q;                                     // let fall where it is
                    q.p = s;
                    q.v = {0, -0.05f, 0};
                    q.vol = 0; q.moist = 0; q.size = layout == Layout::Garden ? .0075f : .0024f; q.life = 3.f;
                    q.kind = PKind::Seed;
                    q.tag = uint8_t(kind);
                    Rgba c = seedInfo(kind).colour;
                    q.rgba = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
                    particles.spawn(q);
                }
                pinchSeed[h] = -1;
                seedGentle_[h] = 0.8f;
            }
        }
        prevPinch_[h] = pinching;
    }
}

// What creatures can tell about your hands: where each is, how fast it moves, how long it has
// been still. An open hand under the seed pouch catches a seed, which makes it an offer.
void Game::senseHands(const FrameInput& in, float dt) {
    for (int h = 0; h < 2; ++h) {
        HandSense& s = handSense_[h];
        const HandInput& hi = in.hands[h];
        s.valid = hi.valid;
        if (!hi.valid) { handPrevOk_[h] = false; s.still = 0; s.free = false; handLatch[h].closed.reset(); handLatch[h].moving.reset(); continue; }
        vec3 p = worldToSim(handBare[h] ? handPose[h].palm : hi.grip.p);
        vec3 v = handPrevOk_[h] ? (p - handPrevS_[h]) / std::max(dt, 1e-3f) : vec3(0, 0, 0);
        handPrevS_[h] = p;
        handPrevOk_[h] = true;
        s.v = lerp(s.v, v, std::min(1.f, dt * 15.f));
        if (h == rimGrip) s.v = {0, 0, 0};   // riding round with the rim it holds: to the animals it is not moving
        s.p = p;
        // Free: not holding anything, not closed. A bare hand's closing is held steady, so a creature
        // riding it is not set down by one noisy frame.
        HandLatches& hl = handLatch[h];
        const bool steady = handTuning.steady && handBare[h];
        const float shut = std::max(hi.use, hi.grab);
        const bool rawClosed = !(hi.use < 0.5f && hi.grab < 0.5f);
        const bool closed = steady ? hl.closed.update(shut > 0.55f, shut < 0.45f, 0.06f, 0.04f, dt) : hl.closed.set(rawClosed);
        s.free = !holding(h) && !closed;
        // Still: nearly motionless. A bare hand's tremble (its own and the tracker's) is not a move:
        // the count starts again only once the hand has been moving for a few frames.
        const float sp = length(s.v);
        const bool moving = steady ? hl.moving.above(sp, 0.045f, 0.035f, 0.06f, 0.f, dt) : hl.moving.set(sp >= 0.045f);
        s.still = !moving ? s.still + dt : 0.f;
        // A seed falling onto an open hand stays there (a bare hand has to be palm up to catch it).
        const float upY = handPose[h].palmOut.y;
        const bool up = !handBare[h] ? hl.palmUp.quiet(false) : steady ? hl.palmUp.above(upY, 0.5f, 0.4f, 0.f, 0.05f, dt) : hl.palmUp.set(upY > 0.45f);
        bool catches = s.free && (!handBare[h] || up);
        // Turn a bare hand over and the seed rolls off.
        const bool over = !handBare[h] ? hl.palmOver.quiet(false) : steady ? hl.palmOver.below(upY, 0.1f, 0.16f, 0.05f, 0.f, dt) : hl.palmOver.set(upY < 0.1f);
        if (handSeed[h] >= 0 && handBare[h] && over) s.free = false;
        if (catches && handSeed[h] < 0) {
            for (Particle& q : particles.list) {
                if (q.kind != PKind::Seed || q.tag == uint8_t(SeedKind::Grass) || q.life <= 0) continue;
                vec3 d = q.p - p;
                if (d.x * d.x + d.z * d.z < 0.032f * 0.032f && d.y > -0.01f && d.y < 0.03f) {
                    handSeed[h] = q.tag;
                    q.life = 0;
                    q.p.y = -5.f;
                    break;
                }
            }
        }
        // Close the hand (or grab something) and the seed drops.
        if (handSeed[h] >= 0 && !s.free) {
            Particle q;
            q.p = p;
            q.v = {0, -0.05f, 0};
            q.vol = 0; q.moist = 0; q.size = 0.0017f; q.life = 3.f;
            q.kind = PKind::Seed;
            q.tag = uint8_t(handSeed[h]);
            Rgba c = seedInfo(handSeed[h]).colour;
            q.rgba = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
            particles.spawn(q);
            handSeed[h] = -1;
        }
    }
}

// ---------------- Mood: weather, the title, event banners ----------------
float Game::nightAmount() const {
    float h = timeOfDay;
    if (h < 6.f) return 1.f - smoothstep(4.8f, 6.0f, h);
    if (h > 19.f) return smoothstep(19.0f, 20.3f, h);
    return 0;
}

void Game::updateMood(float dt) {
    // The title: up while the table is being placed, gone a moment after the garden has built.
    float want = phase == Phase::Placing ? 1.f : (phase == Phase::Building && buildT < 1.6f ? 1.f : 0.f);
    if (want > titleAlpha) titleAlpha += (want - titleAlpha) * std::min(1.f, dt * 4.f);
    else titleAlpha = std::max(want, titleAlpha - dt * (0.6f + 1.6f * titleAlpha));   // out in about a second: no ghost of it over the intro card
    if (phase == Phase::Placing) { titlePose = {hintPose.p + vec3(0, 0.185f, 0), hintPose.q}; titlePoseOk = true; }
    else if (!titlePoseOk) { titlePose = dock() * Pose{vec3(0, 0.36f, -0.22f), quat::axisAngle({1, 0, 0}, -0.12f)}; titlePoseOk = true; }

    // Weather: drifts on its own unless held. Rainy days are the rule here; clear ones the exception.
    Weather& w = weather;
    if (weatherForce >= 0) w.kind = weatherForce;
    else if (phase == Phase::Playing) {
        w.changeIn -= dt;
        if (w.changeIn <= 0) {
            float r = moodRng_.range(0.f, 1.f);
            w.kind = r < 0.22f ? 0 : r < 0.50f ? 1 : r < 0.82f ? 2 : 3;
            w.changeIn = moodRng_.range(70.f, 160.f);
            LOGI("Weather: %s", w.kind == 0 ? "clear" : w.kind == 1 ? "overcast" : w.kind == 2 ? "drizzle" : "rain");
        }
    }
    const float wantOver[4] = {0.12f, 0.6f, 0.8f, 1.0f}, wantRain[4] = {0, 0, 0.35f, 1.0f};
    w.overcast += (wantOver[w.kind] - w.overcast) * std::min(1.f, dt * 0.25f);
    w.rain += (wantRain[w.kind] - w.rain) * std::min(1.f, dt * 0.30f);
    bool sea = layout == Layout::Beach || layout == Layout::Creek || layout == Layout::Island;
    if (phase == Phase::Playing && w.rain > 0.02f && mode != GameMode::Tide) {
        // Droplets over the whole plot. One in four carries a little water (it dampens the ground and, in time, fills
        // hollows); the rest are only seen. On a slab with a sea none of them carry any.
        rainAcc_ += dt * w.rain * (140.f + 260.f * (kW * kD) / (1.2f * 0.72f));
        int n = std::min(int(rainAcc_), 40);
        rainAcc_ -= n;
        for (int k = 0; k < n; ++k) {
            Particle p;
            p.p = {moodRng_.range(0.f, kW), moodRng_.range(0.26f, 0.40f), moodRng_.range(0.f, kD)};
            p.v = {0.10f, -1.3f, 0.04f};
            p.kind = PKind::Water;
            p.tag = 1;   // rain
            p.vol = (!sea && (k & 3) == 0) ? 2.5e-9f : 0.f;
            p.moist = 1; p.size = 0.0011f; p.life = 1.5f;
            particles.spawn(p);
        }
    }
    sound.rain = phase == Phase::Playing ? w.rain : 0.f;
    sound.night = phase == Phase::Playing ? nightAmount() * 0.8f : 0.f;
}

// The lie of the land: each cell's height averaged over the square of `radius` cells about it (a summed-area table,
// so it costs two passes over the plot whatever the radius). A flat hand pats the ground down to this.
void Game::groundLevel(std::vector<float>& out, int radius) const {
    const int nx = sim.nx, nz = sim.nz, w = nx + 1;
    out.assign(sim.h.size(), 0.f);
    std::vector<double> sum(size_t(w) * (nz + 1), 0.0);
    for (int j = 0; j < nz; ++j) {
        double row = 0;
        for (int i = 0; i < nx; ++i) {
            row += sim.h[size_t(sim.idx(i, j))];
            sum[size_t(j + 1) * w + (i + 1)] = sum[size_t(j) * w + (i + 1)] + row;
        }
    }
    for (int j = 0; j < nz; ++j) {
        const int ja = std::max(j - radius, 0), jb = std::min(j + radius + 1, nz);
        for (int i = 0; i < nx; ++i) {
            const int ia = std::max(i - radius, 0), ib = std::min(i + radius + 1, nx);
            const double total = sum[size_t(jb) * w + ib] - sum[size_t(ja) * w + ib] - sum[size_t(jb) * w + ia] + sum[size_t(ja) * w + ia];
            out[size_t(sim.idx(i, j))] = float(total / double((jb - ja) * (ib - ia)));
        }
    }
}
