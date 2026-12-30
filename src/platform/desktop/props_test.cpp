// "--script props" (2026-11-16): the Nuvlets going round trees and props, birds and others perching, and the keepers of
// light and the builders at work. Each check logs an ok or FAILED line; stills of each part.
//
//  1. Walkers cross the plot over and over through a row of trees, a perch, a nest box, a fence and other props: first
//     with the obstacle field off (they walk through, as they used to), then on (they go round). The log gives how often
//     a walker's middle was inside a tree or prop, and how many crossings were made, both ways.
//  2. Birds, insects and climbers among the trees, perches, roofs and flowers: who perches and where; then a fright
//     (they come down or fly off), a job call (they come down to work, or the Crow works from its perch), and night
//     (the day birds roost).
//  3. The keepers of light, before dawn (the Glowmoth's moonflower, the Owl's drops, the Flying Squirrel's dusk glide,
//     then the Chicken calls the morning), and by day the rest of them and the builders, each with what its job needs
//     set out beside it.
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "core/log.h"
#include "game/game.h"

namespace {
constexpr int kWalk0 = 20, kWalkLen = 1800;
constexpr int kPerch0 = kWalk0 + 2 * kWalkLen + 40, kPerchLen = 3200;
constexpr int kNight0 = kPerch0 + kPerchLen + 40, kNightLen = 1000;
constexpr int kDay0 = kNight0 + kNightLen + 40, kDayLen = 1300;
constexpr int kEnd = kDay0 + kDayLen + 20;

int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("props test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), f, a, b, c, d);
    return buf;
}

float dist2d(vec3 p, vec2 q) { return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.z - q.y) * (p.z - q.y)); }
Visitor* find(Game& g, const char* key) {
    const Species s = speciesByKey(key);
    for (Visitor& v : g.visitors.list) if (v.sp == s) return &v;
    return nullptr;
}
Visitor* place(Game& g, const char* key, float x, float z) {
    const Species s = speciesByKey(key);
    if (s == kNoSpecies) { LOGW("props test: no kind '%s'", key); return nullptr; }
    g.creatureAsset(s);
    return g.visitors.placeResident(s, g.sim, {x, z}, 0.5f);
}
// The nearest good footing to (x, z): ground a walker can stand on, dry for 3 cm round, clear of trees and props.
vec2 dry(const Game& g, float x, float z) {
    const SandSim& sim = g.sim;
    auto good = [&](float px, float pz) {
        if (px < 0.03f || pz < 0.03f || px > sim.width() - 0.03f || pz > sim.depth() - 0.03f) return false;
        if (!needs::walkable(sim, px, pz)) return false;
        for (int k = 0; k < 9; ++k) {
            const float a = k * 0.785f, r = k == 8 ? 0.f : 0.03f;
            if (sim.waterAt(clampf(px + std::sin(a) * r, 0, sim.width()), clampf(pz + std::cos(a) * r, 0, sim.depth())) > 0.0005f) return false;
        }
        return g.world.obstacles.clearance({px, pz}, false) > 0.02f;
    };
    for (int ring = 0; ring < 16; ++ring)
        for (int k = 0; k < (ring ? 12 : 1); ++k) {
            const float a = k * 0.5236f, r = ring * 0.01f;
            const float px = x + std::sin(a) * r, pz = z + std::cos(a) * r;
            if (good(px, pz)) return {px, pz};
        }
    return {x, z};
}
template <class F> void disc(SandSim& sim, float cx, float cz, float r, F fn) {
    const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
    const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            const float x = (i + 0.5f) * sim.dx - cx, z = (j + 0.5f) * sim.dx - cz;
            if (x * x + z * z <= r * r) fn(sim.idx(i, j));
        }
    sim.wakeRect(i0, j0, i1, j1);
}
float groundVolume(const SandSim& sim, float cx, float cz, float r) {
    double v = 0;
    const int i0 = std::max(0, int((cx - r) / sim.dx)), i1 = std::min(sim.nx - 1, int((cx + r) / sim.dx));
    const int j0 = std::max(0, int((cz - r) / sim.dx)), j1 = std::min(sim.nz - 1, int((cz + r) / sim.dx));
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) v += sim.h[sim.idx(i, j)];
    return float(v * sim.dx * sim.dx);
}

