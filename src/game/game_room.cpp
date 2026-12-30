// The cozy room (2026-11-22, docs/ux/2026-11-22_vr_room, option A: the workroom at Lantern Games). With passthrough off
// (WHERE YOU GARDEN: LANTERN GAMES, or a headset without passthrough), the gardener's table stands in the workroom
// behind Lantern Games, the game shop in Warlok's harbour town: a window behind the garden onto the harbour, and Kuro
// lying on the sill. Here: its layout (the renderer draws it, renderer_room.cpp) and Kuro's little life on the sill.
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include "game/game.h"

namespace {
float hash01(double t) {   // a steady pseudo-random number from a time (nothing else's random numbers are used)
    const double s = std::sin(t * 12.9898 + 78.233) * 43758.5453;
    return float(s - std::floor(s));
}
}  // namespace

Game::RoomLayout Game::roomLayout() const {
    RoomLayout r;
    r.tw = std::max(1.25f, kW + 0.55f);   // the table as the renderer makes it (makeTable)
    r.td = std::max(0.80f, kD + 0.36f);
    r.top = -kFloorT;
    r.sillDepth = 0.22f;
    r.zFar = -(r.td * 0.5f + r.sillDepth);   // the sill's front edge meets the table's far edge
    r.winHalf = clampf(r.tw * 0.62f, 0.85f, 1.25f);
    r.winB = r.top + 0.20f;                 // the sill a hand's height over the table, clear of the garden
    r.winT = r.winB + 1.12f;
    r.hw = std::max(r.winHalf + 0.62f, r.tw * 0.5f + 0.78f);   // the shelves close beside the window, as in the design
    r.zBack = r.td * 0.5f + 1.6f;
    r.kuro = {r.winHalf - 0.42f, r.winB, r.zFar + 0.11f};   // on the sill's right-hand part, as in the design
    for (int k = 0; k < 2; ++k) r.lantern[k] = {(k ? 1.f : -1.f) * (r.winHalf + 0.36f), r.winT - 0.24f, r.zFar + 0.36f};
    return r;
}

void Game::setRoom(bool on) {
    roomOn = on;
    savePrefs();
    LOGI("Settings: you garden in %s", roomOn ? "the workroom behind Lantern Games" : "your own room");
}

void Game::updateRoom(const FrameInput& in, float dt) {
    headNow = in.head;
    const bool shown = roomShown();
    // The lights come on over a second and a bit when the room appears; it goes at once.
    roomAppear = shown ? std::min(1.f, roomAppear + dt / 1.3f) : 0.f;
    if (!shown) return;
    SillCat& c = sillCat;
    const RoomLayout r = roomLayout();
    // Looked at for half a second, he turns to look back (and gives a slow blink); he looks away again a while after.
    const vec3 kh = tablePose.transform(r.kuro + vec3(-0.15f, 0.14f, 0.f));
    const vec3 to = kh - in.head.p;
    const float d = length(to);
    const vec3 fwd = in.head.q.rotate({0, 0, -1});
    const bool looking = d > 0.05f && dot(to * (1.f / d), fwd) > 0.976f;   // within some 12 degrees
    c.gazeT = looking ? c.gazeT + dt : std::max(0.f, c.gazeT - dt * 2.f);
    const bool want = c.gazeT > 0.5f || c.slow > 0 || kuro.active();   // and while he talks to you
    c.look += ((want ? 1.f : 0.f) - c.look) * std::min(1.f, dt * (want ? 3.f : 1.2f));
    if (c.look > 0.85f && !c.lookedBack) {
        c.lookedBack = true;
        c.slow = 1.6f;
        LOGI("Room: Kuro looks back and blinks slowly");
    }
    if (c.gazeT <= 0 && c.look < 0.2f) c.lookedBack = false;
    c.slow = std::max(0.f, c.slow - dt);
    // A quick blink every few seconds; the slow one (eyes half shut) when he has just looked back.
    c.nextBlink -= dt;
    if (c.blinkT < 0 && c.nextBlink <= 0) { c.blinkT = 0; c.nextBlink = 2.8f + 3.5f * hash01(time); }
    if (c.blinkT >= 0) { c.blinkT += dt; if (c.blinkT > 0.18f) c.blinkT = -1; }
    const float quick = c.blinkT >= 0 ? std::sin(kPi * c.blinkT / 0.18f) : 0.f;
    const float slowLid = c.slow > 0 ? 0.75f * std::sin(kPi * std::min(1.f, (1.6f - c.slow) / 1.6f)) : 0.f;
    c.blink = std::max(quick, slowLid);
    // Now and then, while nobody is looking, he washes (his head dips to his paw a few times).
    if (c.look < 0.1f) c.nextGroom -= dt;
    if (c.nextGroom <= 0 && c.groom <= 0) { c.groom = 3.5f; c.nextGroom = 35.f + 30.f * hash01(time * 1.7); }
    c.groom = std::max(0.f, c.groom - dt);
}
