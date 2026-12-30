// A plant model split into parts (tools/plants/plant_rig.py): the ground it stands on, a chain of bones up its trunk,
// clumps of foliage hinged on the trunk, and each fruit and flower head cut free and hinged at its stalk. Nothing is animated by hand:
// the game poses the bones every frame from what the plant is doing (PlantLife), so one model grows from a shoot, moves
// in the wind, bears fruit that swells, ripens and falls, and wilts when it is neglected.
#pragma once
#include <cstdint>
#include "core/math.h"
#include "game/creature_asset.h"

constexpr int kPlantStem = 4, kPlantLeaf = 16, kPlantFruit = 12;

// What a part cut free of the plant is, by its bone's name. Flower heads (bloom1..) are kept in a list of their own.
enum class PlantPart : uint8_t {
    Fruit,   // fruitN: hangs from a stalk. It sets once the plant is grown, swells, ripens, swings, and can fall.
    Sit,     // sitN: sits on the ground or in it and is the plant's body (a pumpkin, a carrot). There from the start.
    Ear,     // earN: sits on the stalk (a corn cob). It sets and swells like a fruit, but does not swing or fall.
    Charm,   // charmN: a made thing hanging on the plant (a lantern). Always there; it swings.
};

// What the model's bones are for, read once from their names (root, stem1.., leaf1.., bloom1.., and fruit1.. | sit1.. |
// ear1.. | charm1.., which share one numbering).
struct PlantRig {
    bool ok = false;                 // it has at least a stem or a clump of leaves
    int nStem = 0, nLeaf = 0, nFruit = 0, nBloom = 0;
    int stem[kPlantStem] = {}, leaf[kPlantLeaf] = {}, fruit[kPlantFruit] = {}, bloom[kPlantFruit] = {};
    PlantPart kind[kPlantFruit] = {};   // what each of `fruit` is
    bool hangs(int k) const { return kind[k] == PlantPart::Fruit; }   // it can let go and fall
    vec3 fruitC[kPlantFruit];        // the middle of each fruit, model space
    float fruitR[kPlantFruit] = {};  // and its radius
    vec3 foot;                       // where the trunk leaves the ground piece
    float moundR = 0;                // how far the ground piece reaches from the trunk
    float moundY[8] = {};            // its height above the model's floor, in rings out to moundR
};
PlantRig plantRigOf(const CreatureAsset& a);

// What one plant is doing now. Everything is 0..1 unless said; the caller moves the values, the pose follows.
struct PlantLife {
    float grow = 1;      // 0 a bare shoot .. 1 full grown (the trunk rises, the clumps of leaves open one after another)
    float small = 0.2f;  // how big the shoot is, as a share of full grown (so it takes over from its sprout at the same size)
    float part = 1;      // the size of its fruit and flower heads beside the rest of it (the models are drawn with large ones)
    float bloom = 1;     // 0 in bud .. 1 every flower head open (one after another)
    float fruit = 0;     // 0 none .. 1 every fruit full size (they set one after another)
    float ripe = 0;      // 0 green .. 1 ripe
    float wilt = 0;      // 0 well .. 1 wilted (leaves hang and dry, the top nods, fruit shrivels)
    float wind = 1;      // 0 still, 1 a light breeze, 2 and more a gust
    float pop = 0;       // squash and stretch: + taller and thinner, - squat (a growth step, a pat); the caller lets it ring out
    float time = 0;      // seconds: the wind's clock
    float seed = 0;      // so neighbours are out of step
    float fall[kPlantFruit];   // each fruit: seconds since it let go, or < 0 while it hangs
    PlantLife() { for (float& f : fall) f = -1.f; }
};

// The pose: one model-space matrix a bone (the skinning palette), and a tint a bone as 4 floats: rgb multiplies the
// colour (an unripe fruit is greener), a (0..1) dries it towards brown.
void plantPose(const CreatureAsset& a, const PlantRig& r, const PlantLife& life, mat4* palette, float* tint);
