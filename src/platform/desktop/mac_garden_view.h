#pragma once

#include "game/garden_lanterns.h"
#include "game/species.h"
#include <vector>

class Game;
struct Visitor;

enum class MacCreaturePage { None, Profile, Notes };
struct MacCreatureProfile {
    Species species = kNoSpecies;
    const char* status = "";
    float trust = 0;
    bool friendOfGarden = false;
    bool ownsLantern = false;
    bool sleeping = false;
    bool burrow = false;
};
struct MacCreatureRequest {
    MacCreaturePage page = MacCreaturePage::None;
    MacCreatureProfile profile;
};

MacCreatureProfile macCreatureProfile(const Game& game, const Visitor& visitor);
MacCreatureProfile macLanternOwner(const Game& game, const BorderLantern& lantern);
// Owner pointers belong to this frame. Only the profile snapshot crosses into the paused journal.
vec2 macPanGarden(const Game& game, vec2 offset, float yaw, vec2 keys, float step);
