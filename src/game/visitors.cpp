#include "game/visitors.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include "core/log.h"
#include "game/text.h"
#include "game/world.h"
#include "sim/particles.h"
#include "sim/sandsim.h"

namespace {
float dist2(vec3 a, vec2 b) { return (a.x - b.x) * (a.x - b.x) + (a.z - b.y) * (a.z - b.y); }
int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
float len2d(vec2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
bool isPlanted(uint8_t kind) { return kind >= uint8_t(DecorKind::Sunbell) && kind <= uint8_t(DecorKind::Moonflower); }
bool isFlower(uint8_t kind) {
    return kind == uint8_t(DecorKind::Sunbell) || kind == uint8_t(DecorKind::Frostbloom) || kind == uint8_t(DecorKind::BerryBush) ||
           kind == uint8_t(DecorKind::Cactus) || kind == uint8_t(DecorKind::Moonflower);
}
// Water within r of (x, z): the eight points round it and the spot itself.
bool waterNear(const SandSim& sim, float x, float z, float r) {
    for (int k = 0; k < 9; ++k) {
        float a = k * 0.785f, rr = k == 8 ? 0.f : r;
        float px = clampf(x + std::sin(a) * rr, 0.f, sim.width()), pz = clampf(z + std::cos(a) * rr, 0.f, sim.depth());
        if (sim.waterAt(px, pz) > 0.003f) return true;
    }
    return false;
}
// May its wisp come now? (once settled, a resident stays at every hour)
bool whenOk(When w, const CritterCtx& c, float dryFor, float droughtAfter) {
    switch (w) {
        case When::Any: return true;
        case When::Day: return !c.night;
        case When::Dusk: return c.hour > 17.f && c.hour < 21.5f;
        case When::Night: return c.night;
        case When::Rain: return c.rain > 0.2f;
        case When::Grey: return !c.night && c.overcast > 0.5f && c.rain < 0.2f;
        case When::Dawn: return c.hour > 5.f && c.hour < 9.5f;
        case When::Sunshower: return !c.night && c.rain > 0.03f && c.rain < 0.6f;
        case When::Drought: return dryFor > droughtAfter;
    }
    return true;
}
const CreatureAsset* assetOf(const CritterCtx& c, Species s) {
    if (!c.assets || s >= c.assets->size()) return nullptr;
    const CreatureAsset& a = (*c.assets)[s];
    return a.ok() ? &a : nullptr;
}
// The clips a kind has, by role (the reference set is idle, move, happy, sleep and one signature; Pottle's are named
// for what they show).
struct ClipSet { int idle = -1, move = -1, happy = -1, sleep = -1, sig = -1, flee = -1, look = -1, blink = -1, sleepy = -1, fly = -1; };
const ClipSet& clipsOf(const CreatureAsset& a) {
    static std::vector<std::pair<const CreatureAsset*, ClipSet>> cache;
    for (auto& e : cache)
        if (e.first == &a) return e.second;
    ClipSet s;
    s.idle = a.clip("idle");
    s.move = a.clip("move"); if (s.move < 0) s.move = a.clip("slither");
    s.happy = a.clip("happy");
    s.sleep = a.clip("sleep");
    s.flee = a.clip("tuck");
    s.look = a.clip("look_around");
    s.blink = a.clip("blink");
    s.sleepy = a.clip("lids_sleepy");
    s.fly = a.clip("fly");
    s.sig = a.clip("garden_bow");
    if (s.sig < 0)
        for (int k = 0; k < int(a.clips.size()); ++k) {
            const std::string& n = a.clips[size_t(k)].name;
            if (n == "idle" || n == "move" || n == "happy" || n == "sleep" || n == "fly" || n.rfind("blink", 0) == 0 || n.rfind("lids_", 0) == 0) continue;
            s.sig = k;
            break;
        }
    cache.push_back({&a, s});
    return cache.back().second;
}
// How far a creature keeps from trees and props: about a third of its height, and a few millimetres more.
float bodyClear(const SpeciesDef& d, const Visitor& v) { return std::max(0.008f, 0.30f * d.height * v.size) + 0.003f; }
// Kinds that are about after dark (they rest on their perches by day instead).
bool nightKind(const SpeciesDef& d) { return d.when == When::Night || d.when == When::Dusk; }
bool isHomeProp(int k) {
    return k == Prop::NestBox || k == Prop::Nest || k == Prop::Hut || k == Prop::Coop || k == Prop::HollowLog || k == Prop::Den ||
           k == Prop::Perch || k == Prop::LeafPile;
}
}  // namespace

int Visitors::count(Species s) const {
    int n = 0;
    for (const Visitor& v : list) n += v.sp == s && v.state != Visitor::Leaving ? 1 : 0;
    for (const Visitor& v : resting) n += v.sp == s ? 1 : 0;
    return n;
}

bool Visitors::restNow(size_t i) {
    if (i >= list.size() || !list[i].resident) return false;
    Visitor v = list[i];
    v.state = Visitor::Idle; v.hand = -1; v.toRest = false; v.grey = 0; v.unmet = 0; v.spirit = 0;
    v.perched = v.flying = v.toPerch = false; v.perch = -1;
    v.anim = AnimState{};
    resting.push_back(v);
    list.erase(list.begin() + long(i));
    ++rested;
    lastEventSp = v.sp;
    LOGI("Visitor: the %s goes to sleep in the Lantern House (%zu there)", speciesDef(v.sp).key.c_str(), resting.size());
    return true;
}

bool Visitors::wakeNow(size_t r, const SandSim& sim, vec2 at) {
    if (r >= resting.size() || tableFull()) return false;
    Visitor v = resting[r];
    resting.erase(resting.begin() + long(r));
    at.x = clampf(at.x, 0.015f, sim.width() - 0.015f); at.y = clampf(at.y, 0.015f, sim.depth() - 0.015f);
    v.p = {at.x, sim.sandAt(at.x, at.y), at.y};
    v.target = at; v.home = at; v.state = Visitor::Idle; v.cheer = 1;
    list.push_back(v);
    ++woken;
    LOGI("Visitor: the %s wakes and comes out of the Lantern House", speciesDef(v.sp).key.c_str());
    return true;
}

bool Visitors::hasBody(Species s, const CritterCtx& c) const { return assetOf(c, s) || speciesDef(s).model || speciesDef(s).legacyMesh >= 0; }

void Visitors::clear() {
    list.clear();
    clock_ = 10;
    const int n = speciesCount();
    arriveIn_.assign(size_t(n), 20.f);
    lacking_.assign(size_t(n), 0.f);
    wasMet_.assign(size_t(n), 0);
    lureMet.assign(size_t(n), 0);
    stayMet.assign(size_t(n), 0);
    resting.clear();
    marks.clear();
    soilMeals_.clear();
    lined.clear();
    lanterns = 0;
    ring = 1;
}

// ---------------- Reading the garden ----------------
void Visitors::measure(CritterCtx& c) {
    const SandSim& sim = *c.sim;
    int cells = 0, lawn = 0, tall = 0, pond = 0, soil = 0, damp = 0, dampSoil = 0, sand = 0, loose = 0;
    for (int j = 0; j < sim.nz; j += 2)
        for (int i = 0; i < sim.nx; i += 2) {
            int k = sim.idx(i, j);
            ++cells;
            if (sim.w[k] > 0.004f) { ++pond; ++damp; continue; }
            const bool wet = sim.m[k] > 0.45f;
            if (wet) ++damp;
            if (sim.dirt[k] > 0.4f && sim.grass[k] < 0.2f) { ++soil; if (wet) ++dampSoil; if (sim.m[k] > 0.10f) ++loose; }
            else if (sim.dirt[k] < 0.2f && sim.grass[k] < 0.1f && sim.snow[k] < 0.2f && sim.rock[k] < 0.001f) ++sand;
            if (sim.grass[k] > 0.55f) ++tall;
            else if (sim.grass[k] > 0.25f) ++lawn;
        }
    const float ca = 4 * sim.dx * sim.dx;
    soilMeals_.clear();
    if (forageGarden && soilFood) {
        // Keep one edible patch per small region so hungry visitors need not rescan the grid every frame.
        for (int z = 1; z < sim.nz-1; z += 10)
            for (int x = 1; x < sim.nx-1; x += 10) {
                bool found = false;
                for (int j = z; !found && j < std::min(z+10, sim.nz-1); j += 2)
                    for (int i = x; i < std::min(x+10, sim.nx-1); i += 2) {
                        const int cell = sim.idx(i,j);
                        if (sim.dirt[cell] <= .5f || sim.grass[cell] > .2f || sim.snow[cell] > .3f ||
                            sim.w[cell] > .003f || sim.h[cell] <= sim.rock[cell] + .002f) continue;
                        soilMeals_.push_back({(i+.5f)*sim.dx,(j+.5f)*sim.dx});
                        found = true;
                        break;
                    }
            }
    }
    GardenReading r;
    r.lawn = lawn * ca; r.tall = tall * ca; r.pond = pond * ca; r.soil = soil * ca; r.damp = damp * ca; r.dampSoil = dampSoil * ca;
    r.sand = sand * ca;
    r.soilFrac = cells ? float(soil) / cells : 0.f;
    r.looseFrac = cells ? float(loose) / cells : 0.f;
    for (const PlantedSeed& s : c.world->seeds) r.looseSeeds += s.buried ? 0 : 1;
    std::vector<const Decor*> fl;
    for (const Decor& d : c.world->decor) {
        if (d.state != 0) continue;
        r.sunbells += d.kind == uint8_t(DecorKind::Sunbell) ? 1 : 0;
        r.reeds += d.kind == uint8_t(DecorKind::Reed) ? 1 : 0;
        r.shade += d.kind == uint8_t(DecorKind::BerryBush) && d.grow > 0.7f ? 1 : 0;
        if (isPlanted(d.kind)) { ++r.plants; r.sick += d.health == 1 ? 1 : 0; }
        if (isFlower(d.kind) && d.grow > 0.9f && d.health != 1) { ++r.flowers; fl.push_back(&d); }
    }
    for (size_t a = 0; a < fl.size() && !r.flowerPair; ++a)
        for (size_t b = a + 1; b < fl.size(); ++b)
            if (fl[a]->kind != fl[b]->kind && (fl[a]->x - fl[b]->x) * (fl[a]->x - fl[b]->x) + (fl[a]->z - fl[b]->z) * (fl[a]->z - fl[b]->z) < 0.10f * 0.10f) {
                r.flowerPair = true;
                break;
            }
    for (const Prop& p : c.world->props) {
        r.huts += p.kind == Prop::Hut ? 1 : 0;
        r.shade += p.kind == Prop::Hut || p.kind == Prop::Umbrella ? 1 : 0;
    }
    // Ring II: trees and the world kit.
    {
        bool kinds[kDecorKinds] = {};
        std::vector<vec2> tall, oaks;
        for (const Decor& d : c.world->decor) {
            if (d.state != 0) continue;
            const DecorKind k = DecorKind(d.kind);
            if (isTree(k)) {
                if (d.grow >= 0.5f) {
                    if (k == DecorKind::Oak || k == DecorKind::Mulberry || k == DecorKind::Chestnut)
                        ++r.trees[k == DecorKind::Oak ? 0 : k == DecorKind::Mulberry ? 1 : 2];
                    ++r.grownTrees;
                    if (waterNear(sim, d.x, d.z, 0.12f)) r.treeNearPond = true;
                    if (k == DecorKind::Oak) oaks.push_back({d.x, d.z});
                } else {
                    ++r.saplings;
                }
            }
            if (k == DecorKind::Moonflower && d.grow > 0.9f && d.health != 1) ++r.moonflowers;
            if (k == DecorKind::BerryBush && d.grow > 0.9f && d.health != 1) ++r.shrubBlooms;
            if (isFlower(d.kind) && d.grow > 0.9f && d.health != 1) kinds[d.kind] = true;
            if ((isTree(k) && d.grow > 0.3f) || (k == DecorKind::BerryBush && d.grow > 0.7f) || (k == DecorKind::Sunbell && d.grow > 0.9f))
                tall.push_back({d.x, d.z});
        }
        for (bool b : kinds) r.flowerKinds += b ? 1 : 0;
        for (size_t a = 0; a < tall.size() && !r.twoTall; ++a)
            for (size_t b = a + 1; b < tall.size(); ++b) {
                float dx = tall[a].x - tall[b].x, dz = tall[a].y - tall[b].y;
                if (dx * dx + dz * dz < 0.10f * 0.10f) { r.twoTall = true; break; }
            }
        for (const Prop& p : c.world->props) {
            if (p.held || isMess(p.variant)) continue;   // (the overgrown start's mess is not part of the garden)
            switch (p.kind) {
                case Prop::Stone: ++r.stones; break;
                case Prop::PondStones: ++r.pondStones; break;
                case Prop::LeafPile:
                    ++r.leafPiles;
                    for (vec2 o : oaks)
                        if ((o.x - p.p.x) * (o.x - p.p.x) + (o.y - p.p.z) * (o.y - p.p.z) < 0.12f * 0.12f) r.leafPileUnderOak = true;
                    break;
                case Prop::NestBox: ++r.nestBoxes; break;
                case Prop::Perch: ++r.perches; break;
                case Prop::Trinket: ++r.trinkets; break;
                case Prop::Torch: ++r.lanternPosts; break;
                default: break;
            }
            if ((p.kind == Prop::Stone || p.kind == Prop::PondStones) && waterNear(sim, p.p.x, p.p.z, 0.08f)) r.stoneNearPond = true;
            if (p.kind == Prop::Perch || p.kind == Prop::NestBox)
                for (const Decor& d : c.world->decor)
                    if (d.state == 0 && isFlower(d.kind) && d.grow > 0.9f &&
                        (d.x - p.p.x) * (d.x - p.p.x) + (d.z - p.p.z) * (d.z - p.p.z) < 0.15f * 0.15f) {
                        r.perchNearFlowers = true;
                        break;
                    }
        }
        for (const Visitor& v : list) r.residents += v.resident && v.state != Visitor::Leaving ? 1 : 0;
        r.residents += critterHomes;
        r.drySoil = std::max(0.f, r.soil - r.dampSoil);
    }
    // Ring III: the farmyard, read from the ground and the props.
    {
        const float dx = sim.dx;
        auto within = [](vec2 a, vec3 b, float rr) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.z) * (a.y - b.z) < rr * rr; };
        std::vector<vec3> fences, huts;
        std::vector<vec2> trees;
        for (const Decor& d : c.world->decor)
            if (d.state == 0 && isTree(DecorKind(d.kind)) && d.grow >= 0.5f) {
                trees.push_back({d.x, d.z});
                if (d.kind == uint8_t(DecorKind::Apple)) ++r.apples;
                if (sim.grassAt(d.x, d.z) > 0.25f || sim.grassAt(d.x + 0.03f, d.z) > 0.25f) r.treeOnLawn = true;
            }
        for (size_t a = 0; a < trees.size() && !r.treesApart; ++a)
            for (size_t b = a + 1; b < trees.size(); ++b) {
                float ddx = trees[a].x - trees[b].x, ddz = trees[a].y - trees[b].y;
                if (ddx * ddx + ddz * ddz > 0.20f * 0.20f) { r.treesApart = true; break; }
            }
        std::vector<vec3> troughs;
        for (const Prop& p : c.world->props) {
            if (p.held) continue;
            if (p.kind == Prop::Fence) { ++r.fences; fences.push_back(p.p); }
            if (p.kind == Prop::Hut) huts.push_back(p.p);
            if (p.kind == Prop::Coop) ++r.coops;
            if (p.kind == Prop::Trough) { ++r.troughs; troughs.push_back(p.p); }
            if (p.kind == Prop::Ledge) ++r.ledges;
            if (p.kind == Prop::Keepsake && sim.sandAt(p.p.x, p.p.z) > p.p.y + 0.004f) ++r.keepsakesBuried;
        }
        for (const vec3& t : troughs) for (const vec3& h : huts) if (within({t.x, t.z}, h, 0.15f)) r.troughByHut = true;
        for (const vec3& f : fences) for (const vec3& h : huts) if (within({f.x, f.z}, h, 0.18f)) r.hutByFence = true;
        // A yard: two fences with dirt and loose seeds between them; a fold: two fences by tall grass.
        if (fences.size() >= 2) {
            for (const PlantedSeed& s : c.world->seeds) {
                if (s.buried || sim.dirtAt(s.x, s.z) < 0.4f) continue;
                int near = 0;
                for (const vec3& f : fences) near += within({s.x, s.z}, f, 0.12f) ? 1 : 0;
                if (near >= 2) { r.yard = true; break; }
            }
            int nearTall = 0;
            for (const vec3& f : fences)
                for (int k = 0; k < 8; ++k) {
                    float a = k * 0.785f;
                    if (sim.grassAt(clampf(f.x + std::sin(a) * 0.04f, 0, sim.width()), clampf(f.z + std::cos(a) * 0.04f, 0, sim.depth())) > 0.55f) { ++nearTall; break; }
                }
            r.fold = nearTall >= 2;
        }
        // The ground, on a 2-cell grid: wallows, damp sand, steep slopes, deep water, banks, sand by the pond.
        float maxW = 0;
        int mud = 0, dsand = 0, steep = 0;
        for (int j = 2; j < sim.nz - 2; j += 2)
            for (int i = 2; i < sim.nx - 2; i += 2) {
                const int k = sim.idx(i, j);
                const float w = sim.w[k], h = sim.h[k];
                maxW = std::max(maxW, w);
                if (w > 0.002f) {
                    if (w < 0.006f && sim.dirt[k] > 0.4f) ++mud;   // a shallow puddle on dirt is a wallow too
                    if (!r.bank)
                        for (int o = 0; o < 4; ++o) {
                            const int ii = i + (o == 0 ? 2 : o == 1 ? -2 : 0), jj = j + (o == 2 ? 2 : o == 3 ? -2 : 0);
                            const int kk = sim.idx(ii, jj);
                            if (sim.w[kk] < 0.001f && sim.h[kk] - (h + w) > 0.012f) { r.bank = true; break; }
                        }
                    continue;
                }
                if (sim.dirt[k] > 0.4f && sim.m[k] > 0.85f) ++mud;
                if (sim.dirt[k] < 0.2f && sim.grass[k] < 0.1f && sim.snow[k] < 0.2f && sim.m[k] > 0.45f) {
                    ++dsand;
                    if (!r.sandByPond && waterNear(sim, (i + 0.5f) * dx, (j + 0.5f) * dx, 0.03f)) r.sandByPond = true;
                }
                const float gx = (sim.h[sim.idx(i + 2, j)] - sim.h[sim.idx(i - 2, j)]) / (4 * dx);
                const float gz = (sim.h[sim.idx(i, j + 2)] - sim.h[sim.idx(i, j - 2)]) / (4 * dx);
                if (gx * gx + gz * gz > 0.6f * 0.6f) ++steep;
            }
        const float ca = 4 * dx * dx;
        r.mud = mud * ca; r.dampSand = dsand * ca; r.steep = steep * ca;
        r.deepPond = maxW > 0.012f;
        // Sandcastle towers: peaks standing 2 cm over the ground 3 cm round them, at least 3 cm apart; a moat is water
        // within 6 cm of one.
        std::vector<vec2> peaks;
        const int step = 4, ring = std::max(2, int(0.03f / dx));
        for (int j = ring; j < sim.nz - ring; j += step)
            for (int i = ring; i < sim.nx - ring; i += step) {
                const float h = sim.h[sim.idx(i, j)];
                if (sim.w[sim.idx(i, j)] > 0.001f) continue;
                float around = 0;
                for (int o = 0; o < 8; ++o) {
                    float a = o * 0.785f;
                    around += sim.h[sim.idx(clampi(i + int(std::sin(a) * ring), 0, sim.nx - 1), clampi(j + int(std::cos(a) * ring), 0, sim.nz - 1))];
                }
                if (h - around / 8.f < 0.02f) continue;
                const vec2 at = {(i + 0.5f) * dx, (j + 0.5f) * dx};
                bool apart = true;
                for (const vec2& q : peaks) if ((q.x - at.x) * (q.x - at.x) + (q.y - at.y) * (q.y - at.y) < 0.03f * 0.03f) apart = false;
                if (!apart) continue;
                peaks.push_back(at);
                if (waterNear(sim, at.x, at.y, 0.06f)) r.moat = true;
            }
        r.towers = int(peaks.size());
    }
    // Ring IV: the wild edge.
    {
        const float dx = sim.dx;
        auto near2 = [](float ax, float az, float bx, float bz, float rr) { return (ax - bx) * (ax - bx) + (az - bz) * (az - bz) < rr * rr; };
        std::vector<vec3> ledges;
        for (const Prop& p : c.world->props) if (p.kind == Prop::Ledge && !p.held) ledges.push_back(p.p);
        for (const Prop& p : c.world->props) {
            if (p.held || isMess(p.variant)) continue;
            const bool wet = sim.waterAt(p.p.x, p.p.z) > 0.002f;
            if (p.kind == Prop::HollowLog) { ++r.logs; if (waterNear(sim, p.p.x, p.p.z, 0.10f)) r.logByWater = true; }
            if (p.kind == Prop::Nest) {
                ++r.nests;
                if (waterNear(sim, p.p.x, p.p.z, 0.10f)) r.nestByWater = true;
                for (const vec3& l : ledges) if (near2(p.p.x, p.p.z, l.x, l.z, 0.10f)) r.nestByLedge = true;
            }
            if (p.kind == Prop::Den) {
                ++r.dens;
                if (sim.looseAt(p.p.x, p.p.z) < 0.001f && sim.dirtAt(p.p.x, p.p.z) > 0.4f) r.denOnHard = true;
                const float e = 0.05f;
                float hs = std::max(std::max(sim.sandAt(p.p.x + e, p.p.z), sim.sandAt(p.p.x - e, p.p.z)), std::max(sim.sandAt(p.p.x, p.p.z + e), sim.sandAt(p.p.x, p.p.z - e)));
                if (hs - p.p.y > 0.015f || r.bank) r.denByBank = true;
            }
            if ((p.kind == Prop::Trinket || p.kind == Prop::Keepsake) && wet) r.lostInWater = true;
        }
        for (const PlantedSeed& s : c.world->seeds) if (!s.buried && waterNear(sim, s.x, s.z, 0.06f)) r.seedsByWater = true;
        std::vector<vec2> grownTrees;
        for (const Decor& d : c.world->decor) {
            if (d.state != 0) continue;
            const DecorKind k = DecorKind(d.kind);
            if (k == DecorKind::Lotus) ++r.lotus;
            if (isTree(k) && d.grow >= 0.5f) grownTrees.push_back({d.x, d.z});
            if (isTree(k) && d.grow < 0.5f && r.pond > 0) r.saplingPond = true;
            if (isPlanted(d.kind) && k != DecorKind::Lotus && k != DecorKind::Reed && sim.moistureAt(d.x, d.z) < 0.15f && sim.dirtAt(d.x, d.z) > 0.4f) ++r.thirsty;
        }
        for (const vec2& t : grownTrees)
            for (int o = 0; o < 8 && !r.meadowTrees; ++o) {
                float a = o * 0.785f;
                if (sim.grassAt(clampf(t.x + std::sin(a) * 0.06f, 0, sim.width()), clampf(t.y + std::cos(a) * 0.06f, 0, sim.depth())) > 0.55f) r.meadowTrees = true;
            }
        for (const Visitor& v : list) if (v.resident && speciesDef(v.sp).height >= 0.07f) r.bigResident = true;
        for (const Visitor& v : resting) if (speciesDef(v.sp).height >= 0.07f) r.bigResident = true;
        int hard = 0, shallow = 0, west = 0;
        float maxFlow = 0;
        for (int j = 2; j < sim.nz - 2; j += 2)
            for (int i = 2; i < sim.nx - 2; i += 2) {
                const int k = sim.idx(i, j);
                const float w = sim.w[k], x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
                if (w > 0.0005f && w < 0.004f) ++shallow;
                if (w > 0.002f) { vec2 f = sim.flowAt(x, z); maxFlow = std::max(maxFlow, f.x * f.x + f.y * f.y); continue; }
                if (sim.dirt[k] > 0.4f && sim.grass[k] < 0.1f && sim.m[k] < 0.35f && sim.looseAt(x, z) < 0.0008f) ++hard;
                if (sim.grass[k] > 0.55f && x < sim.width() * 0.25f) ++west;
                if (!r.wallowByPond && sim.dirt[k] > 0.4f && sim.m[k] > 0.85f && waterNear(sim, x, z, 0.08f)) r.wallowByPond = true;
            }
        const float ca = 4 * dx * dx;
        r.hard = hard * ca; r.shallows = shallow * ca; r.tallWest = west * ca;
        r.running = maxFlow > 0.12f * 0.12f;
    }
    // Ring V: far shores.
    {
        const float dx = sim.dx;
        std::vector<vec2> trees;
        for (const Decor& d : c.world->decor) {
            if (d.state != 0) continue;
            const DecorKind k = DecorKind(d.kind);
            if (k == DecorKind::Bamboo && d.grow > 0.5f) ++r.bamboo;
            if (k == DecorKind::Rice) ++r.rice;
            if (isPlanted(d.kind) && d.grow < 0.5f) ++r.young;
            if (isTree(k) && d.grow >= 0.5f) trees.push_back({d.x, d.z});
        }
        // Three trees in a row: the middle one within 3 cm of the line through the other two, each step under 25 cm.
        for (size_t a = 0; a < trees.size() && !r.treesRow; ++a)
            for (size_t b = 0; b < trees.size() && !r.treesRow; ++b)
                for (size_t m = 0; m < trees.size() && !r.treesRow; ++m) {
                    if (a == b || m == a || m == b) continue;
                    const vec2 A = trees[a], B = trees[b], M = trees[m];
                    const float lx = B.x - A.x, lz = B.y - A.y, L = std::sqrt(lx * lx + lz * lz);
                    if (L < 0.08f || L > 0.50f) continue;
                    const float t = ((M.x - A.x) * lx + (M.y - A.y) * lz) / (L * L);
                    const float off = std::fabs((M.x - A.x) * lz - (M.y - A.y) * lx) / L;
                    if (t > 0.2f && t < 0.8f && off < 0.03f) r.treesRow = true;
                }
        for (const Prop& p : c.world->props) {
            if (p.held || isMess(p.variant)) continue;
            const float w = sim.waterAt(p.p.x, p.p.z);
            if ((p.kind == Prop::Stone || p.kind == Prop::PondStones || p.kind == Prop::Ledge) && w > 0.002f) r.rockInWater = true;
            if (p.kind == Prop::Stone && sim.dirtAt(p.p.x, p.p.z) < 0.2f && sim.moistureAt(p.p.x, p.p.z) < 0.3f && w < 0.001f) r.stoneOnSand = true;
            if (p.kind == Prop::Hut || p.kind == Prop::HollowLog) r.hutOrLog = true;
        }
        int paddy = 0, dryLawn = 0, drySand = 0, snow = 0;
        for (int j = 2; j < sim.nz - 2; j += 2)
            for (int i = 2; i < sim.nx - 2; i += 2) {
                const int k = sim.idx(i, j);
                const float w = sim.w[k], x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
                if (w > 0.0008f && w < 0.008f && sim.dirt[k] > 0.3f) ++paddy;
                if (w > 0.001f) continue;
                if (sim.snow[k] > 0.4f) {
                    ++snow;
                    if (!r.snowByWater && waterNear(sim, x, z, 0.06f)) r.snowByWater = true;
                    continue;
                }
                if (sim.grass[k] > 0.25f && sim.m[k] < 0.15f) ++dryLawn;
                if (sim.dirt[k] < 0.2f && sim.grass[k] < 0.1f && sim.rock[k] < 0.001f && sim.m[k] < 0.2f) {
                    ++drySand;
                    if (!r.sandByWaterDry && waterNear(sim, x, z, 0.05f)) r.sandByWaterDry = true;
                }
            }
        const float ca = 4 * dx * dx;
        r.paddy = paddy * ca; r.dryLawn = dryLawn * ca; r.drySand = drySand * ca; r.snow = snow * ca;
    }
    // The legends (2026-11-16): the shrines from the prop tray, the parasol tree, and the events that summon them.
    {
        auto near = [](vec3 a, float x, float z, float rr) { return (a.x - x) * (a.x - x) + (a.z - z) * (a.z - z) < rr * rr; };
        std::vector<vec3> huts, torches, gates;
        for (const Prop& p : c.world->props) {
            if (p.held || isMess(p.variant)) continue;
            const float w = sim.waterAt(p.p.x, p.p.z);
            switch (p.kind) {
                case Prop::Bridge: if (waterNear(sim, p.p.x, p.p.z, 0.06f)) r.bridgeOverWater = true; break;
                case Prop::SteppingStones: ++r.stepping; break;
                case Prop::Spring: ++r.springs; break;
                case Prop::Cucumber: if (w > 0.002f) r.cucumberInWater = true; break;
                case Prop::DishStone: if (w > 0.002f || waterNear(sim, p.p.x, p.p.z, 0.03f)) r.dishInWater = true; break;
                case Prop::Gate: ++r.gates; gates.push_back(p.p); break;
                case Prop::Shrine: ++r.shrines; break;
                case Prop::ScarredTree: ++r.scarredTrees; break;
                case Prop::Hut: huts.push_back(p.p); break;
                case Prop::Torch: torches.push_back(p.p); break;
                default: break;
            }
        }
        for (const vec3& h : huts) for (const vec3& t : torches) if (near(h, t.x, t.z, 0.15f)) r.hutLantern = true;
        for (const Decor& d : c.world->decor) {
            if (d.state != 0) continue;
            if (d.kind == uint8_t(DecorKind::Parasol) && d.grow >= 0.5f) ++r.parasols;
            if (isFlower(d.kind) && d.grow > 0.9f && d.health != 1)
                for (const vec3& g : gates) if (near(g, d.x, d.z, 0.10f)) r.flowerByGate = true;
        }
        for (const Visitor& v : list) r.friends += v.friendly && v.state != Visitor::Leaving ? 1 : 0;
        for (const Visitor& v : resting) r.friends += v.friendly ? 1 : 0;
        r.afterRain = sinceRain_ < 600.f && c.rain < 0.05f;
    }
    reading = r;
    const float cm2 = 1e4f;
    const int n = speciesCount();
    for (int s = 0; s < n; ++s) {
        const SpeciesDef& d = speciesDef(Species(s));
        const float a = d.lureArg;
        bool lure = false;
        switch (d.lure) {
            case Lure::None: case Lure::Critter: lure = false; break;
            case Lure::DampSoil: lure = r.dampSoil * cm2 >= a; break;
            case Lure::SoilDamp: lure = r.soil * cm2 >= a && r.damp * cm2 >= 20.f; break;
            case Lure::LooseSeeds: lure = r.looseSeeds >= int(a); break;
            case Lure::Flowers: lure = r.flowers >= int(a); break;
            case Lure::FlowerPair: lure = r.flowerPair; break;
            case Lure::SickPlant: lure = r.sick > 0; break;
            case Lure::LawnSunbell: lure = r.lawn * cm2 >= a && r.sunbells > 0; break;
            case Lure::TallSeeds: lure = r.tall * cm2 >= a && !c.world->seeds.empty(); break;
            case Lure::PondReed: lure = r.pond * cm2 >= a && r.reeds > 0; break;
            // On a crusted plot (the overgrown start) only loosened soil counts: watered or dug, a third as much.
            case Lure::BareDirt: lure = crustCounts ? r.looseFrac * 100.f >= a * 0.35f : r.soilFrac * 100.f >= a; break;
            case Lure::NightBloom: lure = r.moonflowers >= std::max(1, int(a)); break;
            case Lure::Tree: lure = a < 0 ? r.grownTrees > 0 : a >= 3 ? r.apples > 0 : r.trees[int(a)] > 0; break;   // 0 oak, 1 mulberry, 2 chestnut, 3 apple, -1 any
            case Lure::Sapling: lure = r.saplings > 0; break;
            case Lure::TallWater: lure = r.tall * cm2 >= a && r.pond > 0; break;
            case Lure::TallStone: lure = r.tall * cm2 >= a && r.stones > 0; break;
            case Lure::TwoTall: lure = r.twoTall; break;
            case Lure::DryDirtLawn: lure = r.drySoil * cm2 >= a && r.lawn * cm2 >= 40.f; break;
            case Lure::PondStones: lure = r.pond * cm2 >= a && r.stoneNearPond; break;
            case Lure::WarmSand: lure = r.sand * cm2 >= a && (r.stones > 0 || r.huts > 0); break;
            case Lure::ShrubBloom: lure = r.shrubBlooms > 0; break;
            case Lure::HutResidents: lure = r.huts > 0 && r.residents >= int(a); break;
            case Lure::Perch: lure = r.grownTrees + r.lanternPosts + r.perches + r.nestBoxes > 0; break;
            case Lure::LeafPile: lure = r.leafPiles > 0; break;
            case Lure::TreePond: lure = r.treeNearPond; break;
            case Lure::Trinkets: lure = r.trinkets >= std::max(1, int(a)); break;
            case Lure::Hut: lure = r.huts > 0; break;
            case Lure::Residents: lure = r.residents >= int(a); break;
            case Lure::FlowerKinds: lure = r.flowerKinds >= int(a); break;
            case Lure::PondReedClean: lure = r.pond * cm2 >= a && r.reeds >= 2; break;
            case Lure::FencedYard: lure = r.yard; break;
            case Lure::DeepPond: lure = r.pond * cm2 >= a && r.deepPond; break;
            case Lure::DampSand: lure = r.dampSand * cm2 >= a; break;
            case Lure::LawnHut: lure = r.lawn * cm2 >= a && r.huts > 0; break;
            case Lure::TreesLeaves: lure = r.grownTrees >= 2 && r.leafPiles > 0; break;
            case Lure::Rock: lure = r.ledges > 0 || r.steep * cm2 >= a; break;
            case Lure::Slope: lure = r.steep * cm2 >= a; break;
            case Lure::Keepsake: lure = r.keepsakesBuried > 0; break;
            case Lure::Damp: lure = r.damp * cm2 >= a; break;
            case Lure::RoostFruit: lure = (r.huts > 0 || r.grownTrees > 0) && r.apples > 0; break;
            case Lure::TreesApart: lure = r.treesApart; break;
            case Lure::Bank: lure = r.pond * cm2 >= a && r.bank; break;
            case Lure::Castle: lure = r.towers >= std::max(1, int(a)) && r.moat; break;
            case Lure::Tall: lure = r.tall * cm2 >= a; break;
            case Lure::Lawn: lure = r.lawn * cm2 >= a; break;
            case Lure::Hard: lure = r.hard * cm2 >= a; break;
            case Lure::SeedsWater: lure = r.seedsByWater; break;
            case Lure::TallHut: lure = r.tall * cm2 >= a && r.huts > 0; break;
            case Lure::WiltMeadow: lure = r.sick > 0 && r.tall * cm2 >= a; break;
            case Lure::BigFruit: lure = r.bigResident && r.apples > 0; break;
            case Lure::FruitTrees: lure = r.apples >= std::max(1, int(a)) && r.shrubBlooms > 0; break;
            case Lure::LedgeOpen: lure = r.ledges > 0; break;
            case Lure::BigPond: lure = r.pond * cm2 >= a && (r.bank || r.stoneNearPond); break;
            case Lure::Shallows: lure = r.shallows * cm2 >= a; break;
            case Lure::Running: lure = r.running; break;
            case Lure::LostInWater: lure = r.lostInWater; break;
            case Lure::TallEdge: lure = r.tallWest * cm2 >= a; break;
            case Lure::BigPondThirsty: lure = r.pond * cm2 >= a && r.thirsty > 0; break;
            case Lure::WallowPond: lure = r.wallowByPond; break;
            case Lure::Pond: lure = r.pond * cm2 >= a; break;
            case Lure::Bamboo: lure = r.bamboo >= std::max(1, int(a)); break;
            case Lure::TreesRow: lure = r.treesRow; break;
            case Lure::Paddy: lure = r.paddy * cm2 >= a && r.rice > 0; break;
            case Lure::FadedBed: lure = r.plants >= int(a) && r.sick > 0; break;
            case Lure::DrySand: lure = r.drySand * cm2 >= a; break;
            case Lure::SandByWaterDry: lure = r.sandByWaterDry; break;
            case Lure::RockInWater: lure = r.rockInWater; break;
            case Lure::SnowWater: lure = r.snowByWater; break;
            case Lure::DryLawn: lure = r.dryLawn * cm2 >= a; break;
            case Lure::SandSprouts: lure = r.drySand * cm2 >= a && r.young > 0; break;
            case Lure::Snow: lure = r.snow * cm2 >= a; break;
            case Lure::Lanterns: lure = lanterns >= int(a); break;
            case Lure::Parasol: lure = r.parasols > 0; break;
            case Lure::AfterRain: lure = r.afterRain; break;
            case Lure::Cucumber: lure = r.cucumberInWater; break;
            case Lure::Troubles: lure = r.sick >= std::max(1, int(a)); break;
            case Lure::Friends: lure = r.friends >= int(a); break;
            case Lure::FlowerGate: lure = r.flowerByGate; break;
            case Lure::Young: lure = r.young >= std::max(1, int(a)); break;
        }
        // Some come only once a friend of theirs lives here (the fox and the Cloverbun, the bear and the Bee).
        if (lure && !d.with.empty()) {
            const Species w = speciesByKey(d.with.c_str());
            bool here = false;
            for (const Visitor& v : list) here |= v.sp == w && v.resident;
            for (const Visitor& v : resting) here |= v.sp == w;
            lure = here;
        }
        const float b = d.stayArg;
        bool stay = false;
        switch (d.stay) {
            case Stay::None: case Stay::Critter: stay = false; break;
            case Stay::Same: stay = lure; break;
            case Stay::Shade: stay = r.shade > 0; break;
            case Stay::Soil: stay = r.soil * cm2 >= b; break;
            case Stay::Hut: stay = r.huts > 0; break;
            case Stay::Flowers: stay = r.flowers >= int(b); break;
            case Stay::Plants: stay = r.plants >= int(b); break;
            case Stay::Lawn: stay = r.lawn * cm2 >= b; break;
            case Stay::Tall: stay = r.tall * cm2 >= b; break;
            case Stay::Pond: stay = r.pond * cm2 >= b; break;
            case Stay::Moonflowers: stay = r.moonflowers >= int(b); break;
            case Stay::Tree: stay = r.grownTrees > 0; break;
            case Stay::Reeds: stay = r.reeds >= int(b); break;
            case Stay::FlowerKinds: stay = r.flowerKinds >= int(b); break;
            case Stay::Stone: stay = r.stones + r.pondStones > 0; break;
            case Stay::LeafPile: stay = r.leafPiles > 0 || (b > 0 && r.huts > 0); break;   // arg 1: a hut will do too
            case Stay::Hollow: stay = r.trees[0] + r.trees[2] + r.nestBoxes > 0; break;    // a grown oak or chestnut, or a nest box
            case Stay::Perch: stay = r.grownTrees + r.perches + r.nestBoxes > 0; break;
            case Stay::PerchFlowers: stay = r.perchNearFlowers; break;
            case Stay::Coop: stay = r.coops > 0 || r.huts > 0; break;
            case Stay::PondLawn: stay = r.pond * cm2 >= b && r.lawn * cm2 >= b; break;
            case Stay::TreeLawn: stay = r.treeOnLawn; break;
            case Stay::Mud: stay = r.mud * cm2 >= b; break;
            case Stay::Fold: stay = r.fold; break;
            case Stay::Ledge: stay = r.ledges > 0; break;
            case Stay::HutFence: stay = r.hutByFence; break;
            case Stay::TroughHut: stay = r.troughByHut; break;
            case Stay::CastleKeep: stay = r.towers > 0; break;
            case Stay::SandBank: stay = r.sandByPond; break;
            case Stay::Den: stay = r.denOnHard; break;
            case Stay::DenBank: stay = r.dens > 0 && r.denByBank; break;
            case Stay::LogWater: stay = r.logByWater; break;
            case Stay::MeadowTrees: stay = r.meadowTrees; break;
            case Stay::LedgeNest: stay = r.nestByLedge; break;
            case Stay::NestWater: stay = r.nestByWater; break;
            case Stay::ShallowsStay: stay = r.shallows * cm2 >= b; break;
            case Stay::SaplingPond: stay = r.saplingPond; break;
            case Stay::Bank: stay = r.bank; break;
            case Stay::Lotus: stay = r.lotus > 0; break;
            case Stay::DeepPond: stay = r.deepPond; break;
            case Stay::FruitTree: stay = r.apples > 0 || r.grownTrees > 0; break;
            case Stay::BambooStay: stay = r.bamboo > 0; break;
            case Stay::PaddyStay: stay = r.paddy * cm2 >= b; break;
            case Stay::Thicket: stay = r.bamboo > 0 || r.shrubBlooms >= 2; break;
            case Stay::Sand: stay = r.drySand * cm2 >= b; break;
            case Stay::SnowWaterStay: stay = r.snowByWater; break;
            case Stay::HutLog: stay = r.hutOrLog; break;
            case Stay::StoneSand: stay = r.stoneOnSand; break;
            case Stay::SnowStay: stay = r.snow * cm2 >= b; break;
            case Stay::RockWaterStay: stay = r.rockInWater; break;
            case Stay::Bridge: stay = r.bridgeOverWater && r.deepPond; break;
            case Stay::Stepping: stay = r.stepping > 0; break;
            case Stay::Spring: stay = r.springs > 0; break;
            case Stay::HutLantern: stay = r.hutLantern; break;
            case Stay::DishStone: stay = r.dishInWater; break;
            case Stay::Gate: stay = r.gates > 0; break;
            case Stay::Shrine: stay = r.shrines > 0; break;
            case Stay::ScarredTree: stay = r.scarredTrees > 0; break;
        }
        lureMet[size_t(s)] = lure;
        stayMet[size_t(s)] = stay;
    }
    writeGuide();
}

