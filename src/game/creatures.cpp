#include "game/creatures.h"
#include <limits>
#include "core/log.h"
#include "game/text.h"
#include "game/world.h"
#include "sim/particles.h"
#include "sim/sandsim.h"

namespace {
const float INF = std::numeric_limits<float>::infinity();
constexpr float kMinSand = 0.012f;      // m^2 of open sand a Scuttlebug wants (120 cm^2)
constexpr float kBurrowDepth = 0.015f;  // a home is a pit this deep in damp sand
constexpr float kWalk = 0.045f, kRun = 0.14f;

float dist2(vec2 a, vec2 b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }
// The garden's trees and props (game/obstacles.h), while Creatures::update runs: a Scuttlebug walks round them too.
const Obstacles* gObs = nullptr;
constexpr float kClear = 0.0135f;   // how far it keeps from them (it is about 3.5 cm across)
vec2 xz(const vec3& p) { return {p.x, p.z}; }

void setState(Critter& k, Critter::State s) {
    if (k.state == s) return;
    LOGI("Scuttlebug: %s -> %s (trust %.2f%s)", critterStateName(k.state), critterStateName(s), k.trust, k.hasHome ? ", has a burrow" : "");
    k.state = s;
    k.t = 0;
}

// Walks sideways toward k.target. Returns true when it has arrived or can't go on.
bool stepToward(Critter& k, const SandSim& sim, float speed, float dt, float arrive = 0.004f) {
    float dx = k.target.x - k.p.x, dz = k.target.y - k.p.z;
    float d = std::sqrt(dx * dx + dz * dz);
    if (d < arrive) { k.moving += (0 - k.moving) * std::min(1.f, dt * 10); return true; }
    float step = std::min(d - arrive * 0.5f, speed * dt);
    vec2 u = {dx / d, dz / d};
    if (gObs && gObs->ready() && d > kClear + 0.01f) {
        // Round trees and props: the way ahead bent along the edge of what stands in it.
        int8_t side = 0;
        if (!gObs->steer({k.p.x, k.p.z}, u, kClear, kClear * 0.5f + std::max(0.012f, speed * 0.35f), false, side)) return true;
    }
    float nx = k.p.x + u.x * step, nz = k.p.z + u.y * step;
    if (!needs::walkable(sim, nx, nz)) return true;
    k.p.x = nx; k.p.z = nz;
    // A crab walks sideways: the body faces across the direction of travel.
    float want = std::atan2(u.x, u.y) + kPi * 0.5f;
    k.yaw += std::remainder(want - k.yaw, 2 * kPi) * std::min(1.f, dt * 8);
    k.legPhase += step * 260.f;
    k.moving += (1 - k.moving) * std::min(1.f, dt * 10);
    return false;
}

bool pickWander(Critter& k, const SandSim& sim, Rng& rng, vec2 around, float radius) {
    for (int n = 0; n < 12; ++n) {
        float a = rng.range(0, 2 * kPi), r = radius * std::sqrt(rng.uniform());
        float x = around.x + std::cos(a) * r, z = around.y + std::sin(a) * r;
        if (!needs::walkable(sim, x, z)) continue;
        if (gObs && gObs->clearance({x, z}, false) < kClear) continue;   // not inside a tree or prop
        // It likes sand under its feet; other ground only now and then.
        if (sim.dirtAt(x, z) > 0.5f && n < 9) continue;
        k.target = {x, z};
        return true;
    }
    return false;
}
}  // namespace

const char* critterStateName(Critter::State s) {
    static const char* n[] = {"arriving", "wandering", "idle", "going to dig", "digging", "going home", "in its burrow",
                              "going to food", "eating", "coming to your hand", "on your hand", "fleeing", "leaving"};
    return n[int(s)];
}

