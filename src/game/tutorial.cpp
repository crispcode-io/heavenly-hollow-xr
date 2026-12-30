// The First Lantern (game/tutorial.h): the beats as data, the lesson engine that runs them, the ghost hand, and the
// hand recorder.
#include "game/tutorial.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include "core/assets.h"
#include "core/log.h"
#include "game/demo.h"     // lookRotation
#include "game/game.h"
#include "game/meshes.h"   // ToolGeo
#include "game/text.h"

namespace {

float easeOut(float t) {   // a little overshoot: a tool popping onto the bench
    t = saturate(t);
    const float c1 = 1.70158f, c3 = c1 + 1;
    return 1 + c3 * std::pow(t - 1, 3.f) + c1 * std::pow(t - 1, 2.f);
}
float ease(float t) { t = saturate(t); return t * t * (3.f - 2.f * t); }
std::string clockText(float s) {
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", int(s) / 60, int(s) % 60);
    return b;
}

// ---------------- The beats, as data ----------------
enum class Goal : uint8_t { Pressed, Hollow, Damp, SeedIn, Bloomed, Ate, Settled, Turned, LineRead };
enum class Motion : uint8_t { None, Scoop, Spray, Plant, StillHand, SetDown, Turn };
constexpr int kHoldProp = 100;   // ghostHolds: 100 + a Prop::Kind

struct BeatDef {
    Beat beat;
    const char* name;
    int tool;               // the bench tool the beat puts out (an index into Game::tools), or -1
    int trayProp;           // the one prop in the prop tray (a Prop::Kind), or -1
    Goal goal;              // what is checked against the game, every frame
    Motion motion;          // what the ghost hand shows
    int ghostHolds;         // what the ghost holds: a Tool::Kind, kHoldProp + a Prop::Kind, or -1
    const char* stuckHands; // the written fallback (a text key; {0} is Pottle's name), shown only when stuck
    const char* stuckControllers;
    float closerAt;         // seconds into the beat: the ghost moves closer (0: never)
    float wordsAt;          // seconds into the beat: the words come up (0: never)
    float clockBy;          // section 5: the time from the app opening (s) by which the beat should be done
};

// (2026-11-22, Justin: "assume the player has no idea how anything works") What to do is written up at once, in plain
// words, 2.5 s into each beat (after Kuro has begun to say it), not only after being stuck a while.
constexpr float kWordsNow = 2.5f;

// The section 5 table. Clock: the intro card comes up at 0:45; each beat should be done by the time the next one is
// due (Dig by 2:00, Water by 3:00, and so on), the hand-off by 10:00.
const BeatDef kBeats[] = {
    {Beat::Intro, "intro", -1, -1, Goal::Pressed, Motion::None, -1, "", "", 0, 0, 60},
    {Beat::Dig, "dig", 0, -1, Goal::Hollow, Motion::Scoop, Tool::Scoop, "lesson.stuck.dig.hands", "lesson.stuck.dig.controllers", 20, kWordsNow, 120},
    {Beat::Water, "water", 1, -1, Goal::Damp, Motion::Spray, Tool::Bottle, "lesson.stuck.water.hands", "lesson.stuck.water.controllers", 20, kWordsNow, 180},
    {Beat::Plant, "plant", 4, -1, Goal::SeedIn, Motion::Plant, -1, "lesson.stuck.plant.hands", "lesson.stuck.plant.controllers", 20, kWordsNow, 270},
    // Meet: nothing to do but watch. Pottle goes to the sunbell you grew and blooms there (2026-11-18: the still hand
    // over Pottle made no sense on the headset).
    {Beat::Meet, "meet", -1, -1, Goal::Bloomed, Motion::None, -1, "lesson.do.meet", "lesson.do.meet", 0, kWordsNow, 360},
    {Beat::Feed, "feed", -1, Prop::Cucumber, Goal::Ate, Motion::SetDown, kHoldProp + Prop::Cucumber, "lesson.stuck.feed", "lesson.stuck.feed", 20, kWordsNow, 420},
    {Beat::Home, "home", -1, Prop::Umbrella, Goal::Settled, Motion::SetDown, kHoldProp + Prop::Umbrella, "lesson.stuck.home", "lesson.stuck.home", 20, kWordsNow, 510},
    // Turn (added 2026-11-18): turn the garden one notch, by its rim or an arrow on the bench, so far spots come near.
    {Beat::Turn, "turn", -1, -1, Goal::Turned, Motion::Turn, -1, "lesson.stuck.turn.hands", "lesson.stuck.turn.controllers", 10, kWordsNow, 570},
    {Beat::Handoff, "handoff", -1, -1, Goal::LineRead, Motion::None, -1, "", "", 0, 0, 600},
};
constexpr int kBeatCount = int(sizeof(kBeats) / sizeof(kBeats[0]));
const BeatDef& def(Beat b) { return kBeats[std::clamp(int(b), 0, kBeatCount - 1)]; }

constexpr float kClock0 = 45.f;        // the lesson clock starts when the intro card comes up, at 0:45 (section 5)
constexpr float kDigMm = 8.f;          // Dig: a hollow this deep inside the ring
constexpr float kDampCm2 = 20.f;       // Water: this much damp soil inside the ring (it is about 50 cm^2)
constexpr float kWispAfter = 4.f;      // Pottle's wisp comes this long after its want is met (the rule: within 10 s)
constexpr float kMeetFill = 2.5f;      // seconds of a still hand to fill the ring
constexpr float kMeetAnyway = 15.f;    // Meet: it blooms anyway this long after the sunbell is up (if it can't reach it)
constexpr float kPlantCloser = 10.f, kPlantWords = kWordsNow;   // Plant: the ghost comes closer if stuck; the words at once, per small step
constexpr float kHandoffFor = 8.f;     // the last line stays this long

const float kOpen[5] = {0.05f, 0.05f, 0.05f, 0.05f, 0.05f};
const float kFist[5] = {0.8f, 1, 1, 1, 1};
const float kPinch[5] = {0.85f, 0.62f, 0.25f, 0.25f, 0.25f};
const float kPoint[5] = {0.7f, 0, 1, 1, 1};
const float kCup[5] = {0.2f, 0.25f, 0.25f, 0.25f, 0.25f};
const float kTrigger[5] = {0.8f, 0.55f, 1, 1, 1};

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The hand recorder.
bool HandRecorder::start(const std::string& path) {
    stop();
    f_ = std::fopen(path.c_str(), "wb");
    if (!f_) { LOGW("Recorder: cannot write %s", path.c_str()); return false; }
    std::fprintf(f_, "# Heavenly Hollow hand recording: 30 Hz, sim space (m). Each line: t, then per hand: valid, 26 x (x y z r)\nhands 1 30\n");
    t_ = next_ = 0;
    samples = 0;
    LOGI("Recorder: recording both hands to %s", path.c_str());
    return true;
}

void HandRecorder::stop() {
    if (!f_) return;
    std::fclose(f_);
    f_ = nullptr;
    LOGI("Recorder: stopped after %d samples (%.1f s)", samples, samples / 30.f);
}

void HandRecorder::frame(const Game& g, float dt) {
    if (!f_) return;
    t_ += dt;
    if (t_ < next_) return;
    next_ += 1.f / 30.f;
    if (next_ < t_) next_ = t_ + 1.f / 30.f;
    std::fprintf(f_, "%.4f", t_);
    for (int h = 0; h < 2; ++h) {
        const HandSkeleton& s = g.handSkel[h];
        std::fprintf(f_, " %d", s.valid ? 1 : 0);
        for (int j = 0; j < kHandJoints; ++j) {
            const vec3 p = s.valid ? g.worldToSim(s.p[j]) : vec3(0, 0, 0);
            std::fprintf(f_, " %.5f %.5f %.5f %.4f", p.x, p.y, p.z, s.valid ? s.r[j] : 0.f);
        }
    }
    std::fputc('\n', f_);
    ++samples;
    if (samples % 300 == 0) std::fflush(f_);
}

bool HandClip::parse(const std::string& text) {
    samples.clear();
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.empty() || line[0] == '#' || line.rfind("hands", 0) == 0) continue;
        std::istringstream w(line);
        float t;
        if (!(w >> t)) continue;
        Sample s;
        bool ok = true;
        for (int h = 0; h < 2 && ok; ++h) {
            int v = 0;
            ok = bool(w >> v);
            s.valid[h] = v != 0;
            s.skel[h].valid = s.valid[h];
            for (int j = 0; j < kHandJoints && ok; ++j) ok = bool(w >> s.skel[h].p[j].x >> s.skel[h].p[j].y >> s.skel[h].p[j].z >> s.skel[h].r[j]);
        }
        if (ok) samples.push_back(s);
    }
    return ok();
}

// ---------------------------------------------------------------------------------------------------------------
const char* Tutorial::beatName(Beat b) { return b == Beat::Off ? "off" : b == Beat::Done ? "done" : def(b).name; }