// The guide card. Short by default (2026-11-18: the whole list after Pottle settled was too much): the lanterns, who
// lives here on one line, then the next three to come, nearest to ready first, each with only what it still needs.
// GUIDE pressed again shows the whole list: every open kind that is here, on its way, or close.
void Visitors::writeGuide() {
    std::string s = trf("guide.lanterns", {std::to_string(lanterns), std::to_string(ring)});
    if (!resting.empty()) { s += "\n"; s += trf("guide.house", {std::to_string(resting.size())}); }
    if (tableFull()) {
        bool waiting = false;
        for (int k = 0; k < speciesCount() && k < int(lureMet.size()); ++k)
            waiting |= lureMet[size_t(k)] && kindOpenNow(k) && count(Species(k)) == 0;
        if (waiting) { s += "\n"; s += tr("guide.full"); }
    }
    s += "\n";
    const int n = speciesCount();
    auto hereOf = [&](int k) {
        const Visitor* here = nullptr;
        for (const Visitor& v : list) if (v.sp == Species(k) && v.state != Visitor::Leaving) here = &v;
        return here;
    };
    auto open = [&](int k) {
        const SpeciesDef& d = speciesDef(Species(k));
        return kindOpenNow(k) && d.lure != Lure::None && d.lure != Lure::Critter && size_t(k) < lureMet.size();
    };
    if (!guideFull) {
        std::string living;
        for (int k = 0; k < n; ++k) {
            if (!open(k)) continue;
            const Visitor* here = hereOf(k);
            if (!here || !here->resident) continue;
            if (!living.empty()) living += ", ";
            living += tr(speciesDef(Species(k)).text.c_str());
        }
        if (!living.empty()) { s += "\n"; s += trf("guide.livehere", {living}); s += "\n"; }
        // The next to come: not living here yet, the most wants met first (then the order of the table).
        std::vector<std::pair<int, int>> next;   // (score, kind)
        for (int k = 0; k < n; ++k) {
            if (!open(k)) continue;
            const Visitor* here = hereOf(k);
            if (here && here->resident) continue;
            next.push_back({(lureMet[size_t(k)] ? 2 : 0) + (stayMet[size_t(k)] ? 1 : 0) + (here ? 4 : 0), k});
        }
        std::stable_sort(next.begin(), next.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        guideKinds.clear();
        for (size_t q = 0; q < next.size() && q < 3; ++q) guideKinds.push_back(next[q].second);
        if (!next.empty()) { s += "\n"; s += tr("guide.next"); s += "\n"; }
        for (size_t q = 0; q < next.size() && q < 3; ++q) {
            const int k = next[q].second;
            const SpeciesDef& d = speciesDef(Species(k));
            const Visitor* here = hereOf(k);
            s += "\n";
            s += tr(d.text.c_str());
            const char* note = !here ? (lureMet[size_t(k)] ? "guide.coming" : nullptr) : here->spirit > 0.5f ? "guide.wisp" : "guide.here";
            if (note) { s += "  "; s += tr(note); }
            s += "\n ";
            s += trf("guide.needs", {tr((d.text + (lureMet[size_t(k)] ? ".stay" : ".lure")).c_str())});
            s += "\n";
        }
        s += "\n";
        s += tr("guide.more");
        guide = s;
        return;
    }
    int shown = 0;
    for (int k = 0; k < n && shown < 9; ++k) {
        const SpeciesDef& d = speciesDef(Species(k));
        if (!kindOpenNow(k) || d.lure == Lure::None || d.lure == Lure::Critter) continue;
        if (size_t(k) >= lureMet.size()) break;
        const Visitor* here = hereOf(k);
        const bool lure = lureMet[size_t(k)], stay = stayMet[size_t(k)];
        s += "\n";
        s += tr(d.text.c_str());
        const char* note = !here ? (lure ? "guide.coming" : nullptr)
                                 : here->friendly ? "guide.friend" : here->resident ? (here->grey > 0.3f ? "guide.grey" : "guide.resident")
                                 : here->spirit > 0.5f ? "guide.wisp" : "guide.here";
        if (note) { s += "  "; s += tr(note); }
        s += "\n";
        s += lure ? " + " : " - ";
        s += tr((d.text + ".lure").c_str());
        s += "\n";
        s += stay ? " + " : " - ";
        s += tr((d.text + ".stay").c_str());
        s += "\n";
        ++shown;
    }
    s += "\n";
    s += tr("guide.less");
    guide = s;
}

// ---------------- Where each kind likes to be ----------------
bool Visitors::likes(Species s, const SandSim& sim, float x, float z) const {
    if (x < 0.012f || z < 0.012f || x > sim.width() - 0.012f || z > sim.depth() - 0.012f) return false;
    const SpeciesDef& d = speciesDef(s);
    if (crowd > 0) return needs::walkable(sim, x, z);
    float g = sim.grassAt(x, z), w = sim.waterAt(x, z);
    if (d.gait == Gait::Fly) return w < 0.02f;
    switch (d.lure) {
        case Lure::DampSoil: case Lure::SoilDamp: case Lure::BareDirt:
            return needs::walkable(sim, x, z) && w < 0.003f && (sim.dirtAt(x, z) > 0.3f || sim.moistureAt(x, z) > 0.4f);
        case Lure::LawnSunbell: return needs::walkable(sim, x, z) && g > 0.25f && w < 0.001f;
        case Lure::TallSeeds: return needs::walkable(sim, x, z) && g > 0.5f;
        case Lure::PondReed: {
            if (w > 0.012f) return false;
            float e = 0.025f;
            return sim.waterAt(clampf(x + e, 0, sim.width()), z) > 0.003f || sim.waterAt(clampf(x - e, 0, sim.width()), z) > 0.003f ||
                   sim.waterAt(x, clampf(z + e, 0, sim.depth())) > 0.003f || sim.waterAt(x, clampf(z - e, 0, sim.depth())) > 0.003f || w > 0.002f;
        }
        default: return needs::walkable(sim, x, z) && w < 0.002f;
    }
}

bool Visitors::pick(Species s, const SandSim& sim, vec2 from, float within, vec2& out) {
    // Somewhere it likes, and not inside a tree or a prop (fliers mind only the tall things).
    const SpeciesDef& d = speciesDef(s);
    const float need = std::max(0.008f, 0.30f * d.height) + 0.003f;
    for (int k = 0; k < 40; ++k) {
        float x = rng_.range(0.015f, sim.width() - 0.015f), z = rng_.range(0.015f, sim.depth() - 0.015f);
        if (k < 28 && (x - from.x) * (x - from.x) + (z - from.y) * (z - from.y) > within * within) continue;
        if (obs_ && k < 36 && obs_->clearance({x, z}, d.gait == Gait::Fly) < need) continue;
        if (likes(s, sim, x, z)) { out = {x, z}; return true; }
    }
    return false;
}

void Visitors::spawn(Species s, const SandSim& sim) {
    vec2 to;
    if (!pick(s, sim, {sim.width() * 0.5f, sim.depth() * 0.5f}, 10.f, to)) return;
    // It comes in over the nearest edge to where it is headed, at a spot whose ground will hold it (not snow, rock or
    // water at the edge, where it would stand stuck), sliding along the edge or trying the next nearest if it must.
    const SpeciesDef& sd = speciesDef(s);
    const bool anyGround = sd.gait == Gait::Fly || sd.lure == Lure::PondReed;
    const float e = 0.012f, W = sim.width(), D = sim.depth();
    vec2 from = to;
    float bestD = 1e9f;
    for (int side = 0; side < 4; ++side)
        for (int k = 0; k < 7; ++k) {
            const float off = k == 0 ? 0.f : (k % 2 ? 1.f : -1.f) * 0.03f * float((k + 1) / 2);
            const vec2 c = side == 0 ? vec2{e, clampf(to.y + off, e, D - e)} : side == 1 ? vec2{W - e, clampf(to.y + off, e, D - e)}
                         : side == 2 ? vec2{clampf(to.x + off, e, W - e), e} : vec2{clampf(to.x + off, e, W - e), D - e};
            const float dd = std::sqrt((c.x - to.x) * (c.x - to.x) + (c.y - to.y) * (c.y - to.y));
            if (dd >= bestD || (!anyGround && !needs::walkable(sim, c.x + (side == 0 ? 0.004f : side == 1 ? -0.004f : 0.f), c.y + (side == 2 ? 0.004f : side == 3 ? -0.004f : 0.f)))) continue;
            bestD = dd;
            from = c;
        }
    Visitor v;
    v.sp = s;
    v.p = {from.x, sim.sandAt(from.x, from.y), from.y};
    v.target = to;
    v.yaw = std::atan2(to.x - from.x, to.y - from.y);
    v.size = rng_.range(0.92f, 1.08f);
    v.jobIn = rng_.range(15.f, 30.f);
    list.push_back(v);
    ++arrivals;
    lastEventSp = s;
    LOGI("Visitor: a %s wisp arrives", speciesDef(s).key.c_str());
}

void Visitors::watch(Species s, const SandSim& sim) {
    const size_t before = list.size();
    const int arrivalsWas = arrivals;
    spawn(s, sim);
    arrivals = arrivalsWas;   // noticing is not arriving
    if (list.size() == before) {
        Visitor v;
        v.sp = s;
        const float x = rng_.range(0.05f, sim.width() - 0.05f);
        v.p = {x, sim.sandAt(x, 0.012f), 0.012f};   // the far edge
        v.target = {x, sim.depth() * 0.5f};
        v.size = rng_.range(0.92f, 1.08f);
        v.jobIn = rng_.range(15.f, 30.f);
        list.push_back(v);
    }
    Visitor& v = list.back();
    v.state = Visitor::Watch;
    v.home = {v.p.x, v.p.z};   // where it will step in
    const float W = sim.width(), D = sim.depth(), o = 0.010f;   // on the rim's lip, where the side cannot hide it
    v.glide = 1;
    if (int(s) == noticeFromKind) {
        // It noticed from right here (under the stone just lifted): the patch it wants is a little way in from it, and
        // it slips to the nearest stretch of rim first, where the player can see it.
        const vec2 nf = {noticeFrom.x, noticeFrom.z};
        vec2 to;
        bool found = false;
        for (int k = 0; k < 60 && !found; ++k) {
            const float a = rng_.range(-kPi, kPi), r = 0.06f * std::sqrt(rng_.range(0.f, 1.f)) + (k > 30 ? 0.03f : 0.f);
            const float x = clampf(nf.x + 0.09f + std::sin(a) * r, 0.055f, W - 0.055f), z = clampf(nf.y - 0.05f + std::cos(a) * r, 0.055f, D - 0.055f);   // the whole ring on the soil
            if (!likes(s, sim, x, z) || (obs_ && obs_->clearance({x, z}, false) < 0.02f)) continue;
            to = {x, z};
            found = true;
        }
        if (found || pick(s, sim, nf, 0.14f, to)) v.target = to;
        const float dl = nf.x, dr = W - nf.x, df = nf.y, dn = D - nf.y, mm = std::min(std::min(dl, dr), std::min(df, dn));
        v.home = mm == dl ? vec2{0.012f, nf.y} : mm == dr ? vec2{W - 0.012f, nf.y} : mm == df ? vec2{nf.x, 0.012f} : vec2{nf.x, D - 0.012f};
        v.flyFrom = noticeFrom + vec3(0, 0.004f, 0);
        v.glide = 0;
        noticeFromKind = -1;
    }
    vec2 out = v.home;
    const float dl = v.home.x, dr = W - v.home.x, df = v.home.y, dn = D - v.home.y, m = std::min(std::min(dl, dr), std::min(df, dn));
    // It waits on the soil's lip just inside the stones, both feet on the ground (2026-11-19: on the stones it read as hovering).
    if (m == dl) out.x = 0.018f; else if (m == dr) out.x = W - 0.018f; else if (m == df) out.y = 0.018f; else out.y = D - 0.018f;
    v.watchAt = {out.x, sim.sandAt(clampf(v.home.x, 0.f, W), clampf(v.home.y, 0.f, D)) + 0.004f, out.y};
    v.p = v.glide < 1 ? v.flyFrom : v.watchAt;
    v.yaw = std::atan2(v.target.x - out.x, v.target.y - out.y);
    ++notices;
    lastEventSp = s;
    LOGI("Visitor: the %s notices the garden and waits at the edge", speciesDef(s).key.c_str());
}

Visitor* Visitors::placeResident(Species s, const SandSim& sim, vec2 at, float trust) {
    Visitor v;
    v.sp = s;
    at.x = clampf(at.x, 0.015f, sim.width() - 0.015f); at.y = clampf(at.y, 0.015f, sim.depth() - 0.015f);
    v.p = {at.x, sim.sandAt(at.x, at.y), at.y};
    v.target = at;
    v.home = at;
    v.state = Visitor::Idle;
    v.spirit = 0;
    v.resident = true;
    v.trust = trust;
    v.friendly = trust >= 1.f;
    v.yaw = rng_.range(-kPi, kPi);
    v.jobIn = rng_.range(10.f, 30.f);
    list.push_back(v);
    return &list.back();
}

// The crowd benchmark's members appear where they will live, most of them bloomed, a fifth still spirits.
// crowdMix 1: every kind with a model in turn (a stride through the table, so the first fifty span all the rings),
// leaving out the burrowing critters, which the Creatures list keeps.
void Visitors::spawnCrowd(const SandSim& sim) {
    Species pottle = speciesByKey("snail");
    if (crowdMix) {
        const int n = speciesCount();
        for (int tries = 0; tries < n; ++tries) {
            const Species s = Species((crowdNext_++ * 37) % n);
            if (speciesDef(s).model && speciesDef(s).lure != Lure::Critter) { pottle = s; break; }
        }
    }
    if (pottle == kNoSpecies) return;
    vec2 to;
    int nb[4];
    for (int tries = 0; tries < 12; ++tries) {
        if (!pick(pottle, sim, {sim.width() * 0.5f, sim.depth() * 0.5f}, 10.f, to)) return;
        if (nearby(to.x, to.y, 0.045f, nb, 4) == 0) break;
    }
    Visitor v;
    v.sp = pottle;
    v.p = {to.x, sim.sandAt(to.x, to.y), to.y};
    v.target = to;
    v.yaw = rng_.range(-kPi, kPi);
    v.state = Visitor::Idle;
    v.wait = rng_.range(0.5f, 6.f);
    v.size = rng_.range(0.78f, 1.22f);
    v.social = rng_.range(2.f, 20.f);
    v.spirit = list.size() % 5 == 4 ? 1.f : 0.f;
    list.push_back(v);
    buildGrid(sim);
}

void Visitors::buildGrid(const SandSim& sim) {
    gw_ = int(sim.width() / kGridCell) + 1;
    gh_ = int(sim.depth() / kGridCell) + 1;
    cellStart_.assign(size_t(gw_) * gh_ + 1, 0);
    cellItems_.resize(list.size());
    auto cell = [&](const Visitor& v) {
        int i = std::min(gw_ - 1, std::max(0, int(v.p.x / kGridCell))), j = std::min(gh_ - 1, std::max(0, int(v.p.z / kGridCell)));
        return j * gw_ + i;
    };
    for (const Visitor& v : list) ++cellStart_[size_t(cell(v)) + 1];
    for (size_t k = 1; k < cellStart_.size(); ++k) cellStart_[k] += cellStart_[k - 1];
    std::vector<int>& fill = gridFill_;
    fill.assign(cellStart_.begin(), cellStart_.end() - 1);
    for (size_t n = 0; n < list.size(); ++n) cellItems_[size_t(fill[size_t(cell(list[n]))]++)] = int(n);
}

int Visitors::nearby(float x, float z, float r, int* out, int cap) const {
    if (gw_ == 0 || cellItems_.size() != list.size()) return 0;
    int i0 = std::max(0, int((x - r) / kGridCell)), i1 = std::min(gw_ - 1, int((x + r) / kGridCell));
    int j0 = std::max(0, int((z - r) / kGridCell)), j1 = std::min(gh_ - 1, int((z + r) / kGridCell));
    int n = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i)
            for (int k = cellStart_[size_t(j) * gw_ + i]; k < cellStart_[size_t(j) * gw_ + i + 1]; ++k) {
                const Visitor& o = list[size_t(cellItems_[size_t(k)])];
                float dx = o.p.x - x, dz = o.p.z - z;
                if (dx * dx + dz * dz <= r * r && n < cap) out[n++] = cellItems_[size_t(k)];
            }
    return n;
}

