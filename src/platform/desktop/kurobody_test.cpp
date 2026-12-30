// "--script kurobody": Kuro's 3D body (2026-11-22, Game::KuroBody, game_kuro_body.cpp). With his model in
// (assets/creatures/kuro.nuv, or a file still being made through SANDBOX_ASSET_DIR), he sits on the far corner stone
// in passthrough and on the sill in the cozy room. Checks that he sits on his perch (not sunk into it, not floating),
// that his jaw opens and shuts with his voice, that his face turns to the player while he talks, that his head (not his
// body) follows the player a little way round, that he shifts on his seat when they go well round, that looked at he
// looks back with a slow blink, and that with nothing to say he lies down again (when the file has the lying clips).
// Stills from the player's eyes, close, and from the side.
#include <algorithm>
#include <cmath>
#include <string>
#include "core/log.h"
#include "game/game.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("kurobody test: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
std::string num(float v) { char b[32]; std::snprintf(b, sizeof b, "%.3f", v); return b; }

// His lowest point, in the world, as he is drawn now (every vertex of his lightest mesh, skinned).
float lowestY(const Game& g) {
    const Game::KuroBody& k = g.kuroBody;
    const CreatureAsset& a = k.asset;
    mat4 pal[kMaxCreatureBones];
    animPalette(k.anim, a, pal);
    const mat4 M = g.kuroMatrix();
    const std::vector<SkinVertex>& V = a.lods.empty() ? a.verts : a.lods.back().verts;
    float lo = 1e9f;
    for (const SkinVertex& v : V) {
        vec3 p(0, 0, 0);
        float w = 0;
        for (int j = 0; j < 4 && v.weights[j]; ++j) {
            p = p + pal[v.joints[j]].transformPoint({v.px, v.py, v.pz}) * float(v.weights[j]);
            w += float(v.weights[j]);
        }
        if (w > 0) lo = std::min(lo, M.transformPoint(p * (1.f / w)).y);
    }
    return lo;
}
// Where his face looks (world) and where his head is.
vec3 faceDir(const Game& g) {
    const Game::KuroBody& k = g.kuroBody;
    static const AnimState rest;
    const quat headRest = animBoneGlobal(rest, k.asset, k.head).q;
    const quat hq = animBoneGlobal(k.anim, k.asset, k.head).q;
    return normalize(k.pose.q.rotate((hq * headRest.conj()).rotate({0, 0, 1})));
}
vec3 headAt(const Game& g) { return g.kuroMatrix().transformPoint(animBoneGlobal(g.kuroBody.anim, g.kuroBody.asset, g.kuroBody.head).p); }
float faceOff(const Game& g) {   // degrees between where his face looks and the player's eyes
    const vec3 to = normalize(g.headNow.p - headAt(g));
    return std::acos(clampf(dot(faceDir(g), to), -1.f, 1.f)) * 57.2958f;
}
float jawAngle(const Game& g) {   // his jaw's turn off where the body clip has it (radians)
    const Game::KuroBody& k = g.kuroBody;
    if (k.jaw < 0) return 0;
    AnimState shut = k.anim;
    shut.mixAmt = 0;
    const quat d = animBoneGlobal(k.anim, k.asset, k.jaw).q * animBoneGlobal(shut, k.asset, k.jaw).q.conj();
    return 2.f * std::acos(std::min(1.f, std::fabs(d.w)));
}
float wrapPi(float a) { while (a > kPi) a -= 2 * kPi; while (a < -kPi) a += 2 * kPi; return a; }
float gJawMax = 0, gJawMin = 1, gBodyYaw = 0, gFaceBest = 180;
bool gCanLie = false;
}  // namespace

extern const int kKuroBodyTestFrames = 1850;

void kuroBodyTestCamera(const Game& g, int f, vec3& tgt, float& yaw, float& pitch, float& dist) {
    const vec3 fz = g.tablePose.q.rotate({0, 0, 1});
    yaw = std::atan2(fz.x, fz.z);
    if (f < 720) {   // the corner stone
        tgt = g.kuro.catPose.p + vec3(0, 0.05f, 0);
        pitch = -0.32f;
        dist = 0.45f;
        if (f >= 380 && f < 520) { yaw += 0.7f; pitch = -0.55f; }   // off to one side: his head follows, his body stays
        else if (f >= 520) yaw += 1.75f;         // well round: he shifts on his seat to face them
        return;
    }
    const Game::RoomLayout r = g.roomLayout();   // the sill
    if (f >= 1130 && f < 1715) {   // the player busy with the garden beside him: he is in view, not looked at
        tgt = g.tablePose.transform(r.kuro + vec3(-0.34f, 0.02f, 0.30f));
        pitch = -0.30f;
        dist = 0.95f;
        return;
    }
    tgt = g.tablePose.transform(r.kuro + vec3(0, 0.14f, 0));
    pitch = -0.18f;
    dist = 0.95f;
    if (f >= 1760) { yaw -= 0.9f; dist = 0.8f; }   // and from one side
}