void Tutorial::load(const std::string& savePath) {
    savePath_ = savePath;
    fileFound_ = false;
    resume_ = -1;
    if (savePath.empty()) return;
    FILE* f = std::fopen((savePath + ".lesson").c_str(), "rb");
    if (!f) return;
    char key[32];
    int v = 0;
    while (std::fscanf(f, "%31s %d", key, &v) == 2) {
        if (!std::strcmp(key, "done")) done = v != 0;
        else if (!std::strcmp(key, "skipped")) skipped = v != 0;
        else if (!std::strcmp(key, "beat")) resume_ = v;
    }
    std::fclose(f);
    fileFound_ = true;
    LOGI("Lesson: remembered from %s.lesson: %s%s", savePath.c_str(), done ? (skipped ? "skipped" : "done") : "not done",
         !done && resume_ > 0 ? (std::string(", at the ") + def(Beat(resume_)).name + " beat").c_str() : "");
}

void Tutorial::save(const std::string& savePath) const {
    if (savePath.empty()) return;
    const std::string file = savePath + ".lesson", tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "done %d\nskipped %d\nbeat %d\n", done ? 1 : 0, skipped ? 1 : 0, active() ? int(beat) : -1);
    std::fclose(f);
    std::remove(file.c_str());
    std::rename(tmp.c_str(), file.c_str());
}

// Nothing else fires while the lesson runs: no other Nuvlet comes, the day and the weather hold, no trouble (troubles
// come at dawn, and the day does not turn), no hint or card but the lesson's own. Plants grow three times as fast.
void Tutorial::quietWorld(Game& g, bool on) {
    if (on == quiet_) return;
    quiet_ = on;
    if (on) {
        kept_.daySpeed = g.daySpeed;
        kept_.growRate = g.world.growRate;
        kept_.bloomAfter = g.visitors.bloomAfter;
        kept_.settleAfter = g.visitors.settleAfter;
        kept_.arrivalIn = g.creatures.nextArrivalIn;
        kept_.weatherForce = g.weatherForce;
        kept_.onlyRing = g.visitors.onlyRing;
        kept_.needFood = g.visitors.needFood;
        g.visitors.needFood = false;   // the lesson feeds Pottle its own way (the Feed beat)
        kept_.noLeaving = g.visitors.noLeaving;
        if (g.nightAmount() > 0.2f) g.timeOfDay = 10.5f;   // a lesson by day
        if (g.weatherForce < 0) g.weatherForce = g.weather.kind >= 2 ? 1 : g.weather.kind;   // the sky stays as it is (no rain)
    } else {
        g.daySpeed = kept_.daySpeed;
        g.world.growRate = kept_.growRate;
        g.visitors.bloomAfter = kept_.bloomAfter;
        g.visitors.settleAfter = kept_.settleAfter;
        g.creatures.nextArrivalIn = std::max(kept_.arrivalIn, 25.f);
        g.weatherForce = kept_.weatherForce;
        g.visitors.onlyRing = kept_.onlyRing;
        g.visitors.noLeaving = kept_.noLeaving;
        g.visitors.needFood = kept_.needFood;
        g.director.lesson = false;
        g.director.lessonPlaque("", "");
        g.lessonTools = 0;   // the tools go back to the basket (game_kit.cpp)
        g.trayOnly.clear();
        g.trayLimited = false;
    }
}

void Tutorial::begin(Game& g, const char* why) {
    started = true;
    if (g.layout != Layout::Garden) { LOGW("Lesson: not started (%s): it runs in the garden only", why); return; }
    std::memset(beatsFired, 0, sizeof(beatsFired));
    std::memset(beatAt, 0, sizeof(beatAt));
    banners = 0;
    clock = 0;
    done = skipped = false;
    wispCame = fedByHand = false;
    wispIn_ = coverIn_ = eatT_ = settleT_ = lanternT_ = -1;
    sliceProp_ = umbrellaProp_ = -1;
    toolsShown_ = 0;
    for (float& p : toolPop_) p = 0;
    for (Tool& t : g.tools) if (t.heldBy >= 0) t.heldBy = -1;   // the bench is cleared
    g.director.lessonReset();
    g.director.closeCards();
    g.openSettings(false);
    quietWorld(g, true);
    // A replay: whoever was Pottle steps aside (one of each kind); the lesson's Pottle will live here at the end.
    for (size_t k = 0; k < g.visitors.list.size();)
        if (g.visitors.list[k].sp == speciesByKey("snail")) g.visitors.list.erase(g.visitors.list.begin() + long(k)); else ++k;
    for (size_t k = 0; k < g.visitors.resting.size();)
        if (g.visitors.resting[k].sp == speciesByKey("snail")) g.visitors.resting.erase(g.visitors.resting.begin() + long(k)); else ++k;
    if (!clipsTried_) {
        clipsTried_ = true;
        for (int b = 1; b < kBeatCount; ++b) {
            std::vector<uint8_t> bytes;
            const std::string path = std::string("lesson/") + kBeats[b].name + ".hand";
            if (loadAsset(path.c_str(), bytes) && clips_[b].parse(std::string(bytes.begin(), bytes.end())))
                LOGI("Lesson: the %s beat's ghost plays a recording (%s, %.1f s)", kBeats[b].name, path.c_str(), clips_[b].length());
        }
    }
    pickSpot(g);
    LOGI("Lesson: the First Lantern begins (%s)", why);
    const int resume = resume_;
    resume_ = -1;
    if (resume > int(Beat::Intro) && resume < int(Beat::Done)) {
        // Back to where it was left. What the earlier beats made is in the saved garden; Pottle is brought back if the
        // garden did not keep it.
        if (resume > int(Beat::Water)) wispCame = true;
        if (resume >= int(Beat::Meet) && !pottle(g)) bringPottle(g, resume > int(Beat::Meet));
        LOGI("Lesson: going on from the %s beat", kBeats[resume].name);
        enter(g, Beat(resume));
    } else {
        enter(g, Beat::Intro);
    }
}

void Tutorial::leaveGarden(Game& g) {
    if (active()) save(g.savePath);
    quietWorld(g, false);
    recorder.stop();
    *this = Tutorial{};
}

void Tutorial::skip(Game& g, const char* why) {
    if (!active()) return;
    LOGI("Lesson: skipped at the %s beat (%s): free play, the guide open", beatName(beat), why);
    g.kuroDismiss(false);
    endLesson(g, true);
}

void Tutorial::endLesson(Game& g, bool skippedIt) {
    quietWorld(g, false);
    beat = Beat::Done;
    done = true;
    skipped = skippedIt;
    line.clear();
    glows.clear();
    // Skipping (I KNOW THE WAY, END): free play with the guide open, the player's choice. Finishing opens nothing
    // (2026-11-18, the player-path plan step 1): the basket and its guide tab glow at the hand-off instead.
    if (skippedIt) g.director.lessonCard(Card::Guide, true);
    // A Pottle met in the lesson but not yet settled stays as a guest; one fed and housed is a resident already.
    save(g.savePath);
    LOGI("Lesson: %s at %s on the lesson clock (%d banners)", skippedIt ? "ended early" : "finished", clockText(kClock0 + clock).c_str(), banners);
}

// Where the ring goes: open soil near the player's edge of the plot, clear of plants and props.
void Tutorial::pickSpot(Game& g) {
    const SandSim& sim = g.sim;
    const vec3 near = g.worldToSim(g.dock().p);
    const float W = sim.width(), D = sim.depth();
    vec2 want = {clampf(near.x, 0.12f, W - 0.12f), clampf(near.z, 0.10f, D - 0.10f)};
    // 11 cm in from the near edge, toward the middle of the plot.
    const vec2 mid = {W * 0.5f, D * 0.5f};
    vec2 in = {mid.x - want.x, mid.y - want.y};
    const float il = std::sqrt(in.x * in.x + in.y * in.y);
    if (il > 1e-4f) want = {want.x + in.x / il * 0.04f, want.y + in.y / il * 0.04f};
    float best = 1e9f;
    vec2 at = want;
    bool found = false;
    for (float z = 0.06f; z <= D - 0.06f; z += 0.01f)
        for (float x = 0.07f; x <= W - 0.07f; x += 0.01f) {
            int soil = 0, n = 0;
            for (float a = 0; a < 6.28f; a += 0.785f)
                for (float r : {0.f, 0.02f, 0.04f}) {
                    ++n;
                    if (sim.dirtAt(x + std::cos(a) * r, z + std::sin(a) * r) > 0.4f && sim.grassAt(x + std::cos(a) * r, z + std::sin(a) * r) < 0.3f &&
                        sim.waterAt(x + std::cos(a) * r, z + std::sin(a) * r) < 0.001f) ++soil;
                }
            bool clear = true;
            for (const Decor& d : g.world.decor)
                if (d.state == 0 && (d.x - x) * (d.x - x) + (d.z - z) * (d.z - z) < 0.065f * 0.065f && d.kind >= uint8_t(DecorKind::Sunbell)) { clear = false; break; }
            for (const Prop& p : g.world.props)
                if ((p.p.x - x) * (p.p.x - x) + (p.p.z - z) * (p.p.z - z) < 0.09f * 0.09f) { clear = false; break; }
            const float d = std::sqrt((x - want.x) * (x - want.x) + (z - want.y) * (z - want.y)) + (soil < n ? 0.6f + 0.02f * float(n - soil) : 0.f) + (clear ? 0.f : 0.5f);
            if (d < best) { best = d; at = {x, z}; found = soil == n && clear; }
        }
    spot = at;
    if (!found) {
        // No open soil near enough: the ring's patch is made soil (bare dirt, a little damp it is not).
        SandSim& s = g.sim;
        const int ci = int(spot.x / s.dx), cj = int(spot.y / s.dx), rr = int(0.050f / s.dx) + 1;
        for (int j = cj - rr; j <= cj + rr; ++j)
            for (int i = ci - rr; i <= ci + rr; ++i) {
                if (i < 1 || j < 1 || i >= s.nx - 1 || j >= s.nz - 1) continue;
                const float r = std::sqrt(float((i - ci) * (i - ci) + (j - cj) * (j - cj))) * s.dx;
                if (r > 0.050f) continue;
                const int c = s.idx(i, j);
                s.dirt[size_t(c)] = 1.f;
                s.grass[size_t(c)] = 0.f;
            }
        s.wakeAll();
    }
    LOGI("Lesson: the ring is at (%.3f, %.3f) in the plot (%s)", spot.x, spot.y, found ? "open soil" : "made soil");
}