// Greetings: two that are standing about near each other turn to face, one is glad, and the other answers.
void Visitors::meet(CritterCtx& c) {
    int nb[12];
    for (size_t n = 0; n < list.size(); ++n) {
        Visitor& v = list[n];
        v.social -= c.dt;
        if (v.cheerIn > 0) { v.cheerIn -= c.dt; if (v.cheerIn <= 0) v.cheer = 1; }
        if (v.social > 0 || v.state != Visitor::Idle) continue;
        int k = nearby(v.p.x, v.p.z, 0.075f, nb, 12);
        Visitor* best = nullptr;
        float bestD = 1e9f;
        for (int q = 0; q < k; ++q) {
            Visitor& o = list[size_t(nb[q])];
            if (&o == &v || o.social > 0 || (o.state != Visitor::Idle && o.state != Visitor::Eat)) continue;
            float d = length(o.p - v.p);
            if (d < bestD) { bestD = d; best = &o; }
        }
        if (!best) { v.social = 1.5f; continue; }
        Visitor& o = *best;
        v.faceYaw = std::atan2(o.p.x - v.p.x, o.p.z - v.p.z);
        o.faceYaw = std::atan2(v.p.x - o.p.x, v.p.z - o.p.z);
        v.faceFor = o.faceFor = 3.f;
        v.wait = std::max(v.wait, v.t + 3.f);
        o.wait = std::max(o.wait, o.t + 3.5f);
        v.cheerIn = 0.5f;
        o.cheerIn = 1.3f;
        v.social = rng_.range(16.f, 34.f);
        o.social = rng_.range(16.f, 34.f);
        ++greetings;
    }
}

// The first, gentle trouble: now and then at dawn one grown plant is blighted (yellowed). Blight left two days kills
// the plant. The Ladybird is drawn by it and clears it.
void Visitors::blight(CritterCtx& c) {
    std::vector<Decor*> grown, sick;
    for (Decor& d : c.world->decor) {
        if (d.state != 0 || !isPlanted(d.kind) || d.kind == uint8_t(DecorKind::Reed)) continue;
        if (d.health == 1) sick.push_back(&d);
        else if (d.health == 0 && d.grow > 0.95f) grown.push_back(&d);
    }
    for (Decor* d : sick) {
        // tint carries how long it has been sick: 0.6 on the first day, 0.45 on the second; then it dies.
        if (keepSick) continue;
        if (d->tint < 0.5f) { d->state = 1; d->health = 0; LOGI("Garden: a blighted plant dies"); }
        else d->tint = 0.45f;
    }
    if (grown.size() >= 4 && rng_.range(0.f, 1.f) < 0.6f && troublesOn) {
        Decor* d = grown[size_t(rng_.range(0.f, float(grown.size()) - 0.01f))];
        d->health = 1;
        d->tint = 0.6f;
        LOGI("Garden: a plant is blighted");
    }
    ++c.world->version;
}

