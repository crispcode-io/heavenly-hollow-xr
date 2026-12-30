// "--script earthland" and "--script stack": two measurements of the ground, with no window.
//
// earthland: each tool makes one scripted stroke on a flat patch (the scoop pushed forward, the hoe and the rake drawn
// back, a bare hand pushed sideways, bare fingers drawn back, one finger poked in), on dry sand, damp sand and the
// garden's soil bed. The ground is compared before and after, and the log says where what the tool moved ended up:
// under where the tool passed, within 2 cm of its edge, or further; how far any of it is from the nearest place earth
// was taken from; and how far the loose grains it kicks up fly. The rule (docs/GAMEPLAY_LOOP.md, section 7): earth a
// tool moves lands within 2 cm of the tool's edge, and nothing travels more than 5 cm unless it is poured from a height.
//
// stack: five scoops dug and poured on one spot, and a bucket filled and turned out, in dry, damp and wet sand. The log
// gives the height of the cone and whether the tower stands. The target: a cone of damp sand at least 6 cm tall, and a
// damp tower that keeps its height.
//
// SANDBOX_CASE=<text> runs only the cases whose name contains the text.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "core/jobs.h"
#include "core/log.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/hands.h"
#include "game/meshes.h"

namespace {
using Clock = std::chrono::steady_clock;
constexpr float kDt = 1.f / 72;

bool wanted(const std::string& name) {
    const char* only = std::getenv("SANDBOX_CASE");
    return !only || !*only || name.find(only) != std::string::npos;
}

// A game with nobody in it but the test: no weather, no visitors, the light held at midday.
struct Rig {
    JobPool pool;
    Game g;
    FrameInput in;
    HandDriver drv;
    double updMs = 0, simMs = 0;   // summed while `timing` is on
    int timedFrames = 0;
    bool timing = false;
    // A real tracked hand is never still. tremble > 0 shakes whatever the rig holds: about a millimetre of position and
    // a degree of turn at 1, changing over a few frames (the same shake every run).
    float tremble = 0;
    uint32_t shakeSeed = 9781;
    vec3 shakeP{0, 0, 0}, shakeR{0, 0, 0};
    float rnd() {
        shakeSeed = shakeSeed * 1664525u + 1013904223u;
        return float(shakeSeed >> 8) / 8388608.f - 1.f;   // -1 .. 1
    }
    Pose shaken(const Pose& p) {
        if (tremble <= 0) return p;
        shakeP = shakeP * 0.5f + vec3(rnd(), rnd(), rnd()) * (0.5f * 0.0016f * tremble);
        shakeR = shakeR * 0.5f + vec3(rnd(), rnd(), rnd()) * (0.5f * 0.028f * tremble);
        const float a = length(shakeR);
        const quat dq = a > 1e-6f ? quat::axisAngle(shakeR * (1.f / a), a) : quat();
        return {p.p + shakeP, normalize(dq * p.q)};
    }

    explicit Rig(Layout lay) {
        pool.start(3);
        g.freshGarden = true;
        g.setPlot(0);
        g.handsDig = true;
        g.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, GameMode::Sandbox, lay);
        g.daySpeed = 0;
        g.timeOfDay = 13.f;
        g.weatherForce = 0;
        g.creatures.nextArrivalIn = 1e9f;
        g.visitors.onlyRing = 99;
        g.sim.talusBudgetMs = 1e9f;   // the sand always settles in full, however busy the PC is: the same numbers every run
        for (int f = 0; f < 1200 && g.phase != Phase::Playing; ++f) step();
        for (int f = 0; f < 40; ++f) step();
    }
    void step() {
        in.dt = kDt;
        in.time += kDt;
        const float pitch = -0.66f;
        const vec3 fwd = {0, std::sin(pitch), -std::cos(pitch)};
        in.head = {g.tablePose.p + vec3(0, 0.02f, -0.03f) - fwd * 0.78f, lookRotation(fwd)};
        Haptics hp;
        const auto t0 = Clock::now();
        g.update(in, hp);
        const auto t1 = Clock::now();
        g.stepSim(kDt);
        const auto t2 = Clock::now();
        if (timing) {
            updMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
            simMs += std::chrono::duration<double, std::milli>(t2 - t1).count();
            ++timedFrames;
        }
    }
    void idle(int frames) {
        for (int f = 0; f < frames; ++f) step();
    }
    // A controller takes hold of tool k (the hand goes to it, then squeezes).
    void take(int k) {
        HandInput& hi = in.hands[1];
        hi = HandInput{};
        hi.valid = true;
        hi.grip = g.tools[k].pose;
        hi.grab = 0;
        step();
        hi.grip = g.tools[k].pose;
        hi.grab = 1;
        step();
        // Lifted well clear of the bench and the plot before it goes anywhere (a tool carried in a straight line from
        // the rack would plough through the edge of the plot on its way).
        Pose up = g.tools[k].pose;
        up.p.y += 0.25f;
        for (int f = 0; f < 14; ++f) {
            hi = HandInput{};
            hi.valid = true;
            hi.grab = 1;
            hi.grip = up;
            step();
        }
    }
    // Hold tool k so that it sits at `want` (world). Scoop, rake and hoe share one grip.
    void hold(const Pose& want) {
        HandInput& hi = in.hands[1];
        hi = HandInput{};
        hi.valid = true;
        hi.grab = 1;
        hi.grip = shaken(want * Pose{vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, 0.6f)});
    }
    void letGo() {
        in.hands[1] = HandInput{};
        step();
    }
    // A bare right hand with `joint` at `at` (sim space).
    void bareHand(vec3 at, int joint, float pitch, float roll, const float curl[5], float spread) {
        const quat q = g.boxPose.q * quat::axisAngle({1, 0, 0}, -pitch) * quat::axisAngle({0, 0, 1}, roll);
        Pose palm = {vec3(0, 0, 0), q};
        HandSkeleton sk = makeHand(palm, true, curl, spread);
        palm.p = g.simToWorld(at) - sk.p[joint];
        palm = shaken(palm);
        sk = makeHand(palm, true, curl, spread);
        HandInput& hi = in.hands[1];
        hi = HandInput{};
        hi.bare = true;
        hi.skel = sk;
        for (float& r : hi.skel.r) r = 0.015f;   // what the PICO runtime reports for every joint
    }
};