int Tutorial::litNow(const Game& g) const {
    int n = g.visitors.critterHomes + int(g.visitors.resting.size());
    for (const Visitor& v : g.visitors.list) n += v.resident && v.state != Visitor::Leaving ? 1 : 0;
    return n;
}

Visitor* Tutorial::pottle(Game& g) {
    const Species s = speciesByKey("snail");
    for (Visitor& v : g.visitors.list) if (v.sp == s && v.state != Visitor::Leaving) return &v;
    return nullptr;
}

// Pottle's wisp comes in over the plot edge nearest the bed and heads for it. (bloomed: brought back solid.)
Visitor* Tutorial::bringPottle(Game& g, bool bloomed) {
    const Species s = speciesByKey("snail");
    if (s == kNoSpecies) return nullptr;
    const size_t before = g.visitors.list.size();
    g.visitors.spawnNow(s, g.sim);
    if (g.visitors.list.size() == before) {   // nowhere it would like to go: in at the edge by the ring anyway
        Visitor v;
        v.sp = s;
        v.state = Visitor::Arriving;
        g.visitors.list.push_back(v);
        ++g.visitors.arrivals;
        g.visitors.lastEventSp = s;
    }
    Visitor& v = g.visitors.list.back();
    // In over the nearest side edge, about 12 cm from the ring along it.
    const float W = g.sim.width(), D = g.sim.depth();
    const float dl = spot.x, dr = W - spot.x;
    vec2 from = dl < dr ? vec2{0.012f, spot.y} : vec2{W - 0.012f, spot.y};
    if (std::min(dl, dr) > 0.16f) from = {spot.x + (dl < dr ? -0.16f : 0.16f), spot.y};
    from.x = clampf(from.x, 0.012f, W - 0.012f);
    from.y = clampf(from.y, 0.012f, D - 0.012f);
    v.p = {from.x, g.sim.sandAt(from.x, from.y), from.y};
    v.target = {spot.x + (from.x < spot.x ? -1.f : 1.f) * (ringR + 0.012f), spot.y};
    v.yaw = std::atan2(v.target.x - from.x, v.target.y - from.y);
    v.state = Visitor::Arriving;
    v.size = 1.f;
    if (bloomed) { v.spirit = 0; v.state = Visitor::Idle; v.p = {v.target.x, g.sim.sandAt(v.target.x, v.target.y), v.target.y}; }
    LOGI("Lesson: Pottle's %s comes in at (%.3f, %.3f)", bloomed ? "body" : "wisp", v.p.x, v.p.z);
    return &v;
}

// Walk Pottle to `to` and keep it there (it otherwise wanders off on its own business).
void Tutorial::steer(Game& g, Visitor& v, vec2 to, float near) {
    (void)g;
    if (v.state == Visitor::Eat || v.state == Visitor::Flee || v.state == Visitor::OnHand || v.state == Visitor::ToHand || v.state == Visitor::Leaving) return;
    const float d = std::sqrt((v.p.x - to.x) * (v.p.x - to.x) + (v.p.z - to.y) * (v.p.z - to.y));
    if (d > near) {
        if (v.state != Visitor::Arriving) v.state = Visitor::Wander;
        v.target = to;
        if (v.t > 10.f) v.t = 0;   // (a long walk is not given up on)
    } else if (v.state != Visitor::Arriving) {
        if (v.state == Visitor::Wander) { v.state = Visitor::Idle; v.t = 0; }
        v.wait = v.t + 1.f;   // it stays
    }
}

float Tutorial::ringHollow(const Game& g) const {
    // How far the lowest ground inside the ring stands below where the ground was when the beat began (averaged over
    // a 5 mm patch, so one deep cell does not count as a hollow).
    if (base_.empty()) return 0;
    const SandSim& s = g.sim;
    float deepest = 0;
    int k = 0;
    for (float z = -ringR; z <= ringR + 1e-4f; z += 0.005f)
        for (float x = -ringR; x <= ringR + 1e-4f; x += 0.005f) {
            if (x * x + z * z > ringR * ringR) continue;
            if (size_t(k) >= base_.size()) break;
            float now = 0;
            for (int q = 0; q < 4; ++q) now += s.sandAt(spot.x + x + (q & 1 ? 0.0025f : -0.0025f), spot.y + z + (q & 2 ? 0.0025f : -0.0025f)) * 0.25f;
            deepest = std::max(deepest, base_[size_t(k)] - now);
            ++k;
        }
    return deepest;
}

float Tutorial::ringDamp(const Game& g) const {
    const SandSim& s = g.sim;
    const int ci = int(spot.x / s.dx), cj = int(spot.y / s.dx), rr = int(ringR / s.dx) + 1;
    int damp = 0;
    for (int j = cj - rr; j <= cj + rr; ++j)
        for (int i = ci - rr; i <= ci + rr; ++i) {
            if (i < 0 || j < 0 || i >= s.nx || j >= s.nz) continue;
            if (float((i - ci) * (i - ci) + (j - cj) * (j - cj)) * s.dx * s.dx > ringR * ringR) continue;
            const int c = s.idx(i, j);
            if (s.dirt[size_t(c)] > 0.3f && (s.m[size_t(c)] > 0.45f || s.w[size_t(c)] > 0.004f)) ++damp;
        }
    return float(damp) * s.dx * s.dx * 1e4f;   // cm^2
}

// A sunbell seed lying in damp ground in (or just by) the ring, or already up there.
bool Tutorial::seedInRing(Game& g) {
    const float r = ringR + 0.015f;
    for (PlantedSeed& ps : g.world.seeds) {
        if ((ps.x - spot.x) * (ps.x - spot.x) + (ps.z - spot.y) * (ps.z - spot.y) > r * r) continue;
        if (g.sim.moistureAt(ps.x, ps.z) > 0.3f || g.sim.waterAt(ps.x, ps.z) > 0.002f) return true;
    }
    for (const Decor& d : g.world.decor)
        if (d.state == 0 && d.kind == uint8_t(DecorKind::Sunbell) && d.grow < 0.99f && (d.x - spot.x) * (d.x - spot.x) + (d.z - spot.y) * (d.z - spot.y) < r * r) return true;
    return false;
}

bool Tutorial::wasThere(const Prop& p) const {
    for (const vec2& b : before_) if ((b.x - p.p.x) * (b.x - p.p.x) + (b.y - p.p.z) * (b.y - p.p.z) < 0.01f * 0.01f) return true;
    return false;
}

void Tutorial::removeProp(Game& g, int idx) {
    if (idx < 0 || idx >= int(g.world.props.size())) return;
    g.world.props.erase(g.world.props.begin() + idx);
    ++g.world.version;
    for (int h = 0; h < 2; ++h) {
        if (g.heldProp[h] == idx) g.heldProp[h] = -1;
        else if (g.heldProp[h] > idx) --g.heldProp[h];
    }
    for (int* p : {&sliceProp_, &umbrellaProp_}) {
        if (*p == idx) *p = -1;
        else if (*p > idx) --*p;
    }
}