void Visitors::update(CritterCtx& c) {
    const SandSim& sim = *c.sim;
    const double t0 = nowSeconds();
    const int n = speciesCount();
    if (int(arriveIn_.size()) != n) clear();
    buildGrid(sim);
    obs_ = &c.world->obstacles;
    routeBudget_ = ++routeTick_ % 3 == 0 ? 1 : 0;   // one search for a way round every third frame at most
    // The Lantern House stands on the bench, off the plot; should it ever stand over the plot, they walk round it.
    if (c.house) {
        vec3 mid{0, 0, 0};
        for (int k = 0; k < CritterCtx::kHouseSlots; ++k) mid += c.houseSlot[k] * (1.f / CritterCtx::kHouseSlots);
        c.world->obstacles.setHouse(true, {mid.x, mid.z}, 0.065f);
    } else {
        c.world->obstacles.setHouse(false, {0, 0}, 0);
    }
    markPerches(c);
    // Hands back after a while away: the Oakling sings and the beds round its tree perk up (its job, now).
    if (c.hand[0].valid || c.hand[1].valid) {
        if (handsAway_ > 45.f)
            for (Visitor& v : list)
                if (v.resident && speciesDef(v.sp).craft == Craft::Perk) { v.jobIn = 0; v.cheer = 1; }
        handsAway_ = 0;
    } else {
        handsAway_ += c.dt;
    }
    // The Owl's silver drops glitter where help is needed, until it has been given.
    for (size_t k = 0; k < marks.size();) {
        Mark& m = marks[k];
        m.left -= c.dt;
        bool fixed = m.left <= 0;
        vec3 at = {m.at.x, sim.sandAt(m.at.x, m.at.y) + 0.02f, m.at.y};
        if (m.who >= 0) {
            const Visitor* r = nullptr;
            for (const Visitor& o : list) if (o.sp == Species(m.who) && o.resident) r = &o;
            if (!r || r->grey < 0.05f) fixed = true;
            else at = r->p + vec3(0, speciesDef(r->sp).height * r->size + 0.012f, 0);
        } else if (m.plant >= 0) {
            bool still = false;
            for (const Decor& d : c.world->decor)
                if (d.state == 0 && std::fabs(d.x - m.at.x) < 0.002f && std::fabs(d.z - m.at.y) < 0.002f)
                    still = m.plant == 1 ? d.health == 1 : sim.moistureAt(d.x, d.z) < 0.3f;
            fixed |= !still;
        }
        if (fixed) { marks.erase(marks.begin() + long(k)); continue; }
        if (std::fmod(c.time + float(k) * 0.37f, 0.6f) < c.dt) glitter(c, at, 0xe8eef8, 2);
        ++k;
    }
    if (crowd > 0) {
        noLeaving = true;
        const Species pottle = speciesByKey("snail");
        for (int add = 0; add < 4 && (crowdMix ? int(list.size()) : count(pottle)) < crowd; ++add) spawnCrowd(sim);
        spookIn_ -= c.dt;
        if (spookIn_ <= 0 && !list.empty()) {
            list[size_t(rng_.range(0.f, float(list.size()) - 0.01f))].spook = true;
            spookIn_ = rng_.range(4.f, 9.f);
        }
    }
    // Lanterns and the open ring.
    int res = critterHomes;
    for (const Visitor& v : list) res += v.resident && v.state != Visitor::Leaving ? 1 : 0;
    res += int(resting.size());   // asleep in the Lantern House, still lit
    lanterns = res;
    ring = openRing(lanterns);
    // Dawn: guests that never settled go home, and the garden may have a trouble.
    if (wasNight_ && !c.night) {
        ++dawns_;
        for (Visitor& v : list)
            if (!v.resident && v.state != Visitor::Leaving && v.state != Visitor::Watch && !noLeaving && !(v.fed && v.sp < stayMet.size() && stayMet[v.sp])) {   // a fed guest with its home stays
                v.state = Visitor::Leaving; v.target = {v.p.x < sim.width() * 0.5f ? 0.f : sim.width(), v.p.z}; }
        blight(c);
    }
    wasNight_ = c.night;
    dryFor_ = c.rain < 0.05f ? dryFor_ + c.dt : 0.f;
    sinceRain_ = c.rain > 0.2f ? 0.f : sinceRain_ + c.dt;
    clock_ += c.dt;
    clockAll_ += c.dt;
    if (clock_ > 2.f) { clock_ = 0; measure(c); }
    // Arrivals: a kind whose ring is open, whose lure is met and that has a body to show comes as a wisp: within half
    // a minute of the lure being met, sooner at dusk and in rain.
    const bool dusk = c.hour > 17.5f && c.hour < 20.5f;
    // Homes the Silk Moth has lined draw new residents sooner (while the home is still there).
    float silk = 0;
    for (const vec2& l : lined)
        for (const Prop& p : c.world->props)
            if (!p.held && (p.p.x - l.x) * (p.p.x - l.x) + (p.p.z - l.y) * (p.p.z - l.y) < 0.02f * 0.02f) { silk += 1; break; }
    // The gap between arrivals runs twice as fast at dusk and with lined homes (the Silk Moth).
    const float hurry = (dusk ? 2.f : 1.f) * (1.f + 0.5f * std::min(silk, 2.f));
    nextArrival = std::max(0.f, nextArrival - c.dt * hurry);
    eaten.clear();
    eatenSeeds.clear();
    // Notice (the gardener's path): kinds whose level is reached and whose notice want is met come to wait at the edge,
    // at most maxWatch at once; those whose visit wants are met first, then the order of the table.
    if (levelGate && crowd <= 0 && !(early() && guestHere())) {
        // A watcher whose kind closed again (a test, a level table change) slips away.
        for (Visitor& v : list)
            if (v.state == Visitor::Watch && !kindOpenNow(int(v.sp))) v.gone = true;
        if (watching() >= maxWatch) {
            int readyKind = -1;
            for (int k = 0; k < n && readyKind < 0; ++k)
                if (lureMet[size_t(k)] && kindOpenNow(k) && visitOpenNow(k) && count(Species(k)) == 0 && hasBody(Species(k), c) &&
                    speciesDef(Species(k)).lure != Lure::None && speciesDef(Species(k)).lure != Lure::Critter && (!onlyRing || speciesDef(Species(k)).ring == onlyRing))
                    readyKind = k;
            if (readyKind >= 0)
                for (Visitor& v : list)
                    if (v.state == Visitor::Watch && !lureMet[v.sp] && int(v.sp) != preferKind) {
                        v.gone = true;
                        LOGI("Visitor: the %s slips away from the edge to make room for the %s", speciesDef(v.sp).key.c_str(), speciesDef(Species(readyKind)).key.c_str());
                        break;
                    }
            list.erase(std::remove_if(list.begin(), list.end(), [](const Visitor& v) { return v.gone && v.state == Visitor::Watch; }), list.end());
        }
        // Who may notice: kinds whose wants are met first, then the one that waited at the rim least recently (a kind
        // that has never waited first), so new kinds get their turn.
        if (int(watchedAt_.size()) != n) watchedAt_.assign(size_t(n), -1e9f);
        auto candidate = [&](int k) {
            const SpeciesDef& d = speciesDef(Species(k));
            return kindOpenNow(k) && !(onlyRing && d.ring != onlyRing) && count(Species(k)) == 0 && int(list.size()) < kMax && hasBody(Species(k), c) &&
                   d.lure != Lure::None && d.lure != Lure::Critter;
        };
        int fresh = -1;   // a kind that has never waited
        for (int k = 0; k < n && fresh < 0; ++k) if (candidate(k) && watchedAt_[size_t(k)] < -1e8f) fresh = k;
        if (fresh >= 0 && watching() >= maxWatch) {
            // Turns at the rim: the longest-waiting wisp nobody has helped (not the pinned one) steps back after 45 s.
            Visitor* old = nullptr;
            for (Visitor& v : list)
                if (v.state == Visitor::Watch && !lureMet[v.sp] && int(v.sp) != preferKind && v.t > 45.f && (!old || v.t > old->t)) old = &v;
            if (!old)   // all have their wants met but wait for the guest slot: the longest one steps back after 90 s
                for (Visitor& v : list)
                    if (v.state == Visitor::Watch && int(v.sp) != preferKind && v.t > 90.f && (!old || v.t > old->t)) old = &v;
            if (old) {
                LOGI("Visitor: the %s steps back from the edge (its turn is over for now)", speciesDef(old->sp).key.c_str());
                old->gone = true;
                list.erase(std::remove_if(list.begin(), list.end(), [](const Visitor& v) { return v.gone && v.state == Visitor::Watch; }), list.end());
            }
        }
        while (watching() < maxWatch) {
            int pickK = -1;
            for (int k = 0; k < n; ++k) {
                if (!candidate(k)) continue;
                if (pickK < 0) { pickK = k; continue; }
                const bool nk = watchedAt_[size_t(k)] < -1e8f, np = watchedAt_[size_t(pickK)] < -1e8f;   // never waited: the level's news
                if (nk != np) { if (nk) pickK = k; continue; }
                const bool a = lureMet[size_t(k)] != 0, b = lureMet[size_t(pickK)] != 0;
                if (a != b) { if (a) pickK = k; continue; }
                if (watchedAt_[size_t(k)] < watchedAt_[size_t(pickK)]) pickK = k;
            }
            if (pickK < 0) break;
            const size_t before = list.size();
            watch(Species(pickK), sim);
            watchedAt_[size_t(pickK)] = clockAll_;
            if (list.size() == before) break;
        }
    }
    // The pinned wish's kind first, when it is ready (its want held, at the edge).
    int order0 = 0;
    if (preferKind >= 0 && preferKind < n) order0 = preferKind;
    for (int q = 0; q < n; ++q) {
        const int k = (order0 + q) % n;
        const Species s = Species(k);
        const SpeciesDef& d = speciesDef(s);
        const bool ok = lureMet[size_t(k)] != 0;
        lacking_[size_t(k)] = ok ? 0.f : lacking_[size_t(k)] + c.dt;
        Visitor* edge = levelGate ? watcher(s) : nullptr;
        if (levelGate && !edge) { if (!ok) wasMet_[size_t(k)] = 0; continue; }   // a kind crosses only from the edge
        if (!ok || !visitOpenNow(k) || (onlyRing && d.ring != onlyRing) || (count(s) > 0 && !edge) || int(list.size()) >= kMax || !hasBody(s, c) || crowd > 0 || !whenOk(d.when, c, dryFor_, droughtAfter)) {
            if (!ok) wasMet_[size_t(k)] = 0;
            continue;
        }
        // The want has to hold a while (lureHold) before the wisp is invited.
        if (!wasMet_[size_t(k)]) { wasMet_[size_t(k)] = 1; const float jitter = rng_.range(0.f, 15.f); arriveIn_[size_t(k)] = early() ? 20.f : lureHold + jitter; }
        arriveIn_[size_t(k)] -= c.dt * (c.rain > 0.3f ? 1.5f : 1.f);
        if (arriveIn_[size_t(k)] <= 0 && (!oneGuest || !guestHere()) && nextArrival <= 0) {
            if (edge) {
                // It crosses the rim where it waited, and heads for somewhere it likes.
                // It heads for the spot its trace showed (where the player was asked to help); else somewhere it likes.
                vec2 to;
                const bool ringOk = (edge->target.x > 0 || edge->target.y > 0) && likes(s, sim, edge->target.x, edge->target.y);
                if (!ringOk && pick(s, sim, {sim.width() * 0.5f, sim.depth() * 0.5f}, 10.f, to)) edge->target = to;
                const vec2 in = {clampf(edge->home.x, 0.012f, sim.width() - 0.012f), clampf(edge->home.y, 0.012f, sim.depth() - 0.012f)};
                edge->p = {in.x, sim.sandAt(in.x, in.y), in.y};
                edge->home = {0, 0};
                edge->spirit = 1;   // a full wisp again as it crosses (it blooms from there)
                edge->state = Visitor::Arriving;
                edge->t = 0;
                ++arrivals;
                lastEventSp = s;
                LOGI("Visitor: the %s crosses the rim", d.key.c_str());
            } else {
                spawn(s, sim);
            }
            arriveIn_[size_t(k)] = rng_.range(40.f, 80.f);
            nextArrival = early() ? 60.f : std::min(150.f, arrivalGap * (1.f + 0.04f * float(std::min(lanterns, 40))));   // longer as the Hollow fills, 150 s at most
            LOGI("Visitor: %s invited (its want held %.0f s); the next in %.0f s at the soonest", d.key.c_str(), early() ? 20.f : lureHold, nextArrival);
        }
    }
    for (Visitor& v : list) updateOne(v, c);
    // The Lantern House: whoever was carried to its door goes in; a still hand at a lit window brings that sleeper out.
    for (size_t i = 0; i < list.size();)
        if (list[i].toRest && restNow(i)) continue; else ++i;
    if (c.house && crowd <= 0) {
        for (int h = 0; h < 2; ++h) {
            const HandSense& hs = c.hand[h];
            bool carrying = false;
            for (const Visitor& v : list) carrying |= v.hand == h && (v.state == Visitor::OnHand || v.state == Visitor::ToHand);
            int slot = -1;
            if (hs.valid && hs.free && !carrying && hs.still > 0.5f && !(c.handSeed && c.handSeed[h] >= 0))
            {
                float near = 0.025f;   // the nearest window within reach (they are about 2.4 cm apart)
                for (int k = 0; k < CritterCtx::kHouseSlots && k < int(resting.size()); ++k) {
                    const float d = length(hs.p - c.houseSlot[k]);
                    if (d < near) { near = d; slot = k; }
                }
            }
            if (slot >= 0 && slot == houseSlotFor_[h]) houseFor_[h] += c.dt; else { houseFor_[h] = 0; houseSlotFor_[h] = slot; }
            if (slot >= 0 && houseFor_[h] > 1.0f) {
                houseFor_[h] = 0; houseSlotFor_[h] = -1;
                if (tableFull()) {
                    if (!fullNoted_) LOGI("Visitor: the table is full; the sleeper stays in the Lantern House");
                    fullNoted_ = true;
                } else {
                    Visitor v = resting[size_t(slot)];
                    resting.erase(resting.begin() + slot);
                    v.state = Visitor::OnHand; v.hand = h; v.p = hs.p + vec3(0, 0.004f, 0); v.pickedAt = hs.p; v.cheer = 1; v.fromHouse = true;
                    v.anim = AnimState{};
                    list.push_back(v);
                    ++woken;
                    lastEventSp = v.sp;
                    LOGI("Visitor: the %s wakes and climbs onto your hand from the Lantern House", speciesDef(v.sp).key.c_str());
                }
            }
        }
        if (!tableFull()) fullNoted_ = false;
    }
    // Sleepers breathe: their sleep clip plays, lids down.
    for (Visitor& v : resting) {
        const CreatureAsset* a = assetOf(c, v.sp);
        if (!a) continue;
        const ClipSet& cs = clipsOf(*a);
        animPlay(v.anim, cs.sleep >= 0 ? cs.sleep : cs.idle, true);
        v.anim.lidHold = cs.sleepy;
        animAdvance(v.anim, *a, c.dt, -1);
    }
    meet(c);
    list.erase(std::remove_if(list.begin(), list.end(), [](const Visitor& v) { return v.gone; }), list.end());
    statClock_ += c.dt;
    if (statClock_ > 20.f && !list.empty()) {
        statClock_ = 0;
        const Obstacles& ob = c.world->obstacles;
        int up = 0;
        for (const Visitor& v : list) up += v.perched ? 1 : 0;
        LOGI("Visitors: %zu here, %d perched | %d perchings, %d hop-downs, %d detours, %d ways round (%.3f ms each, slowest %.3f), %d shut in | obstacles: %zu blockers, %zu perches, %d rebuilds (last %.3f ms)",
             list.size(), up, perchings, hopDowns, detours, routes, routes ? routeMsSum / routes : 0.f, routeMsMax, stuck, ob.blockers.size(), ob.perches.size(), ob.rebuilds, ob.buildMs);
    }
    statMs = float((nowSeconds() - t0) * 1000.0);
}

// Guests keep walking via the normal obstacle-aware movement until they reach their own meal.
void Visitors::seekMeal(Visitor& v, CritterCtx& c) {
    World& world = *c.world;
    const SandSim& sim = *c.sim;
    const Meal meal = mealOf(v.sp);
    enum class Source { None, Seed, Produce, Plant, Soil };
    Source source = Source::None;
    vec2 target{};
    size_t index = 0;
    float nearest = forageGarden ? sim.width()*sim.width() + sim.depth()*sim.depth() : .30f*.30f;
    const auto consider = [&](Source type, size_t i, vec2 spot) {
        const float distance = dist2(v.p, spot);
        if (distance >= nearest || !sim.inside(spot.x,spot.y)) return;
        if (forageGarden && speciesDef(v.sp).gait != Gait::Fly && !needs::walkable(sim,spot.x,spot.y) && distance > .028f*.028f) return;
        source = type; index = i; target = spot; nearest = distance;
    };
    const auto alreadyEaten = [](const std::vector<vec3>& bites, float x, float z) {
        return std::any_of(bites.begin(), bites.end(), [=](vec3 p) { return p.x == x && p.z == z; });
    };
    if (meal == Meal::Seed) {
        for (size_t i = 0; i < world.seeds.size(); ++i) {
            const PlantedSeed& s = world.seeds[i];
            if (!s.buried && !s.inHole && !alreadyEaten(eatenSeeds,s.x,s.z)) consider(Source::Seed,i,{s.x,s.z});
        }
    }
    if (meal == Meal::Slice || meal == Meal::Berry) {
        for (size_t i = 0; i < world.props.size(); ++i) {
            const Prop& p = world.props[i];
            const bool edible = meal == Meal::Slice ? p.kind == Prop::Cucumber : forageGarden && (p.kind == Prop::Berries || p.kind == Prop::AppleFruit);
            if (edible && !p.held && std::find(eaten.begin(),eaten.end(),i) == eaten.end()) consider(Source::Produce,i,{p.p.x,p.p.z});
        }
        for (size_t i = 0; i < world.decor.size(); ++i) {
            const Decor& d = world.decor[i];
            const Prop::Kind fruit = ripeProduce(d);
            const bool edible = forageGarden ? (meal == Meal::Slice ? fruit == Prop::Cucumber : fruit == Prop::Berries || fruit == Prop::AppleFruit)
                : meal == Meal::Berry && d.state == 0 && d.kind == uint8_t(DecorKind::BerryBush) && d.grow >= .9f;
            if (edible) consider(Source::Plant,i,{d.x,d.z});
        }
    }
    if (meal == Meal::Soil && soilFood) {
        if (soilPourAge < 2.5f && dist2(v.p,soilPourAt) < .075f*.075f) {
            // Keep an offered scoop within eating reach, even when the soil beneath it is unsuitable.
            consider(Source::Soil,0,soilPourAt);
        } else if (forageGarden) {
            const auto richSoil = [&](vec2 spot) {
                return sim.dirtAt(spot.x,spot.y) > .5f && sim.grassAt(spot.x,spot.y) < .2f &&
                       sim.waterAt(spot.x,spot.y) <= .003f && sim.snowAt(spot.x,spot.y) < .3f &&
                       sim.sandAt(spot.x,spot.y) > sim.rockAt(spot.x,spot.y) + .002f;
            };
            vec2 here{v.p.x,v.p.z};
            if (richSoil(here)) consider(Source::Soil,0,here);
            else for (vec2 spot : soilMeals_) if (dist2(v.p,spot) < nearest && richSoil(spot)) consider(Source::Soil,0,spot);
        }
    }
    if (source == Source::None) return;
    v.toPerch = false;
    v.target = source == Source::Plant ? vec2{target.x + .010f, target.y + .010f} : target;
    v.state = Visitor::Wander;
    const float reach = source == Source::Soil && soilPourAge < 2.5f && target.x == soilPourAt.x && target.y == soilPourAt.y ? .075f :
                        source == Source::Plant ? .035f : source == Source::Seed ? .016f : .020f;
    if (nearest > reach*reach) return;
    if (source == Source::Seed) eatenSeeds.push_back({target.x,0,target.y});
    if (source == Source::Produce) eaten.push_back(index);
    if (source == Source::Plant && forageGarden) { world.decor[index].grow = .55f; ++world.version; }
    v.fed = true;
    v.state = Visitor::Eat;
    v.t = 0;
    v.wait = 2.5f;
    v.cheer = 1;
    ++fedEvents;
    lastEventSp = v.sp;
}

// Settling, going grey and moving on, trust becoming friendship, and when to do its job.
void Visitors::life(Visitor& v, CritterCtx& c) {
    const SpeciesDef& d = speciesDef(v.sp);
    const bool stay = v.sp < stayMet.size() && stayMet[v.sp];
    if (!v.resident) {
        if (needFood && !v.fed && v.spirit < .01f && v.hand < 0 &&
            (v.state == Visitor::Idle || v.state == Visitor::Wander)) seekMeal(v,c);
        // A guest left waiting for its meal or its home steps back to the rim after three minutes (the gardener's path):
        // the guest slot is free for someone else; it keeps what it had (its visit, its meal) and comes in again later.
        if (levelGate && v.spirit < 0.01f && v.state != Visitor::Leaving && v.state != Visitor::Arriving && v.hand < 0) {
            v.unhelped = (!v.fed && needFood) || !stay ? v.unhelped + c.dt : 0.f;
            if (v.unhelped > 180.f && watching() >= maxWatch) {
                // The edge is full (at most maxWatch wait there): it goes home for now and comes again later, as at dawn.
                v.state = Visitor::Leaving;
                v.target = {v.p.x < c.sim->width() * 0.5f ? 0.f : c.sim->width(), v.p.z};
                v.unhelped = 0;
                arriveIn_[v.sp] = lureHold;
                LOGI("Visitor: the %s waited too long; the edge is full, so it goes home for now", d.key.c_str());
                return;
            }
            if (v.unhelped > 180.f) {
                const SandSim& S = *c.sim;
                const float W = S.width(), D = S.depth(), o = 0.010f;
                const float dl = v.p.x, dr = W - v.p.x, df = v.p.z, dn = D - v.p.z, m = std::min(std::min(dl, dr), std::min(df, dn));
                v.home = m == dl ? vec2{0.012f, v.p.z} : m == dr ? vec2{W - 0.012f, v.p.z} : m == df ? vec2{v.p.x, 0.012f} : vec2{v.p.x, D - 0.012f};
                const vec2 out = m == dl ? vec2{0.018f, v.p.z} : m == dr ? vec2{W - 0.018f, v.p.z} : m == df ? vec2{v.p.x, 0.018f} : vec2{v.p.x, D - 0.018f};
                v.watchAt = {out.x, S.sandAt(clampf(v.home.x, 0.f, W), clampf(v.home.y, 0.f, D)) + 0.004f, out.y};
                v.flyFrom = v.p;
                v.glide = 0;
                v.state = Visitor::Watch;
                v.t = 0;
                v.unhelped = 0;
                v.blooming = false;
                v.settle = 0;
                arriveIn_[v.sp] = lureHold;
                LOGI("Visitor: the %s waited too long and steps back to the edge (it keeps its visit)", d.key.c_str());
                return;
            }
        }
        if (v.spirit < 0.01f && v.state != Visitor::Leaving && v.state != Visitor::Arriving) {
            const bool ready = stay && (v.fed || !needFood);
            v.settle = ready ? v.settle + c.dt : std::max(0.f, v.settle - c.dt * 0.5f);
            if (v.settle > (early() ? 35.f : settleAfter)) {
                v.resident = true;
                v.home = {v.p.x, v.p.z};
                v.settledFor = 0;
                v.cheer = 1;
                v.faceYaw = std::atan2(0.f, 1.f);   // a look back at the player (their side is +Z) as its lantern lights
                v.faceFor = 2.2f;
                ++settled;
                lastEventSp = v.sp;
                LOGI("Visitor: the %s settles; its lantern is lit", d.key.c_str());
            }
        }
        return;
    }
    if (crowd > 0) return;
    // A resident whose home has gone: grey, then gone after a day.
    v.unmet = stay ? 0.f : v.unmet + c.dt;
    float wantGrey = v.unmet > greyAfter ? 1.f : 0.f;
    v.grey += (wantGrey - v.grey) * std::min(1.f, c.dt * 0.25f);
    if (v.unmet > greyAfter + moveOnAfter && !noLeaving && v.state != Visitor::OnHand) {
        v.state = Visitor::Leaving;
        v.resident = false;
        v.target = {v.p.x < c.sim->width() * 0.5f ? 0.f : c.sim->width(), v.p.z};
        ++movedOn;
        lastEventSp = v.sp;
        LOGI("Visitor: the %s moves on", d.key.c_str());
        return;
    }
    if (!v.friendly && v.trust >= 0.999f) {
        v.friendly = true;
        ++befriended;
        lastEventSp = v.sp;
        LOGI("Visitor: the %s is your friend", d.key.c_str());
    }
    // Its job, now and then by day, while it is well (a grey resident doesn't work). The keepers of time and light work
    // at any hour (the Glowmoth and the Owl at night, the Chicken before dawn).
    if (d.job == Job::None || v.grey > 0.3f) return;
    v.jobIn -= c.dt;
    if (v.jobIn <= 0 && (v.state == Visitor::Idle || v.state == Visitor::Wander) && (!c.night || d.job == Job::Light) && !v.flying) {
        v.jobIn = rng_.range(22.f, 40.f);
        v.jobAt = {v.p.x, v.p.z};
        if (d.job == Job::Light || d.job == Job::Build) {
            if (!craftTarget(v, c)) return;   // nothing to do just now (craftTarget says when to look again)
            if (craftHere(v)) {
                // Done where it stands, or from its perch (the Crow spreads its wings up there).
                doJob(v, c);
                v.state = Visitor::Eat;   // its signature clip plays while it works
                v.t = 0;
                return;
            }
        }
        if (d.job == Job::Heal) {
            // The nearest blighted plant on the plot: it goes there first.
            float best = 1e9f;
            bool any = false;
            for (const Decor& p : c.world->decor)
                if (p.state == 0 && p.health == 1) {
                    float dd = dist2(v.p, {p.x, p.z});
                    if (dd < best) { best = dd; v.jobAt = {p.x, p.z}; any = true; }
                }
            if (!any) return;
        }
        v.target = v.jobAt;
        v.state = Visitor::Work;
        v.t = 0;
    }
}

