#include "game/garden_walk.h"
#include "game/garden_lanterns.h"
#include "game/text.h"
#include "core/log.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
vec3 forwardOnFloor(const Pose& head) {
    vec3 f = head.q.rotate({0, 0, -1});
    f.y = 0;
    return length(f) > .1f ? normalize(f) : vec3{0, 0, -1};
}
quat upright(const Pose& head) {
    const vec3 f = forwardOnFloor(head);
    return quat::axisAngle({0, 1, 0}, std::atan2(-f.x, -f.z));
}
template <typename G> auto pottle(G& g) -> decltype(&g.visitors.list.front()) {
    const Species sp = speciesByKey("snail");
    for (auto& v : g.visitors.list)
        if (v.sp == sp && !v.gone && v.state != Visitor::Leaving && v.state != Visitor::Arriving)
            return &v;
    return nullptr;
}
vec3 surface(const Game& g, vec2 p) { return g.simToWorld({p.x, g.sim.sandAt(p.x, p.y), p.y}); }
bool occupied(const Game& g, int h) {
    if (g.holding(h) || g.heldProp[h] >= 0 || g.rimGrip == h || g.pinchSeed[h] >= 0 ||
        g.handSeed[h] >= 0 || g.handLoad[h] > 1e-7f) return true;
    for (const Visitor& v : g.visitors.list)
        if (v.state == Visitor::OnHand && v.hand == h) return true;
    for (const auto& c : g.creatures.list)
        if (c.hand == h && c.state == Critter::OnHand) return true;
    return false;
}
Visitor* visitorOf(Game& g, Species sp, vec3 near) {
    Visitor* best = nullptr;
    float bestD = 1e9f;
    for (Visitor& v : g.visitors.list) {
        if (v.sp != sp || v.gone || v.state == Visitor::Leaving) continue;
        const float d = length(v.p - near);
        if (d < bestD) { bestD = d; best = &v; }
    }
    return best;
}
// The cultivator's words are for a mouse; a headset player taps their fingertips.
std::string headsetWords(std::string s) {
    auto swap = [&](const char* from, const char* to) {
        for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + std::strlen(to)))
            s.replace(at, std::strlen(from), to);
    };
    swap(" · Shift-click to feed", "");
    swap(" · Shift+点击喂食", "");
    swap("Double-click to read", "Tap to read");
    swap("Click", "Tap");
    swap("click", "tap");
    swap("双击放大阅读", "轻点阅读");
    swap("点击", "轻点");
    return s;
}
// The tools the Garden Kit offers on its Tools page, in their belt order: the hand, then the unlocked tools.
constexpr int kBelt[] = {0, Tool::Scoop + 1, Tool::Bottle + 1, Tool::Rake + 1, Tool::Hoe + 1, Tool::Seeds + 1, Tool::Sack + 1,
                         Tool::Shears + 1, Tool::Bucket + 1};
constexpr int kBeltCount = int(sizeof(kBelt) / sizeof(kBelt[0]));
}  // namespace

void GardenWalk::prepareGarden(Game& g) {
    if (ready && !placing && currentSlot == g.slot && currentPlot == g.plot)
        return;
    *this = GardenWalk{};
    currentSlot = g.slot;
    currentPlot = g.plot;
    selectBed(g, false);
    survey(g);
    ready = true;
}

void GardenWalk::survey(const Game& g) {
    float deepest = .0015f;
    hasPond = false;
    for (int j = 2; j < g.sim.nz - 2; j += 2)
        for (int i = 2; i < g.sim.nx - 2; i += 2) {
            float depth = g.sim.w[g.sim.idx(i, j)];
            if (depth <= deepest)
                continue;
            deepest = depth;
            pond = {(i + .5f) * g.sim.dx, (j + .5f) * g.sim.dx};
            hasPond = true;
        }
    hasPottle = pottle(g) != nullptr;
}

void GardenWalk::selectBed(const Game& g, bool next) {
    const vec2 current = bed;
    const vec2 ideal = next ? current : vec2{.47f * g.sim.width(), .70f * g.sim.depth()};
    bed = ideal;
    float nearest = 1e6f;
    // On the gardener's path, visit the actual debris first. Never edit a plot just to stage a view.
    for (const auto& prop : g.world.props) {
        const float d = std::hypot(prop.p.x - ideal.x, prop.p.z - ideal.y);
        if (!prop.held && isMess(prop.variant) && d < nearest && (!next || d > .024f)) {
            nearest = d;
            bed = {prop.p.x, prop.p.z};
        }
    }
    if (nearest < 1e6f && !g.opened(Unlock::Seed, packet))
        return;
    if (!next)
        for (const auto& crop : g.world.decor) {
            if (crop.kind == uint8_t(seedInfo(packet).plant) && !crop.state) {
                bed = {crop.x, crop.z};
                return;
            }
        }
    nearest = 1e6f;
    for (float z = .021f; z < g.sim.depth() - .018f; z += .014f)
        for (float x = .021f; x < g.sim.width() - .018f; x += .014f) {
            const float d = std::hypot(x - ideal.x, z - ideal.y);
            if (d >= nearest || (next && d < .035f))
                continue;
            if (g.world.canSowAt(g.sim, packet, x, z) && !g.world.plantOccupies(x, z) &&
                std::none_of(g.world.props.begin(), g.world.props.end(), [&](const Prop& p) {
                    return !p.held && isMess(p.variant) && std::hypot(p.p.x - x, p.p.z - z) < .040f;
                })) {
                nearest = d;
                bed = {x, z};
            }
        }
}

void GardenWalk::refreshCare(const Game& g) {
    hasPottle = pottle(g) != nullptr;
    currentMess = -1;
    float nearest = .040f;
    for (size_t i = 0; i < g.world.props.size(); ++i) {
        const auto& p = g.world.props[i];
        const float d = std::hypot(p.p.x - bed.x, p.p.z - bed.y);
        if (!p.held && isMess(p.variant) && d < nearest) {
            nearest = d;
            currentMess = int(i);
        }
    }
    planted = g.world.plantOccupies(bed.x, bed.y);
    pouchOpen = g.opened(Unlock::Tool, Tool::Seeds);
    canPlant = pouchOpen && g.opened(Unlock::Seed, packet) && !planted &&
               currentMess < 0 && g.world.canSowAt(g.sim, packet, bed.x, bed.y);
    if (!canPlant)
        seedHand = -1;
    canWater = g.opened(Unlock::Tool, Tool::Bottle);
}

bool GardenWalk::sow(Game& g, vec2 p) {
    if (!canPlant || g.world.plantOccupies(p.x, p.y) || !g.world.canSowAt(g.sim, packet, p.x, p.y))
        return false;
    g.world.addSeed(g.sim, p.x, p.y, packet, true);
    bed = p;
    g.sound.hit(SoundEv::Drop, surface(g, p));
    return true;
}

void GardenWalk::openMenu(const Pose& head, bool map) {
    menuOpen = true;
    open = map;
    kitPage = KitPage::Closed;
    kitMessage.clear();
    menuIdle = awayFor = 0;
    dock(head);
    cancel();
}

void GardenWalk::closeMenu() {
    menuOpen = open = false;
    kitPage = KitPage::Closed;
    kitMessage.clear();
    cancel();
}