// ---------------------------------------------------------------------------------------------------------------
void Tutorial::enter(Game& g, Beat b) {
    beat = b;
    beatT = 0;
    ghostT_ = 0;
    ghostCloser_ = false;
    stuckWords_ = false;
    copiedFor_ = 0;
    g.kuroLessonBeat(int(b));
    g.director.lessonPlaque("", "");
    g.trayOnly.clear();
    g.trayLimited = true;
    const BeatDef& d = def(b);
    // Only this beat's tool comes out of the basket (the last one stays out a while as a recent tool, game_kit.cpp).
    toolsShown_ = d.tool >= 0 ? 1 << d.tool : 0;
    if (d.tool >= 0) toolPop_[d.tool] = 0;
    if (d.trayProp >= 0) { g.trayOnly.push_back(Prop::Kind(d.trayProp)); g.propTrayT = 6.f; }
    switch (b) {
        case Beat::Intro:
            introShow = 0;
            beginFlash = skipFlash = 0;
            break;
        case Beat::Dig: {
            // The ground in the ring as it is now: the hollow is measured against it.
            base_.clear();
            for (float z = -ringR; z <= ringR + 1e-4f; z += 0.005f)
                for (float x = -ringR; x <= ringR + 1e-4f; x += 0.005f) {
                    if (x * x + z * z > ringR * ringR) continue;
                    float h = 0;
                    for (int q = 0; q < 4; ++q) h += g.sim.sandAt(spot.x + x + (q & 1 ? 0.0025f : -0.0025f), spot.y + z + (q & 2 ? 0.0025f : -0.0025f)) * 0.25f;
                    base_.push_back(h);
                }
            break;
        }
        case Beat::Plant: g.tools[4].species = int(SeedKind::Sunbell); coverIn_ = -1; plantStep_ = 1; stepT_ = 0; break;
        case Beat::Turn: turnStart_ = g.turn; break;
        case Beat::Meet:
            meetFill = 0;
            meetT_ = -1;
            sproutWait_ = 0;
            if (!wispCame) wispIn_ = 0;   // planted before it came: it comes now
            break;
        case Beat::Feed:
            before_.clear();
            for (const Prop& p : g.world.props) if (p.kind == Prop::Cucumber) before_.push_back({p.p.x, p.p.z});
            sliceProp_ = -1;
            eatT_ = -1;
            if (Visitor* v = pottle(g)) {
                // Beside Pottle, on the player's side of it.
                const vec3 near = g.worldToSim(g.dock().p);
                vec2 d2 = {near.x - v->p.x, near.z - v->p.z};
                const float l = std::max(1e-4f, std::sqrt(d2.x * d2.x + d2.y * d2.y));
                outline = {clampf(v->p.x + d2.x / l * 0.055f, 0.02f, g.sim.width() - 0.02f), clampf(v->p.z + d2.y / l * 0.055f, 0.02f, g.sim.depth() - 0.02f)};
            } else {
                outline = spot;
            }
            break;
        case Beat::Home: {
            before_.clear();
            for (const Prop& p : g.world.props) if (p.kind == Prop::Umbrella) before_.push_back({p.p.x, p.p.z});
            umbrellaProp_ = -1;
            settleT_ = -1;
            // By the bed, to the side away from the plot's nearest side edge.
            const float side = spot.x < g.sim.width() * 0.5f ? 1.f : -1.f;
            outline = {clampf(spot.x + side * 0.075f, 0.03f, g.sim.width() - 0.03f), spot.y};
            break;
        }
        case Beat::Handoff: {
            // Nothing comes out by itself (2026-11-18, the player-path plan step 1): the basket and its guide tab glow, and
            // the player opens them when they like.
            toolsShown_ = 0;
            // What now (2026-11-22): it lives here; make it a friend, and grow more to bring more (the old line counted
            // lanterns to the next ring; places open by level now, docs/LEVELS.md).
            line = trf("lesson.line.now", {tr("species.pottle")});
            g.director.lessonPlaque("lesson.next", line);
            handoffT_ = 0;
            break;
        }
        default: break;
    }
    LOGI("Lesson %7s: the %s beat begins (lesson clock %s)", clockText(kClock0 + clock).c_str(), d.name, clockText(kClock0 + clock).c_str());
    save(g.savePath);
}

void Tutorial::finish(Game& g, Beat b) {
    const BeatDef& d = def(b);
    ++beatsFired[int(b)];
    beatAt[int(b)] = clock;
    const float at = kClock0 + clock;
    LOGI("Lesson %7s: the %s beat is done after %.1f s (section 5: by %s)%s", clockText(at).c_str(), d.name, beatT, clockText(d.clockBy).c_str(),
         at > d.clockBy ? " LATE" : "");
    // The reward: a soft glow where it happened. (No chime: Justin found the dinging too much, 2026-11-18.)
    rewardT_ = 0;
    rewardAt_ = {spot.x, g.sim.sandAt(spot.x, spot.y), spot.y};
    if (Visitor* v = pottle(g); v && int(b) >= int(Beat::Meet)) rewardAt_ = v->p;
    if (b == Beat::Handoff) { endLesson(g, false); return; }
    enter(g, Beat(int(b) + 1));
}

// ---------------------------------------------------------------------------------------------------------------
void Tutorial::update(Game& g, const FrameInput& in, float dt) {
    if (recorder.on()) recorder.frame(g, dt);
    if (rewardT_ >= 0) rewardT_ += dt;
    lightDim = std::max(0.f, lightDim - dt * 0.6f);
    if (lanternT_ >= 0) {
        lanternT_ += dt;
        lightDim = std::max(lightDim, std::sin(kPi * saturate(lanternT_ / 2.4f)) * 0.9f);
        if (lanternT_ > 6.f) lanternT_ = -1;
    }
    if (g.phase != Phase::Playing) {
        ghostAlpha = std::max(0.f, ghostAlpha - dt * 4.f);
        return;
    }
    if (!started) {
        started = true;
        load(g.savePath);
        if (g.firstTen) begin(g, "debug.sandbox.firstten");
        else if (!fileFound_ && !g.savePath.empty() && !g.gardenWasSaved && g.levelsOn) {
            done = true;   // the gardener's path teaches a new garden (docs/LEVELS.md section 4.3); Settings still plays the lesson
            save(g.savePath);
            LOGI("Lesson: a new garden on the gardener's path: the lesson steps aside (Settings plays it)");
        } else if (!fileFound_ && !g.savePath.empty() && !g.gardenWasSaved) begin(g, "a new garden");
        else if (!fileFound_ && !g.savePath.empty()) {
            done = true;   // a garden from before the lesson existed: it counts as done (Settings replays it)
            save(g.savePath);
            LOGI("Lesson: a garden from before the First Lantern: not started (Settings replays it)");
        } else if (fileFound_ && !done) begin(g, "carrying on");
    }
    glows.clear();
    if (!active()) {
        introShow = std::max(0.f, introShow - dt * 5.f);
        ghostAlpha = std::max(0.f, ghostAlpha - dt * 4.f);
        if (rewardT_ >= 0 || lanternT_ >= 0) addGlows(g);
        return;
    }
    clock += dt;
    beatT += dt;
    // What the lesson holds, every frame (other code may have changed it).
    g.director.lesson = true;
    g.world.growRate = 3.f;
    g.daySpeed = 0;
    g.visitors.onlyRing = 99;     // nobody comes on their own: the lesson brings Pottle
    g.visitors.noLeaving = true;
    g.visitors.bloomAfter = 1e9f; // Pottle blooms when the lesson says
    g.visitors.settleAfter = 1e9f;
    g.creatures.nextArrivalIn = 1e9f;
    g.trayLimited = true;
    g.tools[4].species = int(SeedKind::Sunbell);   // the pouch holds sunbells only
    if (g.pickerTool == 4) g.picker.clear();
    if (beat == Beat::Intro) stepIntro(g, in, dt);
    else {
        introShow = std::max(0.f, introShow - dt * 5.f);
        stepBeat(g, in, dt);
    }
    if (!active()) return;
    showTools(g, dt);
    stepGhost(g, dt);
    addGlows(g);
}

void Tutorial::stepIntro(Game& g, const FrameInput& in, float dt) {
    introShow = std::min(1.f, introShow + dt * 2.5f);
    // Over the bench, facing the player, where the settings panel stands.
    introPose = g.dock() * Pose{vec3(0.f, 0.225f, 0.0f), quat::axisAngle({1, 0, 0}, -0.22f)};   // a little higher: the garden shows under it
    beginAt = {0.050f, -0.060f};
    beginHalf = {0.052f, 0.017f};
    skipAt = {-0.078f, -0.060f};
    skipHalf = {0.046f, 0.012f};
    beginFlash = std::max(0.f, beginFlash - dt * 3.f);
    skipFlash = std::max(0.f, skipFlash - dt * 3.f);
    if (introShow < 0.6f) return;
    auto at = [&](vec2 c) { return introPose * Pose{vec3(c.x, c.y, 0), quat()}; };
    auto click = [&](vec2 c) { g.sound.hit(SoundEv::Click, at(c).p); };
    if (g.pokeButton(in, at(beginAt), beginHalf, beginPress_, beginHover, dt)) {
        beginFlash = 1;
        click(beginAt);
        finish(g, Beat::Intro);
        return;
    }
    if (g.pokeButton(in, at(skipAt), skipHalf, skipPress_, skipHover, dt)) {
        skipFlash = 1;
        click(skipAt);
        skip(g, "I KNOW THE WAY");
    }
}