// Sets a patch of ground: levelled to its mean height (blended out over 3 cm) and given a moisture.
float preparePatch(SandSim& sim, float cx, float cz, float half, float moist, bool level, float halfZ = -1) {
    const float dx = sim.dx;
    if (halfZ < 0) halfZ = half;
    const int i0 = std::max(1, int((cx - half - 0.03f) / dx)), i1 = std::min(sim.nx - 2, int((cx + half + 0.03f) / dx));
    const int j0 = std::max(1, int((cz - halfZ - 0.03f) / dx)), j1 = std::min(sim.nz - 2, int((cz + halfZ + 0.03f) / dx));
    double sum = 0;
    int n = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) { sum += sim.h[sim.idx(i, j)]; ++n; }
    const float mean = float(sum / std::max(n, 1));
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            const float x = (i + 0.5f) * dx - cx, z = (j + 0.5f) * dx - cz;
            const float d = std::max(std::fabs(x) - half, std::fabs(z) - halfZ);
            const float k = 1.f - clampf(d / 0.03f, 0.f, 1.f);
            const int c = sim.idx(i, j);
            if (level) sim.h[c] += (mean - sim.h[c]) * k;
            if (moist >= 0) sim.m[c] += (moist - sim.m[c]) * k;
        }
    sim.wakeRect(i0, j0, i1, j1);
    return level ? mean : sim.sandAt(cx, cz);
}

// Where what a stroke moved ended up.
struct Landing {
    const SandSim* sim = nullptr;
    int i0 = 0, j0 = 0, nw = 0, nh = 0;
    std::vector<float> h0;
    std::vector<uint8_t> mask;      // cells the tool's working part passed over while it was at the ground
    std::vector<vec2> grains;       // where loose (decorative) grains were seen near the ground
    // Dry sand does not stay where it is put: heaped at a tool's edge it slides out to its 32-degree slope. On dry sand
    // the two lines are drawn this much further out (1.5 cm: the foot of a heap 1 cm tall).
    float slide = 0;

    void begin(const SandSim& s, float cx, float cz, float half) {
        sim = &s;
        i0 = std::max(0, int((cx - half) / s.dx));
        j0 = std::max(0, int((cz - half) / s.dx));
        nw = std::min(s.nx - 1, int((cx + half) / s.dx)) - i0 + 1;
        nh = std::min(s.nz - 1, int((cz + half) / s.dx)) - j0 + 1;
        h0.resize(size_t(nw) * nh);
        for (int j = 0; j < nh; ++j)
            for (int i = 0; i < nw; ++i) h0[size_t(j) * nw + i] = s.h[s.idx(i0 + i, j0 + j)];
        mask.assign(size_t(nw) * nh, 0);
        grains.clear();
    }
    float before(float x, float z) const {
        const int i = clampi(int(x / sim->dx) - i0, 0, nw - 1), j = clampi(int(z / sim->dx) - j0, 0, nh - 1);
        return h0[size_t(j) * nw + i];
    }
    static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
    // Marks the cells within r of the segment a-b (on the ground plane).
    void markSeg(vec3 a, vec3 b, float r) {
        const float dx = sim->dx;
        const int ia = std::max(0, int((std::min(a.x, b.x) - r) / dx) - i0), ib = std::min(nw - 1, int((std::max(a.x, b.x) + r) / dx) - i0);
        const int ja = std::max(0, int((std::min(a.z, b.z) - r) / dx) - j0), jb = std::min(nh - 1, int((std::max(a.z, b.z) + r) / dx) - j0);
        const float ex = b.x - a.x, ez = b.z - a.z, el2 = std::max(ex * ex + ez * ez, 1e-10f);
        for (int j = ja; j <= jb; ++j)
            for (int i = ia; i <= ib; ++i) {
                const float px = (i0 + i + 0.5f) * dx - a.x, pz = (j0 + j + 0.5f) * dx - a.z;
                const float t = clampf((px * ex + pz * ez) / el2, 0.f, 1.f);
                const float ox = px - ex * t, oz = pz - ez * t;
                if (ox * ox + oz * oz <= r * r) mask[size_t(j) * nw + i] = 1;
            }
    }
    void sampleGrains(const Particles& parts) {
        for (const Particle& p : parts.list)
            if (p.kind == PKind::Deco && p.life > 0 && sim->inside(p.p.x, p.p.z) && p.p.y < sim->sandAt(p.p.x, p.p.z) + 0.004f)
                grains.push_back({p.p.x, p.p.z});
    }

    // SANDBOX_MAP=1: a picture of what changed, one character for each 5 mm square, the stroke's start at the top.
    // Digits: millimetres gained (# over 9). Letters: millimetres lost (a = 1). ':' unchanged where the tool passed.
    void printMap(const char* title) const {
        if (!std::getenv("SANDBOX_MAP")) return;
        LOGI("map: %s", title);
        for (int j = 8; j + 1 < nh - 8; j += 2) {
            std::string row;
            for (int i = 8; i + 1 < nw - 8; i += 2) {
                float d = 0;
                bool m = false;
                for (int b = 0; b < 2; ++b)
                    for (int a = 0; a < 2; ++a) {
                        const int k = (j + b) * nw + i + a;
                        const float dd = sim->h[sim->idx(i0 + i + a, j0 + j + b)] - h0[k];
                        if (std::fabs(dd) > std::fabs(d)) d = dd;
                        m |= mask[k] != 0;
                    }
                const int mm = int(std::lround(std::fabs(d) * 1000.f));
                row += mm == 0 ? (m ? ':' : '.') : d > 0 ? (mm > 9 ? '#' : char('0' + mm)) : char('a' + std::min(mm, 26) - 1);
            }
            LOGI("map: %s", row.c_str());
        }
    }

