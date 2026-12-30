// The First Lantern: the guided first ten minutes (docs/GAMEPLAY_LOOP.md section 5, build step 4).
//
// An intro card, then one whole turn of the Welcome loop with Pottle (the snail) as the first guest:
//
//   Dig    the scoop alone on the bench, a ring on the soil          done at a hollow 8 mm deep inside the ring
//   Water  the bottle                                               done when the soil in the ring is damp
//          (Pottle's want is met: its wisp comes in at the edge within ten seconds; banner 1)
//   Plant  the pouch, sunbells only                                 done when a seed lies in damp ground in the ring
//   Meet   a ring round a still hand fills                          Pottle blooms (banner 2); it blooms anyway after 40 s
//   Feed   a cucumber slice on the bench, an outline by Pottle      Pottle goes to it and eats (banner 3); a still open
//                                                                   hand holding it works too and earns trust sooner
//   Home   the umbrella alone in the prop tray, an outline          Pottle settles, the light dips, its lantern lights
//          by the bed                                               (banner 4)
//   Hand-off  the guide opens once, every tool comes back, and a last line says what the next lanterns open
//
// Each beat is one row of data (kBeats in tutorial.cpp): its goal, the tool or prop it puts out, what it highlights, the
// ghost hand's motion, its written fallbacks (shown only when the player is stuck) and its reward. Words appear only
// when the player is stuck. While the lesson runs nothing else fires: no other Nuvlet, no weather or day change, no
// trouble, no hint or card; plants grow three times as fast (World::growRate) and the bench holds only the tool the
// beat needs. Progress is kept beside the garden (savePath + ".lesson"). The intro card's I KNOW THE WAY skips it, and
// Settings replays it (or ends it while it runs).
//
// The ghost hand: a see-through hand (holding a see-through tool when the beat needs one) plays the beat's motion at
// the spot, loops, and fades once the player starts doing it. Its motions are stand-ins built from keyframes until
// recordings of real hands replace them: a file assets/lesson/<beat>.hand written by the hand recorder
// (debug.sandbox.record on the headset, --record on the desktop) is played instead when it is there.
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "core/math.h"
#include "game/hands.h"
#include "game/press.h"

class Game;
struct FrameInput;
struct Press;

// What the lesson is doing. The order is the lesson's order (and the save's numbering).
enum class Beat : int { Off = -1, Intro = 0, Dig, Water, Plant, Meet, Feed, Home, Turn, Handoff, Done, Count };

// The hand recorder (roadmap T3): every joint of both hands, 30 times a second, in the garden's frame (sim space), so a
// recording can be played back at any spot. One line a sample: "t" then for each hand "valid" and 26 joints (x y z r).
class HandRecorder {
public:
    bool start(const std::string& path);
    void stop();
    bool on() const { return f_ != nullptr; }
    void frame(const Game& g, float dt);
    int samples = 0;
private:
    FILE* f_ = nullptr;
    float t_ = 0, next_ = 0;
};

// A recording read back (the ghost's motion when there is one): joints in sim space, at 30 Hz.
struct HandClip {
    struct Sample { bool valid[2]; HandSkeleton skel[2]; };
    std::vector<Sample> samples;
    float hz = 30;
    bool ok() const { return !samples.empty(); }
    bool parse(const std::string& text);
    float length() const { return samples.size() / hz; }
};

class Tutorial {
public:
    // ---- state ----
    Beat beat = Beat::Off;
    bool active() const { return beat != Beat::Off && beat != Beat::Done; }
    bool done = false;              // finished or skipped once (saved)
    bool skipped = false;           // the last run ended with I KNOW THE WAY (or END from Settings)
    float beatT = 0;                // seconds in this beat
    float clock = 0;                // seconds since the intro card came up (the lesson's own clock, for the log)
    int beatsFired[int(Beat::Count)] = {};   // times each beat has finished (a test fails if any fires twice)
    float beatAt[int(Beat::Count)] = {};     // the lesson clock when each beat finished
    int banners = 0;                // banners the lesson has asked for