void Tutorial::stepBeat(Game& g, const FrameInput& in, float dt) {
    (void)in;
    const BeatDef& d = def(beat);
    const std::string name = tr("species.pottle");
    const bool bare = g.handBare[0] || g.handBare[1];
    // Plant's small steps: pinch the glowing seed off the open pouch in the basket (step 1; since the seed dish,
    // 2026-11-18, it need not be held first), then let go over the ring (step 2). Each has its own ghost, glow and
    // words, and the if-stuck clock starts again at each. (Step 0, taking the pouch, is no longer asked for.)
    if (beat == Beat::Plant) {
        const int now = (g.pinchSeed[0] >= 0 || g.pinchSeed[1] >= 0) ? 2 : 1;
        if (now != plantStep_) {
            static const char* const kStepNames[] = {"take the pouch", "pinch a seed", "let go over the ring"};
            LOGI("Lesson %7s: plant, step %d (%s) after %.1f s at step %d", clockText(kClock0 + clock).c_str(), now + 1, kStepNames[now], stepT_, plantStep_ + 1);
            plantStep_ = now;
            stepT_ = 0;
            ghostT_ = 0;
            ghostCloser_ = false;
            if (stuckWords_) g.director.lessonPlaque("", "");
            stuckWords_ = false;
        }
        stepT_ += dt;
    }
    const float stuckT = beat == Beat::Plant ? stepT_ : beatT;
    const float wordsAt = beat == Beat::Plant ? kPlantWords : d.wordsAt, closerAt = beat == Beat::Plant ? kPlantCloser : d.closerAt;
    const char* words = bare ? d.stuckHands : d.stuckControllers;
    if (beat == Beat::Plant && bare) words = plantStep_ == 0 ? "lesson.stuck.plant.hands" : plantStep_ == 1 ? "lesson.stuck.plant.seed" : "lesson.stuck.plant.drop";
    // What to do, in words (at once since 2026-11-22; it was the fallback when stuck).
    if (wordsAt > 0 && stuckT >= wordsAt && !stuckWords_) {
        stuckWords_ = true;
        g.director.lessonPlaque((std::string("lesson.stuck.") + d.name).c_str(), trf(words, {name}));
        LOGI("Lesson %7s: stuck %.0f s in the %s beat: the words come up (%s)", clockText(kClock0 + clock).c_str(), stuckT, d.name, words);
    }
    if (closerAt > 0 && stuckT >= closerAt && !ghostCloser_) {
        ghostCloser_ = true;
        LOGI("Lesson %7s: stuck %.0f s in the %s beat: the ghost hand comes closer", clockText(kClock0 + clock).c_str(), stuckT, d.name);
    }
    // Pottle's wisp, once its want is met (it comes within ten seconds).
    if (wispIn_ >= 0) {
        wispIn_ -= dt;
        if (wispIn_ <= 0) {
            wispIn_ = -1;
            if (!pottle(g)) bringPottle(g, false);
            wispCame = true;
            if (g.director.lessonBanner("lesson.banner.noticed", {name}, "evt_wanders")) ++banners;
        }
    }
    if (d.trayProp >= 0) {
        bool out = false;
        for (int h = 0; h < 2; ++h)
            out |= g.heldProp[h] >= 0 && g.heldProp[h] < int(g.world.props.size()) && g.world.props[size_t(g.heldProp[h])].kind == d.trayProp;
        if (!out && (beat == Beat::Feed ? sliceProp_ < 0 : umbrellaProp_ < 0)) g.propTrayT = std::max(g.propTrayT, 1.f);
    }
    Visitor* v = pottle(g);
    if (v && v->spirit > 0.5f && v->state != Visitor::Arriving && int(beat) < int(Beat::Meet))
        steer(g, *v, {spot.x + (v->p.x < spot.x ? -1.f : 1.f) * (ringR * 0.6f), spot.y}, 0.012f);   // the wisp keeps to the damp bed
    if (!v && wispCame && int(beat) >= int(Beat::Meet)) v = bringPottle(g, int(beat) > int(Beat::Meet));   // lost (the plot was rebuilt)
    // Pottle eating what it was given (the slice goes once it is eaten).
    if (eatT_ >= 0) {
        eatT_ += dt;
        if (eatT_ > 3.f) { if (sliceProp_ >= 0) removeProp(g, sliceProp_); eatT_ = -1; }
    }
    switch (beat) {
        case Beat::Dig:
            hollowMm = ringHollow(g) * 1000.f;
            if (hollowMm >= kDigMm) finish(g, beat);
            break;
        case Beat::Water:
            dampCm2 = ringDamp(g);
            if (dampCm2 >= kDampCm2) {
                wispIn_ = kWispAfter;
                LOGI("Lesson %7s: Pottle's want is met (%.0f cm2 of damp soil in the ring): its wisp comes in %.0f s", clockText(kClock0 + clock).c_str(), dampCm2, kWispAfter);
                finish(g, beat);
            }
            break;
        case Beat::Plant:
            if (seedInRing(g)) {
                LOGI("Lesson %7s: a sunbell seed is in damp ground in the ring", clockText(kClock0 + clock).c_str());
                finish(g, beat);
            }
            break;
        case Beat::Meet: {
            // The seed comes up first (a seed left lying on the ground is folded in, so it can).
            bool up = false;
            for (const Decor& dd : g.world.decor)
                up |= dd.state == 0 && dd.kind == uint8_t(DecorKind::Sunbell) && (dd.x - spot.x) * (dd.x - spot.x) + (dd.z - spot.y) * (dd.z - spot.y) < (ringR + 0.02f) * (ringR + 0.02f);
            for (PlantedSeed& ps : g.world.seeds)
                if (!ps.buried && (ps.x - spot.x) * (ps.x - spot.x) + (ps.z - spot.y) * (ps.z - spot.y) < (ringR + 0.02f) * (ringR + 0.02f)) {
                    if (coverIn_ < 0) coverIn_ = 2.5f;
                }
            if (coverIn_ >= 0) {
                coverIn_ -= dt;
                if (coverIn_ <= 0) {
                    coverIn_ = -1;
                    SandSim& s = g.sim;
                    for (PlantedSeed& ps : g.world.seeds) {
                        if (ps.buried || (ps.x - spot.x) * (ps.x - spot.x) + (ps.z - spot.y) * (ps.z - spot.y) > (ringR + 0.02f) * (ringR + 0.02f)) continue;
                        const int ci = int(ps.x / s.dx), cj = int(ps.z / s.dx);
                        for (int j = cj - 3; j <= cj + 3; ++j)
                            for (int i = ci - 3; i <= ci + 3; ++i) {
                                if (i < 1 || j < 1 || i >= s.nx - 1 || j >= s.nz - 1) continue;
                                const float r = std::sqrt(float((i - ci) * (i - ci) + (j - cj) * (j - cj))) * s.dx;
                                const int c = s.idx(i, j);
                                s.h[size_t(c)] += 0.0045f * (1.f - smoothstep(0.002f, 0.0075f, r));
                                s.dirt[size_t(c)] = std::max(s.dirt[size_t(c)], 0.9f);
                            }
                    }
                    s.wakeAll();
                    LOGI("Lesson %7s: the seed left on the ground is folded in", clockText(kClock0 + clock).c_str());
                }
            }
            sproutWait_ += dt;
            const bool ready = (up || sproutWait_ > 6.f) && v && v->state != Visitor::Arriving;
            if (!ready) break;
            // Nothing for the player to do: Pottle goes to the sunbell they grew, and blooms beside it. (The place they
            // made brought it: that is the moment the lesson is for.)
            meetHand_ = -1;
            if (meetT_ < 0) meetT_ = 0;
            meetT_ += dt;
            const vec2 beside = {spot.x + (v->p.x < spot.x ? -1.f : 1.f) * 0.022f, spot.y};
            steer(g, *v, beside, 0.008f);
            const float dd = std::sqrt((v->p.x - beside.x) * (v->p.x - beside.x) + (v->p.z - beside.y) * (v->p.z - beside.y));
            meetFill = saturate(1.f - dd / 0.12f);   // how close it has come (the tests and the log read it)
            const bool there = dd < 0.012f, anyway = meetT_ >= kMeetAnyway;
            if (there || anyway) {
                v->blooming = true;
                v->yaw = std::atan2(spot.x - v->p.x, spot.y - v->p.z);   // facing the flower
                LOGI("Lesson %7s: Pottle blooms (%s)", clockText(kClock0 + clock).c_str(), there ? "beside the sunbell you grew" : "anyway, it could not reach the sunbell");
                if (g.director.lessonBanner("lesson.banner.arrived", {name}, "evt_bloomed")) ++banners;
                finish(g, beat);
            }
            break;
        }
        case Beat::Feed: {
            if (!v) break;
            // Garden first: the slice set down anywhere in the garden; Pottle goes to it.
            if (sliceProp_ < 0)
                for (int k = 0; k < int(g.world.props.size()); ++k) {
                    const Prop& p = g.world.props[size_t(k)];
                    if (p.kind == Prop::Cucumber && !p.held && g.sim.inside(p.p.x, p.p.z) && !wasThere(p)) { sliceProp_ = k; break; }
                }
            if (sliceProp_ >= 0 && eatT_ < 0) {
                const Prop& p = g.world.props[size_t(sliceProp_)];
                steer(g, *v, {p.p.x, p.p.z}, 0.022f);
                if ((v->p.x - p.p.x) * (v->p.x - p.p.x) + (v->p.z - p.p.z) * (v->p.z - p.p.z) < 0.026f * 0.026f) {
                    v->state = Visitor::Eat; v->t = 0; v->cheer = 1;
                    v->yaw = std::atan2(p.p.x - v->p.x, p.p.z - v->p.z);
                    v->trust = std::min(1.f, v->trust + 0.2f);
                    v->fed = true;
                    ++g.visitors.fedEvents; g.visitors.lastEventSp = v->sp;
                    eatT_ = 0;
                    LOGI("Lesson %7s: Pottle eats the slice set down in the garden (trust %.2f)", clockText(kClock0 + clock).c_str(), v->trust);
                    if (g.director.lessonBanner("lesson.banner.ate", {name}, "evt_ate")) ++banners;
                    finish(g, beat);
                    break;
                }
            }
            // The bonus: held out on a still, open hand, low beside it.
            for (int h = 0; h < 2 && beat == Beat::Feed; ++h) {
                const int hp = g.heldProp[h];
                if (hp < 0 || hp >= int(g.world.props.size()) || g.world.props[size_t(hp)].kind != Prop::Cucumber) continue;
                const HandSense& hs = g.handSensed(h);
                const float above = hs.p.y - g.sim.sandAt(clampf(hs.p.x, 0, g.sim.width()), clampf(hs.p.z, 0, g.sim.depth()));
                const float dd = std::sqrt((hs.p.x - v->p.x) * (hs.p.x - v->p.x) + (hs.p.z - v->p.z) * (hs.p.z - v->p.z));
                if (!hs.valid || hs.still < 0.6f || above > 0.07f || dd > 0.25f) continue;
                steer(g, *v, {hs.p.x, hs.p.z}, 0.02f);
                if (dd < 0.032f) {
                    v->state = Visitor::Eat; v->t = 0; v->cheer = 1;
                    v->trust = std::min(1.f, v->trust + 0.5f);
                    ++g.visitors.fedEvents; g.visitors.lastEventSp = v->sp;
                    fedByHand = true;
                    removeProp(g, hp);   // eaten from the hand
                    LOGI("Lesson %7s: Pottle eats the slice from your hand (trust %.2f)", clockText(kClock0 + clock).c_str(), v->trust);
                    if (g.director.lessonBanner("lesson.banner.ate", {name}, "evt_ate")) ++banners;
                    finish(g, beat);
                }
            }
            break;
        }
        case Beat::Home: {
            if (!v) break;
            if (umbrellaProp_ < 0)
                for (int k = 0; k < int(g.world.props.size()); ++k) {
                    const Prop& p = g.world.props[size_t(k)];
                    if (p.kind != Prop::Umbrella || p.held || !g.sim.inside(p.p.x, p.p.z) || wasThere(p)) continue;
                    const float toBed = std::sqrt((p.p.x - spot.x) * (p.p.x - spot.x) + (p.p.z - spot.y) * (p.p.z - spot.y));
                    if (toBed < 0.16f) { umbrellaProp_ = k; settleT_ = 0; LOGI("Lesson %7s: the umbrella stands by the bed", clockText(kClock0 + clock).c_str()); break; }
                }
            if (umbrellaProp_ >= 0) {
                const Prop& p = g.world.props[size_t(umbrellaProp_)];
                if (p.held) { umbrellaProp_ = -1; settleT_ = -1; break; }   // picked up again
                settleT_ += dt;
                vec2 under = {p.p.x + (spot.x - p.p.x) * 0.25f, p.p.z + (spot.y - p.p.z) * 0.25f};
                steer(g, *v, under, 0.02f);
                const float dd = std::sqrt((v->p.x - under.x) * (v->p.x - under.x) + (v->p.z - under.y) * (v->p.z - under.y));
                if ((dd < 0.03f || settleT_ > 12.f) && v->state != Visitor::Eat) {
                    v->resident = true;
                    v->home = {v->p.x, v->p.z};
                    v->unmet = 0;
                    ++g.visitors.settled;
                    g.visitors.lastEventSp = v->sp;
                    lanternT_ = 0;
                    v->cheer = 1;
                    const int lit = litNow(g);
                    LOGI("Lesson %7s: Pottle settles under the umbrella; its lantern lights (%d lit)", clockText(kClock0 + clock).c_str(), lit);
                    if (g.director.lessonBanner(lit == 1 ? "lesson.banner.movedin" : "banner.settled", {name, std::to_string(lit)})) ++banners;
                    finish(g, beat);
                }
            }
            break;
        }
        case Beat::Turn: {
            const float turned = std::fabs(std::remainder(g.turn - turnStart_, 2.f * kPi));
            if (turned >= Game::kNotch * 0.9f && g.rimGrip < 0) {
                LOGI("Lesson %7s: the garden turned %.0f degrees", clockText(kClock0 + clock).c_str(), turned * 180.f / kPi);
                finish(g, beat);
            }
            break;
        }
        case Beat::Handoff:
            handoffT_ += dt;
            if (handoffT_ >= kHandoffFor) {
                g.director.lessonPlaque("", "");
                finish(g, beat);
            }
            break;
        default: break;
    }
}

