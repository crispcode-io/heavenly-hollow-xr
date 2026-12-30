#include "mac_garden_view.h"
#include "game/game.h"
#include <algorithm>
#include <cmath>
#include <tuple>

vec2 macPanGarden(const Game& g, vec2 offset, float yaw, vec2 keys, float step) {
    const vec3 world = quat::axisAngle({0, 1, 0}, yaw).rotate(normalize({keys.x, 0, -keys.y}));
    const vec3 delta = g.boxPose.q.conj().rotate(world) * step;
    const float xLimit = g.sim.width() * .5f, zLimit = g.sim.depth() * .5f;
    return {clampf(offset.x + delta.x, -xLimit, xLimit), clampf(offset.y + delta.z, -zLimit, zLimit)};
}

MacCreatureProfile macCreatureProfile(const Game& g, const Visitor& v) {
    const char* status = "cn.visiting";
    if (v.resident) status = v.grey > .3f ? "cn.grey" : v.friendly ? "cn.friend" : "cn.lives";
    else if (v.state == Visitor::Watch) status = "cn.waiting";
    else if (!g.feedLabel(v).empty()) status = "cn.hungry";
    else if (v.spirit < .06f) status = "cn.bloomed";
    return {v.sp, status, v.trust, v.friendly};
}

MacCreatureProfile macLanternOwner(const Game& g, const BorderLantern& lamp) {
    MacCreatureProfile owner;
    if (lamp.visitor) owner = macCreatureProfile(g, *lamp.visitor);
    else {
        owner.species = lamp.species;
        owner.trust = lamp.critter->trust;
        owner.status = "cn.lives";
        owner.burrow = true;
    }
    owner.ownsLantern = true;
    owner.sleeping = lamp.sleeping;
    return owner;
}