    // ---- what the player sees (read by the renderer) ----
    // The intro card: in front of the bench, three pictures and two buttons.
    float introShow = 0;            // 0..1
    Pose introPose;
    vec2 introSize{0.300f, 0.172f};   // 2026-11-19 polish: no empty band at the top; less of the garden hidden
    vec2 beginAt, beginHalf, skipAt, skipHalf;   // on the card (its frame: +X right, +Y up)
    float beginHover = 0, skipHover = 0, beginFlash = 0, skipFlash = 0;
    float introPicX[3] = {-0.092f, 0.f, 0.092f};
    const Press& beginPress() const { return beginPress_; }
    const Press& skipPress() const { return skipPress_; }
    float introPicY = 0.042f, introWordY = -0.010f;
    // Glows on the ground, on tools and round a hand (sim space, as the renderer's glow batch takes them).
    struct Glow { vec3 p; float r; vec3 c; float core; };
    std::vector<Glow> glows;
    // The ghost hand: a skeleton in world space, how strongly it shows, and what it holds (a Tool::Kind, or 100 + a
    // Prop::Kind, or -1 for nothing) at what pose (world).
    HandSkeleton ghost;
    float ghostAlpha = 0;           // how far it has faded in (it fades out while the player is doing the thing)
    float ghostFade_ = 0;           // each loop fades in at its start and out at its end
    float ghostDraw() const { return ghost.valid ? ghostAlpha * ghostFade_ : 0.f; }
    int ghostHolds = -1;            // (-2: a seed, in the pinch)
    Pose ghostHoldPose;
    float lightDim = 0;             // 0..1: the light dips for a moment when the first lantern lights
    std::string line;               // the hand-off's last line, while it is up (also put on the plaque)

    // ---- the beat's spot ----
    vec2 spot{0, 0};                // the ring's centre (sim space)
    float ringR = 0.040f;
    vec2 outline{0, 0};             // where the slice or the umbrella is wanted
    float meetFill = 0;             // 0..1: the ring round a still hand
    float hollowMm = 0, dampCm2 = 0;   // progress, for the log and tests
    bool fedByHand = false;
    bool wispCame = false;

    // ---- control ----
    void update(Game& g, const FrameInput& in, float dt);
    void begin(Game& g, const char* why);            // the intro card comes up (a fresh garden, firstten, or Settings)
    void skip(Game& g, const char* why);             // free play with the guide open
    void leaveGarden(Game& g);                      // release lesson rules before another garden is loaded
    void load(const std::string& savePath);
    void save(const std::string& savePath) const;
    static const char* beatName(Beat b);
    bool started = false;           // considered for this session (the autostart is looked at once)
    HandRecorder recorder;

private:
    void enter(Game& g, Beat b);
    void finish(Game& g, Beat b);
    void endLesson(Game& g, bool skippedIt);
    void quietWorld(Game& g, bool on);
    void stepBeat(Game& g, const FrameInput& in, float dt);
    void stepIntro(Game& g, const FrameInput& in, float dt);
    void showTools(Game& g, float dt);
    void stepGhost(Game& g, float dt);
    void addGlows(Game& g);
    void pickSpot(Game& g);
    struct Visitor* pottle(Game& g);
    int litNow(const Game& g) const;
    struct Visitor* bringPottle(Game& g, bool bloomed);
    void steer(Game& g, struct Visitor& v, vec2 to, float near);
    bool copying(Game& g) const;
    float ringHollow(const Game& g) const;
    float ringDamp(const Game& g) const;
    bool seedInRing(Game& g);
    void removeProp(Game& g, int idx);
    bool wasThere(const struct Prop& p) const;   // it stood there before the beat began
    std::vector<vec2> before_;
    std::vector<float> base_;       // the ground in the ring when Dig began
    int baseN_ = 0;
    float ghostT_ = 0, copiedFor_ = 0;
    bool fileFound_ = false;
    int resume_ = -1;               // the beat a saved, unfinished lesson was at
    float rewardT_ = -1;
    vec3 rewardAt_{0, 0, 0};
    int meetHand_ = -1;
    Press beginPress_, skipPress_;
    bool ghostCloser_ = false;
    float wispIn_ = -1;             // seconds until Pottle's wisp comes (after Water)
    float sproutWait_ = 0, coverIn_ = -1;
    int sliceProp_ = -1, umbrellaProp_ = -1;
    float eatT_ = -1, settleT_ = -1, lanternT_ = -1, handoffT_ = 0;
    bool stuckWords_ = false;
    // Plant comes in three small steps, each with its own ghost, glow and words (2026-11-18, after the first headset
    // try: nothing showed that a seed comes from the pouch): 0 take the pouch, 1 pinch a seed from its mouth, 2 let go
    // over the ring. stepT_ is the time in the current step (the if-stuck clock for Plant).
    int plantStep_ = 0;
    float stepT_ = 0;
    float turnStart_ = 0;           // Turn: the garden's turn when the beat began
    float meetT_ = -1;              // Meet: seconds since Pottle set off for the sunbell
    int toolsShown_ = 0;            // bit mask of the tools out on the bench
    float toolPop_[8] = {};
    // What the lesson changed, put back when it ends.
    struct Kept { float daySpeed = 0, growRate = 1, bloomAfter = 75, settleAfter = 90, arrivalIn = 0; int weatherForce = -1, onlyRing = 0; bool noLeaving = false, needFood = true; };
    Kept kept_;
    bool quiet_ = false;
    std::string savePath_;
    HandClip clips_[int(Beat::Count)];
    bool clipsTried_ = false;
};
