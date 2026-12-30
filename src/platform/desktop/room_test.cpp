// "--script room": the cozy room (docs/ux/2026-11-22_vr_room, option A, the workroom at Lantern Games; game_room.cpp,
// renderer_room.cpp). The desktop has no passthrough, so the room is up once the garden is: its lights come on; WHERE
// YOU GARDEN is in the settings and kept in the preferences; looked at, Kuro looks back and blinks slowly. Stills from
// the player's seat on a rainy afternoon, at dusk and at night, and of each wall.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "core/log.h"
#include "game/game.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("room test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
std::string readFile(const std::string& path) {
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[512];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
        std::fclose(f);
    }
    return s;
}
// The camera at the player's seat (eyes some 47 cm over the table, 32 cm in from its near edge), looking at `at`.
void lookFromSeat(const Game& g, vec3 atTable, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const Game::RoomLayout r = g.roomLayout();
    const vec3 seat = g.tablePose.transform({0.f, r.top + 0.47f, r.td * 0.5f + 0.32f});
    tgt = g.tablePose.transform(atTable);
    const vec3 d = tgt - seat;
    dist = length(d);
    const vec3 f = d * (1.f / dist);
    pitch = std::asin(clampf(f.y, -1.f, 1.f));
    yaw = std::atan2(-f.x, -f.z);
}
}  // namespace

extern const int kRoomTestFrames = 900;

void roomTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const Game::RoomLayout r = g.roomLayout();
    const float eye = r.top + 0.47f;
    vec3 at = {0.f, r.top + 0.10f, -0.15f};   // the garden, the window behind it
    if (f >= 180 && f < 230) at = {0.f, r.winB + 0.30f, r.zFar};                       // the window
    if (f >= 230 && f < 330) at = r.kuro + vec3(-0.15f, 0.14f, 0.f);                   // Kuro (he looks back)
    if (f >= 340 && f < 380) at = {-r.hw, eye, 0.2f};                                  // the left wall
    if (f >= 380 && f < 420) at = {r.hw, eye, 0.2f};                                   // the right wall
    if (f >= 420 && f < 460) at = {0.f, eye, r.zBack};                                 // the wall behind
    if (f >= 460 && f < 500) at = {-(r.winHalf + 0.34f), r.winT, r.zFar + 0.30f};       // a lantern, up
    if (f >= 580 && f < 610) at = {0.f, r.winB + 0.30f, r.zFar};                       // the window at dusk
    if (f >= 700 && f < 730) at = {0.f, r.winB + 0.30f, r.zFar};                       // and at night
    lookFromSeat(g, at, tgt, yaw, pitch, dist);
}

void roomTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    (void)in;
    // The hour, held: a rainy afternoon, then dusk, then night.
    g.timeOfDay = f < 520 ? 14.f : f < 640 ? 18.6f : 22.f;
    if (f == 150) {
        check(g.roomShown() && g.roomAppear > 0.99f, "with no passthrough the room is up, and its lights have come on",
              std::to_string(g.roomAppear));
        bool row = false;
        for (const Game::SettingRow& r : g.settingsRows) row = row || (r.kind == Game::SettingRow::Room && r.choices.size() == 2);
        check(row, "SETTINGS has WHERE YOU GARDEN (YOUR ROOM, LANTERN GAMES)");
        // (a script run keeps no gardens: the preferences go to a scratch file for this check)
        const std::string keep = g.slotBase;
        const char* tmp = std::getenv("TEMP");
        if (g.langBase().empty()) g.slotBase = std::string(tmp ? tmp : ".") + "/sandbox_room_test";
        const std::string prefs = g.langBase() + ".prefs";
        g.setRoom(true);
        const bool on = readFile(prefs).find("room 1") != std::string::npos;
        g.setRoom(false);
        const bool off = readFile(prefs).find("room 0") != std::string::npos;
        std::remove(prefs.c_str());
        g.slotBase = keep;
        check(on && off && !g.roomOn, "the choice is kept in the preferences", prefs);
        const Game::RoomLayout r = g.roomLayout();
        check(r.zFar < -r.td * 0.5f && r.winB > r.top + 0.1f && r.kuro.x > 0 && r.kuro.x < r.winHalf, "the window stands past the table's far edge, Kuro on its sill");
        shot = "seat";
    }
    if (f == 200) shot = "window_day";
    if (f == 326) check(g.sillCat.look > 0.85f && g.sillCat.lookedBack, "looked at, Kuro looks back", std::to_string(g.sillCat.look));
    if (f == 328) shot = "kuro";
    if (f == 370) shot = "wall_left";
    if (f == 410) shot = "wall_right";
    if (f == 450) shot = "wall_back";
    if (f == 490) shot = "lantern";
    if (f == 520) check(g.sillCat.look < 0.6f, "looked away from, he turns back to the room", std::to_string(g.sillCat.look));
    if (f == 600) shot = "window_dusk";
    if (f == 720) shot = "window_night";
    if (f == 760) shot = "seat_night";
    if (f == kRoomTestFrames - 2) LOGI("room test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