// Where each label sits on the board (its frame: +X right, +Y up, +Z toward the player), and whether it is up at all.
// One surface at a time: a creature's card, the shop's placing, the seated placement, rest, or one page of the menu.
// With the menu shut, nothing is shown, except the care labels for a player who tends hands-free (LOOK TO TEND).
bool GardenWalk::layout(int id, vec3& o) const {
    if (!ready || !docked) return false;
    const bool visiting = stop != Table;
    constexpr float L = -.074f, R = .074f, r0 = .070f, dy = -.062f;
    auto at = [&](float x, int row) { o = {x, r0 + dy * float(row), 0}; return true; };
    if (id == MenuChip) return false;   // on the wrist, not the board (marker() places it)
    if (inspecting != kNoSpecies) {
        // The creature's card stands above the board's top row; its actions under it.
        if (id == Pet) return at(L, 1);
        if (id == Feed) return at(R, 1);
        if (id == CloseNote) return at(0, 2);
        return false;
    }
    if (placingProp >= 0) return id == Back && at(0, 3);
    if (placing) return false;   // the table follows the hand (Game::placeByHand); no board over it
    if (resting) return id == Rest && at(0, 1);
    if (kitPage == KitPage::Position) {
        switch (id) {
            case BringHere: return at(0, 0);
            case ShiftLeft: return at(L, 1);
            case ShiftRight: return at(R, 1);
            case Nearer: return at(L, 2);
            case Farther: return at(R, 2);
            case Raise: return stop == Table && at(L, 3);
            case Lower: return stop == Table && at(R, 3);
            case Done: return at(0, stop == Table ? 4 : 3);
            default: return false;
        }
    }
    if (kitPage == KitPage::Contents) {
        switch (id) {
            case Tools: return visiting && at(L, 0);
            case Packets: return visiting && pouchOpen && at(R, 0);
            case Props: return at(visiting ? L : L, 1);
            case Basket: return at(R, 1);
            case Back: return at(0, 2);
            default: return false;
        }
    }
    if (kitPage != KitPage::Closed) {   // Packets, Props, Tools, Materials: a card, then < > and choose
        switch (id) {
            case PreviousItem: return at(L, 1);
            case NextItem: return at(R, 1);
            case ChooseItem: return at(0, 2);
            case Back: return at(0, 3);
            default: return false;
        }
    }
    if (open) {   // the trail map
        switch (id) {
            case Bed: return floorAvailable && stop != Bed && at(L, 0);
            case Shelter: return floorAvailable && stop != Shelter && hasPottle && at(R, 0);
            case Pond: return floorAvailable && stop != Pond && hasPond && at(L, 1);
            case Table: return visiting && at(R, 1);
            case Map: return at(0, 2);   // back to the menu
            default: return false;
        }
    }
    if (menuOpen) {   // the first page
        if (visiting) {
            switch (id) {
                case Map: return at(L, 0);
                case Kit: return at(R, 0);
                case Coach: return at(L, 1);
                case MoveGarden: return at(R, 1);
                case Rest: return at(L, 2);
                case Table: return at(R, 2);
                case Refit: return at(L, 3);
                case DwellCare: return at(R, 3);
                case CloseMenu: return at(0, 4);
                default: return false;
            }
        }
        switch (id) {
            case Map: return at(L, 0);
            case MoveGarden: return at(R, 0);
            case Refit: return at(L, 1);
            case Rest: return at(R, 1);
            case DwellCare: return at(L, 2);
            case CloseMenu: return at(R, 2);
            default: return false;
        }
    }
    // Menu shut. A player who tends hands-free keeps the care labels, low, at the bed.
    if (visiting && stop == Bed && dwellShown_) {
        switch (id) {
            case Sow: return canPlant && (o = {-.165f, -.150f, 0}, true);
            case Clear: return currentMess >= 0 && !canPlant && (o = {-.165f, -.150f, 0}, true);
            case Water: return canWater && (o = {0, -.150f, 0}, true);
            case Next: return (o = {.165f, -.150f, 0}, true);
            default: return false;
        }
    }
    return false;
}

bool GardenWalk::visible(int id) const {
    if (id == MenuChip) return chipHand >= 0 && chipAppear > .6f && !menuShown() && inspecting == kNoSpecies && !resting &&
                               placingProp < 0 && stop != Table && transition <= 0;
    vec3 o;
    return layout(id, o);
}

Pose GardenWalk::marker(int id) const {
    if (id == MenuChip) return chipPose;
    vec3 o{};
    layout(id, o);
    return board * Pose{o, quat()};
}

void GardenWalk::cycleItem(const Game& g, int step) {
    if (kitPage == KitPage::Tools) {
        int at = 0;
        for (int i = 0; i < kBeltCount; ++i) if (kBelt[i] == item) at = i;
        for (int i = 0; i < kBeltCount; ++i) {
            at = (at + step + kBeltCount) % kBeltCount;
            if (MacGardenInput::available(g, kBelt[at])) { item = kBelt[at]; return; }
        }
        return;
    }
    if (kitPage == KitPage::Materials) {
        const int n = int(GroundMaterial::Count);
        item = ((item + step) % n + n) % n;
        return;
    }
    const bool packets = kitPage == KitPage::Packets;
    const int count = packets ? kSeedKinds : int(Prop::KindCount);
    for (int i = 0; i < count; ++i) {
        item = (item + step + count) % count;
        if (packets ? item != int(SeedKind::Grass) && g.opened(Unlock::Seed, item) : g.stocksProp(item)) return;
    }
}

void GardenWalk::placeProp(Game& g, vec3 at) {
    if (!g.stocksProp(placingProp)) { placingProp = -1; return; }
    const int cost = Game::propPrice(placingProp);
    if (cost > g.lanternPoints || g.world.props.size() >= 499) {
        kitMessage = tr(cost > g.lanternPoints ? "walk.shopfunds" : "walk.shopfull");
        return;
    }
    if (!g.purchaseProp(Prop::Kind(placingProp), at)) {
        kitMessage = tr("walk.shopretry");
        return;
    }
    placingProp = -1;
    kitMessage.clear();
}

