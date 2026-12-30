#include "game/garden_lanterns.h"
#include "game/game.h"
#include <algorithm>
#include <tuple>

namespace {
// Start at the middle of the near edge, then fill the sides and the far edge.
// An unusually full garden gets a second row outside the first.
vec2 rimPosition(float width, float depth, int index) {
    constexpr float spacing = .044f;
    const int across = 2 * int(width / (2 * spacing)) + 1;
    const int along = std::max(1, int(depth / spacing));
    const int count = 2 * (across + along);
    const float margin = .045f + spacing * (index / count);
    index %= count;
    if (index < across || index >= across + 2 * along) {
        const bool front = index < across;
        if (!front) index -= across + 2 * along;
        const int column = (index + 1) / 2 * (index % 2 ? -1 : 1);
        return {width * .5f + column * spacing, front ? depth + margin : -margin};
    }
    index -= across;
    return {index % 2 ? width + margin : -margin, depth * (1.f - (index / 2 + .5f) / along)};
}
}

void gardenBorderLanterns(const Game& g, std::vector<BorderLantern>& lamps) {
    lamps.clear();
    auto add = [&](vec2 home, Species species) -> BorderLantern& {
        auto& lamp = lamps.emplace_back();
        lamp.species = species;
        lamp.bed = {home.x, g.sim.sandAt(home.x, home.y), home.y};
        return lamp;
    };
    auto visitor = [&](const Visitor& v, bool sleeping) {
        if (v.gone || !v.resident || v.state == Visitor::Leaving) return;
        auto& lamp = add(v.home, v.sp);
        lamp.visitor = &v;
        lamp.sleeping = sleeping;
        lamp.settled = v.settledFor;
        lamp.scale = smoothstep(.4f, 1.6f, v.settledFor);
        lamp.brightness = 1.f - .75f * v.grey;
    };
    for (const Visitor& v : g.visitors.list) visitor(v, false);
    for (const Visitor& v : g.visitors.resting) visitor(v, true);
    const Species crab = speciesByKey("crab");
    if (crab != kNoSpecies)
        for (const Critter& c : g.creatures.list)
            if (c.hasHome) add(c.home, crab).critter = &c;

    // Going to sleep or moving around the garden keeps a resident in the same display order.
    std::sort(lamps.begin(), lamps.end(), [](const auto& a, const auto& b) {
        return std::tie(a.species, a.bed.x, a.bed.z) < std::tie(b.species, b.bed.x, b.bed.z);
    });
    for (size_t i = 0; i < lamps.size(); ++i) {
        auto& lamp = lamps[i];
        const vec2 spot = rimPosition(g.sim.width(), g.sim.depth(), int(i));
        lamp.scale *= 1.55f;
        lamp.center = {spot.x, -Game::kFloorT + .0104f * lamp.scale, spot.y};
    }
}