// The bench: only the tools the lesson has put out so far, each popping up as it comes.
void Tutorial::showTools(Game& g, float dt) {
    g.lessonTools = uint8_t(toolsShown_);
    for (int k = 0; k < Game::kTools; ++k) {
        Tool& t = g.tools[k];
        if (!(toolsShown_ & (1 << k))) continue;   // a tool still in hand stays there; the basket takes it back later
        if (toolPop_[k] < 1.f) {
            toolPop_[k] = std::min(1.f, toolPop_[k] + dt / 0.55f);
            if (t.heldBy < 0) t.appear = easeOut(toolPop_[k]);
        }
    }
}

bool Tutorial::copying(Game& g) const {
    switch (beat) {
        case Beat::Dig: return g.tools[0].heldBy >= 0;
        case Beat::Water: return g.tools[1].heldBy >= 0;
        case Beat::Plant: return false;   // each small step shows its own ghost until it is done
        case Beat::Meet: return false;
        case Beat::Turn: return g.rimGrip >= 0;
        case Beat::Feed: case Beat::Home: {
            const Prop::Kind want = beat == Beat::Feed ? Prop::Cucumber : Prop::Umbrella;
            for (int h = 0; h < 2; ++h)
                if (g.heldProp[h] >= 0 && g.heldProp[h] < int(g.world.props.size()) && g.world.props[size_t(g.heldProp[h])].kind == want) return true;
            return beat == Beat::Feed ? sliceProp_ >= 0 : umbrellaProp_ >= 0;
        }
        default: return false;
    }
}