void GardenWalk::activate(Game& g, int id, FrameInput& out) {
    menuIdle = 0;
    if (id == MenuChip) {
        openMenu(out.head);
    } else if (id == CloseNote) {
        inspecting = kNoSpecies;
        petting = kNoSpecies;
    } else if (id == Pet) {
        // From the card: a slow stroke of its own for a moment and a half (the same rule as a hand's).
        petting = inspecting;
        petFor = 1.7f;
    } else if (id == Feed) {
        if (Visitor* v = visitorOf(g, inspecting, aimedAt); v && MacGardenInput::canOffer(g, *v)) {
            MacGardenInput::offer(g, *v);
            kitMessage.clear();
        }
    } else if (id == CloseMenu) {
        closeMenu();
    } else if (id == Coach) {
        closeMenu();
        coachOn = true;
        coachT = coachDone = 0;
        for (float& s : coachSeen) s = 0;
    } else if (id == MoveGarden && stop == Table) {
        closeMenu();
        g.moveTable();   // the table follows an open hand, palm down, as it always has
    } else if (id == MoveGarden) {
        kitPage = KitPage::Position;
        kitMessage.clear();
        dock(out.head);
    } else if (id == Done) {
        closeMenu();
    } else if (id == BringHere && stop != Table) {
        pending = stop;
        transition = .21f;
    } else if (id >= BringHere && id <= Lower) {
        shiftGarden(g, out.head, id);
    } else if (id == Kit) {
        kitPage = KitPage::Contents;
        kitMessage.clear();
    } else if (id == Back) {
        if (placingProp >= 0) {
            placingProp = -1;
            pointer.selectedProp = -1;
            menuOpen = true;
            kitPage = KitPage::Props;
            dock(out.head);
        } else kitPage = kitPage == KitPage::Contents ? KitPage::Closed : KitPage::Contents;
        kitMessage.clear();
    } else if (id == Basket || (id == Props && stop == Table)) {
        closeMenu();
        if (stop == Table) {
            g.fanOpen = true;
            g.fanIdle = -6.f;
            g.propShelfOn = id == Props;
            g.propTrayT = id == Props ? 30.f : 0.f;
            if (id == Props) g.openShop(true);
        } else {
            basketOnArrival = true;
            pending = Table;
            transition = .21f;
        }
    } else if (id == Props || id == Packets || id == Tools) {
        kitPage = id == Props ? KitPage::Props : id == Packets ? KitPage::Packets : KitPage::Tools;
        item = id == Props ? int(Prop::Stone) : id == Packets ? packet : pointer.selectedTool;
        if (id == Props && !g.stocksProp(item)) cycleItem(g, 1);
        kitMessage.clear();
    } else if (id == NextItem || id == PreviousItem) {
        cycleItem(g, id == NextItem ? 1 : -1);
        kitMessage.clear();
    } else if (id == ChooseItem) {
        if (kitPage == KitPage::Packets) {
            packet = item;
            g.tools[Tool::Seeds].species = packet;
            if (stop != Table) pointer.chooseSeed(g, packet);
            closeMenu();
            refreshCare(g);
        } else if (kitPage == KitPage::Tools) {
            pointer.choose(g, item);
            if (item == Tool::Seeds + 1) { kitPage = KitPage::Packets; item = packet; }
            else if (item == Tool::Sack + 1) { kitPage = KitPage::Materials; item = int(pointer.groundMaterial); }
            else closeMenu();
        } else if (kitPage == KitPage::Materials) {
            pointer.choosePacket(g, MacGardenInput::kPackets - int(GroundMaterial::Count) + item);
            closeMenu();
        } else if (g.stocksProp(item) && Game::propPrice(item) <= g.lanternPoints) {
            placingProp = item;
            if (stop != Table) pointer.startPlacement(g, item);
            closeMenu();
        } else kitMessage = tr("walk.shopfunds");
    } else if (id == Map) {
        if (!open) {
            open = true;
            menuOpen = true;
            survey(g);
        } else {
            open = false;   // back to the menu's first page
        }
    } else if (id == Place)
        out.seatedPlacement = true;
    else if (id == Rest) {
        resting = !resting;
        closeMenu();
    } else if (id == DwellCare)
        g.setDwellCare(!g.dwellCare);
    else if (id == Refit && stop==Table) {
        g.anchorTableToHead(out.head, true);   // back where the player set it from them, wherever they sit now
        closeMenu();
        dock(out.head);
    } else if (id == Refit) {
        pending = stop;
        transition = .21f;
    } else if (id == Sow)
        sow(g, bed);
    else if (id == Water)
        g.waterSeatedBed(bed);
    else if (id == Clear && currentMess >= 0)
        g.putPropAway(currentMess, surface(g, bed));
    else {
        if (id == Next)
            selectBed(g, true);
        pending = id == Next ? int(Bed) : id;
        transition = .21f;
        closeMenu();
    }
    thumbs[0].reset();
    thumbs[1].reset();
    walkSpeed = 0;
    walkVel = {};
    cancel();
}

void GardenWalk::shiftGarden(Game& g, const Pose& head, int id) {
    constexpr float step = .08f;
    vec3 offset{};
    if (id == ShiftLeft || id == ShiftRight) offset.x = id == ShiftLeft ? -step : step;
    if (id == Nearer || id == Farther) offset.z = id == Nearer ? step : -step;
    if (id == Raise || id == Lower) offset.y = id == Raise ? step : -step;
    const vec3 delta = upright(board).rotate(offset);
    if (stop == Table) {
        const Pose previous = g.tablePose;
        if (id == BringHere) { g.anchorTableToHead(head, true); return; }
        g.setTable({previous.p + delta, previous.q});
        const Pose change = g.tablePose * previous.inverse();
        for (Tool& tool : g.tools)
            if (tool.heldBy < 0) tool.pose = change * tool.pose;
        g.placementSaved = true;
        g.rememberHeadAnchor(head);
        return;
    }
    const vec3 feet = view({{head.p.x, trackingFloorY, head.p.z}, {}}).p;
    const vec3 from = g.worldToSim(feet);
    vec3 to = g.worldToSim(feet - turn.rotate(delta) / magnification);
    to.x = clampf(to.x, std::min(from.x,.008f), std::max(from.x,g.sim.width()-.008f));
    to.z = clampf(to.z, std::min(from.z,.008f), std::max(from.z,g.sim.depth()-.008f));
    to.y = g.sim.sandAt(to.x, to.z);
    gardenOrigin += g.simToWorld(to) - feet;
}

void GardenWalk::dock(const Pose& head) {
    // Low and a forearm away, leaned back to face the eyes: read with a glance down, reached with the elbow at rest,
    // and out of the way of the garden ahead.
    const quat yaw = upright(head);
    board.p = head.p + yaw.rotate({0, -.150f, -.42f});
    board.q = yaw * quat::axisAngle({1, 0, 0}, -.34f);
    docked = true;
}

Pose GardenWalk::view(const Pose& p) const {
    return stop == Table ? p : Pose{gardenOrigin + turn.rotate(p.p - physicalOrigin) / magnification, turn * p.q};
}

void GardenWalk::cancel() {
    highlight = owner = -1;
    pressedFor = 0;
    neutral[0] = neutral[1] = false;
    palmTracked[0] = palmTracked[1] = false;
    lookedFor = 0;
    attentionSource = -2;
}

void GardenWalk::leaveTools(Game& g) {
    // Back at the table: the cultivator's tools go home to the basket and the table's own hands take over.
    if (!visitTools) return;
    pointer.choose(g, 0);
    pointer.cancelStroke();
    for (Tool& t : g.tools)
        if (t.heldBy == 1 && !g.handValid[1]) { t.heldBy = -1; t.homeT = 0; t.holdAsGrabbed = false; }
    if (g.pointerCarryingProp && g.heldProp[1] >= 0) {
        g.world.props[size_t(g.heldProp[1])].held = false;
        g.heldProp[1] = -1;
    }
    g.pointerCarryingProp = false;
    g.pointerGardenTools = false;
    if (pointer.selectedProp >= 0) pointer.selectedProp = -1;
    placingProp = -1;
    visitTools = false;
}