// ---------------------------------------------------------------------------------------------
// Needs reader
// ---------------------------------------------------------------------------------------------
namespace needs {
float openSandArea(const SandSim& sim) {
    int n = 0;
    for (int j = 0; j < sim.nz; j += 2)
        for (int i = 0; i < sim.nx; i += 2) {
            int c = sim.idx(i, j);
            if (sim.dirt[c] + sim.snow[c] < 0.3f && sim.w[c] < 0.001f && sim.h[c] > sim.rock[c] + 0.003f) ++n;
        }
    return n * 4 * sim.dx * sim.dx;
}

bool dampSand(const SandSim& sim, float x, float z) {
    float m = sim.moistureAt(x, z);
    return sim.dirtAt(x, z) + sim.snowAt(x, z) < 0.3f && m > 0.15f && m < 0.93f && sim.waterAt(x, z) < 0.0005f;
}

float pitDepth(const SandSim& sim, float x, float z) {
    float ring = 0;
    for (int k = 0; k < 8; ++k) {
        float a = k * kPi / 4;
        ring += sim.sandAt(clampf(x + std::cos(a) * 0.014f, 0, sim.width()), clampf(z + std::sin(a) * 0.014f, 0, sim.depth()));
    }
    return ring / 8 - sim.sandAt(x, z);
}

bool findPit(const SandSim& sim, float minDepth, vec2 near, float maxDist, vec2& out) {
    float best = maxDist * maxDist;
    bool found = false;
    for (int j = 6; j < sim.nz - 6; j += 2)
        for (int i = 6; i < sim.nx - 6; i += 2) {
            float x = (i + 0.5f) * sim.dx, z = (j + 0.5f) * sim.dx;
            float d2 = (x - near.x) * (x - near.x) + (z - near.y) * (z - near.y);
            if (d2 >= best) continue;
            int c = sim.idx(i, j);
            // Cheap reject first: the cell must sit well below a neighbour 5 cells away.
            if (sim.h[c + 5] - sim.h[c] < minDepth * 0.6f && sim.h[c - 5] - sim.h[c] < minDepth * 0.6f) continue;
            if (!dampSand(sim, x, z) || pitDepth(sim, x, z) < minDepth) continue;
            best = d2;
            out = {x, z};
            found = true;
        }
    return found;
}

bool walkable(const SandSim& sim, float x, float z) {
    const float e = 0.008f;
    if (x < e || z < e || x > sim.width() - e || z > sim.depth() - e) return false;
    if (sim.waterAt(x, z) > 0.003f || sim.snowAt(x, z) > 0.4f) return false;
    float h = sim.sandAt(x, z), r = sim.rockAt(x, z);
    if (r > 0.001f && h - r < 0.002f) return false;   // bare rock
    float gx = sim.sandAt(x + 0.004f, z) - sim.sandAt(x - 0.004f, z), gz = sim.sandAt(x, z + 0.004f) - sim.sandAt(x, z - 0.004f);
    return gx * gx + gz * gz < (0.008f * 6.f) * (0.008f * 6.f);   // it climbs anything short of a wall (about 80 degrees)
}
}  // namespace needs

// ---------------------------------------------------------------------------------------------
std::string Creatures::journal() const {
    bool home = false;
    float trust = 0;
    for (const Critter& k : list) { home |= k.hasHome; trust = std::max(trust, k.trust); }
    std::string s = std::string(tr("species.scuttlebug")) + "\n";
    s += std::string(needSand ? "+ " : "- ") + tr("scuttlebug.want.sand") + "\n";
    s += std::string(home ? "+ " : "- ") + tr("scuttlebug.want.burrow") + "\n";
    if (list.empty()) return s + tr(needSand ? "scuttlebug.coming" : "scuttlebug.notyet");
    s += std::string(tr(home ? "scuttlebug.lives" : "scuttlebug.visiting")) + "\n";
    s += tr(trust >= 0.99f ? "scuttlebug.trusts" : trust >= 0.3f ? "scuttlebug.wary" : "scuttlebug.shy");
    return s;
}

