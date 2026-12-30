// Tracked bare hands. The platform fills a HandSkeleton from the headset's hand tracking (the 26
// joints of XR_EXT_hand_tracking, in its order); everything the game does with a hand - press
// into the sand, rake it with spread fingers, scoop it in a cupped palm, pinch, grasp, poke a
// button - is read from those joints, so a hand acts as the solid thing it is. Before anything reads
// them the joints are steadied (drop-outs ridden out, tremble smoothed, radii checked): hand_filter.h.
#pragma once
#include "core/math.h"
#include "game/meshes.h"

enum HandJoint : int {
    HJ_Palm = 0, HJ_Wrist,
    HJ_ThumbMeta, HJ_ThumbProx, HJ_ThumbDist, HJ_ThumbTip,
    HJ_IndexMeta, HJ_IndexProx, HJ_IndexInter, HJ_IndexDist, HJ_IndexTip,
    HJ_MiddleMeta, HJ_MiddleProx, HJ_MiddleInter, HJ_MiddleDist, HJ_MiddleTip,
    HJ_RingMeta, HJ_RingProx, HJ_RingInter, HJ_RingDist, HJ_RingTip,
    HJ_LittleMeta, HJ_LittleProx, HJ_LittleInter, HJ_LittleDist, HJ_LittleTip,
    kHandJoints
};

struct HandSkeleton {
    bool valid = false;
    vec3 p[kHandJoints];      // joint centres
    float r[kHandJoints];     // joint radii (how thick the hand is there)
};

// The solid hand: a capsule along each bone. finger: 0 thumb .. 4 little; palm bones lie in the palm.
struct HandBone { uint8_t a, b, finger; bool palm; };
constexpr int kHandBones = 19;
extern const HandBone kHandBoneList[kHandBones];

// What a skeleton is doing, in the terms the game uses.
struct HandPose {
    vec3 palm;            // centre of the palm, on its surface
    vec3 palmOut;         // unit normal out of the palm (the way it faces)
    vec3 fingers;         // unit direction from the wrist to the knuckles
    vec3 across;          // unit direction across the palm, toward the little finger
    float curl[5] = {0, 0, 0, 0, 0};   // thumb .. little: 0 straight, 1 fully curled
    float pinch = 0;      // thumb and index fingertips: 0 apart, 1 touching
    float grasp = 0;      // middle, ring and little fingers closed: 0 relaxed or open, 1 a fist
    vec3 pinchPoint;      // between the thumb and index fingertips
    float cup = 0;        // 0 a flat hand, 1 fingers together and curved: how well it holds sand
};
HandPose readHand(const HandSkeleton& s, bool right);

// Grip pose (the OpenXR convention tools are held by) worked out from the joints, for when the
// runtime gives joints but no grip pose, and for synthetic hands.
Pose gripFromHand(const HandSkeleton& s, bool right);

// Where a handle held in this hand's fist lies: the grip pose again, but centred in the fist (a
// handle's radius off the palm, at the roots of the fingers) and not on the palm's surface.
// -Z runs through the fist and out past the thumb, +Y back toward the wrist, +X through the palm.
Pose holdFromHand(const HandSkeleton& s, bool right);

// A synthetic hand, for the desktop preview and scripted tests. palm: origin at the palm joint,
// -Z toward the fingers, +Y out of the back of the hand. curl: thumb .. little, 0 straight .. 1 curled.
HandSkeleton makeHand(const Pose& palm, bool right, const float curl[5], float spread = 0.15f);

// Some runtimes report one radius for every joint: PICO 15 mm and Galaxy XR 10 mm, palm and
// fingertip alike. PICO's would make each finger 3 cm thick; Galaxy XR's is the right size for a
// finger but no thinner at the tip, so it passes a test of sizes alone. So radii are trusted only
// if they taper like a hand's (strict), and never when they are all the same. Otherwise they are
// replaced with a hand's, scaled to the length of this hand's bones. Returns true if it did.
//   strict false: the sizes test alone (before 2026-11-16, kept to compare: debug.sandbox.handradii 0).
//   force: replace them whatever they look like (once a runtime has shown placeholder radii, the
//   game keeps using the model for that hand, so the hand's thickness never changes mid-session).
// Every reader of a radius (the hold pose, the hand's contact with the sand, resting it on the
// table, the drawn hand) reads the skeleton after this, in Game::conditionInput.
bool fitHandRadii(HandSkeleton& s, bool strict = true, bool force = false);
bool radiiLookReal(const HandSkeleton& s);

// Triangles for a skeleton (a sphere at each joint, a tapered tube along each bone), in the space
// the joints are in. inflate scales the radii. cuffLen > 0 adds a glove's cuff running back from
// the wrist, in the cuff colour.
void buildHandMesh(const HandSkeleton& s, float inflate, Rgba colour, MeshData& out, float cuffLen = 0, Rgba cuff = {0, 0, 0, 255});
