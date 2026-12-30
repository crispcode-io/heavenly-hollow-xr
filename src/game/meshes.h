// Procedural geometry: the sandbox frame, the scoop, the spray bottle, cursors and pixel text.
// Everything is generated at startup; there are no asset files.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    uint8_t r, g, b, a;
};

struct MeshData {
    std::vector<Vertex> v;
    std::vector<uint32_t> i;
};

struct Rgba { uint8_t r, g, b, a; };
inline Rgba rgb(float r, float g, float b, float a = 1) {
    return {uint8_t(r * 255 + .5f), uint8_t(g * 255 + .5f), uint8_t(b * 255 + .5f), uint8_t(a * 255 + .5f)};
}

// Shared tool dimensions (tool-local space: origin at the hand's grip, -Z forward, +Y up).
namespace ToolGeo {
// Scoop: half-cylinder bowl, axis along Z, open on top and at the front.
constexpr float kBowlR = 0.036f;
constexpr float kBowlYc = 0.028f;     // axis height
constexpr float kBowlBack = -0.100f;  // closed back plate
constexpr float kBowlFront = -0.195f; // open front lip
constexpr float kHandleR = 0.0135f;
constexpr float kScoopCapacity = 1.7e-4f;  // m^3
vec3 lowestScoopRim(const quat& rotation); // offset from the tool origin in garden coordinates
// Bottle: body along -Y below the hand, sprayer head above it.
constexpr float kBottleR = 0.035f;
constexpr float kBottleBottom = -0.200f;
constexpr float kBottleShoulder = -0.050f;
// Finger contact on the front of the Blender trigger paddle, in the bottle's grip frame.
const vec3 kBottleTriggerPad = {0.f, -0.015f, -0.039f};
const vec3 kNozzle = {0.f, 0.024f, -0.066f};
// Bucket (tower mould): tool frame centred on the body, open end up (+Y) when held upright.
constexpr float kBucketRim = 0.033f;    // radius at the open end
constexpr float kBucketTop = 0.027f;    // radius at the closed end
constexpr float kBucketH = 0.054f;
constexpr float kBucketRimY = 0.027f;   // open end above the tool origin
constexpr float kBucketCap = 1.53e-4f;  // m^3: what the mould holds (a frustum 5.4 cm deep), so a full bucket turns out a full tower
// Rake: handle along -Z from the grip, seven tines pointing down at the head.
constexpr float kRakeHeadZ = -0.144f;
constexpr float kRakeTineY = -0.028f;
constexpr float kHoeBladeZ = -0.150f;   // the blade's plane
constexpr float kHoeBladeY = -0.046f;   // its cutting edge
constexpr float kHoeBladeHalf = 0.030f; // half its width
constexpr float kRakeTineDx = 0.013f;
constexpr int kRakeTines = 7;
}  // namespace ToolGeo

void appendBox(MeshData& m, vec3 mn, vec3 mx, Rgba c);
MeshData makeFrame(float W, float D, float wallT, float wallH, float floorT);
MeshData makeFloorBoard(float W, float D, float floorT);
MeshData makeContactShadow(float W, float D, float wallT, float y, float spread);
MeshData makeScoop();
MeshData makeLoadDome();
MeshData makeBottle();
MeshData makeTrigger();
MeshData makeFlag();
MeshData makeSphere(float r, int seg, Rgba c);
MeshData makeRing(float r, float thick, int seg, Rgba c);
MeshData makeTable(float w, float d, float topY, float floorY);
MeshData makeFloorPlane(float half, float y);
// Pixel text centred at the origin in the XY plane, facing +Z, with a backing panel.
MeshData makeText(const std::string& text, float pixel, Rgba fg, Rgba panel);