void GardenWalk::land(Game& g, Stop dest, const Pose& head) {
    aimedButton = -1;
    aimedSpecies = kNoSpecies;
    aimedSoil = false;
    const bool firstVisit = stop == Table && dest != Table;
    const bool same = dest == stop;   // BRING HERE or REFIT: a fresh landing at the same place, its page kept
    stop = dest;
    heading = forwardOnFloor(head);
    turn = {};
    walkSpeed = 0;
    walkVel = {};
    inspecting = kNoSpecies;
    petting = kNoSpecies;
    for (auto& thumb : thumbs) thumb.reset();
    if (!same) closeMenu();
    dock(head);
    cancel();
    if (dest == Table) {
        leaveTools(g);
        if (basketOnArrival) {
            g.fanOpen = true;
            g.fanIdle = -6.f;
            g.propShelfOn = false;
        }
        basketOnArrival = false;
        coachOn = false;
        return;
    }
    // The movement coach comes up on the way in until every move has been tried once.
    if (firstVisit && (g.walkTaught & Game::kWalkAll) != Game::kWalkAll) {
        coachOn = true;
        coachT = coachDone = 0;
    }
    vec2 target = dest == Bed ? bed : dest == Pond ? pond : shelter;
    if (dest == Shelter)
        if (const auto* v = pottle(g))
            target = {v->p.x, v->p.z};
    // One physical floor anchor for the two eyes, joints and aiming rays. Tabletop tilt
    // belongs to the miniature; in a visit its terrain normal is the tracking-space up axis.
    physicalOrigin = {head.p.x, trackingFloorY, head.p.z};
    turn = normalize(g.boxPose.q * upright(g.boxPose).conj());
    heading = turn.rotate(heading);
    const float distance = clampf((head.p.y - trackingFloorY) * 1.15f, .65f, 1.85f);
    vec3 feet = g.worldToSim(surface(g, target) - heading * (distance / magnification));
    // A landmark can be right on the rim. Choose an approach from inside the
    // garden, keeping the destination in front of the chair when the visit opens.
    constexpr float inset = .025f;
    const float w = g.sim.width(), d = g.sim.depth();
    if (feet.x < inset || feet.z < inset || feet.x > w-inset || feet.z > d-inset) {
        vec3 inward{w*.5f-target.x, 0, d*.5f-target.y};
        if (length(inward) < .001f) inward = {1,0,0};
        feet = vec3{target.x,0,target.y} + normalize(inward)*(distance/magnification);
        feet.x = clampf(feet.x,inset,w-inset);
        feet.z = clampf(feet.z,inset,d-inset);
        const vec3 front = g.boxPose.q.rotate({target.x-feet.x,0,target.y-feet.z});
        if (length(front) > .001f) {
            const vec3 normal = g.boxPose.q.rotate({0,1,0});
            const float angle = std::atan2(dot(cross(heading,front),normal), dot(heading,front));
            turn = normalize(quat::axisAngle(normal,angle)*turn);
            heading = turn.rotate(forwardOnFloor(head));
        }
    }
    feet.y = g.sim.sandAt(feet.x, feet.z);
    gardenOrigin = g.simToWorld(feet);
    lookedFor = 0;
    seedNeutral[0] = seedNeutral[1] = false;
    // The cultivator's tool set works the garden from here on.
    if (!visitTools) {
        visitTools = true;
        g.pointerGardenTools = true;
        pointer.selectedTool = 0;
    }
}

void GardenWalk::loseFocus() {
    for (auto& thumb : thumbs) thumb.reset();
    walkSpeed = 0;
    walkVel = {};
    aimedButton = -1;
    aimedSoil = false;
    aimedSpecies = kNoSpecies;
    cancel();
    gazeLatch = -1;
    confirmArmed[0] = confirmArmed[1] = false;
    closeMenu();
    basketOnArrival = false;
    placingProp = -1;
    pointer.selectedProp = -1;
    pointer.cancelStroke();
    pointerDown = pointerTapQueued = false;
    transition = 0;
    pending = -1;
    seedHand = -1;
    seedNeutral[0] = seedNeutral[1] = false;
    docked = false;
    lookedFor = 0;
    chipHand = -1;
    chipAppear = 0;
    petting = kNoSpecies;
}

void GardenWalk::recenter(const Pose& change) {
    heading = change.q.rotate(heading);
    turn = normalize(change.q * turn * change.q.conj());
    walkSpeed = 0;
    walkVel = {};
    for (auto& thumb : thumbs) thumb.reset();
    board = change * board;
    physicalOrigin = change.transform(physicalOrigin);
    gardenOrigin = change.transform(gardenOrigin);
    cancel();
    closeMenu();
    basketOnArrival = false;
    placingProp = -1;
    pointer.selectedProp = -1;
    pending = -1;
    transition = 0;
    seedHand = -1;
    seedNeutral[0] = seedNeutral[1] = false;
}

vec3 GardenWalk::seedPosition(const Game& g) const {
    if (seedHand >= 0) {
        auto& s = hands[seedHand];
        return view({(s.p[HJ_ThumbTip] + s.p[HJ_IndexTip]) * .5f, quat()}).p;
    }
    return surface(g, bed) + view(board).q.rotate({.002f, .007f, 0});
}

void GardenWalk::tend(Game& g, const FrameInput& in) {
    if (stop == Bed && canPlant) {
        for (int h = 0; h < 2; ++h) {
            const auto& s = hands[h];
            if (!s.valid) {
                if (seedHand == h)
                    seedHand = -1;
                seedNeutral[h] = false;
                continue;
            }
            const HandPose pose = readHand(s, h == 1);
            const vec3 pinch = view({pose.pinchPoint, quat()}).p;
            if (pose.pinch < .30f) {
                seedNeutral[h] = true;
                if (seedHand == h) {
                    vec3 p = g.worldToSim(pinch);
                    if (std::hypot(p.x - bed.x, p.z - bed.y) < .044f && std::fabs(p.y - g.sim.sandAt(p.x, p.z)) < .015f) {
                        sow(g, {p.x, p.z});
                    }
                    seedHand = -1;
                }
            } else if (seedNeutral[h] && seedHand < 0 && pose.pinch > .72f &&
                       length(pinch - seedPosition(g)) * magnification < .055f) {
                seedHand = h;
                seedNeutral[h] = false;
            }
        }
    }
    if (stop != Shelter)
        return;
    Visitor* v = pottle(g);
    if (!v)
        return;
    Pose eye = view(in.head);
    vec3 face = g.simToWorld(v->p + vec3{0, .026f, 0}), toward = face - eye.p;
    bool calm = v->state == Visitor::Idle || v->state == Visitor::Wander;
    const vec3 delta = g.worldToSim(face) - g.worldToSim(eye.p);
    bool looking = calm && std::hypot(delta.x, delta.z) * magnification < 2.f && dot(normalize(toward), eye.q.rotate({0, 0, -1})) > .93f;
    vec3 attentionAt = eye.p;
    int source = looking ? -1 : -2;
    for (int h = 0; h < 2; ++h) {
        const auto& sk = hands[h];
        if (!sk.valid) {
            palmTracked[h] = false;
            continue;
        }
        const vec3 palm = sk.p[HJ_Palm];
        const bool slow = palmTracked[h] && length(palm - previousPalm[h]) <= .35f * in.dt;
        previousPalm[h] = palm;
        palmTracked[h] = true;
        const vec3 at = view({palm, quat()}).p;
        const auto posture = readHand(sk, h == 1);
        if (calm && slow && posture.pinch < .35f && posture.grasp < .35f && length(at - face) * magnification < .24f) {
            source = h;
            attentionAt = at;
            break;
        }
    }
    if (source != attentionSource || source == -2)
        lookedFor = 0;
    attentionSource = source;
    if (source != -2)
        lookedFor += in.dt;
    greetCooldown = std::max(0.f, greetCooldown - in.dt);
    if (lookedFor > .55f && greetCooldown <= 0) {
        const vec3 player = g.worldToSim(attentionAt);
        v->faceYaw = std::atan2(player.x - v->p.x, player.z - v->p.z);
        v->faceFor = 1.2f;
        v->state = Visitor::Idle;
        v->wait = 1.4f;
        v->t = 0;
        v->cheer = 1.f;
        greetCooldown = 7.f;
    }
}