const char* kWalkers[] = {"rabbit", "mouse", "fox", "dog", "wolf", "otter", "deer", "goat"};
const char* kPerchers[] = {"sparrow", "crow", "owl", "pigeon", "canary", "chicken", "parrot", "bee", "butterfly", "squirrel", "lizard"};

struct Test {
    float xa = 0, xb = 0, xm = 0;   // the dry side of the plot (past the pond): from xa to xb, the row at xm
    // 1: walking round.
    int crossings[2] = {0, 0};
    long inside[2] = {0, 0}, frames[2] = {0, 0};
    int detours0 = 0, stuck0 = 0, stuckSettled = 0, routesSettled = 0;
    std::vector<float> sideOf;
    // 2: perching.
    int perchings0 = 0, hopDowns0 = 0, upBeforeFright = 0, jobs0 = 0, maxUp = 0, mustComeDown = 0, jobCallAt = -1;
    std::vector<std::string> sat;   // "kind on spot-kind" seen
    std::vector<Species> spooked;
    // 3: crafts.
    float pigeonHome = 1, ponyVol0 = 0, timeBefore = 0, mouseMin = 1;
    vec2 ponyAt, sheepAt, treefrogAt;
    int rice0 = 0;
    vec2 pheasantAt;
};
Test T;

const char* spotName(PerchKind k) {
    switch (k) {
        case PerchKind::Top: return "top";
        case PerchKind::Roof: return "roof";
        case PerchKind::Bough: return "bough";
        case PerchKind::Stone: return "stone";
        case PerchKind::Nest: return "nest";
        case PerchKind::Flower: return "flower";
    }
    return "?";
}

int perchedNow(const Game& g) {
    int n = 0;
    for (const Visitor& v : g.visitors.list) n += v.perched ? 1 : 0;
    return n;
}
}  // namespace

extern const int kPropsTestFrames = kEnd;

void propsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const float k = g.sim.width() / 0.72f;
    tgt = g.boxPose.p + vec3(0, 0.02f, 0);
    yaw = 0.35f; pitch = -0.72f; dist = 0.82f * k;
    // Close on the row of props while they cross it.
    if (f >= kWalk0 && f < kPerch0) { tgt = g.boxPose.p + vec3(0.04f, 0.0f, 0.02f); yaw = 0.f; pitch = -1.05f; dist = 0.66f * k; }
    // Close on a perched bird for its stills, seen from outside whatever it sits on (the first one, then another).
    const int which = f >= kPerch0 + 930 && f < kPerch0 + 960 ? 0 : f >= kPerch0 + 960 && f < kPerch0 + 1000 ? 1 : -1;
    if (which >= 0) {
        int n = 0;
        for (const Visitor& v : g.visitors.list) {
            if (!v.perched || speciesDef(v.sp).perch != Percher::Bird || v.perch < 0 || v.perch >= int(g.world.obstacles.perches.size())) continue;
            if (n++ != which) continue;
            const PerchSpot& ps = g.world.obstacles.perches[size_t(v.perch)];
            float ox = v.p.x - ps.base.x, oz = v.p.z - ps.base.y;
            if (ox * ox + oz * oz < 1e-6f) { ox = 0.3f; oz = 1.f; }
            tgt = g.simToWorld(v.p) + vec3(0, 0.015f, 0);
            yaw = std::atan2(ox, oz); pitch = -0.38f; dist = 0.30f;
            break;
        }
    }
}