// The ghost hand: the beat's motion at the spot, looping; it fades while the player is doing it, and comes closer to
// the player when they have been stuck a while.
void Tutorial::stepGhost(Game& g, float dt) {
    const BeatDef& d = def(beat);
    Visitor* v = pottle(g);
    bool show = d.motion != Motion::None;
    if (beat == Beat::Meet && (!v || v->state == Visitor::Arriving || sproutWait_ < 1.5f)) show = false;
    copiedFor_ = copying(g) ? copiedFor_ + dt : 0.f;
    if (copiedFor_ > 0.4f) show = false;
    const float want = show ? (ghostCloser_ ? 0.62f : 0.48f) : 0.f;
    ghostAlpha += (want - ghostAlpha) * std::min(1.f, dt * (want > ghostAlpha ? 2.f : 5.f));
    if (ghostAlpha < 0.005f) { ghostT_ = 0; ghost.valid = false; ghostHolds = -1; return; }
    ghostT_ += dt * (ghostCloser_ ? 0.85f : 1.f);

    // Where it plays: the spot (or by Pottle, or the outline), drawn toward the player's edge when they are stuck.
    vec2 at = spot;
    if (beat == Beat::Meet && v) at = {v->p.x, v->p.z};
    if (beat == Beat::Feed || beat == Beat::Home) at = outline;
    const vec3 nearS = g.worldToSim(g.dock().p);
    vec2 toward = {nearS.x - at.x, nearS.z - at.y};
    const float tl = std::max(1e-4f, std::sqrt(toward.x * toward.x + toward.y * toward.y));
    toward = {toward.x / tl, toward.y / tl};   // unit, sim xz, toward the player
    if (ghostCloser_ && beat != Beat::Meet) at = {at.x + toward.x * std::min(0.06f, tl * 0.35f), at.y + toward.y * std::min(0.06f, tl * 0.35f)};
    const float ground = g.sim.sandAt(clampf(at.x, 0, g.sim.width()), clampf(at.y, 0, g.sim.depth()));
    // The hand's frame: fingers pointing away from the player, across the plot.
    const float yaw = std::atan2(toward.x, toward.y);   // rotates -Z (fingers) to point away from the player
    const vec2 across = {toward.y, -toward.x};            // to the player's right
    auto simP = [&](float a, float t, float y) { return vec3(at.x + across.x * a - toward.x * t, ground + y, at.y + across.y * a - toward.y * t); };
    const quat base = g.boxPose.q * quat::axisAngle({0, 1, 0}, yaw);
    auto palmQ = [&](float pitch, float roll) { return base * quat::axisAngle({1, 0, 0}, -pitch) * quat::axisAngle({0, 0, 1}, roll); };
    // Put joint `joint` of a hand turned `q` with these curls at world point `p`.
    auto handAt = [&](int joint, vec3 p, quat q, const float* curl, float spread) {
        HandSkeleton s = makeHand({vec3(0, 0, 0), q}, true, curl, spread);
        const vec3 off = s.p[joint];
        s = makeHand({p - off, q}, true, curl, spread);
        return s;
    };
    auto mix5 = [](const float* a, const float* b, float t, float* out) { for (int k = 0; k < 5; ++k) out[k] = lerpf(a[k], b[k], t); };

    // A recording, when there is one, is played as it was made, moved to this spot.
    if (clips_[int(beat)].ok()) {
        const HandClip& c = clips_[int(beat)];
        const size_t n = c.samples.size();
        const size_t k = size_t(ghostT_ * c.hz) % n;
        vec3 c0 = c.samples[0].skel[1].p[HJ_Palm];
        for (const HandClip::Sample& s : c.samples) if (s.valid[1]) { c0 = s.skel[1].p[HJ_Palm]; break; }
        const vec3 move = {at.x - c0.x, ground - std::min(c0.y, ground), at.y - c0.z};
        const int h = c.samples[k].valid[1] ? 1 : 0;
        ghost = c.samples[k].skel[h];
        for (int j = 0; j < kHandJoints; ++j) ghost.p[j] = g.simToWorld(ghost.p[j] + move);
        ghost.valid = c.samples[k].valid[h];
        ghostHolds = d.ghostHolds;
        ghostHoldPose = holdFromHand(ghost, h == 1);
        return;
    }

    ghostHolds = d.ghostHolds;
    float curl[5];
    float loopL = d.motion == Motion::Scoop ? 4.4f : d.motion == Motion::Spray ? 3.0f : d.motion == Motion::SetDown ? 3.6f : 4.0f;
    switch (d.motion) {
        case Motion::Scoop: {
            // The scoop alone: in over the ring, dug through it, lifted aside and tipped out. 4.4 s a loop.
            const float L = 4.4f, u = std::fmod(ghostT_, L);
            float a, y, pitch = 0.05f, roll = 0;
            if (u < 0.8f) { const float e = ease(u / 0.8f); a = -0.030f; y = lerpf(0.09f, 0.015f, e); }
            else if (u < 2.2f) { const float e = ease((u - 0.8f) / 1.4f); a = lerpf(-0.030f, 0.026f, e); y = -0.008f; pitch = -0.45f * std::min(1.f, (u - 0.8f) / 0.3f); }
            else if (u < 3.1f) { const float e = ease((u - 2.2f) / 0.9f); a = lerpf(0.026f, 0.095f, e); y = lerpf(-0.008f, 0.07f, e); pitch = lerpf(-0.45f, 0.05f, e); }
            else { const float e = ease((u - 3.1f) / 0.8f); a = 0.095f; y = 0.07f; roll = 2.0f * e; }
            const quat q = base * quat::axisAngle({1, 0, 0}, pitch) * quat::axisAngle({0, 0, 1}, roll);
            const vec3 c = {0, ToolGeo::kBowlYc - ToolGeo::kBowlR * 0.5f, 0.5f * (ToolGeo::kBowlBack + ToolGeo::kBowlFront)};
            const vec3 T = g.simToWorld(simP(a, 0, y));
            ghostHoldPose = {T - q.rotate(c), q};
            // The fist round the handle (the scoop's handle runs along its Z, the lip toward -Z, out past the thumb).
            const Pose hold = ghostHoldPose * Pose{vec3(0, 0, 0.010f), quat()};
            HandSkeleton s0 = makeHand({vec3(0, 0, 0), quat()}, true, kFist, 0.05f);
            ghost = makeHand(hold * holdFromHand(s0, true).inverse(), true, kFist, 0.05f);
            break;
        }
        case Motion::Spray: {
            // The bottle over the ring, aimed into it, the finger squeezing now and then. 3 s a loop.
            const float L = 3.0f, u = std::fmod(ghostT_, L);
            const vec3 T = g.simToWorld(simP(0, 0, 0));
            const vec3 P = g.simToWorld(simP(0.11f, 0.05f, 0.15f - 0.02f * ease(std::min(1.f, u / 0.6f))));
            const quat q = lookRotation(T - P);
            ghostHoldPose = {P - q.rotate(ToolGeo::kNozzle), q};
            const float squeeze = (u > 0.9f && u < 1.3f) || (u > 1.7f && u < 2.1f) ? 1.f : 0.f;
            mix5(kFist, kTrigger, 1.f - squeeze, curl);
            // The fist round the neck, under the trigger, the thumb toward the head (-Z of the fist along the bottle's +Y).
            const Pose hold = ghostHoldPose * Pose{vec3(0, -0.065f, 0.004f), quat::axisAngle({1, 0, 0}, kPi * 0.5f)};
            HandSkeleton s0 = makeHand({vec3(0, 0, 0), quat()}, true, curl, 0.05f);
            ghost = makeHand(hold * holdFromHand(s0, true).inverse(), true, curl, 0.05f);
            break;
        }
        case Motion::Plant: {
            // Three small steps, each its own loop (2026-11-18). 0: a hand goes to the pouch and takes it. 1: the other
            // hand pinches a seed from the pouch's mouth and lifts it out. 2: the seed is carried over the ring and let go.
            ghostHolds = -1;
            const Pose pouch = g.tools[4].pose;
            const vec3 up = g.boxPose.q.rotate({0, 1, 0});
            if (plantStep_ == 0) {
                loopL = 2.6f;
                const float u = std::fmod(ghostT_, loopL);
                const float down = ease(u / 0.9f), shut = smoothstep(0.9f, 1.2f, u), lift = ease((u - 1.3f) / 0.8f);
                mix5(kOpen, kPinch, shut, curl);
                const vec3 top = pouch.transform({0, 0.030f, 0});
                ghost = handAt(HJ_ThumbTip, top + up * (0.08f * (1.f - down) + 0.04f * lift), palmQ(0.5f, 0), curl, 0.1f);
            } else if (plantStep_ == 1) {
                loopL = 2.4f;
                const float u = std::fmod(ghostT_, loopL);
                const float down = ease(u / 0.8f), shut = smoothstep(0.8f, 1.05f, u), lift = ease((u - 1.1f) / 0.8f);
                mix5(kOpen, kPinch, shut, curl);
                const vec3 mouth = pouch.transform({0, 0.05f * g.tools[4].size, 0});
                const vec3 tip = mouth + up * (0.06f * (1.f - down) + 0.05f * lift);
                ghost = handAt(HJ_ThumbTip, tip, palmQ(0.5f, 0), curl, 0.1f);
                if (shut > 0.6f) { ghostHolds = -2; ghostHoldPose = {tip - up * 0.003f, quat()}; }   // the seed, in the pinch
            } else {
                loopL = 2.6f;
                const float u = std::fmod(ghostT_, loopL);
                const float open = smoothstep(1.1f, 1.35f, u), lift = ease((u - 1.5f) / 0.9f);
                mix5(kPinch, kOpen, open, curl);
                ghost = handAt(HJ_ThumbTip, g.simToWorld(simP(0, 0, 0.035f + 0.05f * lift)), palmQ(0.5f, 0), curl, 0.1f);
                if (open < 0.5f) { ghostHolds = -2; ghostHoldPose = {g.simToWorld(simP(0, 0, 0.032f)), quat()}; }
            }
            break;
        }
        case Motion::Turn: {
            // A hand takes the garden's rim on the player's side and draws it round, then lets go. 3.0 s a loop.
            loopL = 3.0f;
            ghostHolds = -1;
            const float u = std::fmod(ghostT_, loopL);
            const float W = g.sim.width(), D = g.sim.depth();
            const vec3 nearS2 = g.worldToSim(g.dock().p);
            const vec2 edge = {clampf(nearS2.x, W * 0.2f, W * 0.8f), clampf(nearS2.z, 0.f, D)};   // the rim nearest the player
            const float shut = smoothstep(0.35f, 0.6f, u) * (1.f - smoothstep(2.0f, 2.3f, u));
            const float slide = ease((u - 0.6f) / 1.3f);
            mix5(kOpen, kFist, shut, curl);
            const vec2 p2 = {edge.x + across.x * lerpf(-0.07f, 0.07f, slide) + toward.x * 0.012f, edge.y + across.y * lerpf(-0.07f, 0.07f, slide) + toward.y * 0.012f};
            const float rimY = g.sim.sandAt(clampf(p2.x, 0, W), clampf(p2.y, 0, D)) + 0.012f;
            ghost = handAt(HJ_Palm, g.simToWorld({p2.x, rimY + 0.02f * (1.f - shut), p2.y}), palmQ(0.6f, 0), curl, 0.1f);
            break;
        }
        case Motion::StillHand: {
            // An open hand, palm up, held low and still beside it. 4 s a loop.
            ghostHolds = -1;
            const float u = std::fmod(ghostT_, 4.0f);
            const float down = ease(u / 1.2f);
            ghost = handAt(HJ_Palm, g.simToWorld(simP(0, -0.065f, lerpf(0.08f, 0.022f, down))), palmQ(0.1f, kPi), kCup, 0.1f);
            break;
        }
        case Motion::SetDown: {
            // Carried down to the outline, let go, the hand lifts away. 3.6 s a loop.
            const float L = 3.6f, u = std::fmod(ghostT_, L);
            const float down = ease(u / 1.4f), open = smoothstep(1.6f, 1.9f, u), up = ease((u - 2.0f) / 1.0f);
            const bool umbrella = beat == Beat::Home;
            const float hold = umbrella ? 0.075f : 0.012f;   // how high over the ground the pinch holds it once it is down
            mix5(kPinch, kOpen, open, curl);
            const vec3 pinch = g.simToWorld(simP(0, 0, lerpf(0.10f, hold, down) + 0.06f * (u > 2.0f ? up : 0.f)));
            ghost = handAt(HJ_ThumbTip, pinch, palmQ(0.5f, 0), curl, 0.1f);
            const vec3 objAt = u < 1.6f ? pinch - g.boxPose.q.rotate({0, hold, 0}) : g.simToWorld(simP(0, 0, 0));
            ghostHoldPose = {objAt, g.boxPose.q * quat::axisAngle({0, 1, 0}, yaw)};
            break;
        }
        default: ghost.valid = false; break;
    }
    // Each loop it fades in at its start and out at its end, so the jump back is not seen.
    const float u = std::fmod(ghostT_, loopL);
    ghostFade_ = smoothstep(0.f, 0.35f, u) * (1.f - smoothstep(loopL - 0.35f, loopL, u));
}

