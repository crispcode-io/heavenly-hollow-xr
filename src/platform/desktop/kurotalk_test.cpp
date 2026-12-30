// "--script kurotalk": Kuro looks like he is the one talking (2026-11-22). His voice drives his mouth: the clip's
// loudness 30 times a second (tools/make_kuro_lipsync.py), read against how long he has been speaking. On the corner
// stone (passthrough: here the desktop pretends to have it) his open-mouthed picture comes and goes with the words,
// on his card's portrait too; in the cozy room the sill cat turns to you, nods a little and opens his mouth. Stills
// of each, mouth open and shut.
#include <algorithm>
#include <cmath>
#include <string>
#include "core/log.h"
#include "game/game.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("kurotalk test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
float gMin = 1, gMax = 0;
int gOpenShot = -1;
}  // namespace

extern const int kKuroTalkTestFrames = 900;

void kuroTalkTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const vec3 fz = g.tablePose.q.rotate({0, 0, 1});
    yaw = std::atan2(fz.x, fz.z);
    if (f < 420) {   // his corner stone, close
        tgt = g.kuro.catPose.p + vec3(0, 0.05f, 0);
        pitch = -0.30f;
        dist = 0.42f;
        return;
    }
    const Game::RoomLayout r = g.roomLayout();   // the sill, close
    tgt = g.tablePose.transform(r.kuro + vec3(-0.10f, 0.12f, 0.f));
    pitch = -0.12f;
    dist = 0.75f;
}

void kuroTalkTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    (void)in;
    // Passthrough first (Kuro on the corner stone), then the cozy room (Kuro on the sill).
    g.passthroughAvail = f < 420;
    if (f == 30) {
        g.kuroDismiss(true);   // past the opening cards, so the line below is the one he says
    }
    if (f == 60) {
        g.kuroSpeak("kuro.ms.night", 20, 20.f, kNoSpecies, true);
        check(g.kuro.active() && !g.kuro.lip.empty(), "he speaks a line, and his mouth has its clip's loudness to follow",
              std::to_string(g.kuro.lip.size()) + " frames");
    }
    if (f > 90 && f < 300 && g.kuro.active()) {
        gMin = std::min(gMin, g.kuro.mouth);
        gMax = std::max(gMax, g.kuro.mouth);
        if (gOpenShot < 0 && g.kuro.mouth > 0.75f && f > 120) { gOpenShot = f; shot = "corner_open"; }
    }
    if (f == 300) check(gMax > 0.6f && gMin < 0.2f, "his mouth opens and shuts with the words", std::to_string(gMin) + " .. " + std::to_string(gMax));
    if (f == 330) check(!g.kuro.active() || g.kuro.mouth >= 0.f, "(still speaking or done)");
    if (f == 400) {
        g.kuroDismiss(false);
    }
    if (f == 410) check(g.kuro.mouth < 0.3f && !g.kuro.active(), "dismissed, he stops talking: his mouth closes", std::to_string(g.kuro.mouth));
    if (f == 416) shot = "corner_shut";
    // The cozy room: a new line on the sill.
    if (f == 520) {
        g.kuroSpeak("kuro.level.5", 20, 20.f, kNoSpecies, true);
        gMin = 1; gMax = 0; gOpenShot = -1;
    }
    if (f > 540 && f < 760 && g.kuro.active()) {
        gMin = std::min(gMin, g.kuro.mouth);
        gMax = std::max(gMax, g.kuro.mouth);
        if (gOpenShot < 0 && g.kuro.mouth > 0.75f && f > 600) { gOpenShot = f; shot = "room_open"; }
    }
    if (f == 600) check(g.roomShown() && g.sillCat.look > 0.85f, "in the room he turns to you while he talks", std::to_string(g.sillCat.look));
    if (f == 760) check(gMax > 0.6f && gMin < 0.2f, "and his mouth on the sill opens and shuts with the words", std::to_string(gMin) + " .. " + std::to_string(gMax));
    if (f == 770) g.kuroDismiss(false);
    if (f == 800) shot = "room_shut";
    // NARRATION (2026-11-23): off, he says nothing and nothing counts as said; on again, the same line comes.
    auto heard = [&](const char* k) { for (const std::string& h : g.kuro.heard) if (h == k) return true; return false; };
    if (f == 830) {
        check(g.narrationOn, "NARRATION is on by default");
        g.setNarration(false);
        g.kuroSpeak("kuro.ms.rain", 20, 20.f, kNoSpecies, true);
        check(!g.kuro.active() && !heard("kuro.ms.rain"), "NARRATION off: he says nothing, and the line is not counted as said");
    }
    if (f == 850) {
        g.setNarration(true);
        g.kuroSpeak("kuro.ms.rain", 20, 20.f, kNoSpecies, true);
        check(g.kuro.active() && g.kuro.key == "kuro.ms.rain", "on again, the line not yet heard is said", g.kuro.key);
    }
    if (f == 880) g.kuroDismiss(false);
    if (f == kKuroTalkTestFrames - 2) LOGI("kurotalk test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