    struct Result {
        double moved = 0, lost = 0;          // m^3 gained and given up by cells in the window
        double under = 0, near = 0, far = 0; // of what was gained: under the tool's path, within 2 cm of it, beyond
        float farthest = 0;                  // m: the farthest cell from the tool's path that gained 0.25 mm or more
        double travelFar = 0;                // m^3 gained more than 5 cm from the nearest place earth was taken
        float travelMax = 0;                 // m: the same, for the farthest cell that gained 0.25 mm or more
        float grainMax = 0;                  // m: the farthest a loose grain was seen from the tool's path
        float deepest = 0, highest = 0;      // m: the deepest cut and the highest heap
        int maskCells = 0;
        float slide = 0;
    };
    Result finish() const {
        Result r;
        r.slide = slide;
        const float dx = sim->dx, cell = dx * dx;
        std::vector<int> maskCells, lossCells;
        for (int k = 0; k < nw * nh; ++k)
            if (mask[k]) maskCells.push_back(k);
        r.maskCells = int(maskCells.size());
        std::vector<float> d(size_t(nw) * nh, 0.f);
        for (int j = 0; j < nh; ++j)
            for (int i = 0; i < nw; ++i) {
                const int k = j * nw + i;
                d[k] = sim->h[sim->idx(i0 + i, j0 + j)] - h0[k];
                if (d[k] < -2e-5f) lossCells.push_back(k);
                r.deepest = std::max(r.deepest, -d[k]);
                r.highest = std::max(r.highest, d[k]);
            }
        auto nearest = [&](const std::vector<int>& set, float x, float z) {
            float best = 1e9f;
            for (int k : set) {
                const float ox = (k % nw + 0.5f) * dx - x, oz = (k / nw + 0.5f) * dx - z;
                best = std::min(best, ox * ox + oz * oz);
            }
            return set.empty() ? 0.f : std::sqrt(best);
        };
        for (int k = 0; k < nw * nh; ++k) {
            if (d[k] < 0) r.lost += double(-d[k]) * cell;
            if (d[k] <= 1e-6f) continue;
            const double v = double(d[k]) * cell;
            r.moved += v;
            const float x = (k % nw + 0.5f) * dx, z = (k / nw + 0.5f) * dx;
            const float dm = mask[k] ? 0.f : std::max(0.f, nearest(maskCells, x, z) - 0.5f * dx);
            const float dl = std::max(0.f, nearest(lossCells, x, z) - 0.5f * dx);
            if (mask[k]) r.under += v;
            else if (dm <= 0.02f + slide) r.near += v;
            else r.far += v;
            if (dl > 0.05f + slide) r.travelFar += v;
            if (d[k] >= 0.00025f) {
                r.farthest = std::max(r.farthest, dm);
                r.travelMax = std::max(r.travelMax, dl);
            }
        }
        for (const vec2& gp : grains) {
            const float x = gp.x - i0 * dx, z = gp.y - j0 * dx;
            const int i = int(x / dx), j = int(z / dx);
            if (i >= 0 && j >= 0 && i < nw && j < nh && mask[j * nw + i]) continue;
            r.grainMax = std::max(r.grainMax, nearest(maskCells, x, z));
        }
        return r;
    }
};

const char* const kHow[3] = {"steady", "shaky", "fast"};

struct StrokeCase {
    const char* tool;
    const char* ground;
    Landing::Result atLift, settled;
    float collected = 0;     // m^3 left in the tool or the hand
    double churn = 0;        // m^3 of ground changed frame by frame over the stroke (the same earth counted each time it moves)
    int grainCount = 0;      // loose grains thrown up over the stroke
    int how = 0;             // 0 steady, 1 shaky, 2 shaky and fast
    double updMs = 0, simMs = 0;
    bool ok = false;
};

// What one frame of a stroke asks for: where along the stroke (0..1), how far the tool is lowered (0 up .. 1 at depth).
struct StrokeAt { float along, down; };
StrokeAt strokeAt(int f, int drawFrames) {
    // 24 frames over the start, 12 lowering, the draw, 12 lifting.
    if (f < 24) return {0, 0};
    if (f < 36) return {0, (f - 24 + 1) / 12.f};
    if (f < 36 + drawFrames) return {(f - 36 + 1) / float(drawFrames), 1};
    const int g = f - 36 - drawFrames;
    return {1, std::max(0.f, 1.f - (g + 1) / 12.f)};
}

void report(const StrokeCase& c) {
    auto line = [&](const char* when, const Landing::Result& r) {
        const double mv = std::max(r.moved, 1e-12);
        LOGI("earthland | %-22s | %-9s | %-6s | %-7s | moved %6.1f ml | under the tool %3.0f%% | within %.1f cm %3.0f%% | beyond %4.1f%% (farthest %4.1f cm) | "
             "over %.1f cm from where it was taken %4.1f%% (farthest %4.1f cm) | grains fly %4.1f cm | cut %4.1f mm, heap %4.1f mm",
             c.tool, c.ground, kHow[c.how], when, r.moved * 1e6, 100.0 * r.under / mv, (0.02f + r.slide) * 100.f, 100.0 * r.near / mv, 100.0 * r.far / mv, r.farthest * 100.f,
             (0.05f + r.slide) * 100.f, 100.0 * r.travelFar / mv, r.travelMax * 100.f, r.grainMax * 100.f, r.deepest * 1000.f, r.highest * 1000.f);
    };
    line("at lift", c.atLift);
    line("settled", c.settled);
}

