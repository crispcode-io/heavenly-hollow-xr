// "levels": the gardener's path from a new garden (docs/LEVELS.md sections 3 and 4), levels 1 to 4, played by a scripted
// controller at the game's own timers. It checks that
//   - a new garden starts overgrown: mess only, the scoop alone in the basket, level 1, nobody here;
//   - carrying the big stone off the plot pays and frees the Earthworm, whose wisp waits at the edge (Notice);
//   - two more pieces of mess make level 2 and open the bottle;
//   - a damp patch held brings the Earthworm over the rim (Visit), which makes level 3 and opens grass seed;
//   - it blooms, eats the damp soil, settles (Stay): level 4 opens the umbrella, the slice and turning;
//   - Pottle waits at the edge from level 3 and crosses only from level 4; never more than three wait at once;
//   - nobody crosses before its visit level, and only one guest is here at a time.
// The time of each step is logged against section 4.3's table. Stills with --out.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {
constexpr int kHz = 72;
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    ok ? ++gOk : ++gFailed;
    LOGI("levels test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
}
std::string num(float v, const char* fmt = "%.1f") { char b[48]; std::snprintf(b, sizeof(b), fmt, v); return b; }

vec3 gHand{0, 0, 0};
bool gHandOk = false;
void moveHand(const Game& g, FrameInput& in, vec3 to, float speed, float grab) {
    if (!gHandOk) { gHand = g.dock().transform({0.25f, 0.16f, 0.25f}); gHandOk = true; }
    const vec3 d = to - gHand;
    const float l = length(d), step = speed / kHz;
    gHand = l <= step ? to : gHand + d * (step / l);
    HandInput& h = in.hands[1];
    h = HandInput{};
    h.valid = true;
    h.grip = {gHand, g.boxPose.q};
    h.grab = grab;
}

// Carrying one piece of mess off the near edge: 0 to it, 1 take it, 2 up, 3 out past the rim, 4 let go.
int gCarry = 0, gCleared = 0, gTarget = -1;
float gCarryT = 0;
int nearestMess(const Game& g, bool big) {
    int best = -1;
    float bz = -1e9f;
    for (size_t i = 0; i < g.world.props.size(); ++i) {
        const Prop& p = g.world.props[i];
        if (!isMess(p.variant) || p.held) continue;
        if (big != (p.variant == kBigStoneVariant)) continue;
        if (p.p.z > bz) { bz = p.p.z; best = int(i); }   // nearest the player's edge (+Z)
    }
    return best;
}
bool carryOff(Game& g, FrameInput& in, bool big) {
    gCarryT += 1.f / kHz;
    const float D = g.sim.depth();
    if (gCarry == 0) {
        gTarget = nearestMess(g, big);
        if (gTarget < 0) { moveHand(g, in, gHand, 0.2f, 0); return false; }
        const Prop& p = g.world.props[size_t(gTarget)];
        const vec3 at = g.simToWorld(p.p + vec3(0, 0.008f, 0));
        moveHand(g, in, at, 0.30f, 0);
        if (length(gHand - at) < 0.002f) { gCarry = 1; gCarryT = 0; }
    } else if (gCarry == 1) {
        moveHand(g, in, gHand, 0.2f, 1);
        if (gCarryT > 0.3f) { gCarry = 2; gCarryT = 0; }
    } else if (gCarry == 2) {
        const vec3 s = g.worldToSim(gHand);
        const vec3 to = g.simToWorld({s.x, g.sim.sandAt(clampf(s.x, 0.f, g.sim.width()), clampf(s.z, 0.f, D)) + 0.07f, s.z});
        moveHand(g, in, to, 0.25f, 1);
        if (length(gHand - to) < 0.002f) { gCarry = 3; gCarryT = 0; }
    } else if (gCarry == 3) {
        const vec3 s = g.worldToSim(gHand);
        const vec3 to = g.simToWorld({s.x, s.y, D + 0.11f});
        moveHand(g, in, to, 0.25f, 1);
        if (length(gHand - to) < 0.002f) { gCarry = 4; gCarryT = 0; }
    } else {
        moveHand(g, in, gHand + vec3(0, 0.002f, 0), 0.1f, 0);
        if (gCarryT > 0.5f) { gCarry = 0; gCarryT = 0; ++gCleared; return true; }
    }
    return false;
}