void kuroBodyTestStep(Game& g, int f, FrameInput& in, std::string& shot) {
    (void)in;
    Game::KuroBody& k = g.kuroBody;
    g.passthroughAvail = f < 720;   // passthrough (the corner stone) first, then the cozy room (the sill)
    if (f == 20) {
        const bool ok = k.asset.ok() && k.sit >= 0 && k.head >= 0;
        check(ok, "his model loads, with a sitting clip and a head",
              ok ? std::to_string(k.asset.bones.size()) + " bones, " + std::to_string(k.asset.clips.size()) + " clips" : "no creatures/kuro.nuv");
        check(k.jaw >= 0 && k.jawOpen >= 0 && k.neck >= 0, "and a jaw that opens, and a neck");
        gCanLie = k.lie >= 0 && k.lieToSit >= 0 && k.sitToLie >= 0;
        LOGI("kurobody test: lying clips %s, sit_talk %s, groom %s", gCanLie ? "yes" : "no", k.talk >= 0 ? "yes" : "no", k.groom >= 0 ? "yes" : "no");
        if (!k.asset.ok()) gFailed += 100;
    }
    if (!k.asset.ok()) return;
    if (f == 30) g.kuroDismiss(true);   // past the opening cards, so the line below is the one he says
    if (f == 50) {
        check(g.kuroModelShown() && !k.inRoom, "in passthrough his 3D body is on the far corner stone (his pictures are not drawn)");
        const float lo = lowestY(g), perch = g.kuro.catPose.p.y;
        check(std::fabs(lo - perch) < 0.004f, "he sits on the stone: not sunk into it, not floating over it",
              "lowest point " + num((lo - perch) * 1000.f) + " mm from its top");
        shot = gCanLie ? "corner_lying" : "corner_idle";
    }
    if (f == 80) {
        g.kuroSpeak("kuro.ms.night", 20, 20.f, kNoSpecies, true);
        gJawMax = 0; gJawMin = 1; gFaceBest = 180;
    }
    if (f > 110 && f < 330 && g.kuro.active()) {
        const float j = jawAngle(g);
        gJawMax = std::max(gJawMax, j);
        gJawMin = std::min(gJawMin, j);
        if (f > 160) gFaceBest = std::min(gFaceBest, faceOff(g));
        static bool talkShot = false;   // mouth open, eyes open (not mid-blink)
        if (!talkShot && f > 180 && g.kuro.mouth > 0.6f && k.anim.lidClip < 0) { talkShot = true; shot = "corner_talk"; }
    }
    if (f == 200) check(k.state == Game::KuroBody::Sitting, "talking, he sits up", std::to_string(int(k.state)));
    if (f == 330) {
        check(gJawMax > 0.6f * 0.30f && gJawMin < 0.05f, "his jaw opens and shuts with the words",
              num(gJawMin) + " .. " + num(gJawMax) + " rad (wide open 0.30)");
        check(gFaceBest < 20.f, "while he talks his face turns to the player", num(gFaceBest) + " degrees off at best");
    }
    if (f == 360) { g.kuroDismiss(false); gBodyYaw = k.bodyYaw; }
    // The player off to one side (the camera goes round 40 degrees): his head follows them, his body stays put.
    if (f == 505) {
        check(std::fabs(wrapPi(k.bodyYaw - gBodyYaw)) < 0.05f, "the player a little way round: his body stays where it was",
              num(wrapPi(k.bodyYaw - gBodyYaw)) + " rad");
        check(faceOff(g) < 25.f, "and his head turns to follow them", num(faceOff(g)) + " degrees off");
        shot = "corner_side";
    }
    // Well round (100 degrees): he shifts round on his seat to face them.
    if (f == 700) {
        vec3 to = g.headNow.p - k.pose.p;
        to.y = 0;
        const float off = wrapPi(std::atan2(to.x, to.z) - k.bodyYaw);
        check(std::fabs(off) < 0.25f, "the player well round: he shifts round on his seat to face them", num(off) + " rad off");
    }
    // The cozy room: on the sill.
    if (f == 800) {
        check(g.roomShown() && g.kuroModelShown() && k.inRoom, "in the cozy room his 3D body is on the sill (the stand-in is not drawn)");
        const Game::RoomLayout r = g.roomLayout();
        const float lo = lowestY(g), sill = g.tablePose.transform(r.kuro).y;
        check(std::fabs(lo - sill) < 0.010f, "he is on the sill: not sunk into it, not floating",
              "lowest point " + num((lo - sill) * 1000.f) + " mm from its top");
        shot = "room_idle";
    }
    if (f == 860) check(k.lookedBack, "looked at for half a second, he looks back (with a slow blink)", std::to_string(k.gazeT));
    if (f == 900) g.kuroSpeak("kuro.level.5", 20, 20.f, kNoSpecies, true);
    if (f > 930 && f < 1100 && g.kuro.active() && g.kuro.mouth > 0.75f && f > 980 && shot.empty()) {
        static bool once = false;
        if (!once) { once = true; shot = "room_talk"; }
    }
    if (f == 1120) g.kuroDismiss(false);
    if (f == 1712) {
        if (gCanLie) check(k.state == Game::KuroBody::Lying || k.state == Game::KuroBody::Lowering, "with nothing to say and nobody watching, he lies down again (after a wash, half the time)",
                           std::to_string(int(k.state)));
        else LOGI("kurobody test: (no lying clips in this file: he stays sitting)");
    }
    if (f == 1740) shot = "room_after";
    {
        static bool washShot = false, lieShot = false;
        if (!washShot && k.state == Game::KuroBody::Washing && k.stateT > 1.4f) { washShot = true; shot = "room_wash"; LOGI("kurobody test: he washes"); }
        if (!lieShot && f > 1130 && k.state == Game::KuroBody::Lying && k.stateT > 0.8f && f < 1715) { lieShot = true; shot = "room_lying"; }
    }
    if (f == 1800) shot = "room_side";
    if (f == kKuroBodyTestFrames - 2) LOGI("kurobody test: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
}