bool passes(const Landing::Result& r) {
    // Two parts in a hundred of what moved (or a tenth of a millilitre) may lie past a line, and a cell is 2.5 mm wide:
    // a heap's foot may stand one cell past it.
    const double slack = std::max(0.02 * r.moved, 1e-7);
    return r.far <= slack && r.farthest <= 0.0225f + r.slide && r.travelFar <= slack && r.travelMax <= 0.0525f + r.slide && r.grainMax <= 0.05f;
}

// One stroke of one tool. `tool`: 0 scoop, 3 rake, 5 hoe (the game's tool numbers); -1 flat hand, -2 fingers, -3 one finger.
StrokeCase strokeCase(const char* toolName, const char* groundName, Layout lay, int tool, float moist, int how) {
    const bool shaky = how > 0;
    using namespace ToolGeo;
    StrokeCase out;
    out.tool = toolName;
    out.ground = groundName;
    out.how = how;
    Rig rig(lay);
    Game& g = rig.g;
    SandSim& sim = g.sim;
    const float W = sim.width(), D = sim.depth();
    const bool bed = lay == Layout::Garden;
    // The sandbox: a levelled patch right of the middle. The garden: its tilled bed, worked along its length.
    const vec2 c = bed ? vec2{0.58f * W, 0.80f * D} : vec2{0.62f * W, 0.55f * D};
    const float surf = preparePatch(sim, c.x, c.y, 0.11f, moist, !bed);
    rig.idle(bed ? 150 : 40);
    // The stroke runs 10 cm along `dir`. Tools that are drawn (hoe, rake, fingers) come back toward their handle;
    // the scoop is pushed lip first; the flat hand goes sideways.
    const vec2 dir = bed ? vec2{1, 0} : vec2{0, 1};
    const bool pushed = tool == 0 || tool == 10;
    const vec2 fwd = pushed ? dir : vec2{-dir.x, -dir.y};          // the way the tool (or the fingers) points
    const float yaw = std::atan2(-fwd.x, -fwd.y);
    const quat qy = quat::axisAngle({0, 1, 0}, yaw);
    const vec2 start = {c.x - dir.x * 0.05f, c.y - dir.y * 0.05f};
    // A steady draw is 15 cm a second; a fast one 120, a brisk swipe (the finger pokes in a twelfth of a second, not a third).
    const float speed = tool == -3 ? 0.f : (how == 2 ? 1.20f : 0.15f);
    const int drawFrames = tool == -3 ? (how == 2 ? 6 : 24) : int(0.10f / speed * 72);
    const int total = 36 + drawFrames + 12;

    const float kFlat[5] = {0, 0, 0, 0, 0}, kClaw[5] = {0.3f, 0.35f, 0.35f, 0.35f, 0.35f}, kPoint[5] = {0.7f, 0, 1, 1, 1};
    Landing land;
    const int held = tool == 10 ? 0 : tool == 15 ? 5 : tool;   // 10: the scoop again, turned on its side; 15: the hoe in a bare hand
    const float kPinch[5] = {0.85f, 0.62f, 0.25f, 0.25f, 0.25f}, kNearPinch[5] = {0.4f, 0.35f, 0.25f, 0.25f, 0.25f};
    vec3 handAt{0, 0, 0}, hoeWant{0, 0, 0};
    if (tool == 15) {
        // A bare hand comes down over the hoe's handle, pinches it and lifts it off the rack.
        auto reach = [&](float upY, const float* curl) {
            rig.bareHand(g.worldToSim(g.tools[5].pose.transform({0, 0, -0.03f})) + vec3(0, upY, 0), HJ_ThumbTip, 0.5f, 0.f, curl, 0.1f);
            rig.step();
        };
        for (int f = 0; f < 20; ++f) reach(0.06f, kNearPinch);
        for (int f = 0; f < 20; ++f) reach(0.06f - 0.056f * (f + 1) / 20.f, kNearPinch);
        for (int f = 0; f < 10; ++f) reach(0.004f, kPinch);
        if (g.tools[5].heldBy != 1) LOGE("earthland: the bare hand did not take the hoe");
        handAt = g.worldToSim(g.handSkel[1].p[HJ_ThumbTip]);
        for (int f = 0; f < 24; ++f) {
            handAt.y += 0.010f;
            rig.bareHand(handAt, HJ_ThumbTip, 0.5f, 0.f, kPinch, 0.1f);
            rig.step();
        }
    } else if (tool >= 0) rig.take(held);
    std::vector<float> prevH;
    size_t grainsSeen = 0;
    for (int f = tool == 15 ? -110 : -14; f < total; ++f) {
        // The first frames bring the tool over the start of the stroke; then the ground is noted and the stroke begins.
        if (f == 0) { land.begin(sim, c.x, c.y, 0.17f); land.slide = (!bed && moist < 0.1f) ? 0.015f : 0.f; rig.timing = true; rig.tremble = shaky ? 1.f : 0.f; prevH = sim.h; }
        const StrokeAt s = strokeAt(std::max(f, 0), drawFrames);
        const vec2 at = {start.x + dir.x * 0.10f * s.along, start.y + dir.y * 0.10f * s.along};
        const float up = 0.06f * (1.f - s.down);
        if (tool == 0) {
            // The scoop, tipped lip down, the lip 15 mm into the ground; levelled as it lifts.
            const float pitch = lerpf(0.05f, -0.45f, s.down);
            const quat q = qy * quat::axisAngle({1, 0, 0}, pitch);
            const vec3 bc = {0, kBowlYc - kBowlR, kBowlFront};
            const vec3 T = g.simToWorld({at.x, surf - 0.015f + up, at.y});
            rig.hold({T - g.boxPose.q.rotate(q.rotate(bc)), g.boxPose.q * q});
        } else if (tool == 10) {
            // The scoop turned on its side (it keeps almost nothing: it shoves), its lowest edge 15 mm into the ground.
            const quat q = qy * quat::axisAngle({1, 0, 0}, lerpf(0.05f, -0.2f, s.down)) * quat::axisAngle({0, 0, 1}, 1.3f);
            float low = 1e9f;
            for (float z : {kBowlFront, kBowlBack})
                for (int k = 0; k <= 12; ++k) {
                    const float th = kPi + kPi * k / 12;
                    low = std::min(low, q.rotate({kBowlR * std::cos(th), kBowlYc + kBowlR * std::sin(th), z}).y);
                }
            const vec3 mid = q.rotate({0, 0, 0.5f * (kBowlFront + kBowlBack)});
            const vec3 T = g.simToWorld({at.x, surf - 0.015f + up - low, at.y});
            rig.hold({T - g.boxPose.q.rotate({mid.x, 0, mid.z}), g.boxPose.q * q});
        } else if (tool == 15) {
            // The hoe in a pinch, palm down: the hand is steered so that the blade's edge goes where the controller's
            // hoe goes (8 mm into the ground). The first frames carry it over the start.
            const vec3 want = {at.x, surf - 0.008f + up, at.y};
            const vec3 blade = g.worldToSim(g.tools[5].pose.transform({0, kHoeBladeY, kHoeBladeZ}));
            if (f <= 0) {
                // Before the stroke the hand finds where it has to be for the blade to hang over the start...
                const vec3 err = want - blade;
                const float el = length(err), stepMax = f < -40 ? 0.02f : 0.004f;
                handAt += err * (el > stepMax ? stepMax / el : 1.f) * 0.5f;
            } else {
                handAt += want - hoeWant;   // ...and then it makes the same stroke the controller's hoe makes
            }
            hoeWant = want;
            rig.bareHand(handAt, HJ_ThumbTip, 0.35f, 0.f, kPinch, 0.1f);
            HandInput& hi = rig.in.hands[1];
            const vec3 pivot = g.simToWorld(handAt);
            for (vec3& p : hi.skel.p) p = pivot + g.boxPose.q.rotate(qy.rotate(g.boxPose.q.conj().rotate(p - pivot)));
        } else if (tool == 5) {
            // The hoe, its edge 8 mm into the ground.
            const vec3 T = g.simToWorld({at.x, surf - 0.008f + up, at.y});
            rig.hold({T - g.boxPose.q.rotate(qy.rotate({0, kHoeBladeY, kHoeBladeZ})), g.boxPose.q * qy});
        } else if (tool == 3) {
            // The rake, its tines 2.5 mm into the ground.
            const vec3 T = g.simToWorld({at.x, surf - 0.0025f + up, at.y});
            rig.hold({T - g.boxPose.q.rotate(qy.rotate({0, kRakeTineY, kRakeHeadZ})), g.boxPose.q * qy});
        } else if (tool == -1) {
            // A flat hand, palm down, pressed about 8 mm in and pushed sideways.
            rig.bareHand({at.x, surf + 0.003f + up, at.y}, HJ_Palm, 0.f, 0.f, kFlat, 0.15f);
        } else if (tool == -2) {
            // Bent fingers, their tips 10 mm in, drawn back toward the wrist.
            rig.bareHand({at.x, surf - 0.010f + up, at.y}, HJ_MiddleTip, 0.5f, 0.f, kClaw, 0.3f);
        } else {
            // One pointed finger pushed 15 mm in and taken out again.
            rig.bareHand({c.x, surf - 0.015f + up * 0.5f, c.y}, HJ_IndexTip, 1.0f, 0.f, kPoint, 0.1f);
        }
        if (tool < 0) {
            // The hand turns with the stroke (it was built facing -Z).
            HandInput& hi = rig.in.hands[1];
            const vec3 pivot = g.simToWorld({tool == -3 ? c.x : at.x, surf, tool == -3 ? c.y : at.y});
            const quat turn = tool == -1 ? quat::axisAngle({0, 1, 0}, yaw + kPi * 0.5f) : qy;
            for (vec3& p : hi.skel.p) p = pivot + g.boxPose.q.rotate(turn.rotate(g.boxPose.q.conj().rotate(p - pivot)));
        }
        rig.step();
        if (f < 0) continue;
        {
            double ch = 0;
            for (int j = 0; j < land.nh; ++j)
                for (int i = 0; i < land.nw; ++i) {
                    const int cc = sim.idx(land.i0 + i, land.j0 + j);
                    ch += std::fabs(sim.h[cc] - prevH[cc]);
                }
            out.churn += ch * sim.dx * sim.dx;
            prevH = sim.h;
            size_t now = 0;
            for (const Particle& p : g.particles.list) now += p.kind == PKind::Deco ? 1 : 0;
            if (now > grainsSeen) out.grainCount += int(now - grainsSeen);
            grainsSeen = now;
        }
        // The tool's working part, wherever it is within 3 mm of the ground it started over.
        if (tool == 0 || tool == 10) {
            const Pose& tp = g.tools[0].pose;
            vec3 lowest(0, 1e9f, 0);
            for (float z : {kBowlFront, kBowlBack})
                for (int k = 0; k <= 12; ++k) {
                    const float th = kPi + kPi * k / 12;
                    const vec3 p = g.worldToSim(tp.transform({kBowlR * std::cos(th), kBowlYc + kBowlR * std::sin(th), z}));
                    if (p.y < lowest.y) lowest = p;
                }
            if (lowest.y < land.before(lowest.x, lowest.z) + 0.003f)
                land.markSeg(g.worldToSim(tp.transform({0, 0, kBowlFront})), g.worldToSim(tp.transform({0, 0, kBowlBack})), kBowlR * 1.06f);
        } else if (tool == 5 || tool == 15) {
            const Pose& tp = g.tools[5].pose;
            const vec3 a = g.worldToSim(tp.transform({-kHoeBladeHalf, kHoeBladeY, kHoeBladeZ})), b = g.worldToSim(tp.transform({kHoeBladeHalf, kHoeBladeY, kHoeBladeZ}));
            if (std::min(a.y, b.y) < land.before(0.5f * (a.x + b.x), 0.5f * (a.z + b.z)) + 0.003f) land.markSeg(a, b, sim.dx * 1.6f);
        } else if (tool == 3) {
            const Pose& tp = g.tools[3].pose;
            const float halfHead = kRakeTineDx * (kRakeTines - 1) * 0.5f + 0.004f;
            const vec3 a = g.worldToSim(tp.transform({-halfHead, kRakeTineY, kRakeHeadZ})), b = g.worldToSim(tp.transform({halfHead, kRakeTineY, kRakeHeadZ}));
            if (std::min(a.y, b.y) < land.before(0.5f * (a.x + b.x), 0.5f * (a.z + b.z)) + 0.003f) land.markSeg(a, b, 0.0065f);
        } else {
            // Every bone of the hand that is down at the ground.
            const HandSkeleton& sk = g.handSkel[1];
            if (sk.valid)
                for (const HandBone& b : kHandBoneList) {
                    const vec3 a = g.worldToSim(sk.p[b.a]), e = g.worldToSim(sk.p[b.b]);
                    const float ra = sk.r[b.a], rb = sk.r[b.b];
                    if (std::min(a.y - ra, e.y - rb) < land.before(0.5f * (a.x + e.x), 0.5f * (a.z + e.z)) + 0.003f) land.markSeg(a, e, std::max(ra, rb));
                }
        }
        land.sampleGrains(g.particles);
    }
    rig.timing = false;
    rig.tremble = 0;
    out.updMs = rig.updMs / std::max(rig.timedFrames, 1);
    out.simMs = rig.simMs / std::max(rig.timedFrames, 1);
    for (int f = 0; f < 6; ++f) { rig.step(); land.sampleGrains(g.particles); }
    out.atLift = land.finish();
    for (int f = 0; f < 110; ++f) { rig.step(); land.sampleGrains(g.particles); }
    out.settled = land.finish();
    land.printMap((std::string(toolName) + " on " + groundName + " (" + kHow[how] + ")").c_str());
    out.collected = held == 0 ? g.tools[0].load : (tool < 0 ? g.handLoad[1] : (tool >= 0 ? g.tools[held].carry.vol : 0.f));
    out.ok = passes(out.atLift) && passes(out.settled);
    return out;
}
}  // namespace

