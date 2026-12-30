#pragma once
#include "core/math.h"
#include "game/species.h"
#include <vector>

class Game;
struct Visitor;

struct BorderLantern {
    vec3 center, bed;
    float scale = 1, brightness = 1, settled = 1e9f;
    Species species = kNoSpecies;
    const Visitor* visitor = nullptr;
    const struct Critter* critter = nullptr;
    bool sleeping = false;
};

void gardenBorderLanterns(const Game& game, std::vector<BorderLantern>& lanterns);