void Creatures::update(CritterCtx& c) {
    SandSim& sim = *c.sim;
    gObs = c.world ? &c.world->obstacles : nullptr;
    // Read the land every couple of seconds.
    needClock_ += c.dt;
    if (needClock_ > 2.f) {
        needClock_ = 0;
        sandArea = needs::openSandArea(sim);
        needSand = sandArea >= kMinSand;
        needBurrow = false;
        for (const Critter& k : list) needBurrow |= k.hasHome;
    }
    lackSand_ = needSand ? 0.f : lackSand_ + c.dt;

    // The land is the lure: with enough open sand, a Scuttlebug wanders in from the edge.
    if (needSand && c.arrivals && int(list.size()) < std::min(maxHere, kMax)) {
        nextArrivalIn -= c.dt;
        if (nextArrivalIn <= 0) {
            nextArrivalIn = 50.f + rng_.range(0.f, 30.f);
            for (int n = 0; n < 200; ++n) {
                float x = rng_.range(0.02f, sim.width() - 0.02f), z = rng_.range(0.02f, sim.depth() - 0.02f);
                if (sim.dirtAt(x, z) + sim.snowAt(x, z) > 0.3f || !needs::walkable(sim, x, z)) continue;
                // Start at the nearest edge of the slab and head for that patch of sand.
                float dl = x, dr = sim.width() - x, df = z, dn = sim.depth() - z, m = std::min(std::min(dl, dr), std::min(df, dn));
                vec2 e = m == dl ? vec2{0.012f, z} : m == dr ? vec2{sim.width() - 0.012f, z} : m == df ? vec2{x, 0.012f} : vec2{x, sim.depth() - 0.012f};
                if (!needs::walkable(sim, e.x, e.y)) continue;
                Critter k;
                k.p = {e.x, sim.sandAt(e.x, e.y), e.y};
                k.target = {x, z};
                k.yaw = rng_.range(0, 6.28f);
                list.push_back(k);
                LOGI("Scuttlebug: one arrives (%.0f cm2 of open sand), heading for (%.2f, %.2f)", sandArea * 1e4f, x, z);
                break;
            }
        }
    }
    for (size_t i = 0; i < list.size();) {
        updateOne(list[i], c);
        bool gone = list[i].state == Critter::Leaving && list[i].t > 0.5f &&
                    (list[i].p.x < 0.02f || list[i].p.z < 0.02f || list[i].p.x > sim.width() - 0.02f || list[i].p.z > sim.depth() - 0.02f || list[i].t > 30);
        if (gone) { LOGI("Scuttlebug: one has left"); list.erase(list.begin() + i); }
        else ++i;
    }
}