GardenWalk::Selection GardenWalk::target(const Game& g, const Pose& aim, int button) const {
    Selection hit;
    hit.button = button;
    if (button >= 0 || stop == Table || menuShown() || resting || inspecting != kNoSpecies) return hit;
    const Pose ray = view(aim);
    const vec3 origin = g.worldToSim(ray.p);
    const vec3 dir = g.worldToSimRot(ray.q).rotate({0, 0, -1});
    constexpr float aimRange = 4.f / magnification;
    float nearest = aimRange;
    for (const Visitor& v : g.visitors.list) {
        if (v.gone || v.state == Visitor::Leaving || v.state == Visitor::OnHand) continue;
        // (2026-11-27) A little larger than the body: a Nuvlet is easy to pick out from across the garden.
        const float radius = std::max(.011f, speciesDef(v.sp).height * v.size * .62f);
        const vec3 delta = v.p + vec3{0, radius, 0} - origin;
        const float along = dot(delta, dir);
        const float miss2 = dot(delta, delta) - along * along;
        if (along <= 0 || miss2 >= radius * radius) continue;
        const float front = std::max(0.f, along - std::sqrt(radius * radius - miss2));
        if (front < nearest) { nearest = front; hit.species = v.sp; hit.at = v.p; }
    }
    if (placingProp >= 0) { hit = {}; nearest = aimRange; }
    else {
        auto candidate = [&](vec3 p, float radius) {
            const vec3 delta = p - origin;
            const float along = dot(delta, dir);
            const float miss = dot(delta,delta)-along*along;
            if (along <= 0 || miss >= radius*radius) return false;
            const float front = std::max(0.f,along-std::sqrt(radius*radius-miss));
            if (front >= nearest) return false;
            nearest = front;
            hit = {};
            hit.at = p;
            return true;
        };
        std::vector<BorderLantern> lamps;
        gardenBorderLanterns(g, lamps);
        for (const auto& lamp : lamps)
            if (lamp.scale > .1f && candidate(lamp.center, .017f * lamp.scale)) {
                hit.species = lamp.species;
                hit.lantern = true;
            }
        for (const auto& seed : g.world.seeds)
            if ((seed.inHole || seed.buried) && candidate({seed.x,g.sim.surfaceAt(seed.x,seed.z)+.003f,seed.z},.008f))
                hit.plant = seed.kind;
        for (const Decor& crop : g.world.decor) {
            if (crop.state || !isGardenPlant(DecorKind(crop.kind))) continue;
            float height = 0;
            decorModel(crop,false,height);
            for (int k=1;k<kSeedKinds;++k) if (seedInfo(k).plant == DecorKind(crop.kind)) {
                if (candidate({crop.x,g.world.decorBaseY(g.sim,crop)+height*.5f,crop.z},clampf(height*.48f,.009f,.04f)))
                    hit.plant = k;
                break;
            }
        }
    }
    for (float t = .002f; t < nearest; t += .003f) {
        const vec3 at = origin + dir * t;
        if (at.x < .005f || at.z < .005f || at.x > g.sim.width()-.005f || at.z > g.sim.depth()-.005f) continue;
        if (at.y > g.sim.surfaceAt(at.x, at.z)) continue;
        hit = {};
        hit.soil = std::hypot(at.x - origin.x, at.z - origin.z) * magnification <= 2.1f;
        hit.at = at;
        break;
    }
    return hit;
}

// One step of the player's feet through the garden (garden-space metres), kept inside the plot and clear of what
// stands in it, the ground followed smoothly underfoot.
void GardenWalk::moveBy(const Game& g, const Pose& head, vec3 step) {
    if (length(step) < 1e-7f) return;
    const vec3 eye = view(head).p;
    const vec3 here = g.worldToSim(eye);
    vec3 next = g.worldToSim(eye + step);
    // A real head lean can cross the rim. Allow an inward step without snapping the view.
    next.x = clampf(next.x, std::min(.008f, here.x), std::max(g.sim.width()-.008f, here.x));
    next.z = clampf(next.z, std::min(.008f, here.z), std::max(g.sim.depth()-.008f, here.z));
    const auto& obstacles = g.world.obstacles;
    const float clearance = obstacles.clearance({next.x,next.z}, true);
    if (clearance < .008f && clearance < obstacles.clearance({here.x,here.z}, true)) {
        // Slide along what is in the way rather than stopping dead: try each axis alone.
        vec3 alongX{next.x, here.y, here.z}, alongZ{here.x, here.y, next.z};
        const bool okX = obstacles.clearance({alongX.x, alongX.z}, true) >= .008f;
        const bool okZ = obstacles.clearance({alongZ.x, alongZ.z}, true) >= .008f;
        if (!okX && !okZ) return;
        next = okX ? alongX : alongZ;
    }
    const float dt = 1.f / 72.f;
    const float physicalY = here.y - g.worldToSim(gardenOrigin).y;
    const float floor = g.sim.sandAt(next.x, next.z);
    next.y = here.y + clampf(floor + physicalY - here.y, -.12f*dt/magnification*2.f, .12f*dt/magnification*2.f);
    gardenOrigin += g.simToWorld(next) - eye;
}

void GardenWalk::snapTurn(const Game& g, const Pose& head, int dir) {
    // Pivot around the CURRENT eye midpoint, even if the player has leaned since landing.
    const vec3 pivot = view(head).p;
    const quat step = quat::axisAngle(g.boxPose.q.rotate({0,1,0}), float(dir) * (20.f*kPi/180.f));
    turn = normalize(step * turn);
    heading = step.rotate(heading);
    gardenOrigin += pivot - view(head).p;
    ++snapTurns;
    coachSeen[3] += 1.f;
}

void GardenWalk::navigate(Game& g, const FrameInput& raw, float dt, const ThumbGesture::Result (&gesture)[2]) {
    const Pose& head = raw.head;
    // Which hand walks and which turns: the preferred hand walks (the basket's side says which one that is).
    const int walkHand = g.basketLeft ? 0 : 1, turnHand = 1 - walkHand;
    // The course belongs to the body, not the eyes: forward is the way the player faced on arrival (turned by each snap
    // turn), so looking round at a Nuvlet while walking leaves the walk where it was going.
    const vec3 up = g.boxPose.q.rotate({0, 1, 0});
    const vec3 fwdG = normalize(heading - up * dot(heading, up)), rightG = cross(fwdG, up);
    constexpr float maxSpeed = .45f;   // physical metres per second
    vec3 want{};                       // garden-space direction times physical speed
    // 1. The thumb sliding along the side of the index finger (kept for those who learned it): forward and back on
    //    the walking hand, a 20 degree turn on the other.
    if (gesture[turnHand].started) snapTurn(g, head, turnHand == 0 ? gesture[turnHand].slide : -gesture[turnHand].slide);
    if (gesture[walkHand].slide) want += fwdG * (maxSpeed * .85f * float(gesture[walkHand].slide));
    // 2. Pinch and push: the walking hand's pinch, pushed the way to go, is a joystick in the air. Push it forward to
    //    walk forward, to either side to step sideways, back toward you to back up; the further, the faster (some
    //    7 cm for full speed); let go to stop.
    if (gesture[walkHand].dragging) {
        vec3 d = gesture[walkHand].drag;
        d.y = 0;
        const float m = length(d);
        const float k = smoothstep(ThumbGesture::kDragStart * .7f, .070f, m);
        if (m > 1e-4f) want += turn.rotate(d) * (maxSpeed * k / m);
    }
    // The turning hand's pinch nudged to one side turns 20 degrees; bring it back to the middle to turn again.
    if (gesture[turnHand].dragging) {
        const float side = dot(gesture[turnHand].drag, cross(forwardOnFloor(head), vec3{0, 1, 0}));
        if (turnArmed[turnHand] && std::fabs(side) > .032f) { snapTurn(g, head, side > 0 ? -1 : 1); turnArmed[turnHand] = false; }
        if (std::fabs(side) < .016f) turnArmed[turnHand] = true;
    } else turnArmed[turnHand] = true;
    // 3. Controllers: the left stick walks and steps sideways, the right stick turns.
    for (int h = 0; h < 2; ++h) {
        const HandInput& in = raw.hands[h];
        if (in.bare || !in.valid || !in.controllerSource) continue;
        const vec2 s = in.stick;
        const float m = std::sqrt(s.x * s.x + s.y * s.y);
        if (h == 0 && m > .18f) {
            const float k = smoothstep(.18f, 1.f, m) / m;
            want += (fwdG * s.y + rightG * s.x) * (maxSpeed * k);
            coachControllers = true;
        }
        if (h == 1) {
            if (stickTurnArmed && std::fabs(s.x) > .65f) { snapTurn(g, head, s.x > 0 ? -1 : 1); stickTurnArmed = false; coachControllers = true; }
            if (std::fabs(s.x) < .30f) stickTurnArmed = true;
        }
    }
    // It picks up speed over a fraction of a second and stops the instant the push ends (a drawn-out stop is the part
    // that unsettles); a change of direction under way is eased.
    const float sp = length(want);
    walkVelocity = turn.conj().rotate(want);
    if (sp < 1e-4f) {
        walkVel = {};
    } else {
        const vec3 target = want / magnification;
        walkVel = lerp(walkVel, target, 1.f - std::exp(-dt / .12f));
    }
    walkSpeed = length(walkVel) * magnification;
    moveBy(g, head, walkVel * dt);
    // What the coach has seen: each move held for half a second counts (forward is where the player faces).
    if (sp > .08f) {
        const vec3 faceG = turn.rotate(forwardOnFloor(head)), faceR = cross(faceG, up);
        const float f = dot(want, faceG) / sp, r = dot(want, faceR) / sp;
        if (f > .7f) coachSeen[0] += dt;
        else if (f < -.7f) coachSeen[1] += dt;
        else if (std::fabs(r) > .7f) coachSeen[2] += dt;
    }
}