// The script's steps and their times.
enum Step { Look, BigStone, TwoMore, Water, Settle, PottleIn, AntIn, SickBed, Grow, Pond, Croak, Done };
Step gStep = Look;
float gStepAt = 0;
int gPieces = 0;
float gL5At = -1, gL6At = -1, gAntInAt = -1, gL7At = -1, gLadyAt = -1;
// The garden as it was at level 7, before it can grow (decorating XP may carry it to level 8 before the Grow step starts).
int gPlotAtL7 = -1, gResidentsAtL7 = -1;
size_t gPropsAtL7 = 0;
bool gLadyOnSick = false;
float gGrowAt = -1, gPondDepth = 0, gCroakAt = -1;
bool gGhostSeen = false, gBottleGhost = false;
bool gCroakOnPond = false;
std::string gCroakWords;
bool gGrowOk = false;
float gNoticeAt = -1, gL2At = -1, gVisitAt = -1, gL3At = -1, gFedAt = -1, gSettleAt = -1, gL4At = -1, gPottleWatchAt = -1, gPottleInAt = -1;
int gMaxWatch = 0, gMaxGuests = 0;
bool gEarlyCross = false;
std::string gEarlyWho;
float gCardMax = 0;
float gWetIn = 0;
vec2 gPatch{0, 0};
int gXp0 = -1;

const Visitor* find(const Game& g, const char* key) {
    const Species s = speciesByKey(key);
    for (const Visitor& v : g.visitors.list) if (v.sp == s && v.state != Visitor::Leaving) return &v;
    return nullptr;
}
std::string clockText(float s) { char b[16]; std::snprintf(b, sizeof(b), "%d:%02d", int(s) / 60, int(s) % 60); return b; }
}  // namespace

extern const int kLevelsTestFrames = 1150 * kHz;

// The camera stands where a player stands (at the near edge, eyes about 55 cm over the table) and looks at what is
// happening: the stone in hand, a wisp at the rim, the level-up card.
vec3 gFocus{0, 0, 0};
float gFocusFor = 0, gFocusDist = 0.42f, gFocusPitch = -0.70f;
void levelsTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    (void)f;
    tgt = g.simToWorld({g.sim.width() * 0.5f, g.sim.sandAt(g.sim.width() * 0.5f, g.sim.depth() * 0.6f), g.sim.depth() * 0.62f});
    yaw = 0; pitch = -0.80f; dist = 0.62f;
    if (g.levelCardShow > 0.2f) { tgt = g.levelCardPose.p; pitch = -0.30f; dist = 0.42f; }
    if (gFocusFor > 0) { tgt = gFocus; pitch = gFocusPitch; dist = gFocusDist; }
}

void levelsTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    in.hands[0] = HandInput{};
    const float t = float(f) / kHz;
    Visitors& V = g.visitors;
    if (f == 0) {
        g.weatherForce = 0;
        g.timeOfDay = 11.f;
        g.daySpeed = 0;
        g.creatures.nextArrivalIn = 1e9f;
        gXp0 = g.progress.xp;
        int mess = 0, big = 0, other = 0;
        for (const Prop& p : g.world.props) { mess += isMess(p.variant) ? 1 : 0; big += p.variant == kBigStoneVariant ? 1 : 0; other += isMess(p.variant) ? 0 : 1; }
        check(g.overgrown && mess >= 10 && big == 1 && other == 0, "a new garden starts overgrown: mess only, one big stone",
              std::to_string(mess) + " pieces of mess, " + std::to_string(other) + " other props");
        int tools = 0;
        for (int k = 0; k < Game::kTools; ++k) tools += g.progress.tool(k) ? 1 : 0;
        check(g.progress.level == 1 && g.progress.xp == 0 && tools == 1 && g.progress.tool(0), "level 1, the scoop alone",
              "level " + std::to_string(g.progress.level) + ", " + std::to_string(tools) + " tools");
        check(V.list.empty(), "nobody is here yet", std::to_string(V.list.size()) + " visitors");
        shot = "0_overgrown";
    }
    gFocusFor -= 1.f / kHz;
    auto focusOn = [&](vec3 w, float secs) { gFocus = w; gFocusFor = secs; gFocusDist = 0.42f; gFocusPitch = -0.70f; };
    // Showcase stills (polish): the basket close, the scene from the player's side.
    if (f == int(3.0f * kHz)) { gFocus = g.basketWorld().p; gFocusFor = 1.0f; gFocusDist = 0.26f; gFocusPitch = -0.55f; }
    if (f == int(3.6f * kHz)) shot = "s_basket";
    if (f == int(5.0f * kHz)) { gFocus = g.simToWorld({g.sim.width() * 0.5f, g.sim.sandAt(g.sim.width() * 0.5f, g.sim.depth() - 0.02f), g.sim.depth() - 0.02f}); gFocusFor = 1.0f; gFocusDist = 0.30f; gFocusPitch = -0.35f; }
    if (f == int(5.6f * kHz)) shot = "s_edge";
    static bool sLift = false, sCleared = false, sNotice = false, sCard = false, sTrace = false, sPop = false;
    if (f == 72) shot = "0a_start_eye";
    if (!sLift && gStep == BigStone && gCarry == 3) { sLift = true; focusOn(gHand, 1.2f); shot = "0b_lift"; }
    if (!sPop && g.progress.messCleared == 1 && !g.progress.pops.empty()) { sPop = true; focusOn(g.progress.pops.back().at, 0.8f); }
    if (!sCleared && sPop && gFocusFor < 0.45f) { sCleared = true; shot = "0c_cleared_pop"; }
    {
        const Visitor* w0 = find(g, "worm");
        if (!sNotice && w0 && w0->state == Visitor::Watch && gNoticeAt >= 0 && t - gNoticeAt > 1.5f) { sNotice = true; focusOn(g.simToWorld(w0->p), 1.0f); }
        if (sNotice && !sTrace && gFocusFor > 0 && gFocusFor < 0.5f) { sTrace = true; shot = "0d_notice"; }
    }
    if (!sCard && g.levelCardShow > 0.95f) { sCard = true; shot = "1a_card"; }
    static bool sBasket = false;
    if (!sBasket && g.toolNew[1] > 1.6f) {
        static float seenAt = -1;
        if (seenAt < 0) { seenAt = t; focusOn(g.basketWorld().p, 1.5f); }
        if (t - seenAt > 0.8f) { sBasket = true; shot = "1b_bottle_in_basket"; }
    }
    // The monitors, every frame.
    int watching = 0, guests = 0;
    for (const Visitor& v : V.list) {
        if (v.state == Visitor::Watch) { ++watching; continue; }
        if (v.state == Visitor::Leaving) continue;
        if (!v.resident) ++guests;
        if (!g.progress.visit(v.sp) && !gEarlyCross) { gEarlyCross = true; gEarlyWho = speciesDef(v.sp).key; }
    }
    gMaxWatch = std::max(gMaxWatch, watching);
    gMaxGuests = std::max(gMaxGuests, guests);
    gCardMax = std::max(gCardMax, g.levelCardShow);
    const Visitor* worm = find(g, "worm");
    const Visitor* pottle = find(g, "snail");
    if (gNoticeAt < 0 && worm && worm->state == Visitor::Watch) { gNoticeAt = t; LOGI("levels test: %s the Earthworm notices", clockText(t).c_str()); }
    if (gVisitAt < 0 && worm && worm->state != Visitor::Watch) { gVisitAt = t; LOGI("levels test: %s the Earthworm crosses the rim", clockText(t).c_str()); }
    if (gFedAt < 0 && worm && worm->fed) { gFedAt = t; LOGI("levels test: %s the Earthworm eats", clockText(t).c_str()); }
    if (gSettleAt < 0 && worm && worm->resident) { gSettleAt = t; LOGI("levels test: %s the Earthworm settles", clockText(t).c_str()); focusOn(g.simToWorld(worm->p), 2.0f); }
    static bool sCere = false;
    if (!sCere && gSettleAt >= 0 && t - gSettleAt > 0.9f) { sCere = true; shot = "4_worm_settled"; }
    if (gPottleWatchAt < 0 && pottle && pottle->state == Visitor::Watch) { gPottleWatchAt = t; LOGI("levels test: %s Pottle waits at the edge", clockText(t).c_str()); }
    if (gPottleInAt < 0 && pottle && pottle->state != Visitor::Watch) { gPottleInAt = t; LOGI("levels test: %s Pottle crosses the rim", clockText(t).c_str()); shot = "5_pottle_in"; }
    const int L = g.progress.level;
    if (L >= 2 && gL2At < 0) { gL2At = t; LOGI("levels test: %s level 2", clockText(t).c_str()); shot = "1_level2"; }
    if (L >= 3 && gL3At < 0) { gL3At = t; LOGI("levels test: %s level 3", clockText(t).c_str()); }
    if (L >= 4 && gL4At < 0) { gL4At = t; LOGI("levels test: %s level 4", clockText(t).c_str()); }

    // The player keeps the patch damp once it has the bottle (a pour every 15 s, as a player would).
    if (gStep >= Water) {
        gWetIn -= 1.f / kHz;
        if (gWetIn <= 0) {
            gWetIn = 15.f;
            for (int k = 0; k < 9; ++k) g.sim.addWater(gPatch.x + 0.015f * float(k % 3 - 1), gPatch.y + 0.015f * float(k / 3 - 1), 1.2e-6f, 0, 0, 0.3f);
        }
    }
    // (2026-11-23) Picking the stone up mid-line does not cut Kuro off (his opening used to fold at the first thing
    // picked up, all three of its lines counted as said).
    {
        static int heldAt = -1;
        static std::string line;
        const bool held = g.heldProp[0] >= 0 || g.heldProp[1] >= 0;
        if (held && heldAt < 0 && g.kuro.active() && g.kuro.key.rfind("kuro.open.", 0) == 0) { heldAt = f; line = g.kuro.key; }
        if (heldAt >= 0 && f == heldAt + kHz / 2)
            check(g.kuro.active() && g.kuro.key == line, "picking the stone up mid-line does not cut Kuro off",
                  line + " -> " + (g.kuro.active() ? g.kuro.key : std::string("nothing")));
    }
    switch (gStep) {
        case Look:
            moveHand(g, in, g.dock().transform({0.10f, 0.20f, 0.20f}), 0.2f, 0);
            // (The player waits a moment first: after 12 s untouched, the ghost hand shows the move.)
            if (f == int(14.6f * kHz)) { gGhostSeen = g.lesson.ghostDraw() > 0.05f; shot = "0e_ghost_hand"; }
            if (t > 16.f) { gStep = BigStone; gStepAt = t; }
            break;
        case BigStone:
            if (carryOff(g, in, true)) {
                check(g.progress.messCleared == 1 && g.progress.xp - gXp0 >= 8, "the big stone carried off pays", std::to_string(g.progress.xp - gXp0) + " XP");
                gStep = TwoMore; gStepAt = t;
            }
            break;
        case TwoMore:
            if (f == int((gStepAt + 2.f) * kHz))
                check(worm && worm->state == Visitor::Watch, "the Earthworm, freed, waits at the edge (Notice)", worm ? "here" : "not here");
            if (carryOff(g, in, false) && ++gPieces >= 2) {
                gStep = Water; gStepAt = t; gWetIn = 22.f;   // (a moment first: the ghost shows the bottle's first pour)
                gPatch = worm && (worm->target.x > 0 || worm->target.y > 0) ? worm->target : vec2{g.sim.width() * 0.5f, g.sim.depth() * 0.62f};   // the ring it showed
            }
            break;
        case Water:
            moveHand(g, in, g.dock().transform({0.10f, 0.20f, 0.20f}), 0.2f, 0);
            if (f == int((gStepAt + 0.5f) * kHz))
                check(g.progress.level >= 2 && g.progress.tool(1), "two more pieces cleared: level 2, the bottle", "level " + std::to_string(g.progress.level));
            if (!gBottleGhost && g.lesson.ghostDraw() > 0.05f && g.lesson.ghostHolds == Tool::Bottle) { gBottleGhost = true; shot = "1c_bottle_ghost"; }
            if (gL3At >= 0) { gStep = Settle; gStepAt = t; shot = "2_level3"; }
            break;
        case Settle: {
            // The Earthworm, bloomed, is hungry: its ring shows beside it; two seconds later the player pours a scoop of
            // soil there (as the scoop does: soil set down, and the game told where).
            static float hungryAt = -1;
            static bool sHungry = false;
            if (worm && !g.feedLabel(*worm).empty()) {
                if (hungryAt < 0) { hungryAt = t; focusOn(g.simToWorld(worm->p), 2.5f); }
                if (!sHungry && t - hungryAt > 1.0f) { sHungry = true; shot = "3_hungry"; }
                if (t - hungryAt > 2.5f) {
                    const vec2 fs = Game::feedSpot(*worm);
                    g.sim.deposit(fs.x, fs.y, 2e-6f, 0.5f, 1.f);
                    g.soilPourAt = fs;
                    g.soilPourT = g.time;
                }
            }
        }
            if (gL4At >= 0) {
                check(g.progress.prop(Prop::Umbrella) && g.progress.prop(Prop::Cucumber) && g.progress.feature(Feature::Turn),
                      "level 4: the umbrella, the slice and turning");
                gStep = PottleIn; gStepAt = t;
            }
            break;
        case PottleIn: {
            // Pottle's welcome (section 4.3, 4:00 to 7:30): it blooms on the damp patch; hungry, it gets a slice in its
            // ring; fed, its home sign asks for shade, and the umbrella goes in the home ring; it settles: level 5.
            static bool sSlice = false, sUmb = false, sHome = false;
            static float homeAt = -1;
            if (pottle && !sSlice && !g.feedLabel(*pottle).empty()) {
                const vec2 fs = Game::feedSpot(*pottle);
                g.world.addProp(g.sim, Prop::Cucumber, clampf(fs.x, 0.02f, g.sim.width() - 0.02f), clampf(fs.y, 0.02f, g.sim.depth() - 0.02f));
                sSlice = true;
                LOGI("levels test: %s a slice in Pottle's ring", clockText(t).c_str());
            }
            if (pottle && !sUmb && !g.homeLabel(*pottle).empty()) {
                if (homeAt < 0) { homeAt = t; focusOn(g.simToWorld(pottle->p), 2.5f); }
                if (!sHome && t - homeAt > 1.0f) { sHome = true; shot = "6_home_sign"; }
                if (t - homeAt > 2.5f) {
                    const vec2 hs = Game::homeSpot(*pottle);
                    g.world.addProp(g.sim, Prop::Umbrella, clampf(hs.x, 0.03f, g.sim.width() - 0.03f), clampf(hs.y, 0.03f, g.sim.depth() - 0.03f));
                    sUmb = true;
                    LOGI("levels test: %s the umbrella in Pottle's home ring", clockText(t).c_str());
                }
            }
            if (pottle && pottle->resident && gL5At < 0 && g.progress.level >= 5) gL5At = t;
            if (gL5At >= 0 && t - gL5At > 3.f) { gStep = AntIn; gStepAt = t; }
            break;
        }
        case AntIn: {
            // Level 5 (section 4.3, 7:30): the Ant notices; its ring asks for loose seeds; three are scattered there; it
            // crosses, and its visit makes level 6.
            // The Earthworm's friend sign shows; the player feeds it from the palm three times (the trust each gives).
            static float friendSeen = -1;
            static int fed = 0;
            // (The player leans in to it: its friend sign shows when looked at, or when nothing else is asking.)
            for (Visitor& w2 : g.visitors.list)
                if (w2.sp == speciesByKey("worm") && w2.resident && !w2.friendly) {
                    if (friendSeen < 0) { friendSeen = t; focusOn(g.simToWorld(w2.p), 2.0f); }
                    if (!g.friendLabel(w2).empty() && t - friendSeen > 1.0f && t - friendSeen < 1.02f) shot = "7a_friend_sign";
                    if (fed < 3 && t - friendSeen > 3.f + 3.f * float(fed)) { w2.trust = std::min(1.f, w2.trust + 0.34f); w2.cheer = 1; ++fed; }
                }
            const Visitor* ant = find(g, "ant");
            static bool sSeeds = false, sAntShot = false;
            static float antSeen = -1;
            if (ant && ant->state == Visitor::Watch && ant->glide >= 1.f) {
                if (antSeen < 0) { antSeen = t; focusOn(g.simToWorld({ant->target.x, g.sim.sandAt(ant->target.x, ant->target.y), ant->target.y}), 2.0f);
                                   LOGI("levels test: %s the Ant waits at the edge: \"%s\"", clockText(t).c_str(), g.traceLabel(ant->sp).c_str()); }
                if (!sAntShot && t - antSeen > 1.f) { sAntShot = true; shot = "7_ant_ring"; }
                if (!sSeeds && t - antSeen > 2.f) {
                    for (int k = 0; k < 3; ++k) g.world.addSeed(g.sim, ant->target.x + 0.008f * float(k - 1), ant->target.y + 0.004f * float(k % 2), int(SeedKind::Grass));
                    sSeeds = true;
                    LOGI("levels test: %s three seeds scattered in the Ant's ring", clockText(t).c_str());
                }
            }
            if (ant && ant->state != Visitor::Watch && gAntInAt < 0) { gAntInAt = t; LOGI("levels test: %s the Ant crosses the rim", clockText(t).c_str()); }
            if (g.progress.level >= 6 && gL6At < 0) { gL6At = t; LOGI("levels test: %s level 6", clockText(t).c_str()); }
            if (gL6At >= 0 && gAntInAt >= 0 && t - std::max(gL6At, gAntInAt) > 2.f) { gStep = SickBed; gStepAt = t; }
            break;
        }
        case SickBed: {
            // The Ant, hungry, gets a seed dropped in its ring; it settles: level 7, and one bed falls sick; the Ladybird
            // waits at the edge with its ring on that plant.
            const Visitor* ant = find(g, "ant");
            static bool sFed = false, sLadyShot = false;
            if (ant && !sFed && !g.feedLabel(*ant).empty()) {
                const vec2 fs = Game::feedSpot(*ant);
                g.world.addSeed(g.sim, clampf(fs.x, 0.02f, g.sim.width() - 0.02f), clampf(fs.y, 0.02f, g.sim.depth() - 0.02f), int(SeedKind::Grass));
                sFed = true;
                LOGI("levels test: %s a seed dropped in the Ant's ring: \"%s\"", clockText(t).c_str(), g.feedLabel(*ant).c_str());
            }
            if (g.progress.level >= 7 && gL7At < 0) {
                gL7At = t;
                LOGI("levels test: %s level 7", clockText(t).c_str());
                if (g.progress.level == 7) {
                    gPlotAtL7 = g.plot;
                    gPropsAtL7 = g.world.props.size();
                    gResidentsAtL7 = 0;
                    for (const Visitor& v : g.visitors.list) gResidentsAtL7 += v.resident ? 1 : 0;
                }
            }
            const Visitor* lady = find(g, "beetle");
            if (lady && lady->state == Visitor::Watch && lady->glide >= 1.f && gLadyAt < 0) {
                gLadyAt = t;
                bool onSick = false;
                for (const Decor& d : g.world.decor)
                    if (d.state == 0 && d.health == 1 && std::fabs(d.x - lady->target.x) < 0.01f && std::fabs(d.z - lady->target.y) < 0.01f) onSick = true;
                gLadyOnSick = onSick;
                focusOn(g.simToWorld({lady->target.x, g.sim.sandAt(lady->target.x, lady->target.y), lady->target.y}), 2.0f);
                LOGI("levels test: %s the Ladybird waits: \"%s\" (ring on the sick plant: %d)", clockText(t).c_str(), g.traceLabel(lady->sp).c_str(), int(onSick));
            }
            if (lady && lady->state == Visitor::Watch && (g.progress.beats & 1u))
                for (const Decor& d : g.world.decor)
                    if (d.state == 0 && d.health == 1 && std::fabs(d.x - lady->target.x) < 0.01f && std::fabs(d.z - lady->target.y) < 0.01f) gLadyOnSick = true;
            if (gLadyAt >= 0 && !sLadyShot && t - gLadyAt > 1.f) { sLadyShot = true; shot = "8_ladybird_sick_bed"; }
            if ((gLadyAt >= 0 && gLadyOnSick && t - gLadyAt > 2.f) || t - gStepAt > 200.f) { gStep = Grow; gStepAt = t; }
            break;
        }
        case Grow: {
            // Level 8 (section 7): the garden grows to the medium plot, keeping everything; the new strip comes in with mess.
            static int residents0 = -1, plot0 = -1;
            static size_t props0 = 0;
            if (residents0 < 0) {
                residents0 = 0;
                for (const Visitor& v : g.visitors.list) residents0 += v.resident ? 1 : 0;
                plot0 = g.plot;
                props0 = g.world.props.size();
                if (gPlotAtL7 >= 0 && g.progress.level >= 8) { plot0 = gPlotAtL7; props0 = gPropsAtL7; residents0 = gResidentsAtL7; }
                if (g.progress.level < 8) g.progress.add(Progress::xpFor(8) - g.progress.xp, g.basketWorld().p, "(the test: the rest of level 7's play)");
            }
            if (g.growT >= 0 && gGrowAt < 0) {
                gGrowAt = t;
                int residents = 0, inside = 0;
                for (const Visitor& v : g.visitors.list) {
                    if (!v.resident) continue;
                    ++residents;
                    inside += v.home.x > g.grownFrom.x - 0.001f && v.home.x < g.grownFrom.z + 0.001f && v.home.y > g.grownFrom.y - 0.001f ? 1 : 0;
                }
                gGrowOk = g.plot == plot0 + 1 && residents == residents0 && inside == residents && g.world.props.size() > props0;
                LOGI("levels test: %s the garden grows: plot %d -> %d, %d of %d residents kept in place, %zu -> %zu props", clockText(t).c_str(), plot0, g.plot,
                     inside, residents0, props0, g.world.props.size());
            }
            if (gGrowAt >= 0 && t - gGrowAt > 1.2f && t - gGrowAt < 1.22f) { shot = "9_grown"; }
            if ((gGrowAt >= 0 && t - gGrowAt > 3.f) || t - gStepAt > 30.f) { gStep = Pond; gStepAt = t; }
            break;
        }
        case Pond: {
            // Level 9: a hollow dug well below the old ground fills from below: a pond.
            static bool dug = false, signShot = false;
            static vec2 at{0, 0};
            if (!signShot) {
                if (g.progress.level < 9) g.progress.add(Progress::xpFor(9) - g.progress.xp, g.basketWorld().p, "(the test: the rest of level 8's play)");
                if (g.basinAt.x > 0 && g.levelCardShow < 0.02f && t - gStepAt > 1.f) {
                    focusOn(g.simToWorld({g.basinAt.x, g.sim.sandAt(g.basinAt.x, g.basinAt.y), g.basinAt.y}), 1.5f);
                    if (t - gStepAt > 2.f) { signShot = true; shot = "9b_basin_sign"; }
                }
                if (t - gStepAt > 25.f) signShot = true;   // (no card-free moment: go on)
                break;
            }
            if (!dug) {
                at = g.basinAt.x > 0 ? g.basinAt : vec2{g.sim.width() * 0.30f, g.sim.depth() * 0.55f};   // the basin the growth uncovered
                for (int j = 0; j < g.sim.nz; ++j)
                    for (int i = 0; i < g.sim.nx; ++i) {
                        const float x = (i + 0.5f) * g.sim.dx, z = (j + 0.5f) * g.sim.dx;
                        const float d2 = ((x - at.x) * (x - at.x) + (z - at.y) * (z - at.y)) / (0.04f * 0.04f);
                        if (d2 < 1.f) g.sim.h[g.sim.idx(i, j)] -= 0.013f * (1.f - d2 * d2);
                    }
                g.sim.wakeAll();
                dug = true;
                LOGI("levels test: %s a hollow dug at level 9", clockText(t).c_str());
            }
            static float dugAt = -1;
            if (dugAt < 0) dugAt = t;
            if (t - dugAt > 40.f && t - dugAt < 40.02f) {
                gPondDepth = g.sim.waterAt(at.x, at.y);
                LOGI("levels test: %s the hollow holds %.1f mm of water", clockText(t).c_str(), gPondDepth * 1e3f);
                focusOn(g.simToWorld({at.x, g.sim.sandAt(at.x, at.y), at.y}), 1.5f);
            }
            if (t - dugAt > 41.f && t - dugAt < 41.02f) shot = "10_pond";
            if (t - dugAt > 42.f) { gStep = Croak; gStepAt = t; }
            break;
        }
        case Croak: {
            // Level 10: Croakle waits with its ring on the pond's bank, asking for a reed.
            static bool given = false;
            if (!given) { given = true; if (g.progress.level < 10) g.progress.add(Progress::xpFor(10) - g.progress.xp, g.basketWorld().p, "(the test: the rest of level 9's play)"); }
            const Visitor* cr = find(g, "toad");
            if (cr && cr->state == Visitor::Watch && cr->glide >= 1.f && gCroakAt < 0) {
                gCroakAt = t;
                gCroakWords = g.traceLabel(cr->sp);
                gCroakOnPond = g.world.seedSuits(g.sim, int(SeedKind::Reed), cr->target.x, cr->target.y) && g.sim.waterAt(cr->target.x, cr->target.y) < 0.002f;
                focusOn(g.simToWorld({cr->target.x, g.sim.sandAt(cr->target.x, cr->target.y), cr->target.y}), 2.0f);
                LOGI("levels test: %s Croakle waits: \"%s\" (ring on the pond: %d)", clockText(t).c_str(), gCroakWords.c_str(), int(gCroakOnPond));
            }
            if (gCroakAt >= 0 && t - gCroakAt > 1.f && t - gCroakAt < 1.02f) shot = "11_croakle_reed";
            if ((gCroakAt >= 0 && t - gCroakAt > 2.f) || t - gStepAt > 120.f) { gStep = Done; gStepAt = t; }
            break;
        }
        case Done: break;
    }
    if (f == kLevelsTestFrames - 4 || (gStep == Done && t - gStepAt > 1.f && t - gStepAt < 1.02f)) {
        check(gNoticeAt >= 0 && gNoticeAt < 25.f, "the Earthworm noticed soon after the stone went", gNoticeAt < 0 ? "never" : clockText(gNoticeAt));
        check(gL2At >= 0 && gL2At < 60.f, "level 2 within the first minute (section 4.3: 1:30)", gL2At < 0 ? "never" : clockText(gL2At));
        check(gVisitAt >= 0 && gL3At >= 0 && gL3At < 150.f, "the Earthworm visits; level 3 (section 4.3: 3:00)", gL3At < 0 ? "never" : clockText(gL3At));
        check(gFedAt >= 0 && gSettleAt > gFedAt, "it eats before it settles", "ate " + (gFedAt < 0 ? std::string("never") : clockText(gFedAt)) + ", settled " + (gSettleAt < 0 ? std::string("never") : clockText(gSettleAt)));
        check(gL4At >= 0 && gL4At < 300.f, "the first lantern: level 4 (section 4.3: 4:00)", gL4At < 0 ? "never" : clockText(gL4At));
        check(gPottleWatchAt >= 0 && gL3At >= 0 && gPottleWatchAt >= gL3At - 0.1f, "Pottle waits at the edge from level 3", gPottleWatchAt < 0 ? "never" : clockText(gPottleWatchAt));
        check(gPottleInAt >= 0 && gL4At >= 0 && gPottleInAt > gL4At, "Pottle crosses only from level 4", gPottleInAt < 0 ? "never" : clockText(gPottleInAt));
        check(gL5At >= 0 && gL5At < 480.f, "Pottle fed, shaded, settled: the second lantern, level 5 (section 4.3: 7:30)", gL5At < 0 ? "never" : clockText(gL5At));
        check(gL6At >= 0 && gL6At < 300.f, "the Earthworm befriended at level 5 makes level 6", gL6At < 0 ? "never" : clockText(gL6At));
        check(gAntInAt >= 0, "the Ant's ring asks for seeds; scattered, it crosses", gAntInAt < 0 ? "never" : clockText(gAntInAt));
        check(gL7At >= 0, "the Ant fed a seed in its ring settles: level 7", gL7At < 0 ? "never" : clockText(gL7At));
        check((g.progress.beats & 1u) != 0, "level 7: one bed falls sick (once)");
        check(gLadyAt >= 0 && gLadyOnSick, "the Ladybird waits with its ring on the sick plant", gLadyAt < 0 ? "never" : clockText(gLadyAt));
        check(gGrowAt >= 0 && gGrowOk, "level 8: the garden grows to the medium plot and keeps everything in place");
        check(gPondDepth > 0.004f, "level 9: a hollow dug below the damp line fills: a pond", std::to_string(gPondDepth * 1e3f) + " mm");
        check(gCroakAt >= 0 && gCroakOnPond && gCroakWords == tr("trace.reed.here"), "level 10: Croakle's ring is on the pond's bank where a reed takes, asking for one", gCroakWords);
        {
            // What the gardener's path keeps beside the garden comes back as it was (no firsts paid twice).
            const std::string tmp = "levels_test_progress.tmp";
            g.progress.save(tmp);
            Progress back;
            const bool ok = back.load(tmp);
            std::remove(tmp.c_str());
            check(ok && back.xp == g.progress.xp && back.level == g.progress.level && back.onPath && back.settled == g.progress.settled &&
                  back.befriended == g.progress.befriended && back.beats == g.progress.beats, "the progress saved beside the garden loads back the same");
        }
        check(gGhostSeen, "the ghost hand shows the move on the big stone when nobody has touched it for 12 s");
        check(!gEarlyCross, "nobody crossed before its visit level", gEarlyWho);
        check(gMaxWatch <= 3, "never more than three at the edge", std::to_string(gMaxWatch));
        check(gMaxGuests <= 1, "one guest at a time", std::to_string(gMaxGuests));
        check(gCardMax > 0.5f, "the level-up card showed", num(gCardMax, "%.2f"));
        LOGI("levels test: %s (%d ok, %d failed); level %d, %d XP, %d pieces cleared", gFailed ? "FAILED" : "all passed", gOk, gFailed, g.progress.level,
             g.progress.xp, g.progress.messCleared);
        if (gStep == Done) std::_Exit(gFailed ? 1 : 0);
    }
}