int runEarthLandTest() {
    struct Row { const char* name; int tool; };
    const Row tools[8] = {{"scoop, lip down", 0}, {"scoop, on its side", 10}, {"hoe, drawn", 5}, {"hoe in a bare hand", 15}, {"rake, drawn", 3}, {"flat hand, sideways", -1}, {"fingers, drawn", -2}, {"one finger, poked", -3}};
    struct Gr { const char* name; Layout lay; float moist; };
    const Gr grounds[3] = {{"dry sand", Layout::Sandbox, 0.04f}, {"damp sand", Layout::Sandbox, 0.40f}, {"soil bed", Layout::Garden, -1.f}};
    std::vector<StrokeCase> all;
    for (const Row& t : tools)
        for (const Gr& gr : grounds) {
            if (!wanted(std::string(t.name) + " " + gr.name)) continue;
            for (int how = 0; how < 3; ++how) all.push_back(strokeCase(t.name, gr.name, gr.lay, t.tool, gr.moist, how));
        }
    LOGI("earthland: the rule is that what a tool moves lands within 2 cm of the tool's edge, and none of it more than 5 cm from where it was taken "
         "(on dry sand, which slides out to its own slope after it lands, both lines are drawn 1.5 cm further out); loose grains may fly 5 cm");
    int bad = 0;
    double upd = 0;
    for (const StrokeCase& c : all) {
        report(c);
        LOGI("earthland | %-22s | %-9s | %-6s | %s | kept in the tool %.1f ml | ground worked over %.1f times | %d grains thrown | game update %.3f ms a frame, sim %.3f ms",
             c.tool, c.ground, kHow[c.how], c.ok ? "PASS" : "FAIL", c.collected * 1e6f,
             c.churn / std::max(c.atLift.moved + c.atLift.lost + double(c.collected), 1e-9), c.grainCount, c.updMs, c.simMs);
        bad += c.ok ? 0 : 1;
        upd += c.updMs;
    }
    // One line a tool: how its strokes did taken together (the worst of them, where a worst is given).
    for (const Row& t : tools) {
        int n = 0, ok = 0, grains = 0;
        double under = 0, churn = 0, far = 0, ms = 0;
        float farthest = 0, travel = 0, fly = 0, heap = 0;
        for (const StrokeCase& c : all) {
            if (std::strcmp(c.tool, t.name) != 0) continue;
            ++n;
            ok += c.ok ? 1 : 0;
            const Landing::Result& r = c.settled;
            under += r.under / std::max(r.moved, 1e-12);
            far = std::max(far, r.moved > 5e-8 ? r.far / r.moved : 0.0);
            churn += c.churn / std::max(c.atLift.moved + c.atLift.lost + double(c.collected), 1e-9);
            farthest = std::max(farthest, r.farthest);
            travel = std::max(travel, r.travelMax);
            fly = std::max(fly, r.grainMax);
            heap = std::max(heap, r.highest);
            grains += c.grainCount;
            ms += c.updMs;
        }
        if (!n) continue;
        LOGI("earthland summary | %-22s | %d of %d keep the rule | under the tool %3.0f%% | worst: beyond the line %4.1f%%, farthest %4.1f cm, from where it was taken %4.1f cm, grains fly %4.1f cm, heap %4.1f mm | worked over %.1f times | %d grains | update %.3f ms",
             t.name, ok, n, 100.0 * under / n, 100.0 * far, farthest * 100.f, travel * 100.f, fly * 100.f, heap * 1000.f, churn / n, grains, ms / n);
    }
    LOGI("earthland: %d of %d strokes keep the rule; game update while working the ground averages %.3f ms a frame", int(all.size()) - bad, int(all.size()),
         all.empty() ? 0.0 : upd / all.size());
    return 0;
}