void GardenWalk::updateChip(const FrameInput& raw, float dt) {
    // The wrist button (the same gesture as the tabletop's): a free bare hand held palm-up toward the eyes, in front of
    // the face, for a quarter of a second, shows MENU just off its wrist. Touch it with the other hand's finger, or look
    // at it and tap.
    int best = -1;
    float bestFace = 0;
    Pose at[2];
    for (int h = 0; h < 2; ++h) {
        float face = 0;
        const HandSkeleton& sk = hands[h];
        if (sk.valid && stop != Table) {
            const HandPose hp = readHand(sk, h == 1);
            const vec3 wrist = sk.p[HJ_Wrist];
            const vec3 toEye = raw.head.p - wrist;
            const float d = length(toEye);
            if (d > .12f && d < .70f && hp.pinch < .55f && wrist.y > raw.head.p.y - .62f) face = dot(hp.palmOut, toEye / d);
            const vec3 p = wrist + hp.palmOut * .030f - hp.fingers * .015f;
            const vec3 dir = normalize(raw.head.p - p);
            const float yaw = std::atan2(dir.x, dir.z), pitch = -std::asin(clampf(dir.y, -1.f, 1.f));
            at[h] = {p, quat::axisAngle({0, 1, 0}, yaw) * quat::axisAngle({1, 0, 0}, pitch)};
        }
        const bool up = face > (chipHand == h ? .45f : .70f);
        chipHeld[h] = up ? chipHeld[h] + dt : 0.f;
        if (up && chipHeld[h] > .25f && face > bestFace) { bestFace = face; best = h; }
    }
    if (chipHand >= 0 && chipHeld[chipHand] > .25f) best = chipHand;
    if (best >= 0) { chipHand = best; chipPose = at[best]; }
    chipAppear = best >= 0 ? std::min(1.f, chipAppear + dt * 6.f) : std::max(0.f, chipAppear - dt * 5.f);
    if (chipAppear <= 0) chipHand = -1;
}

void GardenWalk::updateCoach(Game& g, const FrameInput& raw, float dt) {
    // Each move counts as learned once it has been done, coach or no coach (so it does not come back for nothing).
    uint8_t seen = 0;
    if (coachSeen[0] > .5f) seen |= Game::kWalkForward;
    if (coachSeen[1] > .5f) seen |= Game::kWalkBack;
    if (coachSeen[2] > .5f) seen |= Game::kWalkSide;
    if (coachSeen[3] >= 1.f) seen |= Game::kWalkTurn;
    if (stop != Table) g.setWalkTaught(seen);
    if (!coachOn) { coachGhostA = std::max(0.f, coachGhostA - dt * 3.f); return; }
    coachT += dt;
    if ((g.walkTaught & Game::kWalkAll) == Game::kWalkAll) {
        coachDone += dt;
        if (coachDone > 2.5f) { coachOn = false; LOGI("Garden visit: movement learned (forward, back, sideways, turn)"); }
    }
    if (coachT > 120.f) coachOn = false;   // it has been up long enough; HOW TO MOVE on the menu brings it back
    // The ghost hand: the walking hand's pinch, pushed forward and back, then to the side, over and over, at the
    // height a hand rests in the lap.
    const bool show = coachOn && !menuShown() && !coachControllers && coachDone <= 0;
    coachGhostA += ((show ? 1.f : 0.f) - coachGhostA) * std::min(1.f, dt * 3.f);
    if (coachGhostA > .01f) {
        const int walkHand = g.basketLeft ? 0 : 1;
        const quat yaw = upright(raw.head);
        const float cyc = std::fmod(coachT, 4.8f) / 4.8f;
        // 0 .. .5 push forward and back; .5 .. 1 nudge right and left.
        const float pinch = smoothstep(0.f, .08f, std::fmod(cyc, .5f)) * (1.f - smoothstep(.42f, .5f, std::fmod(cyc, .5f)));
        const float swing = std::sin(std::fmod(cyc, .5f) * 2.f * kPi) * .055f * pinch;
        const vec3 base = raw.head.p + yaw.rotate({walkHand ? .15f : -.15f, -.30f, -.36f});
        const vec3 at = base + yaw.rotate(cyc < .5f ? vec3{0, 0, -swing} : vec3{swing, 0, 0});
        // Palm down and a little inward, fingers forward, the thumb and index meeting as it pinches.
        const quat q = yaw * quat::axisAngle({0, 0, 1}, walkHand ? .45f : -.45f);
        const float curl[5] = {.35f + .45f * pinch, .25f + .55f * pinch, .45f, .55f, .62f};
        coachGhost = makeHand({at, q}, walkHand == 1, curl);
    }
}

void GardenWalk::syncTool() {
    // The pouch carries the Garden Kit's packet; the shop's chosen prop is the one being placed.
    placingProp = pointer.selectedProp;
    if (pointer.selectedTool == Tool::Seeds + 1 && pointer.selectedSeed != packet && pointer.selectedSeed > int(SeedKind::Grass)) packet = pointer.selectedSeed;
}

