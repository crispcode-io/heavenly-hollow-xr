// Scripted "hand" for automated runs: drives the game exactly like a controller would.
// Used by the desktop capture (--script demo) and on the headset/emulator (debug.sandbox.demo=1).
#pragma once
#include <vector>
#include "game/game.h"

quat quatFromBasis(const vec3& r, const vec3& u, const vec3& b);
quat lookRotation(vec3 fwd);

// Plunge: hold the scoop 2 cm under where the surface was (a fixed-depth dig test).
// Poke: fingertip hole. Sow / SowGrass: drop seeds from the pouch.
enum Mode { Idle, Dig, Carry, Pour, PourLine, Mist, Jet, Push, Stamp, Plunge, Poke, Sow, SowGrass };

struct HandDriver {
    int heldTool = 0;  // 0 empty, 1 scoop, 2 bottle, 3 bucket, 4 rake, 5 seed pouch
    float plungeY = 0;
    bool plunging = false;
    int grabStage = 0;
    HandInput hand;
    // tool: 0 empty hand, 1 scoop, 2 bottle. targetSim: point on the sand (sim space, y ignored).
    void drive(Game& g, int tool, Mode mode, vec3 targetSim, float camYaw);
};

struct Seg { int f0, f1, tool; Mode mode; float ax, az, bx, bz; };

// The standard demo: trench, dry pour, mist, damp tower, jet wash, drain. Frames at 72 Hz,
// counted from the start of play.
std::vector<Seg> demoSegments();
// Tide mode: defend = dig three moats and pour three walls in front of the castle, then wait.
std::vector<Seg> tideSegments(bool defend);
// Beach: four bucket towers from damp sand near the water, then rake lines in front of them.
std::vector<Seg> castleSegments();
// Garden: the same 2 cm scoop plunge in dirt, turf, sand and snow; then poke a hole in the bed, drop
// a seed, cover it, sprinkle grass seed, water it all and wait.
std::vector<Seg> gardenSegments();
// Bare-hand test: a synthetic right hand (joints, no controller) pokes a hole, rakes furrows, pats
// the sand, scoops a handful and pours it, picks the scoop up and puts it down, pokes MOVE on the
// menu and re-places the table by resting on it. Fills in.hands[1]; focus is where to look.
// Returns false once the script is over.
constexpr int kHandsScriptFrames = 1520;
bool handsScript(Game& g, int frame, FrameInput& in, vec3& focus);
// Drives `driver` for the given frame of the demo; returns false once the script is over.
bool demoStep(Game& g, HandDriver& driver, const std::vector<Seg>& segs, int frame, float camYaw);