// The glows: the ring on the soil, the tool to pick up, the outline to fill, the ring round a still hand, the reward.
void Tutorial::addGlows(Game& g) {
    auto glow = [&](vec3 p, float r, vec3 c, float core = 0.f) { glows.push_back({p, r, c, core}); };
    const float pulse = 0.75f + 0.25f * std::sin(g.time * 3.2f);
    auto ring = [&](vec2 c, float r, int n, vec3 col, float lit, float y) {
        for (int k = 0; k < n; ++k) {
            const float a = 6.2832f * float(k) / float(n);
            const float x = c.x + std::cos(a) * r, z = c.y + std::sin(a) * r;
            const float on = float(k) < lit * float(n) ? 1.f : 0.25f;
            glow({x, g.sim.sandAt(clampf(x, 0, g.sim.width()), clampf(z, 0, g.sim.depth())) + y, z}, 0.010f, col * (on * pulse), 0.25f);
        }
    };
    if (active()) {
        const BeatDef& d = def(beat);
        // The ring on the soil: gold to dig, blue (a droplet mark) to water, green to plant.
        // (2026-11-18, step 3) The ring fills as the work goes: lit lights for the depth dug, then for the damp made.
        if (beat == Beat::Dig) ring(spot, ringR, 18, vec3(1.0f, 0.74f, 0.32f) * 0.40f, clampf(0.12f + hollowMm / 8.f, 0.f, 1.f), 0.003f);
        if (beat == Beat::Water) {
            ring(spot, ringR, 18, vec3(0.35f, 0.65f, 1.0f) * 0.40f, clampf(0.12f + dampCm2 / 20.f, 0.f, 1.f), 0.003f);
            glow({spot.x, g.sim.sandAt(spot.x, spot.y) + 0.014f + 0.003f * std::sin(g.time * 2.f), spot.y}, 0.012f, vec3(0.35f, 0.65f, 1.0f) * (0.45f * pulse), 0.4f);
        }
        if (beat == Beat::Plant) {
            const float lit = plantStep_ == 2 ? 0.55f : 0.32f;   // brightest once there is a seed to let go of
            ring(spot, ringR, 18, vec3(0.30f, 1.0f, 0.50f) * lit, 1.f, 0.003f);
            const vec3 pouch = g.worldToSim(g.tools[4].pose.p);
            if (plantStep_ <= 1) {
                // The pouch, bright, and a trail of lights from it to the ring: the seed comes from there.
                glow(pouch + vec3(0, 0.015f, 0), 0.055f, vec3(1.0f, 0.80f, 0.40f) * (0.55f * pulse), 0.15f);
                const vec3 ringC = {spot.x, g.sim.sandAt(spot.x, spot.y) + 0.02f, spot.y};
                for (int k = 1; k <= 6; ++k) {
                    const float t = float(k) / 7.f;
                    const float wave = 0.5f + 0.5f * std::sin(g.time * 4.f - float(k) * 0.9f);   // runs toward the ring
                    glow(lerp(pouch + vec3(0, 0.03f, 0), ringC, t) + vec3(0, 0.03f * std::sin(kPi * t), 0), 0.007f, vec3(1.0f, 0.85f, 0.45f) * (0.45f * wave), 0.3f);
                }
                // Its mouth, where the seed sits to be pinched.
                glow(g.worldToSim(g.tools[4].pose.transform({0, 0.05f * g.tools[4].size, 0})), 0.016f, vec3(1.0f, 0.90f, 0.55f) * (0.65f * pulse), 0.5f);
            }
        }
        if (beat == Beat::Turn) {
            // Lights along the rim on the player's side, running sideways, and the two arrows on the bench.
            const float W = g.sim.width(), D = g.sim.depth();
            const vec3 nearS2 = g.worldToSim(g.dock().p);
            const vec2 edge = {clampf(nearS2.x, 0.f, W), clampf(nearS2.z, 0.f, D)};
            const bool alongX = edge.y <= 0.001f || edge.y >= D - 0.001f;
            for (int k = 0; k < 9; ++k) {
                const float a = (float(k) - 4.f) * 0.035f;
                const float x = alongX ? clampf(edge.x + a, 0.f, W) : edge.x, z = alongX ? edge.y : clampf(edge.y + a, 0.f, D);
                const float wave = 0.5f + 0.5f * std::sin(g.time * 3.5f - float(k) * 0.8f);
                glow({x, g.sim.sandAt(x, z) + 0.012f, z}, 0.008f, vec3(1.0f, 0.80f, 0.45f) * (0.45f * wave), 0.3f);
            }
            for (const MenuButton& b : g.menu)
                if (b.shown && (b.action == MenuButton::TurnLeft || b.action == MenuButton::TurnRight))
                    glow(g.worldToSim(g.menuWorld(b).p), 0.020f, vec3(1.0f, 0.80f, 0.40f) * (0.40f * pulse), 0.2f);
            // Something worth bringing near: a soft light on the far side (2026-11-18). It goes round with the garden.
            const vec2 farS = {W - edge.x, D - edge.y};
            glow({farS.x, g.sim.sandAt(clampf(farS.x, 0.f, W), clampf(farS.y, 0.f, D)) + 0.025f + 0.004f * std::sin(g.time * 2.f), farS.y}, 0.022f,
                 vec3(1.0f, 0.86f, 0.55f) * (0.50f * pulse), 0.4f);
        }
        // The hand-off: the basket, where everything now waits, glows (nothing opens by itself).
        if (beat == Beat::Handoff) glow(g.worldToSim(g.basketWorld().transform({0.f, 0.07f, 0.f})), 0.060f, vec3(1.0f, 0.80f, 0.42f) * (0.50f * pulse), 0.2f);
        // The tool to pick up, in the basket.
        if (d.tool >= 0 && g.tools[d.tool].heldBy < 0 && g.tools[d.tool].appear > 0.5f)
            glow(g.worldToSim(g.tools[d.tool].pose.p) + vec3(0, 0.012f, 0), 0.040f, vec3(1.0f, 0.78f, 0.40f) * (0.30f * pulse), 0.1f);
        // The prop to take from the tray.
        if (d.trayProp >= 0)
            for (const Game::TrayProp& tp : g.propTray)
                if (tp.kind == d.trayProp) glow(g.worldToSim(tp.p), 0.036f, vec3(1.0f, 0.78f, 0.40f) * (0.30f * pulse), 0.1f);
        // The outline on the ground where it is wanted.
        if (beat == Beat::Feed && sliceProp_ < 0) ring(outline, 0.022f, 12, vec3(0.70f, 1.0f, 0.55f) * 0.38f, 1.f, 0.003f);
        if (beat == Beat::Home && umbrellaProp_ < 0) ring(outline, 0.034f, 14, vec3(0.75f, 0.85f, 1.0f) * 0.36f, 1.f, 0.003f);
        // The ring round a still hand, filling.
        if (beat == Beat::Meet && meetHand_ >= 0) {
            const HandSense& hs = g.handSensed(meetHand_);
            for (int k = 0; k < 16; ++k) {
                const float a = 6.2832f * float(k) / 16.f;
                const bool on = float(k) < meetFill * 16.f;
                glow({hs.p.x + std::cos(a) * 0.045f, hs.p.y - 0.01f, hs.p.z + std::sin(a) * 0.045f}, 0.008f,
                     on ? vec3(1.0f, 0.86f, 0.50f) * 0.55f : vec3(0.6f, 0.7f, 0.9f) * 0.12f, 0.3f);
            }
        }
    }
    // The reward: a soft warm bloom where the beat was done.
    if (rewardT_ >= 0) {
        const float k = saturate(rewardT_ / 1.2f);
        glow(rewardAt_ + vec3(0, 0.01f + 0.02f * k, 0), 0.02f + 0.05f * k, vec3(1.0f, 0.84f, 0.50f) * (0.6f * (1.f - k) * (1.f - k)));
        if (rewardT_ > 1.2f) rewardT_ = -1;
    }
    // The first lantern: a warm light rises over Pottle's home and holds there a while.
    if (lanternT_ >= 0) {
        vec3 at = rewardAt_;
        if (Visitor* v = pottle(g)) at = {v->home.x, g.sim.sandAt(v->home.x, v->home.y), v->home.y};
        const float k = saturate(lanternT_ / 2.0f), fade = 1.f - smoothstep(4.5f, 6.f, lanternT_);
        glow(at + vec3(0, 0.03f + 0.05f * k, 0), 0.030f, vec3(1.0f, 0.62f, 0.22f) * (0.55f * k * fade), 0.3f);
        glow(at + vec3(0, 0.03f + 0.05f * k, 0), 0.010f, vec3(1.0f, 0.80f, 0.40f) * (0.8f * k * fade), 0.6f);
    }
}