void GardenWalk::workGarden(Game& g, FrameInput& out, const FrameInput& raw, const ThumbGesture::Result (&gesture)[2], const bool* busy) {
    // What the player points at: a controller's ray when one is in a hand, else where they look.
    Pose aim = raw.selectionAim();
    int ctl = -1;
    for (int h = 1; h >= 0; --h)
        if (!raw.hands[h].bare && raw.hands[h].valid && raw.hands[h].aimValid && raw.hands[h].controllerSource) { ctl = h; aim = raw.hands[h].aim; break; }
    const Pose ray = view(aim);
    const vec3 dir = ray.q.rotate({0, 0, -1});
    const vec3 back = dir * -1.f;
    const float yaw = std::atan2(back.x, back.z);
    // A tap is a click; a pinch held still for a third of a second is the button held down (dig deeper, keep
    // spraying, flatten, pet). A pinch that moves is walking, not gardening.
    bool pressed = false, down = false;
    Pose use = ray;
    if (ctl >= 0) {
        const float trig = raw.hands[ctl].use;
        down = trig > (pointerDown ? .32f : .62f);
        pressed = down && !pointerDown;
    } else {
        // What a tap is for is decided as the fingertips meet: a slow tap whose eyes have moved on by the release
        // still acts where they were.
        for (int h = 0; h < 2; ++h) {
            if (!raw.hands[h].bare || busy[h]) continue;
            const auto& r = gesture[h];
            if (r.tipDown) tapRay[h] = ray;
            if (r.tapped) { pointerTapQueued = true; use = tapRay[h]; }
            if (r.holding && !r.dragging && r.heldFor >= .33f) down = true;
        }
        if (pointerTapQueued && !pointerDown) { pressed = true; down = true; pointerTapQueued = false; }
        else if (down && !pointerDown) pressed = true;
        else pointerTapQueued = false;
    }
    pointerDown = down;
    pointer.toolScale = .14f;   // drawn about a forearm long to a Nuvlet-sized player (they work at full size)
    pointer.handSelectsSoil = true;
    const vec3 useDir = use.q.rotate({0, 0, -1});
    pointer.update(g, out, use.p, useDir, yaw, down, pressed, false, false);
    if (pointer.soilPicked) {
        // The empty hand chose a patch to work: the care labels, the seed to pinch and the next sow are for it.
        bed = {pointer.soilPickedAt.x, pointer.soilPickedAt.z};
        stop = Bed;
        refreshCare(g);
    }
    // A Nuvlet or a lantern asked for its card.
    const MacCreatureRequest req = pointer.takeCreatureRequest();
    if (req.page != MacCreaturePage::None && req.profile.species != kNoSpecies) {
        inspecting = req.profile.species;
        dock(raw.head);
    }
    if (g.cnote.sp != kNoSpecies && inspecting == kNoSpecies) {
        // The desktop's in-garden card (Hand on a Nuvlet): in a visit its page is this card, by the player.
        inspecting = g.cnote.sp;
        aimedAt = g.cnote.at;
        g.cnote = {};
        dock(raw.head);
    }
    pointerActive = pointer.overGarden;
    pointerPouring = out.scoop == ScoopAction::Pour;
    pointerCursor = pointer.cursorWorld;
    pointerHint = headsetWords(pointer.plantStatus.empty() ? pointer.hint : pointer.plantStatus + "\n" + pointer.hint);
    syncTool();
}

void GardenWalk::petFromAfar(Game& g, FrameInput& out, const FrameInput& raw, float dt) {
    // A slow stroke of an open hand, palm down, toward the Nuvlet the player is looking at (within a couple of metres
    // as it looks from here) is felt on its back: the same rule as a hand on the tabletop, with the same reward.
    petFlash = std::max(0.f, petFlash - dt);
    Species want = kNoSpecies;
    if (petting != kNoSpecies && petFor > 0) {
        petFor -= dt;
        want = petting;
        if (petFor <= 0) petting = kNoSpecies;
    } else if (aimedSpecies != kNoSpecies && !aimedLantern && currentTool() == 0) {
        bool stroking = false;
        for (int h = 0; h < 2; ++h) {
            const HandSkeleton& sk = hands[h];
            if (!sk.valid) { petPalmOk[h] = false; continue; }
            const HandPose hp = readHand(sk, h == 1);
            const vec3 palm = sk.p[HJ_Palm];
            const float speed = petPalmOk[h] ? length(palm - petPalm[h]) / std::max(dt, 1e-3f) : 0.f;
            petPalm[h] = palm;
            petPalmOk[h] = true;
            const vec3 out = palm - raw.head.p;
            if (hp.pinch < .40f && hp.grasp < .40f && hp.palmOut.y < -.35f && speed > .02f && speed < .45f &&
                dot(out, forwardOnFloor(raw.head)) > .18f) stroking = true;
        }
        petStroke = stroking ? petStroke + dt : std::max(0.f, petStroke - dt * 2.f);
        if (petStroke > .25f) {
            want = aimedSpecies;
            if (Visitor* v = visitorOf(g, aimedSpecies, aimedAt); v && length(g.simToWorld(v->p) - view(raw.head).p) * magnification > 3.2f)
                want = kNoSpecies;   // too far away to feel it
        }
    } else petStroke = 0;
    if (want == kNoSpecies) return;
    Visitor* v = visitorOf(g, want, aimedAt);
    if (!v || v->spirit >= .5f) return;
    const SpeciesDef& def = speciesDef(v->sp);
    const float t = g.time;
    const vec3 top = v->p + vec3{0, def.height * v->size + def.hover + .012f, 0};
    HandInput& h = out.hands[0];
    h = {};
    h.valid = h.aimValid = true;
    h.grip = h.aim = {g.simToWorld(top + vec3{.012f * std::sin(4.f * t), 0, .012f * std::cos(4.f * t)}), g.boxPose.q};
    if (v->petCool > 5.9f && petFlash <= 0) {
        petFlash = 1.2f;
        LOGI("Garden visit: the %s enjoyed being petted (trust %.2f)", speciesDef(v->sp).key.c_str(), v->trust);
    }
}