namespace {
struct StackResult {
    float loads[5] = {0, 0, 0, 0, 0};   // m^3 in the scoop at each pour
    float cone = 0;                     // m: the cone's height over the ground it was poured on
    float base = 0;                     // m: radius of the circle with the cone's footprint (ground raised 1 mm or more)
    double poured = 0;                  // m^3 standing in the cone
    float towerNow = 0, towerLater = 0; // m: the tower's height just after the bucket lifts, and 6 s on
    float towerLoad = 0, towerTop = 0;  // m^3 in the bucket; m: radius of the top that is still within 3 mm of full height
    double simMs = 0, updMs = 0;
};

float peakOver(const SandSim& sim, const std::vector<float>& h0, float cx, float cz, float r, float* base = nullptr, double* vol = nullptr) {
    const float dx = sim.dx;
    float peak = 0;
    int raised = 0;
    double v = 0;
    for (int j = std::max(0, int((cz - r) / dx)); j <= std::min(sim.nz - 1, int((cz + r) / dx)); ++j)
        for (int i = std::max(0, int((cx - r) / dx)); i <= std::min(sim.nx - 1, int((cx + r) / dx)); ++i) {
            const float d = sim.h[sim.idx(i, j)] - h0[sim.idx(i, j)];
            peak = std::max(peak, d);
            if (d >= 0.001f) ++raised;
            if (d > 0) v += double(d) * dx * dx;
        }
    if (base) *base = std::sqrt(raised * dx * dx / kPi);
    if (vol) *vol = v;
    return peak;
}

StackResult stackCase(float moist) {
    using namespace ToolGeo;
    StackResult out;
    {
        // Five scoops, the way a player takes them: the hand trembles, the scoop is tipped lip down and pushed 12 cm
        // through fresh sand with its lip 15 mm under the surface, then carried over and turned out 10 cm above the top
        // of the pile.
        Rig rig(Layout::Sandbox);
        Game& g = rig.g;
        SandSim& sim = g.sim;
        const float W = sim.width(), D = sim.depth();
        const vec2 spot = {0.70f * W, 0.36f * D};
        preparePatch(sim, spot.x, spot.y, 0.10f, moist, true);
        const float z0 = 0.93f * D, z1 = z0 - 0.12f;
        const float laneY = preparePatch(sim, 0.56f * W, 0.5f * (z0 + z1) - 0.03f, 0.25f * W, moist, true, 0.09f);
        rig.idle(30);
        const std::vector<float> h0 = sim.h;
        auto scoopAt = [&](vec3 local, vec3 at, float pitch, float roll) {
            const quat q = quat::axisAngle({1, 0, 0}, pitch) * quat::axisAngle({0, 0, 1}, roll);
            rig.hold({g.simToWorld(at) - g.boxPose.q.rotate(q.rotate(local)), g.boxPose.q * q});
            rig.step();
        };
        const vec3 lip = {0, kBowlYc - kBowlR, kBowlFront}, bowl = {0, kBowlYc - kBowlR * 0.5f, 0.5f * (kBowlBack + kBowlFront)};
        rig.take(0);
        rig.tremble = 1;
        rig.timing = true;
        for (int k = 0; k < 5; ++k) {
            const float lx = (0.36f + 0.10f * k) * W;
            // The lane is wetted again just before it is dug (wet sand drains while it waits its turn).
            for (int j = int((z1 - 0.13f) / sim.dx); j <= std::min(sim.nz - 1, int((z0 + 0.03f) / sim.dx)); ++j)
                for (int i = int((lx - 0.045f) / sim.dx); i <= int((lx + 0.045f) / sim.dx); ++i) sim.m[sim.idx(i, j)] = moist;
            for (int f = 0; f < 24; ++f) scoopAt(lip, {lx, laneY + 0.06f, z0}, 0.05f, 0);
            for (int f = 0; f < 12; ++f) scoopAt(lip, {lx, laneY + 0.06f - 0.075f * (f + 1) / 12.f, z0}, lerpf(0.05f, -0.45f, (f + 1) / 12.f), 0);
            for (int f = 0; f < 58; ++f) scoopAt(lip, {lx, laneY - 0.015f, lerpf(z0, z1, (f + 1) / 58.f)}, -0.45f, 0);
            for (int f = 0; f < 12; ++f) scoopAt(lip, {lx, laneY - 0.015f + 0.10f * (f + 1) / 12.f, z1}, lerpf(-0.45f, 0.05f, (f + 1) / 12.f), 0);
            const vec3 from = {lx, laneY + 0.10f, z1 - 0.05f};
            for (int f = 0; f < 30; ++f) {
                const float t = (f + 1) / 30.f, top = sim.sandAt(spot.x, spot.y);
                scoopAt(bowl, lerp(from, vec3(spot.x, top + 0.10f, spot.y), t), 0.05f, 0);
            }
            out.loads[k] = g.tools[0].load;
            for (int f = 0; f < 500 && (g.tools[0].load > 1e-7f || f < 20); ++f)
                scoopAt(bowl, {spot.x, sim.sandAt(spot.x, spot.y) + 0.10f, spot.y}, 0.05f, std::min(2.3f, 2.3f * (f + 1) / 20.f));
            for (int f = 0; f < 40; ++f) scoopAt(bowl, {spot.x, sim.sandAt(spot.x, spot.y) + 0.10f, spot.y}, 0.05f, 0);   // the last grains land
        }
        rig.tremble = 0;
        for (int f = 0; f < 222; ++f) scoopAt(bowl, {0.5f * W, 0.20f, 0.6f * D}, 0.05f, 0);   // three seconds to settle
        rig.timing = false;
        out.cone = peakOver(sim, h0, spot.x, spot.y, 0.125f, &out.base, &out.poured);
        out.simMs = rig.simMs / std::max(rig.timedFrames, 1);
        out.updMs = rig.updMs / std::max(rig.timedFrames, 1);
    }
    {
        // The bucket: pushed into the sand upright until it is full, carried, turned over onto level sand, lifted off.
        Rig rig(Layout::Sandbox);
        Game& g = rig.g;
        SandSim& sim = g.sim;
        const float W = sim.width(), D = sim.depth();
        const vec2 spot = {0.70f * W, 0.36f * D}, dig = {0.40f * W, 0.80f * D};
        preparePatch(sim, spot.x, spot.y, 0.07f, moist, true);
        preparePatch(sim, dig.x, dig.y, 0.09f, moist, true);
        rig.idle(30);
        const std::vector<float> h0 = sim.h;
        auto drive = [&](Mode mode, vec3 at) {
            rig.drv.drive(g, 3, mode, at, 0.f);
            rig.in.hands[1] = rig.drv.hand;
            rig.step();
        };
        for (int f = 0; f < 20; ++f) drive(Carry, {dig.x, 0, dig.y});
        // Dragged through the sand a few times until the mould is full.
        for (int pass = 0; pass < 4 && g.tools[2].load < 0.98f * kBucketCap; ++pass) {
            const float x0 = dig.x - 0.05f + 0.02f * pass;
            for (int f = 0; f < 40; ++f) drive(Dig, {x0 + 0.06f * (f + 1) / 40.f, 0, dig.y - 0.04f + 0.027f * pass});
            for (int f = 0; f < 12; ++f) drive(Carry, {x0 + 0.06f, 0, dig.y - 0.04f + 0.027f * pass});
        }
        out.towerLoad = g.tools[2].load;
        for (int f = 0; f < 30; ++f) drive(Carry, {lerpf(dig.x, spot.x, (f + 1) / 30.f), 0, lerpf(dig.y, spot.y, (f + 1) / 30.f)});
        for (int f = 0; f < 14; ++f) drive(Stamp, {spot.x, 0, spot.y});
        // Lifted straight up and away.
        for (int f = 0; f < 30; ++f) {
            rig.drv.drive(g, 3, Carry, {spot.x, 0, spot.y}, 0.f);
            rig.drv.hand.grip.p.y += 0.10f;
            rig.in.hands[1] = rig.drv.hand;
            rig.step();
        }
        for (int f = 0; f < 20; ++f) drive(Carry, {0.3f * W, 0, 0.4f * D});
        out.towerNow = peakOver(sim, h0, spot.x, spot.y, 0.06f);
        for (int f = 0; f < 432; ++f) drive(Carry, {0.3f * W, 0, 0.4f * D});
        out.towerLater = peakOver(sim, h0, spot.x, spot.y, 0.06f);
        // How much of the top is still up there.
        int topCells = 0;
        for (int j = int((spot.y - 0.05f) / sim.dx); j <= int((spot.y + 0.05f) / sim.dx); ++j)
            for (int i = int((spot.x - 0.05f) / sim.dx); i <= int((spot.x + 0.05f) / sim.dx); ++i)
                if (sim.h[sim.idx(i, j)] - h0[sim.idx(i, j)] > out.towerNow - 0.011f) ++topCells;
        out.towerTop = std::sqrt(topCells * sim.dx * sim.dx / kPi);
    }
    return out;
}
}  // namespace