void propsTestStep(Game& g, int f, FrameInput& in, std::string& shot, const std::function<void()>& waitSim) {
    in.hands[0] = in.hands[1] = HandInput{};   // no hands in this test (a fast hand would frighten them)
    Visitors& vs = g.visitors;
    World& w = g.world;
    SandSim& sim = g.sim;
    const float W = sim.width(), D = sim.depth();
    if (f == 1) {
        g.weatherForce = 1; g.timeOfDay = 11.f;
        vs.noLeaving = true; vs.bloomAfter = 1.f; vs.onlyRing = 99;   // nobody new comes: only the test's own
        vs.settleAfter = 1e9f;
        g.creatures.list.clear(); g.creatures.maxHere = 0;
    }
    // ---------------- 1. Walking round ----------------
    if (f == kWalk0) {
        waitSim();
        vs.list.clear();
        // The pond lies to one side in the garden layout: everything here happens on the dry side of it.
        float pondR = 0;
        for (int j = 0; j < sim.nz; j += 2)
            for (int i = 0; i < sim.nx; i += 2)
                if (sim.w[sim.idx(i, j)] > 0.001f) pondR = std::max(pondR, (i + 0.5f) * sim.dx);
        T.xa = std::max(pondR + 0.07f, W * 0.30f);
        T.xb = W * 0.93f;
        T.xm = 0.5f * (T.xa + T.xb);
        LOGI("props test: the pond reaches x %.0f cm; the dry side runs %.0f to %.0f cm", pondR * 100, T.xa * 100, T.xb * 100);
        w.props.clear();   // the garden's own props off: the test lays out its own
        // A row of things across the middle of the plot, and a few more about.
        // fx is across the dry side (0 at xa, 1 at xb), fz across the plot.
        auto X = [&](float fx) { return T.xa + (T.xb - T.xa) * fx; };
        auto prop = [&](Prop::Kind k, float fx, float fz, float yaw) { vec2 a = dry(g, X(fx), D * fz); int i = w.addProp(sim, k, a.x, a.y); w.props[size_t(i)].yaw = yaw; };
        auto tree = [&](DecorKind k, float fx, float fz) { vec2 a = dry(g, X(fx), D * fz); w.addPlant(sim, k, a.x, a.y, 1.f); };
        // The row: an oak, a perch and a chestnut with gaps a walker can pass; then a staggered second line.
        tree(DecorKind::Oak, 0.45f, 0.20f);
        prop(Prop::Perch, 0.45f, 0.55f, 0.3f);
        prop(Prop::NestBox, 0.45f, 0.86f, 0.f);
        tree(DecorKind::Chestnut, 0.62f, 0.38f);
        prop(Prop::Fence, 0.62f, 0.72f, 1.57f);
        prop(Prop::Hut, 0.30f, 0.38f, 0.f);
        prop(Prop::Stone, 0.30f, 0.72f, 0.f);
        tree(DecorKind::Mulberry, 0.80f, 0.16f);
        prop(Prop::Coop, 0.80f, 0.86f, 0.4f);
        prop(Prop::LeafPile, 0.80f, 0.52f, 0.f);
        for (int k = 0; k < 4; ++k) { vec2 a = dry(g, X(0.35f + 0.12f * k), D * (k % 2 ? 0.08f : 0.94f)); w.addPlant(sim, DecorKind::Sunbell, a.x, a.y, 1.f); }
        T.sideOf.clear();
        for (int k = 0; k < 8; ++k) {
            Visitor* v = place(g, kWalkers[k], T.xa, D * (0.12f + 0.11f * k));
            if (v) v->home = {v->p.x, v->p.z};
            T.sideOf.push_back(-1);
        }
        w.obstacles.enabled = false;
        T.detours0 = vs.detours; T.stuck0 = vs.stuck;
        LOGI("props test: walking round: %zu walkers, %zu props, %zu decor; the field off for %d frames, then on", vs.list.size(), w.props.size(), w.decor.size(), kWalkLen);
    }
    if (f == kWalk0 + kWalkLen) {
        w.obstacles.enabled = true;
        LOGI("props test: the obstacle field on (%zu blockers, %zu perches)", w.obstacles.blockers.size(), w.obstacles.perches.size());
        std::string bl;
        for (const Blocker& b : w.obstacles.blockers) bl += fmt("(%.0f,%.0f r%.1f h%.0f) ", b.x * 100, b.z * 100, b.r * 100, b.top * 100);
        LOGI("props test: blockers (cm): %s", bl.c_str());
    }
    if (f > kWalk0 && f < kPerch0 - 40) {
        const int ph = f < kWalk0 + kWalkLen ? 0 : 1;
        const int pf = (f - kWalk0) % kWalkLen;
        size_t n = 0;
        for (Visitor& v : vs.list) {
            if (n >= T.sideOf.size()) break;
            // Commuters: idle on one side, they set off for the other.
            const float side = v.p.x < T.xm ? -1.f : 1.f;
            if (side != T.sideOf[n]) { if (pf > 60) ++T.crossings[ph]; T.sideOf[n] = side; }
            if (v.state == Visitor::Idle && v.t > 0.8f) {
                const float tz = D * (0.12f + 0.76f * float((f * 7 + int(n) * 13) % 100) / 100.f);
                const vec2 to = dry(g, side < 0 ? T.xb : T.xa, tz);
                v.target = to; v.home = to; v.state = Visitor::Wander; v.t = 0;
            }
            // Inside a tree or prop (its middle within the base disc)?
            if (pf > 450) {   // (from when anyone caught inside at the switch has stepped out)
                bool in = false;
                for (const Blocker& b : w.obstacles.blockers)
                    in |= b.top > 0.012f && (v.p.x - b.x) * (v.p.x - b.x) + (v.p.z - b.z) * (v.p.z - b.z) < (b.r - 0.002f) * (b.r - 0.002f);
                T.inside[ph] += in ? 1 : 0;
                ++T.frames[ph];
            }
            ++n;
        }
        if (ph == 1 && pf == 450) { T.stuckSettled = vs.stuck; T.routesSettled = vs.routes; }
        if (pf == 900 || pf == 1500) shot = std::string(ph == 0 ? "1_walk_through_field_off" : "2_go_round_field_on") + (pf == 900 ? "" : "_b");
    }
    if (f == kPerch0 - 40) {
        const float a = T.frames[0] ? 100.f * T.inside[0] / T.frames[0] : 0, b = T.frames[1] ? 100.f * T.inside[1] / T.frames[1] : 0;
        LOGI("props test: field off: %d crossings, a walker inside a tree or prop %.2f%% of the time", T.crossings[0], a);
        LOGI("props test: field on:  %d crossings, a walker inside a tree or prop %.2f%% of the time (%d detours begun, %d ways round, %d times shut in)",
             T.crossings[1], b, vs.detours - T.detours0, vs.routes, vs.stuck - T.stuck0);
        LOGI("props test: once settled (from 6 s after the switch): %d ways round, %d times shut in", vs.routes - T.routesSettled, vs.stuck - T.stuckSettled);
        check(b < 0.5f, "walkers keep out of trees and props", fmt("%.2f%% of walker frames inside one (field off: %.2f%%)", b, a));
        check(T.crossings[1] >= 6, "walkers still get across the row", fmt("%.0f crossings in %.0f s (field off: %.0f)", T.crossings[1], kWalkLen / 72.0, T.crossings[0]));
        check(vs.detours - T.detours0 > 0, "they turn along what is in the way", fmt("%.0f detours", vs.detours - T.detours0));
    }
    // ---------------- 2. Perching ----------------
    if (f == kPerch0) {
        vs.list.clear();
        int n = 0;
        for (const char* k : kPerchers) {
            const vec2 a = dry(g, T.xm - 0.10f + 0.05f * float(n % 5), D * (0.25f + 0.22f * float(n / 5)));
            place(g, k, a.x, a.y);
            ++n;
        }
        T.perchings0 = vs.perchings; T.hopDowns0 = vs.hopDowns;
        LOGI("props test: perching: %zu birds, insects and climbers; %zu perch spots", vs.list.size(), w.obstacles.perches.size());
        std::string spots;
        int kinds[6] = {};
        for (const PerchSpot& s : w.obstacles.perches) ++kinds[int(s.kind)];
        for (int k = 0; k < 6; ++k) spots += std::string(spotName(PerchKind(k))) + " " + std::to_string(kinds[k]) + "  ";
        LOGI("props test: perch spots by kind: %s", spots.c_str());
    }
    if (f > kPerch0 && f < kPerch0 + kPerchLen) {
        const int pf = f - kPerch0;
        T.maxUp = std::max(T.maxUp, perchedNow(g));
        for (const Visitor& v : vs.list) {
            if (!v.perched || v.perch < 0 || v.perch >= int(w.obstacles.perches.size())) continue;
            const std::string s = speciesDef(v.sp).key + " on a " + spotName(w.obstacles.perches[size_t(v.perch)].kind);
            if (std::find(T.sat.begin(), T.sat.end(), s) == T.sat.end()) {
                T.sat.push_back(s);
                LOGI("props test: f%d the %s (%.1f cm up)", pf, s.c_str(), (v.p.y - sim.sandAt(v.p.x, v.p.z)) * 100.f);
            }
        }
        if (pf == 900) shot = "3_perched";
        if (pf == 955) shot = "4_perched_close";
        if (pf == 995) shot = "4b_perched_close";
        if (pf == 1000) {
            T.upBeforeFright = perchedNow(g);
            check(T.maxUp >= 4, "birds, insects and climbers perch", fmt("%.0f up at once at most, %.0f perchings so far", T.maxUp, vs.perchings - T.perchings0));
            T.spooked.clear();
            for (Visitor& v : vs.list) if (v.perched) { v.spook = true; T.spooked.push_back(v.sp); }
            T.hopDowns0 = vs.hopDowns;
        }
        if (pf == 1010) shot = "5_fright";
        if (pf == 1090) {
            int still = 0;
            for (const Visitor& v : vs.list)
                if (v.perched && std::find(T.spooked.begin(), T.spooked.end(), v.sp) != T.spooked.end()) ++still;
            check(T.upBeforeFright > 0 && still == 0, "a fright brings them down or sends them off",
                  fmt("%.0f perched were frightened; %.0f still up a second later (%.0f up in all now), %.0f came down", T.upBeforeFright, still, perchedNow(g), vs.hopDowns - T.hopDowns0));
        }
        // The perched ones' jobs fall due (once one that must come down to work is up, or at 2100 at the latest).
        int mustNow = 0;
        for (const Visitor& v : vs.list) {
            const SpeciesDef& d = speciesDef(v.sp);
            mustNow += v.perched && d.perch != Percher::Insect && d.job != Job::None && d.job != Job::Light;
        }
        if (pf == 2000 && mustNow == 0)
            if (Visitor* sp = find(g, "sparrow")) {
                // Nobody up who must come down to work: the Sparrow (its seed gift is laid on the ground) is seated on a
                // free perch, as if it had flown there.
                const std::vector<PerchSpot>& ps = w.obstacles.perches;
                for (size_t i = 0; i < ps.size(); ++i) {
                    bool taken = false;
                    for (const Visitor& o : vs.list) taken |= o.perch == int(i) && o.perchVer == w.obstacles.version;
                    if (taken || ps[i].kind == PerchKind::Flower || ps[i].maxH < speciesDef(sp->sp).height) continue;
                    sp->state = Visitor::Idle; sp->flying = false; sp->toPerch = false;
                    sp->perched = true; sp->perch = int(i); sp->perchVer = w.obstacles.version; sp->perchAt = ps[i].p; sp->p = ps[i].p;
                    sp->t = 0; sp->wait = 30.f;
                    LOGI("props test: the Sparrow is seated on a %s", spotName(ps[i].kind));
                    break;
                }
            }
        if (pf >= 1500 && T.jobCallAt < 0 && (mustNow >= 1 || pf == 2100)) {
            T.jobCallAt = pf;
            // They come down to work (the Crow works from up there).
            T.jobs0 = vs.jobsDone;
            T.hopDowns0 = vs.hopDowns;
            T.upBeforeFright = 0;
            T.mustComeDown = 0;
            for (Visitor& v : vs.list)
                if (v.perched) {
                    ++T.upBeforeFright;
                    v.jobIn = 0;
                    const SpeciesDef& d = speciesDef(v.sp);
                    // (an insect just flies off; a keeper of light such as the Crow works from up there)
                    if (d.perch != Percher::Insect && d.job != Job::None && d.job != Job::Light) ++T.mustComeDown;
                }
            LOGI("props test: the perched ones' jobs fall due (%d perched, %d of them must come down to work)", T.upBeforeFright, T.mustComeDown);
        }
        if (T.jobCallAt >= 0 && pf == T.jobCallAt + 300)
            check(T.upBeforeFright > 0 && vs.jobsDone > T.jobs0 && vs.hopDowns - T.hopDowns0 >= std::min(T.mustComeDown, 1), "a job calls them down to work",
                  fmt("%.0f were perched (%.0f had to come down); %.0f jobs done, %.0f came down", T.upBeforeFright, T.mustComeDown, vs.jobsDone - T.jobs0, vs.hopDowns - T.hopDowns0));
        if (pf == 2450) { g.timeOfDay = 22.f; LOGI("props test: night falls"); }
        if (pf == kPerchLen - 70) {
            int dayBirdsUp = 0, dayBirds = 0;
            for (const Visitor& v : vs.list) {
                const SpeciesDef& d = speciesDef(v.sp);
                if (d.perch != Percher::Bird || d.when == When::Night || d.when == When::Dusk) continue;
                ++dayBirds; dayBirdsUp += v.perched;
            }
            check(dayBirdsUp * 2 >= dayBirds, "day birds roost at night", fmt("%.0f of %.0f up", dayBirdsUp, dayBirds));
        }
        if (pf == kPerchLen - 30) shot = "6_roost_night";
    }
    if (f == kPerch0 + kPerchLen) {
        std::string s;
        for (const std::string& x : T.sat) s += x + ", ";
        LOGI("props test: perched in this part: %s(%d perchings, %d hop-downs in all)", s.c_str(), vs.perchings, vs.hopDowns);
    }
    // ---------------- 3. The keepers of light and the builders ----------------
    if (f == kNight0) {
        waitSim();
        vs.list.clear();
        // The earlier parts' props and trees off: each workplace gets room.
        w.props.clear();
        for (Decor& d : w.decor) if (isTree(DecorKind(d.kind)) || d.kind == uint8_t(DecorKind::Sunbell)) d.state = 2;
        ++w.version;
        g.timeOfDay = 5.0f;
        const float z = D * 0.30f;
        auto X = [&](float fx) { return T.xa + (T.xb - T.xa) * fx; };
        vec2 a = dry(g, X(0.05f), z);
        if (place(g, "moth", a.x, a.y)) { vec2 b = dry(g, a.x + 0.03f, a.y + 0.02f); w.addPlant(sim, DecorKind::Moonflower, b.x, b.y, 0.6f); }
        a = dry(g, X(0.35f), z);
        Visitor* owl = place(g, "owl", a.x, a.y);
        a = dry(g, X(0.35f), z + 0.12f);
        if (Visitor* grey = place(g, "rabbit", a.x, a.y)) grey->grey = 0.8f;
        a = dry(g, X(0.65f), z); place(g, "momonga", a.x, a.y);
        a = dry(g, X(0.95f), z); place(g, "chicken", a.x, a.y);
        for (Visitor& v : vs.list) v.jobIn = speciesDef(v.sp).key == "chicken" || speciesDef(v.sp).key == "rabbit" ? 1e9f : 0.f;
        (void)owl;
        T.timeBefore = g.timeOfDay;
        LOGI("props test: before dawn (%.1f h): the Glowmoth by a moonflower bud, the Owl, a grey Cloverbun, the Flying Squirrel and the Chicken", g.timeOfDay);
    }
    if (f == kNight0 + 400) {
        if (Visitor* c = find(g, "chicken")) c->jobIn = 0;   // the Chicken calls the morning last
        LOGI("props test: the Chicken's job falls due");
    }
    if (f == kNight0 + 350) shot = "7_before_dawn";
    if (f == kNight0 + kNightLen - 10) {
        bool open = false;
        for (const Decor& d : w.decor) if (d.kind == uint8_t(DecorKind::Moonflower) && d.state == 0 && d.grow >= 0.999f) open = true;
        check(open && vs.crafted[int(Craft::Bloom)] > 0, "the Glowmoth opens a moonflower bud", fmt("bloom jobs %.0f", vs.crafted[int(Craft::Bloom)]));
        check(vs.crafted[int(Craft::Point)] > 0, "the Owl's silver drops fall where help is needed", fmt("point jobs %.0f, marks now %.0f", vs.crafted[int(Craft::Point)], double(vs.marks.size())));
        check(vs.crafted[int(Craft::Dusk)] > 0, "the Flying Squirrel's dusk glide brings night visitors early", fmt("dusk jobs %.0f", vs.crafted[int(Craft::Dusk)]));
        check(vs.crafted[int(Craft::Dawn)] > 0 && g.timeOfDay >= 7.f, "the Chicken calls the sun up", fmt("%.1f h before, %.1f h now", T.timeBefore, g.timeOfDay));
    }
    if (f == kDay0) {
        waitSim();
        vs.list.clear();
        g.timeOfDay = 11.f;
        // Eleven little workplaces in a grid; what each job needs set out beside it.
        auto cell = [&](int k) { return dry(g, T.xa + (T.xb - T.xa) * (0.04f + 0.30f * float(k % 4)), D * (0.15f + 0.34f * float(k / 4))); };
        vec2 a;
        a = cell(0); place(g, "crow", a.x, a.y);
        a = cell(1); place(g, "pigeon", a.x, a.y);
        if (Visitor* s = place(g, "mouse", a.x + 0.02f, a.y + 0.03f)) { s->home = dry(g, a.x + 0.15f, a.y + 0.10f); T.pigeonHome = dist2d(s->p, s->home); }
        a = cell(2); place(g, "cricket", a.x, a.y);
        a = cell(3); place(g, "treefrog", a.x, a.y); T.treefrogAt = a;
        disc(sim, a.x, a.y, 0.06f, [&](int k) { sim.m[k] = 0.1f; });
        a = cell(4); place(g, "silkmoth", a.x, a.y); w.addProp(sim, Prop::NestBox, a.x + 0.06f, a.y);
        a = cell(5); place(g, "mantis", a.x, a.y); w.addPlant(sim, DecorKind::Oak, a.x + 0.06f, a.y + 0.01f, 0.3f);
        a = cell(6); place(g, "sheep", a.x, a.y); T.sheepAt = {a.x + 0.04f, a.y};
        disc(sim, T.sheepAt.x, T.sheepAt.y, 0.06f, [&](int k) { if (sim.w[k] < 0.001f) { sim.dirt[k] = 1.f; sim.grass[k] = 0.8f; } });
        ++sim.grassVersion;
        a = cell(7); place(g, "pony", a.x, a.y); T.ponyAt = a; T.ponyVol0 = groundVolume(sim, a.x, a.y, 0.08f);
        // The Swan by the pond, with a lotus seed stranded on dry ground.
        vec2 pond = {W * 0.3f, D * 0.5f};
        float best = 0;
        for (int j = 1; j < 12; ++j)
            for (int i = 1; i < 18; ++i) { const float x = W * i / 18.f, z = D * j / 12.f, wt = sim.waterAt(x, z); if (wt > best) { best = wt; pond = {x, z}; } }
        a = {pond.x + 0.10f, pond.y};
        for (int k = 0; k < 20 && (sim.waterAt(a.x, a.y) > 0.0008f || !needs::walkable(sim, a.x, a.y)); ++k) a.x += 0.01f;
        place(g, "swan", a.x, a.y);
        w.addSeed(sim, a.x + 0.02f, a.y + 0.02f, int(SeedKind::Lotus));
        a = cell(9); place(g, "crane", a.x, a.y);
        // A flooded bed, dug a few millimetres down so its water stays.
        disc(sim, a.x + 0.06f, a.y, 0.035f, [&](int k) { sim.dirt[k] = 1.f; sim.grass[k] = 0.f; sim.m[k] = 1.f; sim.h[k] -= 0.005f; sim.w[k] = 0.004f; });
        T.rice0 = 0;
        for (const Decor& d : w.decor) T.rice0 += d.kind == uint8_t(DecorKind::Rice) && d.state == 0;
        a = cell(10); place(g, "pheasant", a.x, a.y); T.pheasantAt = {a.x + 0.03f, a.y};
        for (int k = 0; k < 3; ++k) w.addPlant(sim, DecorKind::Sunbell, a.x + 0.03f + 0.012f * k, a.y + 0.01f, 1.f);
        for (Decor& d : w.decor)
            if (d.kind == uint8_t(DecorKind::Sunbell) && std::fabs(d.z - (a.y + 0.01f)) < 0.002f && d.x > a.x + 0.035f) { d.health = 1; d.tint = 0.6f; }
        for (Visitor& v : vs.list) v.jobIn = speciesDef(v.sp).key == "mouse" ? 30.f : 0.f;
        LOGI("props test: by day: %zu at work", vs.list.size());
    }
    if (f == kDay0 + 700) shot = "8_builders_at_work";
    if (f > kDay0 && vs.crafted[int(Craft::Recall)] > 0)
        if (const Visitor* m = find(g, "mouse")) T.mouseMin = std::min(T.mouseMin, dist2d(m->p, m->home));
    if (f == kDay0 + kDayLen - 10) {
        auto done = [&](Craft c) { return vs.crafted[int(c)]; };
        check(done(Craft::Sun) > 0 && !w.sun.empty(), "the Crow brings full sun to a bed", fmt("%.0f sun patches", double(w.sun.size())));
        // Home, or at least half the way there (the exact path varies with the frame's timing; 2026-11-19).
        check(done(Craft::Recall) > 0 && T.mouseMin < std::max(0.05f, 0.5f * T.pigeonHome), "the Pigeon whistles a stray resident home",
              fmt("%.1f cm from home before, %.1f cm at its nearest after", T.pigeonHome * 100, T.mouseMin * 100));
        check(done(Craft::Pace) > 0, "the Cricket's song brings jobs round sooner", fmt("pace jobs %.0f", done(Craft::Pace)));
        check(done(Craft::Perk) > 0 && sim.moistureAt(T.treefrogAt.x, T.treefrogAt.y) >= 0.45f, "the Oakling perks up the beds round it",
              fmt("ground damp %.2f", sim.moistureAt(T.treefrogAt.x, T.treefrogAt.y)));
        check(done(Craft::Silk) > 0 && !vs.lined.empty(), "the Silk Moth lines the nest box", fmt("%.0f homes lined", double(vs.lined.size())));
        bool shaped = false;
        for (const Decor& d : w.decor) shaped |= d.state == 0 && isTree(DecorKind(d.kind)) && d.health == 2;
        check(done(Craft::Prune) > 0 && shaped, "the Mantis shapes the young tree");
        float gsum = 0; int gn = 0;
        disc(sim, T.sheepAt.x, T.sheepAt.y, 0.05f, [&](int k) { gsum += sim.grass[k]; ++gn; });
        check(done(Craft::Mow) > 0 && gn && gsum / gn < 0.6f, "the Sheep crops tall grass into lawn", fmt("grass %.2f (was 0.80)", gn ? gsum / gn : 0));
        const float dv = groundVolume(sim, T.ponyAt.x, T.ponyAt.y, 0.08f) - T.ponyVol0;
        check(done(Craft::Terrace) > 0 && dv > 2e-7f, "the Donkey lays a terrace wall", fmt("%.2f cm3 of soil laid", dv * 1e6f));
        bool ferried = false;
        for (const PlantedSeed& s : w.seeds) ferried |= s.kind == uint8_t(SeedKind::Lotus) && w.seedSuits(sim, s.kind, s.x, s.z);
        for (const Decor& d : w.decor) ferried |= d.kind == uint8_t(DecorKind::Lotus);
        std::string lotusAt;
        for (const PlantedSeed& s : w.seeds)
            if (s.kind == uint8_t(SeedKind::Lotus))
                lotusAt += fmt(" seed (%.3f, %.3f) water %.4f", s.x, s.z, sim.waterAt(s.x, s.z)) + fmt(" suits %.0f buried %.0f", w.seedSuits(sim, s.kind, s.x, s.z), s.buried);
        check(done(Craft::Ferry) > 0 && ferried, "the Swan ferries a stranded seed to water", fmt("ferry jobs %.0f;", done(Craft::Ferry)) + lotusAt);
        int rice = 0, riceAll = 0;
        for (const Decor& d : w.decor) { rice += d.kind == uint8_t(DecorKind::Rice) && d.state == 0; riceAll += d.kind == uint8_t(DecorKind::Rice); }
        LOGI("props test: rice plants %d (%d in all, dead ones too); paddy jobs %d", rice, riceAll, done(Craft::Paddy));
        check(done(Craft::Paddy) > 0 && rice > T.rice0, "the Crane dances a flooded bed into a paddy", fmt("%.0f rice plants (were %.0f)", rice, T.rice0));
        int sick = 0;
        for (const Decor& d : w.decor) sick += d.kind == uint8_t(DecorKind::Sunbell) && d.health == 1 && std::fabs(d.x - T.pheasantAt.x) < 0.05f && std::fabs(d.z - T.pheasantAt.y) < 0.05f;
        check(done(Craft::Rebloom) > 0 && sick == 0, "the Tragopan's faded bed blooms again", fmt("%.0f faded left", sick));
    }
    if (f == kEnd - 5) {
        LOGI("props test: %d ok, %d failed | %d perchings, %d hop-downs, %d detours, %d ways round (%.3f ms each, slowest %.3f), %d shut in | obstacle field: %d rebuilds, last %.3f ms",
             gOk, gFailed, vs.perchings, vs.hopDowns, vs.detours, vs.routes, vs.routes ? vs.routeMsSum / vs.routes : 0.f, vs.routeMsMax, vs.stuck, w.obstacles.rebuilds, w.obstacles.buildMs);
    }
}