// ---- environment (local space, y up, metres; origin at the root on the sand) ----
void appendTriFlat(MeshData& m, vec3 a, vec3 b, vec3 c, Rgba col);
MeshData makeGrassClump(uint32_t seed);
MeshData makeMeadowTuft(uint32_t seed);   // a small green tuft for lawns and tall grass
MeshData makeShrub(uint32_t seed, Rgba flower, int flowers);
MeshData makeSeagrass(uint32_t seed);
MeshData makeCoral(uint32_t seed, Rgba base, Rgba tip);
MeshData makeShell(Rgba c);
MeshData makeStarfish(Rgba c);
// A faceted boulder: noisy icosphere, flattened underneath, flat-shaded. Returned in local space
// (centre at the origin, unit radii scaled by `radii`).
MeshData makeRock(uint32_t seed, vec3 radii);
// The gardener's basket (2026-11-19 polish): a low woven trug, base at y = 0, open at the top. Over-and-under strands
// in two wicker tones stand proud of each other, a rolled rim, a brass band, a dark inside.
MeshData makeBasket();
// Garden plants (grown from seed)
MeshData makeFlower(uint32_t seed, Rgba petal, Rgba centre, float height, bool crystal);
MeshData makeCactus(uint32_t seed);
MeshData makeReed(uint32_t seed);
// Growing plants (game/world.cpp chooses which is drawn): the mound over a seed in the ground; a plant's first three
// stages (stage 0 a sprout with two seed leaves, 1 leaves, 2 a bud in `accent`; look 0 a flower, 1 a bush, 2 a cactus,
// 3 a frost flower, 4 a reed or cane), each standing on its mound; and the marks that float `height` over a plant
// that is waiting for something (need 1 water: a droplet, 2 light: a moon, 3 ground that suits it: a cross).
MeshData makeSeedMound();
MeshData makeCucumberVine(int stage, int variant);
MeshData makePlantStage(int look, int stage, Rgba accent);
MeshData makeNeedMark(int need, float height);
// Scuttlebug (a thumb-sized crab), in parts so the legs and claws can move. The body faces +Z.
MeshData makeCrabBody();
MeshData makeCrabLeg();    // hip at the origin, reaching out along +X to a foot 4.5 mm below
MeshData makeCrabClaw();   // shoulder at the origin, reaching forward along +Z
// Props
MeshData makeSeedPouch();
MeshData makeFence();
MeshData makeHut();
MeshData makeUmbrella(Rgba a, Rgba b);
MeshData makeBall();
MeshData makePickedFruit(bool apple);
MeshData makeBuoy();
MeshData makeBoat();
MeshData makeTorch();
// Set dressing in the Moonmist look (2026-11-12). The lantern stands where the torch did: a crooked post, an iron
// crook and a little brass lantern hanging from it at kLanternAt; its panes are a second mesh, drawn glowing.
// What a scoop, a bucket or a cupped hand is holding: a lumpy heap with a ragged foot, in a unit box (x, z in -1..1,
// y 0..1) to be scaled to the load. Its vertex colours are light and shade only; the shader gives it its grains.
MeshData makeLoadHeap();
MeshData makeLantern();
MeshData makeLanternGlass();
constexpr vec3 kLanternAt = {0.0180f, 0.0536f, 0.f};   // the middle of the lantern, in the prop's own frame
MeshData makeHutGlow();                                // the hut's doorway, lit from inside at night
// The cozy room (2026-11-22): a lantern on a chain (its middle at the origin), its glass; Kuro lying on the sill (a
// stand-in for his own model): body, head (origin at the neck), one eye, the end of his tail (origin at the sill's edge).
MeshData makeHangingLantern(float chain);
MeshData makeHangingLanternGlass();
MeshData makeSillPot(int kind);   // a clay pot on the sill: 0 purple flowers, 1 a trailing plant
MeshData makeSillCatBody();
MeshData makeSillCatHead();
MeshData makeSillCatEye();
MeshData makeSillCatTailHang();
MeshData makeSillCatMouth();
MeshData makePaperLantern();       // a resident's paper lantern (option A, 2026-11-23): the paper, drawn glowing
MeshData makePaperLanternTrim();   // and its caps, ribs, loop and tassel, drawn lit; its middle at the origin
MeshData makeKuroPlank(float len);   // Kuro's weathered plank beside the plot (passthrough), along Z, underside at y 0
MeshData makeLavender(uint32_t seed);                  // small things that grow in the moss on their own
MeshData makeMushrooms(uint32_t seed);
MeshData makeSnowdrop(uint32_t seed);
// A ring of mossy stones round a slab W x D (sim space; the table is at y = -0.012, the land's mean height is top).
// The near side (z = D) is kept to low pebbles so the bench and the tools stand clear.
MeshData makeStoneRim(float W, float D, float top, uint32_t seed);
MeshData makeBucket();
MeshData makeRake();
// Hoe: a rake's handle with one flat blade hanging from its end, edge down.
MeshData makeHoe();
// The visiting animals (Species order: rabbit, mouse, toad, snake's head, fox). Built from soft
// blobs, standing on y = 0 and facing +Z, at the size they are on the plot.
MeshData makeVisitor(int species);
// Shears: two blades forward of two looped handles.
MeshData makeShears();