// What each job does, where it is done.
void Visitors::doJob(Visitor& v, CritterCtx& c) {
    const SpeciesDef& d = speciesDef(v.sp);
    SandSim& sim = *c.sim;
    World& w = *c.world;
    const float x = v.p.x, z = v.p.z, r = 0.10f;
    auto inside = [&](float px, float pz) { return px > 0.015f && pz > 0.015f && px < sim.width() - 0.015f && pz < sim.depth() - 0.015f; };
    auto clear = [&](float px, float pz, float rr) {
        for (const Decor& p : w.decor)
            if (p.state == 0 && (p.x - px) * (p.x - px) + (p.z - pz) * (p.z - pz) < rr * rr) return false;
        for (const PlantedSeed& s : w.seeds)
            if ((s.x - px) * (s.x - px) + (s.z - pz) * (s.z - pz) < rr * rr) return false;
        return true;
    };
    bool did = false;
    switch (d.job) {
        case Job::None: break;
        case Job::Soil: {
            // Fine damp soil worked up round it: a row of molehills for a big digger, a thin dark layer for a worm.
            const int spots = d.jobArg > 0.055f ? 3 : 6;
            const float row = rng_.range(-kPi, kPi);
            for (int k = 0; k < spots * 3 && k < 18; ++k) {
                float a = d.jobArg > 0.055f ? row + float(k / spots) * 2.1f : rng_.range(-kPi, kPi);
                if (did && k >= spots) break;
                float dd = d.jobArg > 0.055f ? 0.018f * (k % spots + 1) : rng_.range(0.005f, 0.03f);
                float px = x + std::sin(a) * dd, pz = z + std::cos(a) * dd;
                if (!inside(px, pz) || sim.waterAt(px, pz) > 0.002f) continue;
                sim.deposit(px, pz, d.jobArg > 0.055f ? 2.4e-7f : 3.5e-8f, 0.55f, 1.f);
                did = true;
            }
            break;
        }
        case Job::Plant: case Job::Wildflowers: {
            // An offshoot tucked into a gap in the beds (Pottle), or a wildflower seed beside its trail (the Ant).
            const int kind = int(SeedKind::Sunbell);
            for (int k = 0; k < 16 && !did; ++k) {
                float a = rng_.range(-kPi, kPi), dd = rng_.range(0.015f, r);
                float px = x + std::sin(a) * dd, pz = z + std::cos(a) * dd;
                if (!inside(px, pz) || !clear(px, pz, 0.025f) || !w.seedSuits(sim, kind, px, pz)) continue;
                w.addSeed(sim, px, pz, kind, true);
                w.seeds.back().restY -= 0.004f;   // tucked in, already covered
                did = true;
            }
            break;
        }
        case Job::Grow: {
            // Everything planted round it grows a stage faster.
            for (PlantedSeed& s : w.seeds)
                if ((s.x - x) * (s.x - x) + (s.z - z) * (s.z - z) < r * r) { s.age += 3.f; did = true; }
            for (Decor& p : w.decor)
                if (p.state == 0 && isPlanted(p.kind) && p.grow < 1.f && (p.x - x) * (p.x - x) + (p.z - z) * (p.z - z) < r * r) {
                    p.grow = std::min(1.f, p.grow + 0.25f);
                    did = true;
                }
            if (did) ++w.version;
            break;
        }
        case Job::GiftSeed: {
            // A seed laid on the ground near it: a kind that would take there, if any.
            for (int k = 0; k < 12 && !did; ++k) {
                float a = rng_.range(-kPi, kPi), dd = rng_.range(0.01f, 0.05f);
                float px = x + std::sin(a) * dd, pz = z + std::cos(a) * dd;
                if (!inside(px, pz) || sim.waterAt(px, pz) > 0.002f) continue;
                int kind = 1 + int(rng_.range(0.f, float(kPhysicalSeedKinds - 1) - 0.01f));
                w.addSeed(sim, px, pz, kind);
                did = true;
            }
            break;
        }
        case Job::Heal: {
            for (Decor& p : w.decor)
                if (p.state == 0 && p.health == 1 && (p.x - x) * (p.x - x) + (p.z - z) * (p.z - z) < 0.03f * 0.03f) {
                    p.health = d.jobArg > 0.11f ? 2 : 0;   // the Croakle's dew: never wilts again
                    p.tint = 1.f;
                    did = true;
                }
            if (did) ++w.version;
            break;
        }
        case Job::Water: {
            // A drink for the beds round it: the ground goes dark and damp.
            const int i0 = std::max(0, int((x - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((x + r) / sim.dx));
            const int j0 = std::max(0, int((z - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((z + r) / sim.dx));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float px = (i + 0.5f) * sim.dx - x, pz = (j + 0.5f) * sim.dx - z;
                    if (px * px + pz * pz > r * r) continue;
                    float& m = sim.m[sim.idx(i, j)];
                    if (m < 0.7f) { m = 0.7f; did = true; }
                }
            if (did) sim.wakeRect(i0, j0, i1, j1);
            break;
        }
        case Job::Care: {
            // A resident going grey near it gets its colour back, and its want is forgotten for a while.
            for (Visitor& o : list)
                if (&o != &v && o.resident && o.grey > 0.05f && dist2(o.p, {x, z}) < 0.15f * 0.15f) {
                    o.grey = 0;
                    o.unmet = 0;
                    did = true;
                }
            break;
        }
        case Job::Call: {
            // Its straw bales draw small visitors: every wisp on its way comes sooner.
            for (float& a : arriveIn_) a *= 0.5f;
            did = true;
            break;
        }
        case Job::Light: case Job::Build: doCraft(v, c, did); break;
    }
    if (did) {
        ++jobsDone;
        lastEventSp = v.sp;
        LOGI("Visitor: the %s does its job%s", d.key.c_str(), v.asked ? " where you set it down" : "");
    }
    v.asked = false;
}

// ---------------- The keepers of time and light, and the builders (2026-11-16) ----------------
namespace {
// What needs your help most (the Owl's drops): a resident going grey, then a blighted plant, then a thirsty one.
bool neediest(const std::vector<Visitor>& list, const World& w, const SandSim& sim, const std::vector<Visitors::Mark>& marks, Visitors::Mark& out) {
    auto marked = [&](Species who, float x, float z) {
        for (const Visitors::Mark& m : marks)
            if ((who != kNoSpecies && m.who == int(who)) || (who == kNoSpecies && m.who < 0 && std::fabs(m.at.x - x) < 0.002f && std::fabs(m.at.y - z) < 0.002f)) return true;
        return false;
    };
    float grey = 0.05f;
    for (const Visitor& o : list)
        if (o.resident && o.grey > grey && !marked(o.sp, 0, 0)) { grey = o.grey; out = {{o.p.x, o.p.z}, int(o.sp), -1, 180.f}; }
    if (grey > 0.05f) return true;
    for (int pass = 1; pass <= 2; ++pass)
        for (const Decor& d : w.decor) {
            if (d.state != 0 || !isPlanted(d.kind) || marked(kNoSpecies, d.x, d.z)) continue;
            const bool want = pass == 1 ? d.health == 1
                            : d.kind != uint8_t(DecorKind::Reed) && sim.moistureAt(d.x, d.z) < 0.15f && sim.dirtAt(d.x, d.z) > 0.4f;
            if (want) { out = {{d.x, d.z}, -1, pass, 180.f}; return true; }
        }
    return false;
}
}  // namespace

bool Visitors::craftHere(const Visitor& v) const {
    switch (speciesDef(v.sp).craft) {
        case Craft::Sun: case Craft::Dawn: case Craft::Point: case Craft::Recall: case Craft::Pace: case Craft::Perk:
        case Craft::Dusk: case Craft::Terrace: return true;
        default: return false;
    }
}

// Where its job is done, chosen when the job falls due; false if there is nothing to do just now.
bool Visitors::craftTarget(Visitor& v, CritterCtx& c) {
    const SpeciesDef& d = speciesDef(v.sp);
    const SandSim& sim = *c.sim;
    const World& w = *c.world;
    const vec2 at = {v.p.x, v.p.z};
    auto d2 = [&](float x, float z) { return (x - at.x) * (x - at.x) + (z - at.y) * (z - at.y); };
    const float reach = 0.35f * 0.35f, need = bodyClear(d, v);
    auto beside = [&](float x, float z) { return obs_ ? obs_->outside({x, z}, need, false) : vec2{x, z}; };
    bool found = false;
    float best = reach;
    switch (d.craft) {
        case Craft::None: return false;
        case Craft::Sun: case Craft::Perk: case Craft::Terrace: return true;
        case Craft::Dawn:
            if (c.hour >= 3.f && c.hour < 7.f && c.rain < 0.3f) return true;
            v.jobIn = 3.f;   // it calls only the morning: it listens again in a moment
            return false;
        case Craft::Dusk:
            if (c.hour < 7.f || c.hour > 16.5f) return true;
            v.jobIn = 20.f;
            return false;
        case Craft::Point: { Mark m; found = neediest(list, w, sim, marks, m); break; }
        case Craft::Recall:
            for (const Visitor& o : list)
                found |= &o != &v && ((o.resident && !o.perched && o.state != Visitor::OnHand && o.state != Visitor::Leaving &&
                                       dist2(o.p, o.home) > 0.10f * 0.10f) || (o.state == Visitor::Leaving && o.settle > settleAfter));
            break;
        case Craft::Pace:
            for (const Visitor& o : list)
                found |= &o != &v && o.resident && speciesDef(o.sp).job != Job::None && o.jobIn > 4.f && dist2(o.p, at) < 0.30f * 0.30f;
            break;
        case Craft::Bloom:
            for (const Decor& p : w.decor)
                if (p.state == 0 && p.kind == uint8_t(DecorKind::Moonflower) && (p.grow < 0.95f || p.health == 1) && d2(p.x, p.z) < best) {
                    best = d2(p.x, p.z); v.jobAt = beside(p.x, p.z); found = true;
                }
            break;
        case Craft::Silk:
            for (const Prop& p : w.props) {
                if (p.held || !isHomeProp(p.kind) || isMess(p.variant) || d2(p.p.x, p.p.z) >= best) continue;
                bool done = false;
                for (const vec2& l : lined) done |= (l.x - p.p.x) * (l.x - p.p.x) + (l.y - p.p.z) * (l.y - p.p.z) < 0.02f * 0.02f;
                if (done) continue;
                best = d2(p.p.x, p.p.z); v.jobAt = beside(p.p.x, p.p.z); found = true;
            }
            break;
        case Craft::Prune:
            for (const Decor& p : w.decor)
                if (p.state == 0 && isTree(DecorKind(p.kind)) && p.health != 2 && d2(p.x, p.z) < best) {
                    best = d2(p.x, p.z); v.jobAt = beside(p.x, p.z); found = true;
                }
            break;
        case Craft::Mow:
            // The nearest rough tall grass within 20 cm, on a 2 cm grid.
            best = 0.2f * 0.2f;
            for (float oz = -0.2f; oz <= 0.2f; oz += 0.02f)
                for (float ox = -0.2f; ox <= 0.2f; ox += 0.02f) {
                    const float x = at.x + ox, z = at.y + oz;
                    if (x < 0.02f || z < 0.02f || x > sim.width() - 0.02f || z > sim.depth() - 0.02f || d2(x, z) >= best) continue;
                    if (sim.grassAt(x, z) > 0.55f && needs::walkable(sim, x, z)) { best = d2(x, z); v.jobAt = beside(x, z); found = true; }
                }
            break;
        case Craft::Ferry:
            for (const PlantedSeed& sd : w.seeds)
                if (!sd.buried && d2(sd.x, sd.z) < best && !w.seedSuits(sim, sd.kind, sd.x, sd.z)) { best = d2(sd.x, sd.z); v.jobAt = beside(sd.x, sd.z); found = true; }
            break;
        case Craft::Paddy:
            // The nearest flooded bed (dirt under 1 to 8 mm of water) within 30 cm with no rice in it yet, on a 2 cm grid.
            best = 0.3f * 0.3f;
            for (float oz = -0.3f; oz <= 0.3f; oz += 0.02f)
                for (float ox = -0.3f; ox <= 0.3f; ox += 0.02f) {
                const float x = at.x + ox, z = at.y + oz;
                if (x < 0.02f || z < 0.02f || x > sim.width() - 0.02f || z > sim.depth() - 0.02f || d2(x, z) >= best) continue;
                const float wt = sim.waterAt(x, z);
                if (wt < 0.0008f || wt > 0.008f || sim.dirtAt(x, z) < 0.3f) continue;
                bool rice = false;
                for (const Decor& p : w.decor) rice |= p.state == 0 && p.kind == uint8_t(DecorKind::Rice) && (p.x - x) * (p.x - x) + (p.z - z) * (p.z - z) < 0.02f * 0.02f;
                if (rice) continue;
                // It works from the edge of the flooded bed: the nearest dry footing toward where it stands.
                vec2 q = {x, z};
                for (int st = 0; st < 8 && !needs::walkable(sim, q.x, q.y); ++st) {
                    const float l = std::sqrt(d2(q.x, q.y)) + 1e-5f;
                    q = {q.x + (at.x - q.x) / l * 0.01f, q.y + (at.y - q.y) / l * 0.01f};
                }
                if (!needs::walkable(sim, q.x, q.y)) continue;
                best = d2(x, z); v.jobAt = q; found = true;
                }
            break;
        case Craft::Rebloom:
            for (const Decor& p : w.decor)
                if ((p.state == 0 || p.state == 1) && isFlower(p.kind) && (p.health == 1 || p.state == 1) && d2(p.x, p.z) < best) {
                    best = d2(p.x, p.z); v.jobAt = beside(p.x, p.z); found = true;
                }
            break;
    }
    if (!found) v.jobIn = rng_.range(8.f, 14.f);   // nothing to do here yet: it looks again soon
    return found;
}

void Visitors::glitter(CritterCtx& c, vec3 at, uint32_t rgb, int n) {
    if (!c.parts) return;
    for (int k = 0; k < n; ++k) {
        Particle p;
        p.p = {at.x + rng_.range(-0.01f, 0.01f), at.y + rng_.range(0.f, 0.01f), at.z + rng_.range(-0.01f, 0.01f)};
        p.v = {rng_.range(-0.04f, 0.04f), rng_.range(0.05f, 0.25f), rng_.range(-0.04f, 0.04f)};
        p.vol = 0; p.moist = 0;
        p.size = rng_.range(0.0012f, 0.0022f);
        p.life = rng_.range(0.6f, 1.1f);
        p.kind = PKind::Deco;
        p.rgba = 0xff000000u | (rgb & 0xffu) << 16 | (rgb >> 8 & 0xffu) << 8 | (rgb >> 16 & 0xffu);
        c.parts->spawn(p);
    }
}

// What a keeper of light or a builder does, where it is (it has walked there, or was set down there by your hand).
void Visitors::doCraft(Visitor& v, CritterCtx& c, bool& did) {
    const SpeciesDef& d = speciesDef(v.sp);
    SandSim& sim = *c.sim;
    World& w = *c.world;
    const float x = v.p.x, z = v.p.z;
    auto near2 = [&](float px, float pz) { return (px - x) * (px - x) + (pz - z) * (pz - z); };
    const vec3 top = v.p + vec3(0, d.height * v.size, 0);
    switch (d.craft) {
        case Craft::None: break;
        case Craft::Sun: {
            // Full sun on the bed under its spread wings for three minutes, even on a grey day or in shade.
            w.addSun(x, z, 0.10f, 180.f);
            glitter(c, top, 0xffd27a, 14);
            did = true;
            break;
        }
        case Craft::Dawn: {
            // Its crow calls the sun up: the night ends at once and everyone wakes together.
            if (c.hour >= 3.f && c.hour < 7.f) {
                callDawn = true;
                for (Visitor& o : list) if (o.resident) o.cheer = 1;
                did = true;
            }
            break;
        }
        case Craft::Bloom: {
            // Night flowers in the pale light of its wings open now.
            for (Decor& p : w.decor)
                if (p.state == 0 && p.kind == uint8_t(DecorKind::Moonflower) && near2(p.x, p.z) < 0.10f * 0.10f && (p.grow < 1.f || p.health == 1)) {
                    p.grow = 1; p.health = 0; p.tint = 1;
                    glitter(c, {p.x, w.decorBaseY(sim, p) + 0.05f, p.z}, 0xdfe8ff, 6);
                    did = true;
                }
            if (did) ++w.version;
            break;
        }
        case Craft::Point: {
            // Silver drops on the bed or resident that needs you most; they glitter there until you help (update()).
            Mark m;
            if (neediest(list, w, sim, marks, m)) {
                if (marks.size() >= 6) marks.erase(marks.begin());
                marks.push_back(m);
                glitter(c, top, 0xe8eef8, 10);
                did = true;
            }
            break;
        }
        case Craft::Recall: {
            // Its whistle: every resident that has strayed comes home, even one on its way out of the garden.
            for (Visitor& o : list) {
                if (&o == &v || o.state == Visitor::OnHand || o.flying) continue;
                if (o.state == Visitor::Leaving && o.settle > settleAfter) {
                    o.resident = true; o.unmet = 0; o.grey = std::min(o.grey, 0.5f);
                    o.state = Visitor::Wander; o.target = o.home; o.t = 0;
                    did = true;
                } else if (o.resident && !o.perched && o.state != Visitor::Leaving && dist2(o.p, o.home) > 0.10f * 0.10f) {
                    o.state = Visitor::Wander; o.target = o.home; o.t = 0; o.hand = -1;
                    did = true;
                }
            }
            break;
        }
        case Craft::Pace: {
            // Everyone in earshot works in time with its song.
            for (Visitor& o : list)
                if (&o != &v && o.resident && speciesDef(o.sp).job != Job::None && near2(o.p.x, o.p.z) < 0.30f * 0.30f && o.jobIn > 4.f) {
                    o.jobIn = rng_.range(0.5f, 3.f);
                    did = true;
                }
            break;
        }
        case Craft::Perk: {
            // The beds round its tree perk up: young plants grow on and the ground under them is damp.
            for (Decor& p : w.decor)
                if (p.state == 0 && isPlanted(p.kind) && near2(p.x, p.z) < 0.12f * 0.12f) {
                    if (p.grow < 1.f) p.grow = std::min(1.f, p.grow + 0.15f);
                    p.tint = std::max(p.tint, 0.85f);
                    did = true;
                }
            const float r = 0.08f;
            const int i0 = std::max(0, int((x - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((x + r) / sim.dx));
            const int j0 = std::max(0, int((z - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((z + r) / sim.dx));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float px = (i + 0.5f) * sim.dx - x, pz = (j + 0.5f) * sim.dx - z;
                    float& m = sim.m[sim.idx(i, j)];
                    if (px * px + pz * pz < r * r && m < 0.5f) { m = 0.5f; did = true; }
                }
            sim.wakeRect(i0, j0, i1, j1);
            if (did) { ++w.version; glitter(c, top, 0x9fe08a, 8); }
            break;
        }
        case Craft::Dusk: {
            // Its glide tucks the garden in: night visitors on their way come out early.
            for (int k = 0; k < speciesCount() && k < int(arriveIn_.size()); ++k)
                if (nightKind(speciesDef(Species(k)))) arriveIn_[size_t(k)] *= 0.4f;
            did = true;
            break;
        }
        case Craft::Silk: {
            // It lines the nearest home with silk (a nest box, nest, hut, coop, log, den, perch or leaf pile).
            const Prop* best = nullptr;
            float bd = 0.09f * 0.09f;
            for (const Prop& p : w.props)
                if (!p.held && isHomeProp(p.kind) && !isMess(p.variant) && near2(p.p.x, p.p.z) < bd) { bd = near2(p.p.x, p.p.z); best = &p; }
            if (best) {
                bool done = false;
                for (const vec2& l : lined) done |= (l.x - best->p.x) * (l.x - best->p.x) + (l.y - best->p.z) * (l.y - best->p.z) < 0.02f * 0.02f;
                if (!done) {
                    if (lined.size() >= 8) lined.erase(lined.begin());
                    lined.push_back({best->p.x, best->p.z});
                    glitter(c, best->p + vec3(0, 0.03f, 0), 0xfaf6ee, 12);
                    did = true;
                }
            }
            break;
        }
        case Craft::Prune: {
            // Slow strokes shape the nearest tree: it grows a stage and keeps that shape (it never wilts).
            Decor* best = nullptr;
            float bd = 0.12f * 0.12f;
            for (Decor& p : w.decor)
                if (p.state == 0 && isTree(DecorKind(p.kind)) && near2(p.x, p.z) < bd) { bd = near2(p.x, p.z); best = &p; }
            if (best && best->health != 2) {
                best->grow = std::min(1.f, best->grow + 0.2f);
                best->health = 2;
                best->tint = 1;
                ++w.version;
                glitter(c, {best->x, w.decorBaseY(sim, *best) + 0.06f, best->z}, 0xb8e07a, 10);
                did = true;
            }
            break;
        }
        case Craft::Mow: {
            // Rough tall grass round it cropped into smooth lawn.
            const float r = 0.06f;
            const int i0 = std::max(0, int((x - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((x + r) / sim.dx));
            const int j0 = std::max(0, int((z - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((z + r) / sim.dx));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float px = (i + 0.5f) * sim.dx - x, pz = (j + 0.5f) * sim.dx - z;
                    float& g = sim.grass[sim.idx(i, j)];
                    if (px * px + pz * pz < r * r && g > 0.5f) { g = 0.38f; did = true; }
                }
            if (did) {
                sim.wakeRect(i0, j0, i1, j1);
                ++sim.grassVersion;
                glitter(c, {x, sim.sandAt(x, z) + 0.01f, z}, 0x5aa040, 10);
            }
            break;
        }
        case Craft::Terrace: {
            // A low wall of packed soil laid across the slope, just downhill of it.
            const float e = 0.01f;
            float gx = sim.sandAt(clampf(x + e, 0, sim.width()), z) - sim.sandAt(clampf(x - e, 0, sim.width()), z);
            float gz = sim.sandAt(x, clampf(z + e, 0, sim.depth())) - sim.sandAt(x, clampf(z - e, 0, sim.depth()));
            float gl = std::sqrt(gx * gx + gz * gz);
            if (gl < 1e-6f) { gx = std::sin(v.yaw); gz = std::cos(v.yaw); gl = 1; }
            gx /= gl; gz /= gl;   // uphill
            const float cx = x - gx * 0.02f, cz = z - gz * 0.02f;
            for (int k = -3; k <= 3; ++k) {
                const float px = cx - gz * 0.009f * k, pz = cz + gx * 0.009f * k;
                if (px < 0.015f || pz < 0.015f || px > sim.width() - 0.015f || pz > sim.depth() - 0.015f || sim.waterAt(px, pz) > 0.002f) continue;
                sim.deposit(px, pz, 1.4e-7f, 0.5f, 1.f);
                did = true;
            }
            break;
        }
        case Craft::Ferry: {
            // A seed stranded where it can't take, carried across to ground where it will. Within its reach: 5 cm, or its
            // own body and 3 cm more (2026-12-01: a Swan stands back from the seed by its body when something stands
            // beside it, craftTarget's beside(); it did its job there and the seed stayed where it was).
            // The nearest stranded seed, the one it came for (it took the first in the list within reach before).
            const float ferryReach = std::max(0.05f, bodyClear(d, v) + 0.03f);
            int pick = -1;
            float pickD = ferryReach * ferryReach;
            for (int i = 0; i < int(w.seeds.size()); ++i) {
                const PlantedSeed& sd = w.seeds[size_t(i)];
                if (sd.buried || w.seedSuits(sim, sd.kind, sd.x, sd.z)) continue;
                const float dd = near2(sd.x, sd.z);
                if (dd < pickD) { pickD = dd; pick = i; }
            }
            for (int i = 0; i < int(w.seeds.size()); ++i) {
                if (i != pick) continue;
                PlantedSeed& sd = w.seeds[size_t(i)];
                for (int k = 0; k < 48; ++k) {
                    const float a = rng_.range(-kPi, kPi), r = rng_.range(0.03f, 0.40f);
                    const float px = clampf(x + std::sin(a) * r, 0.02f, sim.width() - 0.02f), pz = clampf(z + std::cos(a) * r, 0.02f, sim.depth() - 0.02f);
                    if (!w.seedSuits(sim, sd.kind, px, pz)) continue;
                    glitter(c, {sd.x, sd.restY + 0.01f, sd.z}, 0xfaf6ee, 4);
                    LOGI("Visitor: ferry: a %s seed from (%.3f, %.3f), %.1f cm from it", tr(seedInfo(sd.kind).name), sd.x, sd.z, std::sqrt(near2(sd.x, sd.z)) * 100.f);
                    sd.x = px; sd.z = pz; sd.inHole = true;
                    sd.restY = sim.sandAt(px, pz) - 0.004f;   // set in, already covered
                    glitter(c, {px, sd.restY + 0.01f, pz}, 0xfaf6ee, 6);
                    did = true;
                    break;
                }
                // Nothing found at random: the nearest ground that suits it within 40 cm, on a 1 cm grid.
                if (!did) {
                    float bd = 0.40f * 0.40f;
                    vec2 to{-1, -1};
                    for (float oz = -0.40f; oz <= 0.40f; oz += 0.01f)
                        for (float ox = -0.40f; ox <= 0.40f; ox += 0.01f) {
                            const float px = x + ox, pz = z + oz, dd = ox * ox + oz * oz;
                            if (dd >= bd || px < 0.02f || pz < 0.02f || px > sim.width() - 0.02f || pz > sim.depth() - 0.02f) continue;
                            if (w.seedSuits(sim, sd.kind, px, pz)) { bd = dd; to = {px, pz}; }
                        }
                    if (to.x >= 0) {
                        glitter(c, {sd.x, sd.restY + 0.01f, sd.z}, 0xfaf6ee, 4);
                        LOGI("Visitor: ferry: a %s seed from (%.3f, %.3f), %.1f cm from it (the nearest ground that takes it)", tr(seedInfo(sd.kind).name), sd.x, sd.z,
                             std::sqrt(near2(sd.x, sd.z)) * 100.f);
                        sd.x = to.x; sd.z = to.y; sd.inHole = true;
                        sd.restY = sim.sandAt(to.x, to.y) - 0.004f;
                        glitter(c, {to.x, sd.restY + 0.01f, to.y}, 0xfaf6ee, 6);
                        did = true;
                    }
                }
                if (did) break;
            }
            if (did) LOGI("Visitor: the %s carries a stranded seed to ground where it will take", d.key.c_str());
            if (!did) {
                float nearest = 9.f;
                for (const PlantedSeed& sd : w.seeds)
                    if (!sd.buried && !w.seedSuits(sim, sd.kind, sd.x, sd.z)) nearest = std::min(nearest, std::sqrt(near2(sd.x, sd.z)));
                LOGI("Visitor: the %s found no stranded seed within %.1f cm (the nearest %.1f cm) at (%.3f, %.3f)", d.key.c_str(), ferryReach * 100.f,
                     nearest * 100.f, x, z);
            }
            break;
        }
        case Craft::Paddy: {
            // The flooded bed it dances on comes up as a neat green paddy.
            int made = 0;
            for (int k = 0; k < 30 && made < 4; ++k) {
                const float px = clampf(x + rng_.range(-0.07f, 0.07f), 0.02f, sim.width() - 0.02f), pz = clampf(z + rng_.range(-0.07f, 0.07f), 0.02f, sim.depth() - 0.02f);
                const float wt = sim.waterAt(px, pz);
                if (wt < 0.0008f || wt > 0.008f || sim.dirtAt(px, pz) < 0.3f) continue;
                bool crowded = false;
                for (const Decor& p : w.decor) crowded |= p.state == 0 && p.kind == uint8_t(DecorKind::Rice) && (p.x - px) * (p.x - px) + (p.z - pz) * (p.z - pz) < 0.018f * 0.018f;
                if (crowded) continue;
                w.addPlant(sim, DecorKind::Rice, px, pz, 0.25f);
                ++made;
            }
            if (made) { did = true; glitter(c, top, 0xffd040, 10); }
            break;
        }
        case Craft::Rebloom: {
            // Faded flowers nipped off: the bed blooms a second time.
            for (Decor& p : w.decor)
                if ((p.state == 0 || p.state == 1) && isFlower(p.kind) && near2(p.x, p.z) < 0.10f * 0.10f && (p.health == 1 || p.state == 1)) {
                    p.state = 0; p.health = 0; p.fade = 1; p.tint = 1; p.grow = 1;
                    did = true;
                }
            if (did) { ++w.version; glitter(c, top, 0xff6a5a, 10); }
            break;
        }
    }
    if (did && int(d.craft) < 16) ++crafted[int(d.craft)];
}

// ---------------- Perching (2026-11-16) ----------------
bool Visitors::canPerchOn(const Visitor& v, const PerchSpot& s) const {
    const SpeciesDef& d = speciesDef(v.sp);
    if (s.maxH < d.height * v.size * 0.9f) return false;
    switch (d.perch) {
        case Percher::Bird: return s.kind != PerchKind::Flower;
        case Percher::Climb: return s.kind == PerchKind::Bough || s.kind == PerchKind::Roof || s.kind == PerchKind::Top;
        case Percher::Insect: return s.kind == PerchKind::Flower || s.kind == PerchKind::Top || s.kind == PerchKind::Bough;
        default: return false;
    }
}

// A free perch within reach that it can sit on (residents keep near home), nearer first with a little chance in it.
int Visitors::findPerch(const Visitor& v, CritterCtx& c, float within) {
    const std::vector<PerchSpot>& ps = c.world->obstacles.perches;
    int best = -1;
    float bestScore = 1e9f;
    for (size_t i = 0; i < ps.size(); ++i) {
        if (i < perchTaken_.size() && perchTaken_[i]) continue;
        const PerchSpot& s = ps[i];
        if (!canPerchOn(v, s)) continue;
        const float d = std::sqrt((s.p.x - v.p.x) * (s.p.x - v.p.x) + (s.p.z - v.p.z) * (s.p.z - v.p.z));
        if (d > within || (v.perched && d < 0.004f)) continue;
        if (v.resident && dist2(s.p, v.home) > 0.30f * 0.30f) continue;
        bool handNear = false;   // not where a hand is busy
        for (int h = 0; h < 2; ++h) handNear |= c.hand[h].valid && length(c.hand[h].p - s.p) < 0.10f;
        if (handNear) continue;
        const float score = d * rng_.range(0.6f, 1.4f);
        if (score < bestScore) { bestScore = score; best = int(i); }
    }
    return best;
}

bool Visitors::goPerch(Visitor& v, CritterCtx& c, float within) {
    const SpeciesDef& d = speciesDef(v.sp);
    const int to = findPerch(v, c, within);
    if (to < 0) return false;
    const Obstacles& ob = c.world->obstacles;
    const PerchSpot& ps = ob.perches[size_t(to)];
    perchTaken_[size_t(to)] = 1;
    v.perch = to; v.perchVer = ob.version; v.perchAt = ps.p;
    v.t = 0;
    if (d.perch == Percher::Climb) {
        // A climber walks to the foot first.
        const float need = bodyClear(d, v);
        float dx = v.p.x - ps.base.x, dz = v.p.z - ps.base.y, dl = std::sqrt(dx * dx + dz * dz);
        if (dl < 1e-4f) { dx = 1; dz = 0; dl = 1; }
        const vec2 foot = ob.outside({ps.base.x + dx / dl * (ps.baseR + need), ps.base.y + dz / dl * (ps.baseR + need)}, need, false);
        if (dist2(v.p, foot) > 0.015f * 0.015f) {
            v.toPerch = true;
            v.state = Visitor::Wander;
            v.target = foot;
            return true;
        }
    }
    flyTo(v, v.perchAt, true, c);
    return true;
}

void Visitors::flyTo(Visitor& v, vec3 to, bool toPerch, CritterCtx& c) {
    const SpeciesDef& d = speciesDef(v.sp);
    const bool climb = d.perch == Percher::Climb;
    const float hd = std::sqrt((to.x - v.p.x) * (to.x - v.p.x) + (to.z - v.p.z) * (to.z - v.p.z)), dy = std::fabs(to.y - v.p.y);
    const float speed = climb ? 0.05f : d.perch == Percher::Insect ? 0.14f : 0.22f;
    v.flyFrom = v.p;
    v.flyTo = to;
    v.flyT = 0;
    v.flyLen = std::max(0.3f, (hd + dy) / speed);
    v.flyArc = climb ? 0.004f : clampf(0.01f + 0.25f * hd, 0.01f, 0.06f);
    v.flying = true;
    v.flyToPerch = toPerch;
    v.perched = false;
    v.toPerch = false;
    (void)c;
}

// Down from its perch: a bird flies straight to where it is going if that is close, else it (and a climber) comes down
// at the foot of what it sat on, on the side it is heading for, clear of it. It goes on with what it meant to do.
void Visitors::leavePerch(Visitor& v, CritterCtx& c, vec2 toward) {
    const SpeciesDef& d = speciesDef(v.sp);
    const SandSim& sim = *c.sim;
    const Obstacles& ob = c.world->obstacles;
    const bool flier = d.gait == Gait::Fly;
    const Visitor::State after = v.state;
    const vec2 afterTarget = v.target;
    vec2 base = {v.perchAt.x, v.perchAt.z};
    float baseR = 0.02f;
    if (v.perch >= 0 && v.perch < int(ob.perches.size())) { base = ob.perches[size_t(v.perch)].base; baseR = ob.perches[size_t(v.perch)].baseR; }
    v.perched = false;
    v.perch = -1;
    if (flier) return;   // an insect just flies on
    const float need = bodyClear(d, v);
    float dx = toward.x - base.x, dz = toward.y - base.y, dl = std::sqrt(dx * dx + dz * dz);
    if (dl < 1e-4f) { dx = std::sin(v.yaw); dz = std::cos(v.yaw); dl = 1; }
    vec2 land = d.perch != Percher::Climb && dl < 0.25f && dl > baseR + need ? toward
              : vec2{base.x + dx / dl * (baseR + need + 0.01f), base.y + dz / dl * (baseR + need + 0.01f)};
    for (int k = 0; k < 8; ++k) {
        land = ob.outside({clampf(land.x, 0.015f, sim.width() - 0.015f), clampf(land.y, 0.015f, sim.depth() - 0.015f)}, need, false);
        if (needs::walkable(sim, land.x, land.y)) break;
        const float a = std::atan2(dx, dz) + (k % 2 ? 1.f : -1.f) * 0.8f * float(k / 2 + 1);
        land = {base.x + std::sin(a) * (baseR + need + 0.01f), base.y + std::cos(a) * (baseR + need + 0.01f)};
    }
    flyTo(v, {land.x, sim.sandAt(land.x, land.y), land.y}, false, c);
    v.afterFly = after;
    v.afterTarget = afterTarget;
    ++hopDowns;
}

// Who sits where: perches are renumbered when the garden changes, so each sitter finds its spot again by position (a
// spot gone, a prop picked up or a tree fallen, leaves it to come down). Then the taken ones are marked.
void Visitors::markPerches(CritterCtx& c) {
    Obstacles& ob = c.world->obstacles;
    perchTaken_.assign(ob.perches.size(), 0);
    for (Visitor& v : list) {
        const bool holds = v.perched || (v.flying && v.flyToPerch) || v.toPerch;
        if (!holds) { v.perch = -1; continue; }
        if (v.perchVer != ob.version || v.perch >= int(ob.perches.size())) {
            int best = -1;
            float bd = 0.015f * 0.015f;
            for (size_t i = 0; i < ob.perches.size(); ++i) {
                const vec3 q = ob.perches[i].p - v.perchAt;
                const float dd = q.x * q.x + q.y * q.y + q.z * q.z;
                if (dd < bd) { bd = dd; best = int(i); }
            }
            v.perch = best;
            v.perchVer = ob.version;
            if (best >= 0) {
                v.perchAt = ob.perches[size_t(best)].p;
                if (v.flying && v.flyToPerch) v.flyTo = v.perchAt;
            }
        }
        if (v.perch >= 0 && v.perch < int(perchTaken_.size()) && !perchTaken_[size_t(v.perch)]) { perchTaken_[size_t(v.perch)] = 1; continue; }
        // Its spot has gone (or someone else holds it): come down.
        v.perch = -1;
        v.toPerch = false;
        if (v.flying && v.flyToPerch) {
            const vec2 g = ob.outside({v.flyTo.x, v.flyTo.z}, bodyClear(speciesDef(v.sp), v), false);
            v.flyTo = {g.x, c.sim->sandAt(g.x, g.y), g.y};
            v.flyToPerch = false;
            v.afterFly = Visitor::Idle;
            v.afterTarget = g;
        }
    }
}

void Visitors::updateOne(Visitor& v, CritterCtx& c) {
    const SandSim& sim = *c.sim;
    const SpeciesDef& in = speciesDef(v.sp);
    const CreatureAsset* asset = assetOf(c, v.sp);
    const float dt = c.dt;
    const bool flier = in.gait == Gait::Fly;
    const bool hides = asset && clipsOf(*asset).flee >= 0;   // Pottle tucks into its pot rather than run
    v.t += dt;
    v.petCool -= dt;
    if (v.settledFor < 1e8f) v.settledFor += dt;
    vec2 here = {v.p.x, v.p.z};
    Obstacles& ob = c.world->obstacles;
    const float need = bodyClear(in, v);
    // How long it rests on a perch: a day bird through its night (a night bird through the day), else a while; an insect
    // only a moment on each flower.
    auto restFor = [&]() {
        if (in.perch == Percher::Insect) return rng_.range(3.f, 9.f);
        const bool sleepHours = nightKind(in) ? !c.night : c.night;
        return sleepHours ? rng_.range(30.f, 60.f) : rng_.range(6.f, 18.f);
    };

    if (v.state == Visitor::Watch) {
        // Notice: on the rim's lip, half a spirit (its colours and face show through), bobbing, looking at the spot it
        // wants (and across at the player now and then). Noticed from under the stone, it slips there first.
        v.spirit = 0.40f;
        if (v.glide < 1) {
            v.glide = std::min(1.f, v.glide + dt / 1.3f);
            const float e = v.glide * v.glide * (3.f - 2.f * v.glide);
            v.p = v.flyFrom + (v.watchAt - v.flyFrom) * e;
            v.p.y += 0.012f * std::sin(kPi * e);
        } else if (v.target.x > 0.f || v.target.y > 0.f) {
            // (2026-11-28, Justin: "nice if it was wandering in the garden as a ghost rather than sitting at the edge")
            // It drifts in as a ghost, in slow loops round the spot it wants, a little over the ground.
            const float a = v.t * 0.30f + v.size * 13.f, r = 0.050f + 0.018f * std::sin(v.t * 0.19f + v.size * 5.f);
            const float tx = clampf(v.target.x + std::cos(a) * r, 0.015f, sim.width() - 0.015f);
            const float tz = clampf(v.target.y + std::sin(a) * r, 0.015f, sim.depth() - 0.015f);
            const float ease = std::min(1.f, dt * 0.8f);
            v.p.x += (tx - v.p.x) * ease;
            v.p.z += (tz - v.p.z) * ease;
            v.p.y = sim.sandAt(clampf(v.p.x, 0.f, sim.width()), clampf(v.p.z, 0.f, sim.depth())) + 0.008f + 0.003f * std::sin(v.t * 1.7f + v.size * 9.f);
        } else {
            v.p = v.watchAt;
            v.p.y += 0.003f * std::sin(v.t * 1.7f + v.size * 9.f);
        }
        if ((in.lure == Lure::PondReed || in.lure == Lure::Pond || in.lure == Lure::PondReedClean) && v.t - std::floor(v.t) < c.dt * 1.5f) {
            // Its ring is on the pond's bank where a reed would take, when there is a pond (looked for once a second).
            float best = 1e9f;
            for (int j = 2; j < sim.nz - 2; j += 2)
                for (int i = 2; i < sim.nx - 2; i += 2) {
                    const float x = (i + 0.5f) * sim.dx, z = (j + 0.5f) * sim.dx;
                    if (sim.w[sim.idx(i, j)] > 0.002f || !c.world->seedSuits(sim, int(SeedKind::Reed), x, z)) continue;
                    const float dd = (x - v.p.x) * (x - v.p.x) + (z - v.p.z) * (z - v.p.z);
                    if (dd < best) { best = dd; v.target = {x, z}; }
                }
        }
        if (in.lure == Lure::SickPlant) {   // its ring is the sick plant itself
            float best = 1e9f;
            for (const Decor& p : c.world->decor)
                if (p.state == 0 && p.health == 1) {
                    const float dd = (p.x - v.p.x) * (p.x - v.p.x) + (p.z - v.p.z) * (p.z - v.p.z);
                    if (dd < best) { best = dd; v.target = {p.x, p.z}; }
                }
        }
        const float look = std::atan2(v.target.x - v.p.x, v.target.y - v.p.z) + 0.30f * std::sin(v.t * 0.4f);
        float d = look - v.yaw;
        while (d > kPi) d -= 2 * kPi;
        while (d < -kPi) d += 2 * kPi;
        v.yaw += d * std::min(1.f, dt * 2.f);
        if (asset) animate(v, c, false, 0.f);   // (its model may still be loading)
        return;
    }
    // A guest whose lure has gone for half a minute leaves the way it came. (Residents go grey instead: life().)
    if (!v.resident && !v.fed && v.state != Visitor::Leaving && v.sp < lacking_.size() && lacking_[v.sp] > 30.f && !noLeaving) {
        float dl = v.p.x, dr = sim.width() - v.p.x, df = v.p.z, dn = sim.depth() - v.p.z;
        float m = std::min(std::min(dl, dr), std::min(df, dn));
        v.target = m == dl ? vec2{0.f, v.p.z} : m == dr ? vec2{sim.width(), v.p.z} : m == df ? vec2{v.p.x, 0.f} : vec2{v.p.x, sim.depth()};
        v.state = Visitor::Leaving;
        v.hand = -1;
        LOGI("Visitor: the %s leaves", in.key.c_str());
    }
    // Riding a hand: it goes where the hand goes, and steps off where the hand rests near the ground.
    if (v.state == Visitor::OnHand) {
        const HandSense& hs = v.hand >= 0 ? c.hand[v.hand] : c.hand[0];
        if (v.hand < 0 || !hs.valid) {
            v.state = Visitor::Idle; v.hand = -1;
        } else {
            v.p = hs.p + vec3(0, 0.004f, 0);
            float ground = sim.sandAt(clampf(hs.p.x, 0, sim.width()), clampf(hs.p.z, 0, sim.depth()));
            const bool low = hs.p.y - ground < 0.025f && sim.inside(hs.p.x, hs.p.z);
            // Carried to the house door and held there: it goes in (not one just taken out at a window, until it has been
            // somewhere else first).
            if (length(hs.p - c.houseDoor) > 0.12f) v.fromHouse = false;
            if (c.house && v.resident && !v.fromHouse && hs.still > 0.6f && length(hs.p - c.houseDoor) < 0.06f) v.toRest = true;
            const bool moved = len2d(vec2{hs.p.x - v.pickedAt.x, hs.p.z - v.pickedAt.z}) > 0.05f;
            if (low && moved && hs.still > 0.8f) {
                v.p = {clampf(hs.p.x, 0.015f, sim.width() - 0.015f), ground, clampf(hs.p.z, 0.015f, sim.depth() - 0.015f)};
                v.state = Visitor::Eat;   // it gets to work at once
                v.t = 0;
                v.hand = -1;
                v.asked = true;
                v.home = {v.p.x, v.p.z};
                v.cheer = 1;
                doJob(v, c);
                LOGI("Visitor: the %s steps off your hand", in.key.c_str());
            }
        }
        v.moving += (0.f - v.moving) * std::min(1.f, dt * 10.f);
        if (asset) animate(v, c, false, 0);
        return;
    }
    // In the air between the ground and a perch (or climbing a tree): it follows its arc, and nothing else for now.
    if (v.flying) {
        v.flyT += dt;
        const float s = clampf(v.flyT / std::max(v.flyLen, 1e-3f), 0.f, 1.f), e = s * s * (3.f - 2.f * s);
        if (!v.flyToPerch) v.flyTo.y = sim.sandAt(clampf(v.flyTo.x, 0, sim.width()), clampf(v.flyTo.z, 0, sim.depth())) + (flier ? in.hover : 0.f);
        vec3 np = v.flyFrom + (v.flyTo - v.flyFrom) * e;
        np.y += v.flyArc * std::sin(kPi * s);
        const float mx = np.x - v.p.x, mz = np.z - v.p.z;
        if (mx * mx + mz * mz > 1e-10f) v.yaw += std::remainder(std::atan2(mx, mz) - v.yaw, 2 * kPi) * std::min(1.f, dt * 12.f);
        const float sp = length(np - v.p) / std::max(dt, 1e-4f);
        v.p = np;
        v.moving += (1.f - v.moving) * std::min(1.f, dt * 10.f);
        if (s >= 1.f) {
            v.flying = false;
            v.t = 0;
            if (v.flyToPerch) {
                v.perched = true;
                v.perchAt = v.flyTo;
                v.state = Visitor::Idle;
                v.wait = restFor();
                ++perchings;
            } else {
                v.state = v.afterFly;
                v.target = v.afterTarget;
                if (v.state == Visitor::Idle) v.wait = rng_.range(1.f, 3.f);
            }
        }
        if (asset) animate(v, c, true, sp);
        return;
    }
    // A fast hand close by frightens it (less as it learns to trust you).
    if (v.state != Visitor::Leaving && v.state != Visitor::Flee && v.state != Visitor::ToHand) {
        vec3 threat;
        bool scared = false;
        for (int h = 0; h < 2 && !scared; ++h) {
            const HandSense& hs = c.hand[h];
            if (hs.valid && length(hs.v) > 0.45f && length(hs.p - v.p) < in.shy * (1.f - 0.6f * v.trust)) { threat = hs.p; scared = true; }
        }
        if (!scared && v.spook) { threat = v.p + vec3(0.03f, 0.02f, 0.01f); scared = true; }
        v.spook = false;
        bool caught = false;
        if (v.startle > 0) {
            v.startle -= dt;
            if (v.startle <= 0 && !scared) { threat = v.startleFrom; scared = caught = true; }
        }
        if (scared && !caught) {
            int nb[16];
            int k = nearby(v.p.x, v.p.z, 0.09f, nb, 16);
            for (int q = 0; q < k; ++q) {
                Visitor& o = list[size_t(nb[q])];
                if (&o == &v || o.state == Visitor::Flee || o.state == Visitor::Leaving || o.state == Visitor::OnHand || o.startle > 0) continue;
                o.startle = rng_.range(0.12f, 0.55f);
                o.startleFrom = threat;
            }
            ++frights;
        }
        if (scared) {
            vec2 away = {v.p.x - threat.x, v.p.z - threat.z};
            float l = std::sqrt(away.x * away.x + away.y * away.y) + 1e-5f;
            vec2 to = {clampf(v.p.x + away.x / l * 0.18f, 0.02f, sim.width() - 0.02f), clampf(v.p.z + away.y / l * 0.18f, 0.02f, sim.depth() - 0.02f)};
            if (!flier && !needs::walkable(sim, to.x, to.y)) pick(v.sp, sim, here, 0.3f, to);
            v.target = hides ? here : to;
            v.state = Visitor::Flee;
            v.hand = -1;
            v.t = 0;
            v.startle = -1;
            v.petT = 0;
        }
    }
    // Food on a still, open hand nearby (in M1 any seed stands in for its favourite offering).
    if ((v.state == Visitor::Idle || v.state == Visitor::Wander) && v.hand < 0 && c.handSeed)
        for (int h = 0; h < 2; ++h) {
            const HandSense& hs = c.hand[h];
            if (hs.valid && hs.free && c.handSeed[h] >= 0 && hs.still > 0.6f && length(hs.p - v.p) < 0.22f && hs.p.y < sim.sandAt(v.p.x, v.p.z) + 0.06f + in.hover) {
                v.hand = h;
                v.state = Visitor::Wander;
            }
        }
    if (v.hand >= 0 && v.state != Visitor::ToHand) {
        const HandSense& hs = c.hand[v.hand];
        if (!hs.valid || !c.handSeed || c.handSeed[v.hand] < 0 || length(hs.v) > 0.25f) {
            v.hand = -1;
        } else {
            v.target = {clampf(hs.p.x, 0.015f, sim.width() - 0.015f), clampf(hs.p.z, 0.015f, sim.depth() - 0.015f)};
            if (dist2(v.p, v.target) < 0.03f * 0.03f) {
                c.handSeed[v.hand] = -1;   // eaten
                v.trust = std::min(1.f, v.trust + 0.34f);
                v.hand = -1;
                v.state = Visitor::Eat;
                v.t = 0;
                v.cheer = 1;
                ++fedEvents;
                v.fed = true;
                lastEventSp = v.sp;
                if (v.spirit > 0.99f) v.blooming = true;   // trust brings it all the way here
                LOGI("Visitor: the %s eats from your hand (trust %.2f)", in.key.c_str(), v.trust);
            }
        }
    }
    // Petting: slow strokes from a free hand just over its back.
    if (v.spirit < 0.5f && (v.state == Visitor::Idle || v.state == Visitor::Eat || v.state == Visitor::Wander) && v.petCool <= 0) {
        bool stroked = false;
        const float top = v.p.y + in.height * v.size + in.hover;
        for (int h = 0; h < 2; ++h) {
            const HandSense& hs = c.hand[h];
            float sp = length(hs.v);
            if (hs.valid && hs.free && sp > 0.01f && sp < 0.20f && len2d(vec2{hs.p.x - v.p.x, hs.p.z - v.p.z}) < 0.04f && hs.p.y > top - 0.01f && hs.p.y < top + 0.04f)
                stroked = true;
        }
        v.petT = stroked ? v.petT + dt : std::max(0.f, v.petT - dt * 0.5f);
        if (stroked) { v.state = Visitor::Idle; v.wait = std::max(v.wait, v.t + 1.f); }
        if (v.petT > 1.5f) {
            v.petT = 0;
            v.petCool = 6.f;
            v.trust = std::min(1.f, v.trust + 0.12f);
            v.cheer = 1;
            ++petted;
            lastEventSp = v.sp;
            LOGI("Visitor: the %s leans into your hand (trust %.2f)", in.key.c_str(), v.trust);
        }
    }
    // A friend comes to a still hand held out low beside it, and climbs on.
    if ((v.friendly || (v.resident && tableFull())) && v.hand < 0 && (v.state == Visitor::Idle || v.state == Visitor::Wander)) {
        int best = -1;
        for (int h = 0; h < 2; ++h) {
            const HandSense& hs = c.hand[h];
            float ground = sim.sandAt(clampf(hs.p.x, 0, sim.width()), clampf(hs.p.z, 0, sim.depth()));
            bool taken = false;   // one rider to a hand
            for (const Visitor& o : list) taken |= &o != &v && o.hand == h && (o.state == Visitor::ToHand || o.state == Visitor::OnHand);
            if (hs.valid && hs.free && !taken && (!c.handSeed || c.handSeed[h] < 0) && hs.still > 0.5f && len2d(vec2{hs.p.x - v.p.x, hs.p.z - v.p.z}) < 0.10f &&
                hs.p.y - ground < 0.03f)
                best = h;
        }
        // The one right beside the hand makes up its mind soonest (so the nearest climbs on, not whoever is first in line).
        const float near = best >= 0 ? len2d(vec2{c.hand[best].p.x - v.p.x, c.hand[best].p.z - v.p.z}) : 1.f;
        v.handFor = best >= 0 ? v.handFor + dt * (1.f + 20.f * std::max(0.f, 0.10f - near)) : 0.f;
        if (best >= 0 && v.handFor > 1.2f) { v.hand = best; v.state = Visitor::ToHand; v.t = 0; v.handFor = 0; }
    }
    if (v.state == Visitor::ToHand) {
        const HandSense& hs = c.hand[std::max(0, v.hand)];
        if (v.hand < 0 || !hs.valid || hs.still < 0.2f || v.t > 8.f) {
            v.state = Visitor::Idle; v.hand = -1; v.t = 0;
        } else {
            v.target = {clampf(hs.p.x, 0.015f, sim.width() - 0.015f), clampf(hs.p.z, 0.015f, sim.depth() - 0.015f)};
            if (dist2(v.p, v.target) < 0.02f * 0.02f) {
                v.state = Visitor::OnHand;
                v.pickedAt = hs.p;
                v.cheer = 1;
                LOGI("Visitor: the %s climbs onto your hand", in.key.c_str());
                return;
            }
        }
    }

    life(v, c);
    // Up on a perch, anything but resting or preening takes it down first (a fright, a job, food on a hand, a friend's
    // hand held out); so does its perch going (the prop picked up, the tree fallen).
    if (v.toPerch && v.state != Visitor::Wander) v.toPerch = false;
    if (v.perched && (v.perch < 0 || (v.state != Visitor::Idle && v.state != Visitor::Eat))) {
        const bool rest = v.state == Visitor::Idle || v.state == Visitor::Eat;
        if (v.state == Visitor::Eat) v.state = Visitor::Idle;
        leavePerch(v, c, rest ? here : v.target);
        if (v.flying) {
            if (asset) animate(v, c, true, 0);
            return;
        }
    }

    // A day bird or climber still about after dark looks for somewhere to roost (a night one, by day).
    if (v.state == Visitor::Wander && !v.toPerch && v.hand < 0 && v.spirit < 0.5f && v.t > 2.f &&
        (in.perch == Percher::Bird || in.perch == Percher::Climb) && (nightKind(in) ? !c.night : c.night) && rng_.range(0.f, 1.f) < dt * 0.8f &&
        goPerch(v, c, in.perch == Percher::Climb ? 0.22f : 0.35f) && v.flying) {
        if (asset) animate(v, c, true, 0);
        return;
    }

    bool walking = v.state == Visitor::Arriving || v.state == Visitor::Wander || (v.state == Visitor::Flee && !hides) || v.state == Visitor::Leaving ||
                   v.state == Visitor::Work || v.state == Visitor::ToHand;
    float speedNow = 0;
    // Whether to see if it has ended up inside a tree or a prop this frame: one walking close by something, and the
    // rest every eighth frame (a prop may be set down on one standing still).
    bool pushOut = !walking && ((routeTick_ + int(&v - list.data())) & 7) == 0;
    if (walking) {
        // How far it stands from the nearest tree or prop: one look a frame (the field changes by no more than it moves,
        // so far from everything it needs no more looks than that).
        const float cHere = ob.ready() ? ob.clearance(here, flier) : Obstacles::kReach;
        // A target inside a tree or a prop: the nearest clear spot beside it instead (fliers mind only tall things).
        const bool newTarget = std::fabs(v.target.x - v.lastTarget.x) + std::fabs(v.target.y - v.lastTarget.y) > 0.002f;
        if (ob.ready() && v.hand < 0 && (newTarget || v.stallT > 0) && ob.clearance(v.target, flier) < need)
            v.target = ob.outside(v.target, need, flier);
        if (newTarget) { v.lastTarget = v.target; v.bestD = 1e9f; v.stallT = 0; v.viaOn = false; }
        vec2 d = {v.target.x - v.p.x, v.target.y - v.p.z};
        float l = std::sqrt(d.x * d.x + d.y * d.y);
        // Not getting any closer (a pocket, or props too close together to pass): a way round, walked to first. Only
        // beside a tree or prop: jostled in a crowd in the open, it just waits its turn.
        if (l < v.bestD - (0.004f + 0.3f * in.speed)) { v.bestD = l; v.stallT = 0; }
        else if (cHere < need + 0.03f) { v.stallT += dt; }
        if (v.viaOn && (dist2(v.p, v.via) < 0.012f * 0.012f || v.stallT > 3.f)) { v.viaOn = false; v.stallT = 0; v.bestD = l; }
        if (ob.ready() && v.stallT > 1.5f && !v.viaOn && routeBudget_ > 0 && v.state != Visitor::Leaving && l > 0.02f) {
            --routeBudget_;
            v.stallT = 0;
            v.bestD = l;
            const double rt0 = nowSeconds();
            if (ob.route(here, v.target, need, flier, flier ? nullptr : &sim, v.via, &v.viaRoom)) { v.viaOn = true; ++routes; }
            routeMsMax = std::max(routeMsMax, float((nowSeconds() - rt0) * 1000.0));
            routeMsSum += float((nowSeconds() - rt0) * 1000.0);
        }
        if (v.viaOn) {
            const float vl = std::sqrt(dist2(v.p, v.via));
            if (vl > 1e-4f) d = {(v.via.x - v.p.x) / vl * l, (v.via.y - v.p.z) / vl * l};
        }
        float step = in.speed * (v.state == Visitor::Flee ? 2.4f : 1.f) * dt;
        float crowded = 0;
        if (l > 1e-5f && v.state != Visitor::Leaving && v.state != Visitor::ToHand) {
            int nb[12];
            int k = nearby(v.p.x, v.p.z, 0.055f, nb, 12);
            vec2 push = {0, 0};
            for (int q = 0; q < k; ++q) {
                const Visitor& o = list[size_t(nb[q])];
                if (&o == &v || o.state == Visitor::OnHand || o.perched || o.flying) continue;
                float ax = v.p.x - o.p.x, az = v.p.z - o.p.z, dd = std::sqrt(ax * ax + az * az);
                float reach = 0.019f * (v.size + o.size);
                if (dd < reach && dd > 1e-5f) { float kk = 1.f - dd / reach; push.x += ax / dd * kk; push.y += az / dd * kk; }
            }
            crowded = std::sqrt(push.x * push.x + push.y * push.y);
            if (crowded > 0) {
                d.x = d.x / l + push.x * 1.6f; d.y = d.y / l + push.y * 1.6f;
                float nl = std::sqrt(d.x * d.x + d.y * d.y);
                if (nl > 1e-4f) { d.x *= l / nl; d.y *= l / nl; } else { d = {v.target.x - v.p.x, v.target.y - v.p.z}; }
            }
        }
        // Round trees, props and homes: the way ahead bent along the edge of whatever stands in it (game/obstacles.h).
        bool shut = false;
        const float ahead = need * 0.5f + std::max(0.012f, step / std::max(dt, 1e-4f) * 0.35f);
        if (v.sideFor > 0) v.sideFor -= dt;
        if (l > 1e-5f && ob.ready() && cHere <= need + ahead + 0.002f) {   // something within reach ahead
            vec2 u = {d.x / l, d.y / l};
            const vec2 u0 = u;
            int8_t side = v.side;
            if (ob.steer(here, u, v.viaOn ? std::min(need, v.viaRoom) : need, ahead, flier, side)) {
                if (u.x != u0.x || u.y != u0.y) {
                    if (v.side == 0) ++detours;
                    v.side = side;
                    v.sideFor = 0.6f;
                } else if (v.sideFor <= 0) {
                    v.side = 0;
                }
                d = {u.x * l, u.y * l};
                if (cHere < need * 0.5f + step) pushOut = true;
            } else {
                shut = v.state != Visitor::Leaving;   // one on its way out pushes on regardless
            }
        }
        // Shut in: a way round, if there is one, before it gives up (it sets off along it next frame). If another has
        // the search this frame, it waits its turn (a second at most).
        bool routed = false;
        if (shut && !v.viaOn && routeBudget_ == 0 && l > 0.02f && v.stallT < 1.f) { v.stallT += dt; routed = true; shut = false; }
        if (shut && !v.viaOn && routeBudget_ > 0 && l > 0.02f) {
            --routeBudget_;
            const double rt0 = nowSeconds();
            if (ob.route(here, v.target, need, flier, flier ? nullptr : &sim, v.via, &v.viaRoom)) { v.viaOn = true; ++routes; routed = true; shut = false; }
            routeMsMax = std::max(routeMsMax, float((nowSeconds() - rt0) * 1000.0));
            routeMsSum += float((nowSeconds() - rt0) * 1000.0);
        }
        if (routed) {
            // (turning onto its way round)
        } else if (l < std::max(step, 0.006f) || (crowded > 0.35f && l < 0.04f && v.hand < 0 && v.state != Visitor::Work)) {
            if (v.state == Visitor::Leaving) { v.gone = true; return; }
            if (v.state == Visitor::Work) {
                doJob(v, c);
                v.state = Visitor::Eat;   // its signature clip plays while it works
                v.t = 0;
            } else if (v.state == Visitor::Wander && v.toPerch && v.perch >= 0 && v.perch < int(ob.perches.size())) {
                // At the foot of its tree: up it goes.
                v.perchAt = ob.perches[size_t(v.perch)].p;
                flyTo(v, v.perchAt, true, c);
                if (asset) animate(v, c, true, 0);
                return;
            } else if (v.state != Visitor::ToHand) {
                v.state = Visitor::Idle;
                v.t = 0;
                v.wait = rng_.range(1.5f, 5.f);
            }
        } else {
            float nx = v.p.x + d.x / l * step, nz = v.p.z + d.y / l * step;
            // (standing on ground it can't stand on, such as snow it was set down on, any step off it will do)
            bool ok = v.state == Visitor::Leaving || flier || in.lure == Lure::PondReed || needs::walkable(sim, nx, nz) || !needs::walkable(sim, v.p.x, v.p.z);
            if (shut) ++stuck;
            if (!ok || v.t > 14.f || shut) {
                v.toPerch = false;
                v.viaOn = false;
                if (v.state == Visitor::Work && l < 0.06f) {
                    // As close as it can get: it works from here.
                    doJob(v, c);
                    v.state = Visitor::Eat;
                } else if (v.state == Visitor::Work || shut) { v.state = Visitor::Idle; v.wait = rng_.range(1.f, 2.5f); }
                else if (!pick(v.sp, sim, v.resident ? v.home : here, 0.25f, v.target)) { v.state = Visitor::Idle; v.wait = 2.f; }
                v.t = 0;
            } else {
                v.p.x = clampf(nx, 0.f, sim.width());
                v.p.z = clampf(nz, 0.f, sim.depth());
                float want = std::atan2(d.x, d.y);
                v.yaw += std::remainder(want - v.yaw, 2 * kPi) * std::min(1.f, dt * 10.f);
                v.hopPhase += step / 0.022f * kPi;
                speedNow = step / std::max(dt, 1e-4f);
            }
        }
    } else if (v.state == Visitor::Idle && v.perched) {
        // Resting up there. Then on to another perch close by, a preen, or down to wander.
        if (v.t > v.wait) {
            const bool sleepHours = nightKind(in) ? !c.night : c.night;
            int to = -1;
            v.t = 0;
            if (sleepHours && in.perch != Percher::Insect) {
                v.wait = 20.f;   // it roosts on
            } else if (rng_.range(0.f, 1.f) < 0.3f && (to = findPerch(v, c, in.perch == Percher::Climb ? 0.10f : 0.25f)) >= 0) {
                if (v.perch >= 0 && v.perch < int(perchTaken_.size())) perchTaken_[size_t(v.perch)] = 0;
                perchTaken_[size_t(to)] = 1;
                v.perch = to; v.perchVer = ob.version; v.perchAt = ob.perches[size_t(to)].p;
                flyTo(v, v.perchAt, true, c);
            } else if (rng_.range(0.f, 1.f) < 0.3f) {
                v.state = Visitor::Eat;
            } else {
                vec2 to2 = here;
                pick(v.sp, sim, v.resident ? v.home : here, 0.2f, to2);
                v.state = Visitor::Wander;
                v.target = to2;
                leavePerch(v, c, to2);
            }
        }
    } else if (v.state == Visitor::Idle) {
        // Now and then a bird flies up to a perch, a climber goes up a tree, an insect settles on a flower (most of all
        // as night comes on, for a day bird).
        bool went = false;
        if (v.t > v.wait && in.perch != Percher::None && v.spirit < 0.5f && v.hand < 0) {
            const bool sleepHours = nightKind(in) ? !c.night : c.night;
            const float chance = sleepHours && in.perch != Percher::Insect ? 0.85f : in.perch == Percher::Bird ? 0.4f : in.perch == Percher::Climb ? 0.25f : 0.35f;
            went = rng_.range(0.f, 1.f) < chance && goPerch(v, c, in.perch == Percher::Climb ? 0.22f : 0.35f);
        }
        if (!went && v.t > v.wait) {
            if (likes(v.sp, sim, v.p.x, v.p.z) && rng_.range(0.f, 1.f) < 0.4f) {
                v.state = Visitor::Eat;
            } else {
                // Residents keep near home; now and then one goes to keep somebody company.
                bool joined = false;
                if (list.size() > 1 && rng_.range(0.f, 1.f) < 0.25f) {
                    const Visitor& o = list[size_t(rng_.range(0.f, float(list.size()) - 0.01f))];
                    float a = rng_.range(-kPi, kPi);
                    vec2 by = {o.p.x + std::sin(a) * 0.05f, o.p.z + std::cos(a) * 0.05f};
                    if (&o != &v && o.state != Visitor::OnHand && dist2(v.p, by) < 0.25f * 0.25f && likes(v.sp, sim, by.x, by.y)) { v.target = by; joined = true; }
                }
                vec2 from = v.resident ? v.home : here;
                v.state = joined || pick(v.sp, sim, from, v.resident ? 0.18f : 0.22f, v.target) ? Visitor::Wander : Visitor::Idle;
                v.wait = rng_.range(1.5f, 4.f);
            }
            v.t = 0;
        }
    } else if (v.state == Visitor::Eat) {
        const ClipSet* cs = asset ? &clipsOf(*asset) : nullptr;
        float eatFor = cs && cs->sig >= 0 ? std::clamp(asset->duration(cs->sig), 2.5f, 5.5f) : 2.5f;
        if (v.t > eatFor) { v.state = Visitor::Idle; v.t = 0; v.wait = rng_.range(1.f, 3.f); }
    } else if (v.state == Visitor::Flee && hides) {
        float hideFor = asset ? std::max(3.f, asset->duration(clipsOf(*asset).flee)) : 4.f;
        if (v.t > hideFor) { v.state = Visitor::Idle; v.t = 0; v.wait = rng_.range(1.f, 3.f); }
    }
    // Two that have ended up on top of each other ease apart.
    if (!walking && v.state != Visitor::Flee && !v.perched && !v.flying) {
        int nb[8];
        int k = nearby(v.p.x, v.p.z, 0.05f, nb, 8);
        for (int q = 0; q < k; ++q) {
            const Visitor& o = list[size_t(nb[q])];
            if (&o == &v || o.state == Visitor::OnHand || o.perched || o.flying) continue;
            float ax = v.p.x - o.p.x, az = v.p.z - o.p.z, dd = std::sqrt(ax * ax + az * az);
            float reach = 0.015f * (v.size + o.size);
            if (dd < reach) {
                if (dd < 1e-4f) { ax = std::sin(v.yaw + 1.f); az = std::cos(v.yaw + 1.f); dd = 1.f; }
                float nx = v.p.x + ax / dd * 0.004f * dt, nz = v.p.z + az / dd * 0.004f * dt;
                if (flier || needs::walkable(sim, nx, nz)) { v.p.x = nx; v.p.z = nz; }
            }
        }
    }
    // Set down inside a tree or a prop (or a prop set down on it): it eases out.
    if (pushOut && !v.perched && !v.flying && ob.ready()) {
        const float cl = ob.clearance({v.p.x, v.p.z}, flier);
        if (cl < need * 0.5f) {
            const vec2 g = ob.gradient({v.p.x, v.p.z}, flier);
            const float mv = std::min(0.05f * dt, need * 0.5f - cl);
            const float nx = clampf(v.p.x + g.x * mv, 0.012f, sim.width() - 0.012f), nz = clampf(v.p.z + g.y * mv, 0.012f, sim.depth() - 0.012f);
            if (flier || needs::walkable(sim, nx, nz)) { v.p.x = nx; v.p.z = nz; }
        }
    }
    if (v.faceFor > 0) {
        v.faceFor -= dt;
        if (!walking && v.state != Visitor::Flee) v.yaw += std::remainder(v.faceYaw - v.yaw, 2 * kPi) * std::min(1.f, dt * 4.f);
    }
    // Wandering spirit -> bloomed.
    if (v.state != Visitor::Arriving && v.state != Visitor::Leaving && v.sp < lureMet.size() && lureMet[v.sp]) v.content += dt;
    if (!v.blooming && v.spirit > 0.99f && v.content > (early() ? 25.f : bloomAfter)) v.blooming = true;
    if (v.blooming && v.spirit > 0) {
        if (v.spirit == 1.f) { ++blooms; lastEventSp = v.sp; LOGI("Visitor: the %s blooms", in.key.c_str()); }
        v.spirit = std::max(0.f, v.spirit - dt / 5.f);
        if (v.spirit <= 0.f) {
            // All here (2026-11-19 polish): a little pop, a happy wiggle, and a look across the table at the player.
            v.fresh = 0;
            v.cheer = 1;
            v.faceYaw = std::atan2(sim.width() * 0.5f - v.p.x, sim.depth() + 0.45f - v.p.z);
            v.faceFor = 2.5f;
        }
    }
    if (v.fresh >= 0) { v.fresh += dt; if (v.fresh > 8.f) v.fresh = -1; }
    v.moving += ((walking ? 1.f : 0.f) - v.moving) * std::min(1.f, dt * 10.f);
    if (asset) animate(v, c, walking, speedNow);
    float ground = sim.sandAt(clampf(v.p.x, 0, sim.width()), clampf(v.p.z, 0, sim.depth()));
    float water = sim.waterAt(clampf(v.p.x, 0, sim.width()), clampf(v.p.z, 0, sim.depth()));
    if (v.perched) {
        v.p = v.perchAt;   // sitting on its perch
    } else if (flier) {
        // Fliers hover, bobbing, and settle on the ground to work and to sleep.
        float lift = (v.state == Visitor::Eat || c.night) ? 0.f : in.hover;
        float bob = 0.004f * std::sin(v.t * 3.1f + v.size * 20.f);
        float want = std::max(ground, ground + water) + lift + (lift > 0 ? bob : 0.f);
        v.p.y += (want - v.p.y) * std::min(1.f, dt * 4.f);
    } else {
        v.p.y = ground + (in.lure == Lure::PondReed ? std::max(0.f, water - 0.003f) : 0.f);
    }
}

// Skinned creatures: choose the body clip from the state, keep gaits in step with the ground, blink, and set the lids
// for the mood (docs/ANIMATION.md).
void Visitors::animate(Visitor& v, CritterCtx& c, bool walking, float speed) {
    const CreatureAsset& a = *assetOf(c, v.sp);
    const ClipSet& k = clipsOf(a);
    const SpeciesDef& d = speciesDef(v.sp);
    AnimState& s = v.anim;
    if (s.seed == 1) s.seed = uint32_t(rng_.range(1.f, 1e6f)) * 2654435761u | 1u;   // each one blinks on its own clock
    s.rate = 1;
    const bool asleep = c.night && v.resident && !walking && v.state == Visitor::Idle;
    if (v.flying && k.fly >= 0) {
        animPlay(s, k.fly, true, 0.15f);
    } else if (v.state == Visitor::Flee && k.flee >= 0) {
        animPlay(s, k.flee, false, 0.12f);
    } else if (v.cheer > 0 && k.happy >= 0 && v.state != Visitor::Eat) {
        animPlay(s, k.happy, false, 0.2f);
        if (s.clip == k.happy && animDone(s, a)) v.cheer = 0;
    } else if (v.state == Visitor::Eat && k.sig >= 0) {
        animPlay(s, k.sig, false, 0.3f);
    } else if (walking && k.move >= 0) {
        animPlay(s, k.move, true, 0.3f);
        s.rate = clampf(speed / std::max(d.speed, 1e-3f), 0.5f, 2.f);
    } else if (asleep && k.sleep >= 0) {
        animPlay(s, k.sleep, true, 0.6f);
    } else if (k.idle >= 0) {
        animPlay(s, k.idle, true, 0.4f);
    } else {
        // Idle with no idle clip (Pottle): the rest pose, now and then a look around.
        bool looking = s.clip == k.look && !animDone(s, a);
        if (!looking) {
            if (s.clip != -1) animPlay(s, -1, false, 0.4f);
            if (k.look >= 0 && v.t > 1.0f && rng_.range(0.f, 1.f) < c.dt * 0.12f) animPlay(s, k.look, false, 0.3f);
        }
    }
    s.lidHold = c.night ? k.sleepy : -1;
    animAdvance(s, a, c.dt, k.blink);
}

// ---------------- Saved residents ----------------
namespace {
const uint32_t kVisMagic = 0x31534956;  // "VIS1"
const uint32_t kHouseMagic = 0x31534F48;  // "HOS1": the Lantern House block after the residents
struct SavedResident { char key[24]; float x, z, yaw, trust, size; uint8_t friendly, pad[3]; };
}

void Visitors::save(FILE* f) const {
    std::vector<SavedResident> out;
    for (const Visitor& v : list) {
        if (!v.resident || v.state == Visitor::Leaving || crowd > 0) continue;
        SavedResident r{};
        std::strncpy(r.key, speciesDef(v.sp).key.c_str(), sizeof(r.key) - 1);
        r.x = v.home.x; r.z = v.home.y; r.yaw = v.yaw; r.trust = v.trust; r.size = v.size; r.friendly = v.friendly;
        out.push_back(r);
    }
    uint32_t hdr[2] = {kVisMagic, uint32_t(out.size())};
    std::fwrite(hdr, sizeof(hdr), 1, f);
    std::fwrite(out.data(), sizeof(SavedResident), out.size(), f);
    // The Lantern House after them, in its own block (older saves end before it).
    std::vector<SavedResident> house;
    for (const Visitor& v : resting) {
        SavedResident r{};
        std::strncpy(r.key, speciesDef(v.sp).key.c_str(), sizeof(r.key) - 1);
        r.x = v.home.x; r.z = v.home.y; r.yaw = v.yaw; r.trust = v.trust; r.size = v.size; r.friendly = v.friendly;
        house.push_back(r);
    }
    uint32_t hh[2] = {kHouseMagic, uint32_t(house.size())};
    std::fwrite(hh, sizeof(hh), 1, f);
    std::fwrite(house.data(), sizeof(SavedResident), house.size(), f);
}

void Visitors::load(FILE* f, const SandSim& sim) {
    uint32_t hdr[2];
    if (std::fread(hdr, sizeof(hdr), 1, f) != 1 || hdr[0] != kVisMagic || hdr[1] > 200) return;
    std::vector<SavedResident> in(hdr[1]);
    if (std::fread(in.data(), sizeof(SavedResident), in.size(), f) != in.size()) return;
    for (const SavedResident& r : in) {
        char key[25] = {};
        std::memcpy(key, r.key, 24);
        Species s = speciesByKey(key);
        if (s == kNoSpecies) continue;
        Visitor* v = placeResident(s, sim, {r.x, r.z}, r.trust);
        v->yaw = r.yaw; v->size = r.size; v->friendly = r.friendly != 0;
    }
    uint32_t hh[2];
    if (std::fread(hh, sizeof(hh), 1, f) == 1 && hh[0] == kHouseMagic && hh[1] <= 200) {
        std::vector<SavedResident> house(hh[1]);
        if (std::fread(house.data(), sizeof(SavedResident), house.size(), f) == house.size())
            for (const SavedResident& r : house) {
                char key[25] = {};
                std::memcpy(key, r.key, 24);
                Species s = speciesByKey(key);
                if (s == kNoSpecies) continue;
                Visitor v;
                v.sp = s; v.state = Visitor::Idle; v.spirit = 0; v.resident = true; v.trust = r.trust; v.friendly = r.friendly != 0;
                v.home = {r.x, r.z}; v.yaw = r.yaw; v.size = r.size;
                resting.push_back(v);
            }
        LOGI("Visitors: %zu asleep in the Lantern House", resting.size());
    }
    LOGI("Visitors: %zu residents back from the save", list.size());
}

// ---------------------------------------------------------------------------------------------------------------
// Want pictures (2026-11-18). Each want maps to the nearest picture we have; several wants show two (a lawn and a
// sunbell). A want with no picture yet shows the "unknown" outline, and the card's words still say it.
Meal mealOf(Species s) {
    const std::string& k = speciesDef(s).key;
    if (k == "worm" || k == "mole") return Meal::Soil;
    if (k == "ant" || k == "sparrow" || k == "crab" || k == "toad" || k == "pigeon" || k == "canary" || k == "chicken" || k == "duck" ||
        k == "mouse" || k == "cricket" || k == "squirrel" || k == "crow" || k == "dragonfly" || k == "marmot") return Meal::Seed;
    if (k == "beetle" || k == "butterfly" || k == "moth" || k == "hedgehog" || k == "firefly" || k == "treefrog" || k == "lizard" ||
        k == "silkmoth" || k == "fly") return Meal::Berry;
    return Meal::Slice;
}

int wantPictures(Species s, bool stay, const char* out[3]) {
    if (s >= Species(speciesCount())) return 0;
    const SpeciesDef& d = speciesDef(s);
    int n = 0;
    auto put = [&](const char* a, const char* b = nullptr) { out[n++] = a; if (b && n < 3) out[n++] = b; };
    if (stay && d.stay != Stay::Same) {
        switch (d.stay) {
            case Stay::Shade: put("home_umbrella"); break;
            case Stay::Soil: case Stay::Mud: case Stay::Bank: put("need_burrow"); break;
            case Stay::Hut: case Stay::TroughHut: case Stay::Coop: put("need_hut"); break;
            case Stay::Flowers: case Stay::Plants: case Stay::FlowerKinds: put("need_sunbell"); break;
            case Stay::Lawn: put("need_lawn"); break;
            case Stay::Tall: put("need_tallgrass"); break;
            case Stay::Pond: case Stay::DeepPond: case Stay::LogWater: case Stay::ShallowsStay: case Stay::Lotus: case Stay::Bridge:
            case Stay::Stepping: case Stay::Spring: case Stay::DishStone: put("need_pond"); break;
            case Stay::Moonflowers: put("need_sunbell", "tod_night"); break;
            case Stay::Reeds: put("need_reed"); break;
            case Stay::Stone: case Stay::Ledge: case Stay::LedgeNest: case Stay::RockWaterStay: put("need_rock"); break;
            case Stay::LeafPile: case Stay::Hollow: case Stay::HutLog: case Stay::Den: case Stay::DenBank: put("home_burrow"); break;
            case Stay::Perch: put("home_nestbox"); break;
            case Stay::PerchFlowers: put("home_nestbox", "need_sunbell"); break;
            case Stay::PondLawn: put("need_pond", "need_lawn"); break;
            case Stay::Fold: case Stay::HutFence: put("home_fence"); break;
            case Stay::CastleKeep: put("need_castle"); break;
            case Stay::SandBank: case Stay::Sand: case Stay::StoneSand: case Stay::NestWater: put("need_nest"); break;
            case Stay::BambooStay: case Stay::PaddyStay: case Stay::Thicket: put("seed_reed"); break;
            case Stay::SnowWaterStay: case Stay::SnowStay: put("need_snow"); break;
            case Stay::HutLantern: put("home_lantern"); break;
            case Stay::Gate: put("home_gate"); break;
            default: put("need_unknown"); break;
        }
        return n;
    }
    switch (d.lure) {
        case Lure::DampSoil: case Lure::SoilDamp: case Lure::Damp: case Lure::DampSand: case Lure::BareDirt: case Lure::Hard:
        case Lure::Slope: case Lure::Bank: put("need_burrow"); break;
        case Lure::LooseSeeds: case Lure::SeedsWater: case Lure::SandSprouts: put("need_seeds"); break;
        case Lure::Flowers: case Lure::FlowerPair: case Lure::FlowerKinds: case Lure::ShrubBloom: case Lure::FlowerGate:
        case Lure::SickPlant: case Lure::WiltMeadow: case Lure::FadedBed: put("need_sunbell"); break;
        case Lure::NightBloom: put("need_sunbell", "tod_night"); break;
        case Lure::LawnSunbell: put("need_lawn", "need_sunbell"); break;
        case Lure::TallSeeds: put("need_tallgrass", "need_seeds"); break;
        case Lure::PondReed: case Lure::PondReedClean: put("need_pond", "need_reed"); break;
        case Lure::TallWater: put("need_tallgrass", "need_pond"); break;
        case Lure::TallEdge: case Lure::Tall: case Lure::TwoTall: put("need_tallgrass"); break;
        case Lure::TallStone: case Lure::Rock: case Lure::LedgeOpen: put("need_rock"); break;
        case Lure::PondStones: case Lure::Pond: case Lure::DeepPond: case Lure::BigPond: case Lure::Shallows: case Lure::Running:
        case Lure::BigPondThirsty: case Lure::WallowPond: case Lure::LostInWater: case Lure::Cucumber: put("need_pond"); break;
        case Lure::WarmSand: case Lure::DrySand: case Lure::SandByWaterDry: put("need_nest"); break;
        case Lure::HutResidents: case Lure::Hut: put("need_hut"); break;
        case Lure::LawnHut: put("need_lawn", "need_hut"); break;
        case Lure::TallHut: put("need_tallgrass", "need_hut"); break;
        case Lure::DryDirtLawn: put("need_burrow", "need_lawn"); break;
        case Lure::Perch: put("home_nestbox"); break;
        case Lure::LeafPile: put("home_burrow"); break;
        case Lure::FencedYard: put("home_fence"); break;
        case Lure::Castle: put("need_castle"); break;
        case Lure::Lawn: case Lure::DryLawn: put("need_lawn"); break;
        case Lure::Bamboo: case Lure::Paddy: put("seed_reed"); break;
        case Lure::RockInWater: put("need_rock", "need_pond"); break;
        case Lure::SnowWater: case Lure::Snow: put("need_snow"); break;
        case Lure::Lanterns: put("home_lantern"); break;
        case Lure::Parasol: put("home_umbrella"); break;
        case Lure::RoostFruit: case Lure::BigFruit: case Lure::FruitTrees: put("seed_berry"); break;
        default: put("need_unknown"); break;
    }
    return n;
}

const char* whenPicture(Species s) {
    if (s >= Species(speciesCount())) return nullptr;
    switch (speciesDef(s).when) {
        case When::Night: return "tod_night";
        case When::Dusk: return "tod_sunset";
        case When::Dawn: return "tod_dawn";
        default: return nullptr;
    }
}

// A guest in the garden: come, not yet settled, not on its way out (one at a time, step 8).
bool Visitors::guestHere() const {
    for (const Visitor& v : list) if (!v.resident && v.state != Visitor::Leaving && v.state != Visitor::Watch && !v.toRest) return true;
    return false;
}

int Visitors::watching() const {
    int n = 0;
    for (const Visitor& v : list) n += v.state == Visitor::Watch ? 1 : 0;
    return n;
}

Visitor* Visitors::watcher(Species s) {
    for (Visitor& v : list) if (v.sp == s && v.state == Visitor::Watch) return &v;
    return nullptr;
}