void Creatures::updateOne(Critter& k, CritterCtx& c) {
    SandSim& sim = *c.sim;
    const float dt = c.dt;
    k.t += dt;
    k.hunger = std::min(1.f, k.hunger + dt / 45.f);
    k.noHand = std::max(0.f, k.noHand - dt);
    k.think -= dt;
    float clawWant = 0;
    const vec2 pos = xz(k.p);

    // ---- your hands ----
    if (k.state != Critter::OnHand) {
        float fleeDist = k.trust >= 0.99f ? 0.035f : (k.trust >= 0.3f ? 0.07f : 0.13f);
        for (int h = 0; h < 2; ++h) {
            const HandSense& hs = c.hand[h];
            if (!hs.valid) continue;
            float d = length(hs.p - k.p), sp = length(hs.v);
            bool scary = (d < fleeDist && sp > 0.22f) || (d < 0.05f && sp > 0.6f) || (!hs.free && d < 0.08f && sp > 0.12f);
            if (scary && k.state != Critter::Flee && k.state != Critter::InBurrow) {
                ++k.scares;
                if (k.trust < 0.99f) k.trust = std::max(0.f, k.trust - 0.05f);
                if (k.hasHome) k.target = k.home;
                else {
                    vec3 away = normalize(vec3(k.p.x - hs.p.x, 0, k.p.z - hs.p.z));
                    k.target = {clampf(k.p.x + away.x * 0.16f, 0.015f, sim.width() - 0.015f), clampf(k.p.z + away.z * 0.16f, 0.015f, sim.depth() - 0.015f)};
                }
                setState(k, Critter::Flee);
            }
        }
        // An offer: a free hand held low and still, with a seed on it (or just the hand, once it trusts you).
        bool calm = k.state == Critter::Wander || k.state == Critter::Idle || k.state == Critter::InBurrow || k.state == Critter::GoFood;
        if (calm && k.noHand <= 0 && !c.night) {
            for (int h = 0; h < 2; ++h) {
                const HandSense& hs = c.hand[h];
                if (!hs.valid || !hs.free || hs.still < 1.0f) continue;
                bool seed = c.handSeed[h] >= 0;
                if (!seed && k.trust < 0.99f) continue;
                float d = std::sqrt(dist2(xz(hs.p), pos));
                float low = hs.p.y - sim.sandAt(clampf(hs.p.x, 0, sim.width()), clampf(hs.p.z, 0, sim.depth()));
                if (d > (seed ? 0.30f : 0.14f) || low > 0.05f || low < -0.02f) continue;
                k.hand = h;
                k.eatFromHand = seed;
                setState(k, Critter::GoHand);
                break;
            }
        }
    }

    switch (k.state) {
        case Critter::Arriving:
            if (stepToward(k, sim, kWalk, dt, 0.01f) || k.t > 20) setState(k, Critter::Idle);
            break;

        case Critter::Idle:
            k.moving += (0 - k.moving) * std::min(1.f, dt * 10);
            if (k.t > 0.4f && k.t < 1.0f && k.scares == 0) clawWant = 0.6f;   // a little wave
            if (k.t > 1.2f + 1.5f * hash2(int(k.p.x * 9000), int(c.time))) setState(k, Critter::Wander), k.think = 0;
            break;

        case Critter::Wander: {
            // Decide what to do next, a couple of times a second.
            if (k.think <= 0) {
                k.think = 0.5f;
                if (k.hasHome && needs::pitDepth(sim, k.home.x, k.home.y) < 0.006f) {
                    k.hasHome = false;   // its burrow was filled in
                    LOGI("Scuttlebug: its burrow is gone");
                }
                if (lackSand_ > 25.f || (k.scares >= 5 && k.trust < 0.3f)) {
                    // Not enough sand any more, or too many frights: it heads for the edge.
                    float dl = k.p.x, dr = sim.width() - k.p.x, df = k.p.z, dn = sim.depth() - k.p.z, m = std::min(std::min(dl, dr), std::min(df, dn));
                    k.target = m == dl ? vec2{0.f, k.p.z} : m == dr ? vec2{sim.width(), k.p.z} : m == df ? vec2{k.p.x, 0.f} : vec2{k.p.x, sim.depth()};
                    setState(k, Critter::Leaving);
                    break;
                }
                if (c.night && k.hasHome) { k.target = k.home; setState(k, Critter::GoHome); break; }
                if (k.hunger > 0.5f) {
                    // A loose seed nearby is dinner.
                    float best = 0.25f * 0.25f;
                    int pick = -1;
                    for (int s = 0; s < int(c.world->seeds.size()); ++s) {
                        const PlantedSeed& sd = c.world->seeds[s];
                        float d2 = dist2({sd.x, sd.z}, pos);
                        if (!sd.buried && d2 < best && needs::walkable(sim, sd.x, sd.z)) { best = d2; pick = s; }
                    }
                    if (pick >= 0) { k.target = {c.world->seeds[pick].x, c.world->seeds[pick].z}; setState(k, Critter::GoFood); break; }
                }
                if (!k.hasHome) {
                    // A ready-made hole (yours or an old one) will do; otherwise find damp sand and dig.
                    vec2 pit;
                    if (needs::findPit(sim, kBurrowDepth * 0.8f, pos, 0.35f, pit)) { k.home = pit; k.hasHome = true; k.target = pit; setState(k, Critter::GoHome); break; }
                    for (int n = 0; n < 30; ++n) {
                        float a = rng_.range(0, 2 * kPi), r = rng_.range(0.01f, 0.28f);
                        float x = k.p.x + std::cos(a) * r, z = k.p.z + std::sin(a) * r;
                        if (x < 0.03f || z < 0.03f || x > sim.width() - 0.03f || z > sim.depth() - 0.03f) continue;
                        if (!needs::dampSand(sim, x, z) || !needs::walkable(sim, x, z) || sim.sandAt(x, z) - sim.rockAt(x, z) < 0.022f) continue;
                        // Not right at the water's edge, or the hole floods.
                        if (sim.waterAt(x + 0.015f, z) + sim.waterAt(x - 0.015f, z) + sim.waterAt(x, z + 0.015f) + sim.waterAt(x, z - 0.015f) > 0) continue;
                        k.target = {x, z};
                        setState(k, Critter::GoDig);
                        break;
                    }
                    if (k.state != Critter::Wander) break;
                }
            }
            bool arrived = stepToward(k, sim, kWalk, dt);
            if (arrived || k.t > 6) {
                if (rng_.uniform() < 0.5f || !pickWander(k, sim, rng_, k.hasHome ? k.home : pos, k.hasHome ? 0.12f : 0.16f)) setState(k, Critter::Idle);
                else k.t = 0;
            }
            break;
        }

        case Critter::GoDig:
            if (stepToward(k, sim, kWalk, dt) || k.t > 12) {
                if (dist2(k.target, pos) < 0.012f * 0.012f && needs::dampSand(sim, k.p.x, k.p.z)) {
                    k.digTop = sim.sandAt(k.p.x, k.p.z);
                    setState(k, Critter::Digging);
                } else setState(k, Critter::Wander);
            }
            break;

        case Critter::Digging: {
            // Really digs: a small sphere pushed down through the sand, the spoil heaped around.
            const float r = 0.0075f, dur = 4.5f;
            float bottom = k.digTop - 0.019f * std::min(1.f, k.t / dur);
            const float dx = sim.dx;
            int i0 = int(std::floor((k.target.x - r) / dx)) - 9, i1 = int(std::ceil((k.target.x + r) / dx)) + 9;
            int j0 = int(std::floor((k.target.y - r) / dx)) - 9, j1 = int(std::ceil((k.target.y + r) / dx)) + 9;
            int cw = i1 - i0, ch = j1 - j0;
            std::vector<float> zb(size_t(cw) * ch, INF);
            for (int jj = 0; jj < ch; ++jj)
                for (int ii = 0; ii < cw; ++ii) {
                    float x = (i0 + ii + 0.5f) * dx - k.target.x, z = (j0 + jj + 0.5f) * dx - k.target.y;
                    float d2 = x * x + z * z;
                    if (d2 < r * r) zb[size_t(jj) * cw + ii] = bottom + r - std::sqrt(r * r - d2);
                }
            sim.carveBite = 3.f;
            float a = k.t * 2.3f;
            CarveResult res = sim.carve(zb.data(), i0, j0, cw, ch, 0, 0, {std::cos(a) * 0.1f, std::sin(a) * 0.1f});
            sim.carveBite = 1.f;
            k.yaw += dt * 2.5f;   // turning as it digs
            k.legPhase += dt * 30.f;
            k.moving = 1;
            clawWant = 0.4f + 0.4f * std::sin(k.t * 14.f);
            if (res.displaced > 0 && rng_.uniform() < dt * 14.f) {
                Particle p;   // a flick of sand
                float fa = rng_.range(0, 2 * kPi);
                p.p = {k.target.x, sim.sandAt(k.target.x, k.target.y) + 0.004f, k.target.y};
                p.v = {std::cos(fa) * 0.18f, rng_.range(0.25f, 0.45f), std::sin(fa) * 0.18f};
                p.vol = 0; p.moist = 0.3f; p.size = rng_.range(0.0012f, 0.0022f); p.life = 0.8f;
                p.kind = PKind::Deco;
                c.parts->spawn(p);
            }
            if (k.t > dur + 0.3f) {
                k.home = k.target;
                float depth = needs::pitDepth(sim, k.home.x, k.home.y);
                k.hasHome = depth > 0.008f;
                LOGI("Scuttlebug: dug a burrow %.1f mm deep at (%.2f, %.2f)%s", depth * 1000.f, k.home.x, k.home.y, k.hasHome ? "" : " - too shallow, trying again");
                setState(k, k.hasHome ? Critter::InBurrow : Critter::Wander);
            }
            break;
        }

        case Critter::GoHome:
            if (stepToward(k, sim, kWalk, dt) || k.t > 15) setState(k, dist2(k.target, pos) < 0.015f * 0.015f ? Critter::InBurrow : Critter::Wander);
            break;

        case Critter::InBurrow: {
            k.moving += (0 - k.moving) * std::min(1.f, dt * 10);
            k.p.x += (k.home.x - k.p.x) * std::min(1.f, dt * 6);
            k.p.z += (k.home.y - k.p.z) * std::min(1.f, dt * 6);
            bool stay = c.night || k.t < (k.scares > 0 ? 5.f : 2.5f);
            float want = stay ? (k.t > 1.5f && !c.night ? 0.35f : 0.f) : 1.f;   // peeks out before it comes up
            k.peek += (want - k.peek) * std::min(1.f, dt * 3);
            if (!stay && k.peek > 0.95f) setState(k, Critter::Wander);
            break;
        }

        case Critter::GoFood:
            if (stepToward(k, sim, kWalk, dt, 0.006f) || k.t > 12) { k.eatFromHand = false; setState(k, Critter::Eating); }
            break;

        case Critter::Eating: {
            k.moving += (0 - k.moving) * std::min(1.f, dt * 10);
            clawWant = 0.5f + 0.5f * std::sin(k.t * 16.f);   // claw to mouth
            if (k.eatFromHand) {
                const HandSense& hs = c.hand[k.hand];
                if (!hs.valid || hs.still < 0.2f || c.handSeed[k.hand] < 0) { setState(k, Critter::Idle); break; }
            }
            if (k.t > 1.5f) {
                if (k.eatFromHand) {
                    c.handSeed[k.hand] = -1;
                    k.trust = std::min(1.f, k.trust + 0.34f);
                    k.scares = 0;
                    LOGI("Scuttlebug: ate from your hand, trust %.2f", k.trust);
                } else {
                    // Eat the nearest loose seed within reach.
                    for (size_t s = 0; s < c.world->seeds.size(); ++s) {
                        const PlantedSeed& sd = c.world->seeds[s];
                        if (!sd.buried && dist2({sd.x, sd.z}, pos) < 0.012f * 0.012f) {
                            c.world->seeds.erase(c.world->seeds.begin() + s);
                            k.trust = std::min(1.f, k.trust + 0.03f);
                            LOGI("Scuttlebug: ate a seed off the ground");
                            break;
                        }
                    }
                }
                k.hunger = 0;
                k.noHand = k.eatFromHand && k.trust >= 0.99f ? 0.f : 2.f;
                setState(k, Critter::Idle);
            }
            break;
        }

        case Critter::GoHand: {
            const HandSense& hs = c.hand[k.hand];
            bool seed = c.handSeed[k.hand] >= 0;
            if (!hs.valid || !hs.free || hs.still < 0.3f || (k.eatFromHand && !seed)) { setState(k, Critter::Idle); break; }
            k.peek += (1 - k.peek) * std::min(1.f, dt * 3);
            k.target = xz(hs.p);
            // Shy ones come in short dashes with pauses; trusting ones walk straight up.
            float speed = (0.022f + 0.03f * k.trust) * (k.trust < 0.6f && std::fmod(k.t, 1.4f) > 0.8f ? 0.f : 1.f);
            if (speed == 0) k.moving += (0 - k.moving) * std::min(1.f, dt * 10);
            if (stepToward(k, sim, std::max(speed, 1e-4f), dt, 0.024f) && dist2(k.target, pos) < 0.03f * 0.03f) {
                if (seed) { k.eatFromHand = true; setState(k, Critter::Eating); }
                else if (k.trust >= 0.99f) { k.carried = 0; setState(k, Critter::OnHand); }
                else setState(k, Critter::Idle);
            } else if (k.t > 25) setState(k, Critter::Idle);
            break;
        }

        case Critter::OnHand: {
            const HandSense& hs = c.hand[k.hand];
            k.carried += dt;
            k.moving += (0 - k.moving) * std::min(1.f, dt * 10);
            clawWant = k.carried < 1.5f ? 0.9f : 0.2f + 0.2f * std::sin(c.time * 3.f);
            float gx = clampf(hs.p.x, 0.012f, sim.width() - 0.012f), gz = clampf(hs.p.z, 0.012f, sim.depth() - 0.012f);
            float ground = sim.sandAt(gx, gz);
            bool lost = !hs.valid || !hs.free;
            bool shaken = length(hs.v) > 1.3f;
            bool setDown = k.carried > 2.f && hs.still > 1.2f && hs.p.y - ground < 0.035f && needs::walkable(sim, gx, gz) && sim.inside(hs.p.x, hs.p.z);
            if (lost || shaken || setDown) {
                k.p = {gx, ground, gz};
                k.noHand = 6.f;
                if (shaken) { ++k.scares; k.target = k.hasHome ? k.home : vec2{gx, gz}; setState(k, Critter::Flee); }
                else setState(k, Critter::Idle);
                break;
            }
            k.p = hs.p + vec3(0, 0.012f, 0);
            k.yaw += dt * 0.3f;
            break;
        }

        case Critter::Flee:
            if (stepToward(k, sim, kRun, dt) || k.t > 4) setState(k, k.hasHome && dist2(k.home, pos) < 0.02f * 0.02f ? Critter::InBurrow : Critter::Idle);
            break;

        case Critter::Leaving:
            // Past the edge of the slab nothing is walkable; it just keeps going and is removed.
            stepToward(k, sim, kWalk, dt);
            if (k.t > 12) { k.p.x = -1; }
            break;
    }

    if (k.state != Critter::OnHand) {
        // Stand on the ground; down its burrow it sinks out of sight.
        if (k.state != Critter::InBurrow) k.peek += (1 - k.peek) * std::min(1.f, dt * 4);
        float gx = clampf(k.p.x, 0, sim.width()), gz = clampf(k.p.z, 0, sim.depth());
        k.p.y = sim.sandAt(gx, gz) - (1.f - k.peek) * 0.004f;
    }
    k.clawUp += (clawWant - k.clawUp) * std::min(1.f, dt * 12);
}