int runStackTest() {
    struct Row { const char* name; float moist; };
    const Row rows[4] = {{"dry sand", 0.04f}, {"barely damp sand", 0.10f}, {"damp sand", 0.40f}, {"soaked sand", 0.98f}};
    LOGI("stack: five scoops poured on one spot by a trembling hand, and a bucket turned out. The target is a cone of damp sand 6 cm tall or more, and a damp tower that stands (the mould is %.1f cm deep, %.1f cm across its top)",
         ToolGeo::kBucketH * 100.f, ToolGeo::kBucketTop * 200.f);
    for (const Row& r : rows) {
        if (!wanted(r.name)) continue;
        const StackResult s = stackCase(r.moist);
        const float slope = s.base > 1e-4f ? std::atan2(s.cone, s.base) * 180.f / kPi : 0.f;
        LOGI("stack | %-16s | five scoops of %.0f %.0f %.0f %.0f %.0f ml | cone %.1f cm tall on a base %.1f cm across, %.0f ml in it, about %.0f degrees | %s",
             r.name, s.loads[0] * 1e6f, s.loads[1] * 1e6f, s.loads[2] * 1e6f, s.loads[3] * 1e6f, s.loads[4] * 1e6f, s.cone * 100.f, s.base * 200.f, s.poured * 1e6,
             slope, s.cone >= 0.06f ? "6 cm reached" : "under 6 cm");
        const bool stands = s.towerLater >= 0.95f * s.towerNow && s.towerNow >= 0.8f * ToolGeo::kBucketH && s.towerTop >= 0.8f * ToolGeo::kBucketTop;
        LOGI("stack | %-16s | bucket of %.0f ml | tower %.1f cm tall when the bucket lifts, %.1f cm six seconds on, its top %.1f cm across | %s | while pouring: sim %.2f ms a frame, game update %.3f ms",
             r.name, s.towerLoad * 1e6f, s.towerNow * 100.f, s.towerLater * 100.f, s.towerTop * 200.f, stands ? "stands" : "does not stand", s.simMs, s.updMs);
    }
    return 0;
}