FrameInput GardenWalk::update(Game& g, const FrameInput& raw, bool focused, const bool* tracked) {
    FrameInput out = raw;
    if (g.phase == Phase::Placing) {
        if (!placing) {
            *this = GardenWalk{};
            placing = ready = true;
        }
        // Setting the table down is the game's own: it follows an open hand held palm down (or a controller) and sets
        // down where the hand rests. Nothing of the visit's is shown over it, and the hands go to it untouched.
        return out;
    } else if (g.phase == Phase::Playing && g.layout == Layout::Garden && g.mode == GameMode::Sandbox &&
               !g.lesson.active()) {
        prepareGarden(g);
        if (stop == Bed || open || kitPage != KitPage::Closed)
            refreshCare(g);
    } else {
        if (ready) {
            leaveTools(g);
            *this = GardenWalk{};
        }
        g.walkAsk = Game::WalkAsk::None;
        return out;
    }
    dwellShown_ = g.dwellCare;
    floorAvailable = raw.hasTrackedFloor && raw.head.p.y > raw.trackingFloorY + .06f;
    if (raw.hasTrackedFloor) {
        trackingFloorY = raw.trackingFloorY;
        if (stop != Table) physicalOrigin.y = trackingFloorY;
    }
    // The tabletop's lantern-post menu asks for the trail map (VISIT).
    if (g.walkAsk != Game::WalkAsk::None && !placing) {
        if (g.walkAsk == Game::WalkAsk::Map) { openMenu(raw.head, true); survey(g); }
        g.walkAsk = Game::WalkAsk::None;
    }
    const bool wasInPanel = menuShown();
    if (!docked)
        dock(raw.head);
    for (int h = 0; h < 2; ++h) {
        // The runtime can still supply a valid hand while a fingertip is occluded.
        // Keep its glove visible, but require tracked gesture joints for interaction.
        displayHands[h] = raw.hands[h].skel;
        displayHands[h].valid &= focused && raw.hands[h].bare;
        if (displayHands[h].valid) fitHandRadii(displayHands[h]);
        hands[h] = displayHands[h];
        hands[h].valid &= !tracked || tracked[h];
    }
    const bool visiting = stop != Table;
    if (visiting) {
        out.hands[0] = out.hands[1] = {};   // the table's hands do not reach into a visit; the tools below do
        out.scoop = ScoopAction::Carry;
    }
    if (!focused) {
        loseFocus();
    } else if (transition > 0) {
        transition = std::max(0.f, transition - raw.dt);
        if (transition <= .10f && pending >= 0) {
            if (pending == Table || floorAvailable) land(g, Stop(pending), raw.head);
            pending = -1;
        }
    } else {
        const bool blocked = seedHand >= 0 || (!placing && stop == Table && (occupied(g,0) || occupied(g,1) || g.basketOpen || g.notesOpen));
        // An open menu stands where it opened. Only once the player has turned well away from it for a while does it
        // come round to where they are looking (so it is never lost); the hands-free care labels follow sooner.
        {
            vec3 bearing = board.p - raw.head.p;
            bearing.y = 0;
            const float distance = length(bearing);
            const bool away = distance > .70f || distance < .08f || dot(bearing, forwardOnFloor(raw.head)) < .34f * distance;
            awayFor = away ? awayFor + raw.dt : 0.f;
            const bool careStrip = g.dwellCare && visiting && stop == Bed && !menuShown();
            if (highlight < 0 && ((menuShown() || inspecting != kNoSpecies) ? awayFor > 1.6f : careStrip && away)) {
                dock(raw.head);
                cancel();
                awayFor = 0;
            }
        }
        // A menu left alone for half a minute folds away by itself.
        menuIdle = menuShown() && highlight < 0 && aimedButton < 0 ? menuIdle + raw.dt : 0.f;
        if (menuIdle > 30.f && kitPage != KitPage::Position) closeMenu();
        updateChip(raw, raw.dt);
        // A controller's menu button (or B / Y) opens and closes the menu during a visit; at the table they open the
        // lantern-post menu as they always have.
        for (int h = 0; h < 2; ++h) {
            const HandInput& in = raw.hands[h];
            const bool btn = in.valid && !in.bare && in.controllerSource && (in.menu || in.secondary);
            if (btn && !prevMenuBtn[h] && visiting && !placing) {
                if (menuShown()) closeMenu(); else openMenu(raw.head);
                coachControllers = true;
            }
            prevMenuBtn[h] = btn;
        }
        ThumbGesture::Result gesture[2];
        bool busy[2] = {};
        for (int h = 0; h < 2; ++h) {
            busy[h] = seedHand == h || (!visiting && occupied(g,h));
            if (hands[h].valid && stop == Bed && canPlant && !menuShown() &&
                length(view({readHand(hands[h], h == 1).pinchPoint, {}}).p - seedPosition(g)) * scale() < .060f)
                busy[h] = true;
            if (busy[h]) thumbs[h].reset();
            else gesture[h] = thumbs[h].update(hands[h], raw.dt);
        }
        int hit = -1, hand = -1;
        for (int h = 0; h < 2; ++h) {
            if (!hands[h].valid) {
                neutral[h] = false;
                continue;
            }
            const auto tip = hands[h].p[HJ_IndexTip];
            int target = -1;
            for (int id = 0; id < ButtonCount; ++id) {
                if (!visible(id) || (id == MenuChip && h == chipHand))
                    continue;
                const vec3 p = marker(id).inverseTransform(tip);
                const vec2 half = id == MenuChip ? vec2{.030f, .030f} : vec2{.065f, .030f};
                if (std::fabs(p.x) < half.x && std::fabs(p.y) < half.y && std::fabs(p.z) < .024f) {
                    target = id;
                    break;
                }
            }
            if (target < 0)
                neutral[h] = true;
            else if (blocked || busy[h] || thumbs[h].inContact() || gesture[h].tapped || readHand(hands[h], h == 1).pinch > .55f)
                neutral[h] = false;
            else if (neutral[h] && (owner < 0 || owner == h)) {
                hit = target;
                hand = h;
            }
        }
        // Looking at a label: a little larger than it is drawn, and larger still for the one already looked at, so a
        // glance that trembles off its edge does not lose it.
        auto labelAt = [&](const Pose& ray) {
            if (aimedButton >= 0 && visible(aimedButton) &&
                pointsAtButton(ray, marker(aimedButton), aimedButton == MenuChip ? vec2{.034f, .034f} : vec2{.074f, .034f}))
                return aimedButton;
            for (int id = 0; id < ButtonCount; ++id)
                if (visible(id) && pointsAtButton(ray, marker(id), id == MenuChip ? vec2{.026f, .026f} : vec2{.064f, .028f})) return id;
            return -1;
        };
        const int looked = labelAt(raw.selectionAim());
        const Selection aim = target(g, raw.selectionAim(), looked);
        aimedButton = looked;
        aimedSpecies = aim.species;
        aimedSoil = aim.soil;
        aimedPlant = aim.plant;
        aimedLantern = aim.lantern;
        if (aim.species != kNoSpecies || aim.soil || aim.plant >= 0 || aim.lantern) aimedAt = aim.at;
        bool clicked = false, selectedWorld = false;
        for (int h = 0; h < 2; ++h) {
            const auto& input = raw.hands[h];
            Selection selection;
            if (input.bare) {
                confirmArmed[h] = false;
                if (gesture[h].tipDown) latched[h] = aim;
                if (!gesture[h].tapped) continue;
                selection = latched[h];
                // A slow tap whose label went out of view as the fingertips met is still meant for it; one whose eyes
                // moved to another label since takes that one.
                if (selection.button < 0 && looked >= 0) selection.button = looked;
            } else {
                if (!input.controllerSource || !input.valid || !input.aimValid) { confirmArmed[h] = false; continue; }
                if (input.use < .32f) confirmArmed[h] = true;
                if (!confirmArmed[h] || input.use < .72f) continue;
                confirmArmed[h] = false;
                selection = target(g, input.aim, labelAt(input.aim));
            }
            if (hit >= 0 || blocked || busy[h]) continue;
            if (selection.button >= 0 && visible(selection.button)) {
                hit = selection.button;
                hand = h;
                clicked = true;
                break;
            }
            if (visiting) continue;   // in a visit the garden itself answers through the tools (workGarden)
            if (placingProp >= 0 && selection.soil) {
                placeProp(g, selection.at);
                selectedWorld = true;
            }
            if (selectedWorld) break;
        }
        // The separately enabled accessibility shortcut uses head direction only on care labels.
        const int headLabel = labelAt(raw.head);
        if (headLabel != gazeLatch) gazeLatch = -1;
        const bool dwell = g.dwellCare && !thumbs[0].inContact() && !thumbs[1].inContact() && (headLabel == Sow || headLabel == Water || headLabel == Clear);
        if (hit < 0 && !blocked && dwell && gazeLatch < 0 && !selectedWorld) {
            hit = headLabel;
            hand = 2;
        }
        const bool free = !menuShown() && !resting && inspecting == kNoSpecies;
        if (visiting && !resting && hit < 0 && (free || inspecting != kNoSpecies))
            navigate(g, raw, raw.dt, gesture);
        else { walkSpeed = 0; walkVel = {}; walkVelocity = {}; }
        if (hit != highlight || owner != hand) {
            highlight = hit;
            owner = hand;
            pressedFor = 0;
        }
        if (hit >= 0 && (clicked || (pressedFor += raw.dt) >= (hand == 2 ? dwellTime : pressTime))) {
            gazeLatch = headLabel;
            activate(g, hit, out);
            if (!placing)
                refreshCare(g);
        }
        // In a visit, with nothing of the menu up: the cultivator's tools work where the player looks.
        if (visiting && free && !blink() && highlight < 0 && aimedButton < 0) {
            workGarden(g, out, raw, gesture, busy);
            petFromAfar(g, out, raw, raw.dt);
            tend(g, raw);
            refreshCare(g);
        } else if (visiting) {
            pointerActive = false;
            pointerHint.clear();
            if (inspecting != kNoSpecies) petFromAfar(g, out, raw, raw.dt);
            if (!menuShown()) pointerDown = false;
        }
        updateCoach(g, raw, raw.dt);
    }
    out.head = view(raw.head);
    if (out.eyeAimValid) out.eyeAim = view(raw.eyeAim);
    if (!visiting && (wasInPanel || menuShown() || blink() || (highlight >= 0 && owner != 2) || !focused || out.seatedPlacement))
        out.hands[0] = out.hands[1] = {};
    if (visiting && (blink() || !focused)) out.hands[0] = out.hands[1] = {};
    return out;
}
