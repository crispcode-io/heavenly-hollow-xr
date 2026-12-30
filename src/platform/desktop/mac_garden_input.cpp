#include "platform/desktop/mac_garden_input.h"
#include "game/meshes.h"
#include "game/text.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr float kEmptyScoop = 1e-8f; // The simulation rounds a load this small to zero.
float strokePressure(float seconds) { return smoothstep(.08f, .78f, seconds); }
constexpr float kShortDigSeconds = 0.09f;
constexpr float kSquirtSeconds = 0.10f;
constexpr float kBedHoldSeconds = .24f;
constexpr float kBedPitch = -1.04f; // handle raised while the teeth or blade rest on the bed
constexpr float kBedDragSlop = .005f;

const char* words(const char* en, const char* zh) {
    return languageIsEnglish() ? en : zh;
}

// March through the actual height field, restricting the ray to the plot in x/z first.
bool soilHit(const Game& g, vec3 o, vec3 d, vec3& hit) {
    float start = 0, end = 4;
    auto clip = [&](float pos, float dir, float bound) {
        if (std::fabs(dir) < 0.00001f) return pos >= 0 && pos < bound;
        float a = -pos / dir, b = (bound - pos) / dir;
        if (a > b) std::swap(a, b);
        start = std::max(start, a);
        end = std::min(end, b);
        return start <= end;
    };
    if (!clip(o.x, d.x, g.sim.width()) || !clip(o.z, d.z, g.sim.depth())) return false;
    float prev = start;
    for (float t = start; t <= end + 0.003f; t += 0.003f) {
        const float at = std::min(t, end);
        vec3 p = o + d * at;
        p.x = clampf(p.x, 0.00001f, g.sim.width() - 0.00001f);
        p.z = clampf(p.z, 0.00001f, g.sim.depth() - 0.00001f);
        if (p.y <= g.sim.surfaceAt(p.x, p.z)) {
            float lo = prev, hi = at;
            for (int i = 0; i < 5; ++i) {
                const float m = (lo + hi) * 0.5f;
                const vec3 q = o + d * m;
                if (q.y > g.sim.surfaceAt(q.x, q.z))
                    lo = m;
                else
                    hi = m;
            }
            hit = o + d * hi;
            hit.x = p.x + d.x * (hi - at);
            hit.z = p.z + d.z * (hi - at);
            hit.x = clampf(hit.x, 0.00001f, g.sim.width() - 0.00001f);
            hit.z = clampf(hit.z, 0.00001f, g.sim.depth() - 0.00001f);
            hit.y = g.sim.surfaceAt(hit.x, hit.z);
            return true;
        }
        prev = at;
    }
    return false;
}

float rayObject(vec3 o, vec3 dir, vec3 center, float radius) {
    const float along = dot(center - o, dir);
    if (along < 0) return 10.f;
    const vec3 nearest = o + dir * along;
    const float radial = dot(center - nearest, center - nearest);
    if (radial > radius * radius) return 10.f;
    return along - std::sqrt(std::max(0.f, radius * radius - radial));
}

enum class CardHit { None, Body, Close, Notes };

CardHit hitCard(const Pose& pose, vec3 origin, vec3 direction, float maxDistance) {
    const vec3 local = pose.inverseTransform(origin);
    const vec3 ray = pose.q.conj().rotate(normalize(direction));
    if (std::abs(ray.z) < .0001f) return CardHit::None;
    const float t = -local.z / ray.z;
    if (t < 0 || t >= maxDistance) return CardHit::None;
    const vec3 at = local + ray * t;
    auto inside = [&](vec2 center, vec2 half) {
        return std::abs(at.x - center.x) <= half.x && std::abs(at.y - center.y) <= half.y;
    };
    if (!inside({}, {Game::kCNote.x * .5f, Game::kCNote.y * .5f})) return CardHit::None;
    if (inside(Game::cnoteCloseAt(), {.013f, .013f})) return CardHit::Close;
    if (inside(Game::cnoteMoreAt(), Game::kCNoteMoreHalf)) return CardHit::Notes;
    return CardHit::Body;
}

bool propAllowed(const Game& g, int kind) {
    if (kind < 0 || kind >= Prop::KindCount) return false;
    if (!g.lesson.active()) return g.opened(Unlock::Prop, kind);
    return (g.lesson.beat == Beat::Feed && kind == Prop::Cucumber) ||
           (g.lesson.beat == Beat::Home && kind == Prop::Umbrella);
}

const PlantedSeed* seedAt(const Game& g, vec3 at) {
    for (const PlantedSeed& seed : g.world.seeds)
        if (std::hypot(seed.x - at.x, seed.z - at.z) < 0.012f) return &seed;
    return nullptr;
}

int seedForPlant(DecorKind plant) {
    for (int k = 1; k < kSeedKinds; ++k) if (seedInfo(k).plant == plant) return k;
    return -1;
}

bool plantedAt(const Game& g, vec3 at) {
    if (g.world.plantOccupies(at.x,at.z)) return true;
    for (const Particle& p : g.particles.list)
        if (p.kind == PKind::Seed && p.inHole && std::hypot(p.p.x-at.x,p.p.z-at.z) < .012f) return true;
    return false;
}

std::string bedHint(int kind) {
    switch (SeedKind(kind)) {
        case SeedKind::Cactus: return words("Needs sand", "需要沙地");
        case SeedKind::Frostbloom: return words("Needs snow", "需要雪地");
        case SeedKind::Lotus: return words("Needs a pond", "需要池塘");
        case SeedKind::Rice: return words("Needs shallow water over dirt", "需要覆有浅水的泥土");
        case SeedKind::Reed: return words("Needs open wet ground", "需要湿润的空地");
        default: return words("Needs dirt · Use Ground to spread Dirt", "需要泥土 · 用地料袋铺土");
    }
}

std::string waterStatus(const Game& g, int kind, float x, float z, std::optional<PlantNeed>& hoverNeed) {
    const DecorKind plant = seedInfo(kind).plant;
    const PlantNeed need = g.world.plantNeedAt(g.sim, plant, x, z);
    hoverNeed = need;
    const char* status = nullptr;
    if (need == PlantNeed::Ground) return MacGardenInput::packetName(kind) + " · " + bedHint(kind);
    if (need == PlantNeed::Water) status = words("Needs water", "需要浇水");
    else if (plant == DecorKind::Cactus) status = words("Keep dry", "保持干燥");
    else if (plant == DecorKind::Frostbloom) status = words("Snow is enough", "有雪即可");
    else status = words("Watered", "水分充足");
    return MacGardenInput::packetName(kind) + " · " + status;
}

std::string seedHint(const Game& g, int kind, vec3 at, bool hole) {
    if (kind < 0) return {};
    if (g.lesson.active()) return words("Click the ring to sow a sunbell", "点击圆圈播下太阳铃花籽");
    const int lotus = int(SeedKind::Lotus), rice = int(SeedKind::Rice);
    if (const PlantedSeed* seed = seedAt(g, at)) {
        if (seed->inHole) return words("Planted · A sprout is on its way", "已种下 · 即将发芽");
        if (!seed->buried && seed->kind != lotus && seed->kind != rice)
            return words("Loose seed · Pick it up with Hand to plant it", "散落的种子 · 用手拿起后种下");
        if (!g.world.seedSuits(g.sim, seed->kind, seed->x, seed->z)) return MacGardenInput::plantCare(seed->kind);
        return words("The seed is taking root", "种子正在生根");
    }
    return std::string(hole ? words("Click to plant in this hole", "点击种入此穴") : words("Click to plant one seed", "点击种下一粒"))
         + " · " + MacGardenInput::plantCare(kind);
}

void placeProp(Game& g, Prop::Kind kind, vec3 at) {
    g.world.addProp(g.sim, kind, at.x, at.z);
    ++g.world.version;
    g.sound.hit(SoundEv::Drop, g.simToWorld(at));
}

bool offeringAllowed(const Game& g, const Visitor& v) {
    if (v.resident || v.fed || v.spirit >= 0.01f || v.state == Visitor::Watch || v.state == Visitor::Leaving ||
        !g.visitors.needFood) return false;
    if (mealOf(v.sp) == Meal::Slice) return propAllowed(g, Prop::Cucumber);
    return mealOf(v.sp) == Meal::Seed && g.opened(Unlock::Tool, Tool::Seeds) &&
           g.opened(Unlock::Seed, int(SeedKind::Sunbell));
}

void putOffering(Game& g, const Visitor& v) {
    const vec2 p = Game::feedSpot(v);
    const float x = clampf(p.x, 0.02f, g.sim.width() - 0.02f);
    const float z = clampf(p.y, 0.02f, g.sim.depth() - 0.02f);
    const vec3 at{x, g.sim.sandAt(x, z), z};
    if (mealOf(v.sp) == Meal::Slice) {
        for (const Prop& prop : g.world.props)
            if (prop.kind == Prop::Cucumber && !prop.held && length(prop.p - at) < 0.035f) return;
        placeProp(g, Prop::Cucumber, at);
    } else {
        for (const PlantedSeed& seed : g.world.seeds)
            if (!seed.buried && std::hypot(seed.x - x, seed.z - z) < 0.035f) return;
        g.world.addSeed(g.sim, x, z, int(SeedKind::Sunbell));
        g.sound.hit(SoundEv::Drop, g.simToWorld(at));
    }
}

const char* toolHint(int key, bool alt) {
    switch (key) {
        case 1:
            return alt ? words("Click to drop the dirt here", "点击此处放下泥土") : words("Click to dig · Hold to dig deeper", "点击挖土 · 按住挖得更深");
        case 2:
            return alt ? words("Mist here", "轻轻喷雾") : words("Click to squirt · Hold to keep spraying", "点击喷水 · 按住持续喷洒");
        case 3:
            return alt ? words("Stamp a sandcastle", "压出沙堡") : words("Fill the bucket", "装满沙桶");
        case 4:
            return words("Click for a seed hole · Drag to rake parallel grooves", "点击挖种穴 · 拖动耙出平行纹路");
        case 6:
            return words("Click for a seed hole · Hold or drag to flatten", "点击挖种穴 · 按住或拖动整平泥土");
        case 7:
            return words("Trim tall grass", "修剪高草");
        case 8:
            return words("Pour soil", "倒土");
        default:
            return words("Tap to pat the soil · Hold for a deeper impression", "轻点拍土 · 按住逐渐压深");
    }
}

void poseHand(HandInput& h, const Game& g, vec3 at, float grip) {
    h = {};
    h.valid = h.aimValid = true;
    h.grip = h.aim = {g.simToWorld(at), g.boxPose.q};
    h.grab = grip;
}

} // namespace

bool MacGardenInput::available(const Game& g, int key) {
    if (key == 0) return true;
    if (key < 1 || key > Game::kTools) return false;
    return g.lesson.active() ? (g.lessonTools & (1u << (key - 1))) != 0 : g.opened(Unlock::Tool, key - 1);
}

bool MacGardenInput::canOffer(const Game& g, const Visitor& v) { return offeringAllowed(g, v); }
void MacGardenInput::offer(Game& g, const Visitor& v) { putOffering(g, v); }

MacCreatureRequest MacGardenInput::takeCreatureRequest() {
    auto request = creatureRequest_;
    creatureRequest_ = {};
    return request;
}

void MacGardenInput::cancelStroke() {
    seedClicks_.clear();
    shaping_ = false;
    pointerCaptured_ = false;
    tapLeft_ = 0;
    digTime_ = 0;
}

bool MacGardenInput::choose(Game& g, int key) {
    if (!available(g, key)) return false;
    if (g.world.carriedSeed) {
        g.world.seeds.push_back(*g.world.carriedSeed);
        g.world.carriedSeed.reset();
    }
    if (g.pointerCarryingProp) {
        if (g.heldProp[1] >= 0) {
            Prop& prop = g.world.props[size_t(g.heldProp[1])];
            prop.p = liftFrom_;
            prop.held = false;
            g.heldProp[1] = -1;
            ++g.world.version;
        }
        g.pointerCarryingProp = false;
    }
    if (key == 0) g.cnote = {};
    cancelStroke();
    if (selectedTool != key || key == 0) gripNext_ = false;
    selectedProp = -1;
    selectedTool = key;
    if (key == Tool::Seeds + 1 && g.lesson.active()) selectedSeed = int(SeedKind::Sunbell);
    return true;
}

unsigned MacGardenInput::packetMask(const Game& g, int tool) {
    if (!available(g, tool)) return 0;
    if (tool == Tool::Sack + 1)
        return ((1u << int(GroundMaterial::Count)) - 1u) << kSeedKinds;
    if (tool != Tool::Seeds + 1) return 0;
    if (g.lesson.active()) return 1u << int(SeedKind::Sunbell);
    return ((1u << kSeedKinds) - 1u) & ~(1u << int(SeedKind::Grass));
}

int MacGardenInput::selectedPacket() const {
    return selectedTool == Tool::Sack + 1 ? kSeedKinds + int(groundMaterial) : selectedSeed;
}

std::string MacGardenInput::packetName(int packet) {
    if (packet < 0 || packet >= kPackets) return {};
    if (packet < kSeedKinds) {
        std::string name = tr(seedInfo(packet).name);
        for (size_t i = 1; i < name.size(); ++i)
            if (name[i] >= 'A' && name[i] <= 'Z') name[i] += 'a' - 'A';
        return name;
    }
    const char* labels[] = {words("Sand", "沙"), words("Snow", "雪"), words("Dirt", "泥土"),
                            words("Grass", "草坪"), words("Tall grass", "高草")};
    return labels[packet-kSeedKinds];
}

bool MacGardenInput::cyclePacket(Game& g, int step) {
    const unsigned choices = packetMask(g, selectedTool);
    if (!step || !choices) return false;
    int next = selectedPacket();
    for (int i = 0; i < kPackets; ++i) {
        next = (next + (step < 0 ? -1 : 1) + kPackets) % kPackets;
        if (choices & (1u << next)) return choosePacket(g, next);
    }
    return false;
}

bool MacGardenInput::chooseSeed(Game& g, int kind) {
    if (kind <= int(SeedKind::Grass) || kind >= kSeedKinds || !(packetMask(g, Tool::Seeds+1) & (1u << kind))) return false;
    choose(g, Tool::Seeds + 1);
    selectedSeed = kind;
    return true;
}

bool MacGardenInput::choosePacket(Game& g, int packet) {
    if (packet < 0 || packet >= kPackets || !(packetMask(g, selectedTool) & (1u << packet))) return false;
    if (selectedTool == Tool::Seeds + 1) return chooseSeed(g, packet);
    cancelStroke();
    groundMaterial = GroundMaterial(packet - kSeedKinds);
    return true;
}
std::string MacGardenInput::plantCare(int kind) {
    switch (SeedKind(kind)) {
        case SeedKind::Cucumber: return words("Keep dirt damp in daylight. Pick ripe cucumbers with Hand.", "保持泥土湿润，白天生长。用手采摘成熟黄瓜。");
        case SeedKind::Cactus: return words("Grows in dry sand", "在干燥沙地生长");
        case SeedKind::Frostbloom: return words("Grows in snow", "在雪地生长");
        case SeedKind::Reed: return words("Likes wet ground", "喜欢湿地");
        case SeedKind::Lotus: return words("Plant in a pond", "种在池塘里");
        case SeedKind::Rice: return words("Likes muddy, shallow water", "喜欢有泥的浅水");
        default: return words("Water the dirt. Watch for leaves in daylight.", "给泥土浇水，白天留意新叶。");
    }
}

std::string MacGardenInput::propName(int kind) {
    if (kind == Prop::Torch) return words("Lantern post", "灯笼柱");
    if (kind == Prop::Umbrella) return words("Garden parasol", "庭园遮阳伞");
    std::string name = Game::unlockName({Unlock::Prop, kind});
    for (size_t i = 1; i < name.size(); ++i)
        if (name[i] >= 'A' && name[i] <= 'Z') name[i] += 'a' - 'A';
    return name;
}

int MacGardenInput::propPrice(int kind) { return Game::propPrice(kind); }
bool MacGardenInput::stocked(const Game& g, int kind) { return g.stocksProp(kind); }

bool MacGardenInput::startPlacement(Game& g, int kind) {
    const bool supply = kind == Prop::Cucumber && propAllowed(g, kind);
    if (!supply && (!stocked(g, kind) || propPrice(kind) > g.lanternPoints)) return false;
    choose(g, 0);
    selectedProp = kind;
    shopErrorUntil_ = -1;
    return true;
}
void MacGardenInput::beginLesson() {
    introTime_ = 0;
}

void MacGardenInput::transferStep(Game& game, FrameInput& in) {
    HandInput& hand = in.hands[1];
    switch (transfer_) {
        case Transfer::Reach:
            poseHand(hand, game, liftFrom_, 0);
            transfer_ = Transfer::Grip;
            break;
        case Transfer::Grip:
            poseHand(hand, game, liftFrom_, 1);
            transfer_ = Transfer::Lift;
            liftTime_ = 0;
            break;
        case Transfer::Lift: {
            if (game.heldProp[1] != pickedIndex_ || pickedIndex_ < 0) {
                hand = {};
                transfer_ = Transfer::None;
                break;
            }
            liftTime_ += in.dt;
            const float u = clampf(liftTime_ / 0.30f, 0, 1);
            const vec3 at = lerp(liftFrom_, liftTo_, smoothstep(0.f, 1.f, u)) + vec3(0, 0.04f * std::sin(kPi * u), 0);
            poseHand(hand, game, at, 1);
            if (u >= 1) transfer_ = Transfer::Release;
            break;
        }
        case Transfer::Release:
            poseHand(hand, game, liftTo_, 0);
            transfer_ = Transfer::None;
            clearing_ = false;
            break;
        case Transfer::None:
            break;
    }
}

void MacGardenInput::workTool(Game& g, FrameInput& in, vec3 at, float yaw, bool active, bool alternate) {
    HandInput& h = in.hands[1];
    const int idx = selectedTool - 1;
    Tool& tool = g.tools[idx];
    if (tool.heldBy != 1) {
        // Bring a toolbar choice out of its basket, then use the ordinary pickup edge. This records the
        // same unlocks, first-grab hint, haptics and basket state as taking that tool with a controller.
        g.toolRecent[idx] = std::max(g.toolRecent[idx], 3.f);
        g.toolUsedAt[idx] = g.time + 1.f;
        if (g.basketOpen) g.openBasket(false);
        if (!g.toolOut(idx) || tool.appear < 0.55f || g.holding(1)) {
            h = {};
            gripNext_ = false;
            return;
        }
        h = {};
        h.valid = true;
        h.grip = tool.pose;
        h.grab = gripNext_ ? 1.f : 0.f;
        gripNext_ = !gripNext_;
        return;
    }
    gripNext_ = false;
    const float pressure = strokePressure(digTime_);
    driver_.heldTool = selectedTool;
    driver_.grabStage = 0;
    if (selectedTool <= 5 && tool.kind != Tool::Rake) {
        Mode mode = Carry;
        if (active) {
            switch (tool.kind) {
                case Tool::Scoop:
                    mode = alternate ? Pour : Dig;
                    break;
                case Tool::Bottle:
                    mode = alternate ? Mist : Jet;
                    break;
                case Tool::Bucket:
                    mode = alternate ? Stamp : Dig;
                    break;
                default:
                    break;
            }
        }
        // The shaft approaches from the player’s right, even after turning the garden.
        if (tool.kind == Tool::Scoop) {
            const vec3 back = g.boxPose.q.conj().rotate({std::sin(yaw+.46f),0,std::cos(yaw+.46f)});
            yaw = std::atan2(back.x, back.z);
        }
        driver_.drive(g, selectedTool, mode, at, yaw);
        if (tool.kind == Tool::Scoop && mode != Pour) {
            const bool cutting = mode == Dig;
            const float charge = cutting ? pressure : 0.f;
            // Enter on the leading edge, then lever the blade forward and under the soil.
            const float pitch = cutting ? lerpf(-.78f,-.55f,charge) : (tool.load > kEmptyScoop ? -.12f : -.64f);
            const quat tilt = quat::axisAngle({0,1,0},yaw) * quat::axisAngle({1,0,0},pitch);
            const vec3 bite{0,ToolGeo::kBowlYc-ToolGeo::kBowlR,ToolGeo::kBowlFront + .025f*charge};
            const float height = cutting ? -lerpf(.006f,.043f,charge) : .024f;
            at.y = (cutting ? tapSoil_.y : g.sim.sandAt(at.x,at.z)) + height;
            const Pose toolPose{g.simToWorld(at-tilt.rotate(bite)),g.boxPose.q*tilt};
            driver_.hand.grip = toolPose * Pose{{},quat::axisAngle({1,0,0},.6f)};
            if (cutting) {
                in.scoop = ScoopAction::Dig;
                cursorRadius = lerpf(.012f,.043f,charge);
                cursorWorld = g.simToWorld({at.x,g.sim.surfaceAt(at.x,at.z),at.z});
            }
        } else if (mode == Pour) {
            in.scoop = ScoopAction::Pour;
            // Dirt falls from the tipped lip. Put that point directly above the chosen destination.
            const Pose& grip = driver_.hand.grip;
            const quat tilt = g.worldToSimRot(grip.q * quat::axisAngle({1, 0, 0}, -0.6f));
            const vec3 lip = g.worldToSim(grip.p) + ToolGeo::lowestScoopRim(tilt);
            driver_.hand.grip.p += g.boxPose.q.rotate({at.x - lip.x, 0, at.z - lip.z});
        }
        if (tool.kind == Tool::Bottle && active) driver_.hand.use = alternate ? lerpf(.28f,.40f,pressure) : lerpf(.62f,1.f,pressure);
        if (tool.kind == Tool::Bucket && mode == Dig)
            driver_.hand.grip.p += g.boxPose.q.rotate({0, .018f * (1.f - pressure), 0});
        if (tool.kind == Tool::Seeds) tool.species = selectedSeed;
        h = driver_.hand;
        return;
    }
    // Place the active edge at its soil contact. shapeBed supplies the trailing contact when pulling.
    const bool bedTool = tool.kind == Tool::Hoe || tool.kind == Tool::Rake;
    const quat swivel = quat::axisAngle({0, 1, 0}, yaw);
    const float pitch = bedTool ? kBedPitch : tool.kind == Tool::Sack ? (active ? -1.95f : -1.25f) : 0.f;
    const quat q = swivel * quat::axisAngle({1,0,0}, pitch);
    vec3 local;
    Pose offset{{0, 0, 0}, quat::axisAngle({1, 0, 0}, -0.6f)};
    float elevation = active ? 0.005f : bedTool ? .020f : .10f;
    if (tool.kind == Tool::Hoe) {
        local = {0, ToolGeo::kHoeBladeY, ToolGeo::kHoeBladeZ};
        if (active) elevation = -0.006f;
    }
    if (tool.kind == Tool::Rake) {
        local = {0, ToolGeo::kRakeTineY, ToolGeo::kRakeHeadZ};
        if (active) elevation = -.003f;
    }
    if (tool.kind == Tool::Shears) local = {0, 0, -0.075f};
    if (tool.kind == Tool::Sack) {
        local = {0, 0.085f, 0};
        offset = {{0, -0.01f, -0.03f}, quat::axisAngle({1, 0, 0}, -1.25f)};
        elevation = 0.06f;
        in.groundMaterial = groundMaterial;
    }
    at.y = g.sim.sandAt(at.x, at.z) + elevation;
    const Pose intended{g.simToWorld(at - q.rotate(local)), g.boxPose.q * q};
    h = {};
    h.valid = true;
    h.grip = intended * offset.inverse();
    h.grab = 1;
    if (active) {
        if (tool.kind == Tool::Sack) h.use = lerpf(.43f, 1.f, pressure);
        if (tool.kind == Tool::Shears) h.use = lerpf(.38f, 1.f, pressure);
    }
}

void MacGardenInput::shapeBed(Game& g, FrameInput& in, vec3 hit, float yaw, bool down, bool pressed) {
    const bool hoe = selectedTool == Tool::Hoe + 1;
    hint = toolHint(selectedTool, false);
    const vec3 back = g.boxPose.q.conj().rotate({std::sin(yaw+.34f), 0, std::cos(yaw+.34f)});
    const float restYaw = std::atan2(back.x, back.z);
    if (pressed) {
        cancelStroke();
        pointerCaptured_ = true;
        tapSoil_ = strokeFrom_ = bedContact_ = hit;
        strokeYaw_ = restYaw;
        strokeTravel_ = 0;
        gripOffset_ = {};
    }
    if (!pointerCaptured_) {
        workTool(g, in, hit, restYaw, false, false);
        return;
    }
    if (down) digTime_ += in.dt;
    const float dx = hit.x - strokeFrom_.x, dz = hit.z - strokeFrom_.z;
    const float travel = std::hypot(dx, dz);
    shaping_ |= digTime_ >= kBedHoldSeconds || travel >= kBedDragSlop;
    if (!shaping_) {
        if (!down) {
            if (seedAt(g, tapSoil_)) hint = words("A seed is already here", "这里已经有种子了");
            else if (g.pokeSeedHole(tapSoil_.x, tapSoil_.z)) hint = words("Seed hole ready", "种穴挖好了");
            else hint = words("Try a patch of bare soil", "试试一片裸露的泥土");
            cancelStroke();
        }
        workTool(g, in, tapSoil_, strokeYaw_, !down, false);
        return;
    }

    // Tow the blade from the handle. Substepping the handle path lets the working end
    // round a corner instead of teleporting sideways and cutting a second set of tracks.
    const vec3 tip = hoe ? vec3{0,ToolGeo::kHoeBladeY,ToolGeo::kHoeBladeZ}
                         : vec3{0,ToolGeo::kRakeTineY,ToolGeo::kRakeHeadZ};
    const float reach = -toolScale * quat::axisAngle({1,0,0},kBedPitch).rotate(tip).z;
    // A tap aims the head. As the pull begins, transfer control to the grip gradually
    // so even a short swipe works the earth where the gardener first touched it.
    if (strokeTravel_ == 0 && travel > 0)
        gripOffset_ = {reach * dx / travel, reach * dz / travel};
    const int steps = std::max(1, int(std::ceil(travel / .003f)));
    const float contact = lerpf(.28f, 1.f, strokePressure(digTime_)) * std::max(in.dt / steps, std::min(.085f, travel / steps / .065f));
    float moved = 0;
    for (int step = 1; step <= steps; ++step) {
        vec3 grip = lerp(strokeFrom_,hit,float(step)/steps);
        strokeTravel_ += travel / steps;
        const float takeUp = std::max(0.f, 1.f - strokeTravel_ / (2 * reach));
        grip.x += gripOffset_.x * takeUp;
        grip.z += gripOffset_.y * takeUp;
        const vec2 pull{grip.x-bedContact_.x,grip.z-bedContact_.z};
        const float distance = std::hypot(pull.x,pull.y);
        if (distance > reach) {
            strokeYaw_ = std::atan2(pull.x,pull.y);
            bedContact_.x = grip.x - reach*pull.x/distance;
            bedContact_.z = grip.z - reach*pull.y/distance;
        } else if (travel > .0001f) {
            continue; // the handle pivots above the first contact before pulling the head
        }
        const vec2 axis{std::cos(strokeYaw_),-std::sin(strokeYaw_)};
        vec3 at = bedContact_;
        // Engage all the soil under the head, including the bottom of a hollow.
        // till and comb redistribute the material locally and respect bedrock.
        at.y = -g.sim.dx;
        if (hoe) {
            const vec3 across = vec3(axis.x, 0, axis.y) * ToolGeo::kHoeBladeHalf;
            moved += g.sim.till(at - across, at + across, .020f, kFlatBlade.data(), contact).cut;
        } else {
            constexpr float halfWidth = .5f * (ToolGeo::kRakeTines - 1) * ToolGeo::kRakeTineDx + .004f;
            moved += g.sim.comb(at, axis, halfWidth, .009f, -ToolGeo::kRakeTineY,
                                ToolGeo::kRakeTineDx, kGardenGrooves.data(), contact).cut;
        }
    }
    if (moved > 0) g.hearSand(moved / std::max(in.dt, .001f) / 5e-5f, hit);
    strokeFrom_ = hit;
    hint = hoe ? words("Flattening the bed", "正在整平花床") : words("Raking parallel grooves", "正在耙出平行纹路");
    bedContact_.y = g.sim.surfaceAt(bedContact_.x,bedContact_.z);
    cursorWorld = g.simToWorld(bedContact_);
    workTool(g, in, bedContact_, strokeYaw_, down, false);
    if (!down) cancelStroke();
}

void MacGardenInput::update(Game& g, FrameInput& in, const vec3& originWorld, const vec3& dirWorld, float cameraYaw,
                            bool down, bool pressed, bool alternate, bool blocked, bool enlargeCard) {
    in.scoop = ScoopAction::Carry;
    in.groundMaterial = groundMaterial;
    soilPicked = false;
    cursorRadius = selectedTool == Tool::Scoop + 1 ? .012f : .0156f;
    HandInput& hand = in.hands[1];
    hand = {};
    overGarden = false;
    hint.clear();
    plantStatus.clear();
    hoverNeed.reset();
    const Beat beat = g.lesson.beat;
    if (beat != lastBeat_) {
        int tool = -1;
        switch (beat) {
            case Beat::Dig:
                tool = 1;
                break;
            case Beat::Water:
                tool = 2;
                break;
            case Beat::Plant:
                tool = 5;
                selectedSeed = int(SeedKind::Sunbell);
                break;
            case Beat::Meet:
            case Beat::Feed:
            case Beat::Home:
            case Beat::Turn:
                tool = 0;
                break;
            default:
                break;
        }
        // A resumed lesson can publish its grant on the following game tick.
        if (tool < 0 || choose(g, tool)) lastBeat_ = beat;
    }
    if (g.phase != Phase::Playing) {
        transfer_ = Transfer::None;
        cancelStroke();
        return;
    }
    if (!available(g, selectedTool)) choose(g, 0);
    if (selectedProp >= 0 && !(selectedProp == Prop::Cucumber ? propAllowed(g, selectedProp) : stocked(g, selectedProp))) selectedProp = -1;

    if (beat == Beat::Intro) {
        if (!blocked && pressed) beginLesson();
        hint = words("Click to begin the First Lantern", "点击开始第一盏灯的教学");
        if (introTime_ >= 0 && g.lesson.introShow >= 0.6f) {
            const vec2 b = g.lesson.beginAt;
            const float depth = 0.013f - std::min(introTime_ * 0.17f, 0.025f);
            hand.valid = hand.aimValid = true;
            hand.aim = hand.grip = {g.lesson.introPose.transform({b.x, b.y, depth}), g.lesson.introPose.q};
            introTime_ += in.dt;
            if (introTime_ > 0.4f) introTime_ = -1;
        }
        return;
    }
    introTime_ = -1;
    if (transfer_ != Transfer::None) {
        hint = clearing_ ? words("Clearing the garden…", "正在清理花园…") : words("Moving the prop…", "正在移动摆件…");
        transferStep(g, in);
        return;
    }

    vec3 hit{};
    const vec3 o = g.worldToSim(originWorld);
    const vec3 d = normalize(g.boxPose.q.conj().rotate(dirWorld));
    overGarden = !blocked && length(dirWorld) > 0.001f && soilHit(g, o, d, hit);
    if (!blocked && !g.pointerCarryingProp && selectedProp < 0 && length(d) > .001f) {
        float closest = overGarden ? length(hit - o) + .002f : 10.f;
        const BorderLantern* lamp = nullptr;
        gardenBorderLanterns(g, lanterns_);
        for (const auto& candidate : lanterns_) {
            if (candidate.scale <= .01f) continue;
            float t = rayObject(o, d, candidate.center, candidate.scale * .017f);
            if (t < closest) { closest = t; lamp = &candidate; }
        }
        const int vi = g.cnote.appear > .01f ? g.cnoteVisitor() : -1;
        const CardHit card = vi >= 0 ? hitCard(g.cnote.pose, originWorld, dirWorld, closest) : CardHit::None;
        if (card != CardHit::None) {
            switch (card) {
                case CardHit::Close:
                    hint = words("Close card", "关闭卡片");
                    if (pressed) g.cnote = {};
                    break;
                case CardHit::Notes:
                case CardHit::Body:
                    hint = card == CardHit::Notes ? tr("cn.more") : words("Double-click to read", "双击放大阅读");
                    if (pressed && (card == CardHit::Notes || enlargeCard))
                        creatureRequest_ = {card == CardHit::Notes ? MacCreaturePage::Notes : MacCreaturePage::Profile,
                                            macCreatureProfile(g, g.visitors.list[size_t(vi)])};
                    break;
                case CardHit::None: break;
            }
        } else if (lamp) {
            hint = words("Click to see who owns this lantern", "点击查看灯笼的主人");
            if (pressed) creatureRequest_ = {MacCreaturePage::Profile, macLanternOwner(g, *lamp)};
        }
        if (card != CardHit::None || lamp) {
            cancelStroke();
            overGarden = false;
            if (selectedTool > 0) workTool(g, in, lastSoil_, cameraYaw, false, false);
            return;
        }
    }
    // Kuro on his plank (or the sill): with the hand, hold to stroke him; he purrs (Game::updateKuroPet).
    if (!blocked && selectedTool == 0 && selectedProp < 0 && !g.pointerCarryingProp && length(dirWorld) > .001f) {
        float tk = 0;
        vec3 soilHitW{};
        const bool soil = soilHit(g, o, d, soilHitW);
        const float soilT = soil ? length(g.simToWorld(soilHitW) - originWorld) : 1e9f;
        if (g.kuroUnder(originWorld, normalize(dirWorld), tk) && tk < soilT) {
            hint = words("Kuro · Hold to pet him", "黑猫库洛 · 按住抚摸");
            if (pressed) { pointerCaptured_ = true; petTime_ = 0; }
            if (down && pointerCaptured_) {
                petTime_ += in.dt;
                const vec3 back = g.kuroPet.body + vec3(0, g.kuroPet.reach * 0.35f, 0);
                hand = {};
                hand.valid = hand.aimValid = true;
                hand.grip = hand.aim = {back + vec3(.012f * std::sin(4.f * petTime_), 0, .012f * std::cos(4.f * petTime_)), g.boxPose.q};
                hint = words("Kuro purrs", "库洛发出呼噜声");
            }
            if (!down) pointerCaptured_ = false;
            overGarden = false;
            return;
        }
    }
    // A Watch visitor waits just outside the stone rim, where there is no soil beneath the pointer.
    const bool inspect = !blocked && length(d) > .001f && selectedTool == 0 && selectedProp < 0 && !g.pointerCarryingProp;
    float closest = overGarden ? length(hit - o) + .012f : 10.f;
    int vi = -1;
    if (inspect) {
        for (int i = 0; i < int(g.visitors.list.size()); ++i) {
            const Visitor& v = g.visitors.list[i];
            if (v.gone || v.state == Visitor::Leaving || v.state == Visitor::OnHand) continue;
            const float h = speciesDef(v.sp).height * v.size;
            const float t = rayObject(o, d, v.p + vec3(0, h * 0.5f, 0), std::max(0.012f, h * 0.63f));
            if (t < closest) {
                closest = t;
                vi = i;
            }
        }
    }
    if (overGarden) {
        cursorWorld = g.simToWorld(hit);
        lastSoil_ = hit;
    } else if (vi >= 0 && (beat == Beat::Off || beat == Beat::Meet || beat == Beat::Handoff)) {
        hit = g.visitors.list[size_t(vi)].p;
    } else {
        if (selectedTool == Tool::Seeds + 1 && !g.lesson.active())
            hint = words("Choose a packet, then plant one seed in the garden", "选好种子包，再到花园播下一粒种子");
        // A camera drag or HUD press must never resume a soil stroke on re-entry.
        cancelStroke();
        if (selectedTool > 0)
            workTool(g, in, lastSoil_, cameraYaw, false, false);
        return;
    }

    if (g.world.carriedSeed && selectedTool == 0 && overGarden) {
        const int kind = g.world.carriedSeed->kind;
        g.world.carriedSeedPos = hit + vec3(0,.035f,0);
        vec3 at = hit, hole;
        if (!alternate && g.seedHoleNear(at.x,at.z,.020f,hole)) at = hole;
        const bool plant = !alternate && g.world.canSowAt(g.sim,kind,at.x,at.z);
        hint = packetName(kind) + " · ";
        if (plant) hint += words("Click to plant", "点击种下");
        else if (alternate) hint += words("Click to drop loose", "点击放下散籽");
        else hint += bedHint(kind) + words(" · Click to set down loose", " · 点击放下散籽");
        if (pressed && plant && plantedAt(g,at)) hint = words("Already planted · Choose another spot", "这里已经种好了 · 试试另一个位置");
        else if (pressed) {
            g.world.addSeed(g.sim,at.x,at.z,kind,plant);
            g.world.carriedSeed.reset();
            g.sound.hit(SoundEv::Plop,g.simToWorld(at));
        }
        cancelStroke();
        return;
    }
    if (g.pointerCarryingProp) {
        const int index = g.heldProp[1];
        if (index < 0) { g.pointerCarryingProp = false; return; }
        Prop& prop = g.world.props[size_t(index)];
        prop.p = hit + vec3(0,.045f,0);
        hint = propName(prop.kind) + words(" · Click to place", " · 点击放置");
        if (pressed) {
            const Prop placement = g.world.previewProp(g.sim,prop.kind,hit.x,hit.z);
            prop.p = placement.p;
            prop.anchor = {placement.p.x,placement.p.z};
            prop.v = {};
            prop.held = false;
            g.pointerCarryingProp = false;
            g.heldProp[1] = -1;
            ++g.world.version;
            g.sound.hit(SoundEv::Drop,g.simToWorld(prop.p));
        }
        cancelStroke();
        return;
    }

    if (beat == Beat::Feed || beat == Beat::Home) {
        const bool food = beat == Beat::Feed;
        const bool outlined = std::hypot(hit.x - g.lesson.outline.x, hit.z - g.lesson.outline.y) <= 0.060f;
        hint = food ? words("Click the outline to offer a cucumber", "点击轮廓放下黄瓜片")
                    : words("Click the outline to place a parasol", "点击轮廓放置遮阳伞");
        if (pressed && outlined) {
            const auto kind = food ? Prop::Cucumber : Prop::Umbrella;
            // The lesson puts one kind in its tray. Its own visitor, eating and settling timers
            // observe the prop placed here, exactly as when it is carried out with a hand.
            if (std::any_of(g.propTray.begin(), g.propTray.end(),
                            [&](const Game::TrayProp& p) { return p.kind == kind; })) {
                const auto outline = g.lesson.outline;
                const vec3 spot{outline.x, g.sim.sandAt(outline.x, outline.y), outline.y};
                bool already = std::any_of(g.world.props.begin(), g.world.props.end(), [&](const Prop& p) {
                    return p.kind == kind && !p.held && length(p.p - spot) < 0.018f;
                });
                if (!already) placeProp(g, kind, spot);
                selectedProp = -1;
            }
        }
        return;
    }
    if (beat == Beat::Turn) {
        hint = words("Click the garden to turn it", "点击花园以旋转");
        if (pressed) g.turnBy(1);
        return;
    }
    if (selectedProp >= 0) {
        const auto kind = Prop::Kind(selectedProp);
        const int cost = kind == Prop::Cucumber ? 0 : propPrice(kind);
        hint = propName(selectedProp);
        hint += cost ? " · " + std::to_string(cost) + words(" pts · Click to buy and place", " 点 · 点击购买并放置")
                     : words(" · Click to place", " · 点击放置");
        if (g.world.props.size() >= 499) {
            hint = words("This garden is full.", "花园已满。");
            return;
        }
        if (cost > g.lanternPoints) {
            hint = words("Earn another lantern to buy this prop.", "点亮更多灯笼即可购买这件摆设。");
            return;
        }
        if (g.time < shopErrorUntil_) hint = words("Couldn’t save your purchase. Click to try again.", "无法保存购买记录。点击重试。");
        if (pressed) {
            if (!g.purchaseProp(kind, hit)) {
                shopErrorUntil_ = g.time + 3.f;
                return;
            }
            selectedProp = -1;
        }
        return;
    }

    Decor* hoveredPlant = nullptr;
    float plantDistance = length(hit-o) + .012f;
    if (!g.lesson.active()) {
        for (Decor& plant : g.world.decor) {
            if (plant.state != 0 || !isGardenPlant(DecorKind(plant.kind))) continue;
            float height = 0;
            decorModel(plant,false,height);
            const float radius = plantStage(plant) > 1 ? .031f : .015f;
            const vec3 base{plant.x,g.sim.surfaceAt(plant.x,plant.z),plant.z};
            float t = rayObject(o,d,base + vec3(0,.008f,0),radius);
            if (height > .02f) t = std::min(t,rayObject(o,d,base+vec3(0,height*.65f,0),std::min(.07f,height*.48f)));
            if (t < plantDistance) { hoveredPlant = &plant; plantDistance = t; }
        }
        if (hoveredPlant) {
            const int k = seedForPlant(DecorKind(hoveredPlant->kind));
            if (k >= 0) plantStatus = waterStatus(g,k,hoveredPlant->x,hoveredPlant->z,hoverNeed);
        } else if (const PlantedSeed* seed = seedAt(g,hit); seed && (seed->inHole || seed->buried))
            plantStatus = waterStatus(g,seed->kind,seed->x,seed->z,hoverNeed);
    }
    if (selectedTool == Tool::Hoe + 1 || selectedTool == Tool::Rake + 1) {
        shapeBed(g, in, hit, cameraYaw, down, pressed);
        return;
    }
    if (pressed) {
        tapSoil_ = pressSurface_ = hit;
        const bool scoop = selectedTool == Tool::Scoop + 1;
        // Decide once, before digging changes the load. The next press can pour it.
        tapAlternate_ = alternate || (scoop && g.tools[Tool::Scoop].load > kEmptyScoop);
        pointerCaptured_ = true;
        digTime_ = 0;
        tapLeft_ = scoop ? kShortDigSeconds : selectedTool == Tool::Bottle + 1 ? kSquirtSeconds : selectedTool == Tool::Sack + 1 ? .12f : .065f;
    }
    if (down && pointerCaptured_) digTime_ += in.dt;
    if (selectedTool > 0) {
        const Tool& tool = g.tools[selectedTool - 1];
        const bool scoop = tool.kind == Tool::Scoop;
        const bool loaded = scoop && tool.load > kEmptyScoop;
        const bool pouring = pointerCaptured_ && scoop && tapAlternate_;
        bool active = pointerCaptured_ && (pouring ? loaded : down || tapLeft_ > 0);
        vec3 at = pouring || (active && (!down || scoop)) ? tapSoil_ : hit;
        const bool usingAlternate = tool.kind != Tool::Seeds && (pointerCaptured_ ? tapAlternate_ : alternate);
        // The shared pickup animates the tool from the basket. Keep a quick click queued
        // until the tool reaches the pointer so a seed cannot fall from the shelf in transit.
        const bool ready = tool.heldBy == 1 && tool.holdBlend >= 1.f;
        if (tool.kind == Tool::Seeds) {
            const int kind = g.lesson.active() ? int(SeedKind::Sunbell) : selectedSeed;
            if (pressed) seedClicks_.push_back({hit, alternate && !g.lesson.active()});
            const bool loose = seedClicks_.empty() ? alternate : seedClicks_.front().loose;
            if (!seedClicks_.empty()) at = seedClicks_.front().at;
            vec3 hole;
            const bool aimedHole = !loose && !g.lesson.active() && g.seedHoleNear(at.x,at.z,.020f,hole);
            if (aimedHole) at = hole;
            const bool plant = !g.lesson.active() && !loose;
            const bool invalidBed = plant && !g.world.canSowAt(g.sim,kind,at.x,at.z);
            hint = loose ? words("Drop one loose seed for wildlife", "撒下一粒种子喂访客") : seedHint(g, kind, at, aimedHole);
            if (invalidBed) hint = bedHint(kind) + words(" · Hand can move a loose seed", " · 可用手移动散籽");
            if (ready && !seedClicks_.empty()) {
                seedClicks_.pop_front();
                const bool occupied = plant && plantedAt(g,at);
                if (occupied) hint = words("Already planted · Choose another spot", "这里已经种好了 · 试试另一个位置");
                else {
                    Particle seed{};
                    seed.kind = PKind::Seed;
                    seed.tag = uint8_t(kind);
                    seed.inHole = plant && !invalidBed; // the pouch nestles one seed into the soil, even without a prepared hole
                    seed.p = {at.x,g.sim.surfaceAt(at.x,at.z)+.045f,at.z};
                    seed.v = {0,-.05f,0};
                    seed.life = 3;
                    seed.size = .0075f;
                    const Rgba c = seedInfo(kind).colour;
                    seed.rgba = uint32_t(c.r) | (uint32_t(c.g)<<8) | (uint32_t(c.b)<<16) | 0xff000000u;
                    g.particles.spawn(seed);
                    g.sound.hit(SoundEv::Plop, g.simToWorld(seed.p));
                    if (seed.inHole) hint = words("Planted · Watch for a sprout", "已播种 · 留意嫩芽");
                }
            }
            // Each physical press supplied exactly one seed. Holding cannot retrigger the pouch.
            active = false;
        } else {
            hint = tool.kind == Tool::Sack ? words("Click to sprinkle · Hold and drag to spread", "点击撒下一撮 · 按住拖动铺开") : toolHint(selectedTool, alternate || loaded);
            if (tool.kind == Tool::Sack && (groundMaterial == GroundMaterial::Grass || groundMaterial == GroundMaterial::TallGrass) &&
                g.sim.dirtAt(at.x,at.z) < .5f)
                hint = words("Grass grows on dirt · Spread Dirt here first", "草在泥土上生长 · 先铺一层泥土");
            if (active && down && scoop && !usingAlternate)
                hint = words("Digging · Lift, then click to drop the dirt", "正在挖土 · 松开后点击放下泥土");
            if (tool.kind == Tool::Scoop && !g.lesson.active()) {
                const PlantedSeed* seed = seedAt(g, at);
                if (seed && !seed->inHole && !seed->buried && seed->kind != int(SeedKind::Lotus) && seed->kind != int(SeedKind::Rice))
                    hint = loaded ? words("Click to cover the seed with soil", "点击给种子盖上一层土")
                                  : words("Dig beside the seed, then click here to cover it", "在种子旁边挖土，再点击这里给种子盖土");
            }
        }
        workTool(g, in, at, cameraYaw, active && ready, usingAlternate);
        if (ready) tapLeft_ = std::max(0.f, tapLeft_ - in.dt);
        if (pouring ? !loaded : !down && tapLeft_ == 0) pointerCaptured_ = false;
        return;
    }

    int pi = -1;
    for (int i = 0; overGarden && i < int(g.world.props.size()); ++i) {
        const Prop& p = g.world.props[i];
        if (p.held) continue;
        float r = std::max(0.014f, p.radius);
        if (isMess(p.variant)) r = p.variant == kBigStoneVariant ? 0.045f : p.variant == kChipVariant ? 0.016f : 0.030f;
        if (p.kind == Prop::HollowLog || p.kind == Prop::Hut) r = 0.044f;
        if (p.kind == Prop::Umbrella) r = 0.050f;
        const float lift = p.kind == Prop::Umbrella ? 0.080f : r * 0.32f;
        const float t = rayObject(o, d, p.p + vec3(0, lift, 0), r);
        if (t < closest) {
            closest = t;
            vi = -1;
            pi = i;
        }
    }
    if (vi >= 0 || pi >= 0) {
        plantStatus.clear();
        hoverNeed.reset();
    }
    if (vi >= 0) {
        Visitor& v = g.visitors.list[vi];
        const auto& def = speciesDef(v.sp);
        const vec3 body = v.p + vec3(0, def.height * v.size * 0.50f, 0);
        const std::string name = tr(def.text.c_str());
        const bool canPet =
            v.spirit < 0.5f && (v.state == Visitor::Idle || v.state == Visitor::Eat || v.state == Visitor::Wander);
        const bool canOffer = offeringAllowed(g, v);
        const bool profileOpen = g.cnoteVisitor() == vi;
        hint = name + (profileOpen ? words(" · Click to close profile", " · 点击关闭档案")
                                   : words(" · Click to inspect", " · 点击查看"));
        if (v.petCool > 0)
            hint += words(" · Enjoyed your petting", " · 很喜欢你的抚摸");
        else if (canPet)
            hint += words(" · Hold to pet", " · 按住抚摸");
        if (canOffer) hint += words(" · Shift-click to feed", " · Shift+点击喂食");
        // A cursor can jump across the plot in one frame. Hovering or inspecting is
        // visual only; emitting a controller at that instant would startle the creature.
        if (pressed) {
            pressSpecies_ = v.sp;
            petTime_ = 0;
            tapLeft_ = 0;
            if (alternate && canOffer) {
                putOffering(g, v);
                pressSpecies_ = kNoSpecies;
                return;
            }
            if (profileOpen)
                g.cnote = {};
            else {
                g.cnote = {};
                g.cnote.sp = v.sp;
                g.cnote.at = v.p;
                v.cheer = 1;
                g.sound.hit(SoundEv::Chime, g.simToWorld(body));
            }
        }
        if (down && pointerCaptured_ && canPet && pressSpecies_ == v.sp) {
            petTime_ += in.dt;
            if (petTime_ > 0.22f) {
                // A circular stroke has finite, gentle velocity even at its turning points.
                vec3 top = v.p + vec3(0, def.height * v.size + def.hover + 0.012f, 0);
                poseHand(hand, g, top + vec3(0.012f * std::sin(4.f * petTime_), 0, 0.012f * std::cos(4.f * petTime_)), 0);
            }
        }
        return;
    }
    if (pressSpecies_ != kNoSpecies && !pressed) pointerCaptured_ = false;
    pressSpecies_ = kNoSpecies;
    if (pi >= 0) {
        const Prop& p = g.world.props[pi];
        const bool mess = isMess(p.variant);
        hint = mess ? (p.kind == Prop::HollowLog ? words("Click to clear the log", "点击清除枯木")
                                                 : words("Click to clear the stone", "点击清除石块"))
                    : isProduce(p.kind) ? propName(p.kind) + words(" · Click to pick up", " · 点击拿起") : words("Click to move this prop", "点击移动摆件");
        if (pressed) {
            if (!mess) {
                // Claim exactly the item under the pointer, including a small fruit beside a tool.
                liftFrom_ = p.p;
                g.world.props[size_t(pi)].held = true;
                g.heldProp[1] = pi;
                g.pointerCarryingProp = true;
                ++g.world.version;
                g.sound.hit(SoundEv::Grab,g.simToWorld(p.p));
                cancelStroke();
                return;
            }
            clearing_ = true;
            pickedIndex_ = pi;
            liftFrom_ = p.p + vec3(0, 0.014f, 0);
            liftTo_ = {p.p.x, g.sim.sandAt(p.p.x, p.p.z) + 0.08f, g.sim.depth() + 0.09f};
            transfer_ = Transfer::Reach;
            transferStep(g, in);
        }
        return;
    }
    if (const PlantedSeed* seed = seedAt(g,hit)) {
        if (!seed->inHole && !seed->buried) {
            hint = packetName(seed->kind) + words(" · Click to pick up", " · 点击拿起");
            if (pressed) {
                const auto index = seed - g.world.seeds.data();
                g.world.carriedSeed = *seed;
                g.world.carriedSeedPos = hit + vec3(0,.035f,0);
                g.world.seeds.erase(g.world.seeds.begin()+index);
                g.sound.hit(SoundEv::Drop,g.simToWorld(hit));
            }
        } else hint = words("Taking root", "正在生根");
        cancelStroke();
        return;
    }
    if (hoveredPlant) {
        const Prop::Kind fruit = ripeProduce(*hoveredPlant);
        hint = fruit == Prop::KindCount ? words("Growing here", "正在这里生长") :
               propName(fruit) + words(" · Click to harvest", " · 点击采收");
        if (pressed && fruit != Prop::KindCount && g.world.props.size() < 499) {
            const float x = hoveredPlant->x + (hoveredPlant->x < g.sim.width()*.5f ? .04f : -.04f);
            placeProp(g,fruit,{x,g.sim.surfaceAt(x,hoveredPlant->z),hoveredPlant->z});
            hoveredPlant->grow = .55f;
        }
        cancelStroke();
        return;
    }
    if (g.overgrown && g.sim.grassAt(hit.x, hit.z) > 0.5f) {
        hint = words("Click to pull weeds", "点击拔草");
        if (pressed) poseHand(hand, g, {hit.x, g.sim.sandAt(hit.x, hit.z) + 0.004f, hit.z}, 1.f);
        pointerCaptured_ = false;
        tapLeft_ = 0;
        return;
    }
    if (handSelectsSoil && beat != Beat::Meet) {
        hint = words("Tap to work this patch", "轻点选择这块地");
        if (pressed) { soilPicked = true; soilPickedAt = hit; }
        pointerCaptured_ = false;
        tapLeft_ = 0;
        return;
    }
    if (beat == Beat::Meet)
        hint = words("Watch Pottle meet your flower", "看看小蜗牛如何遇见你的花");
    else
        hint = toolHint(0, false);
    driver_.heldTool = 0;
    driver_.grabStage = 0;
    const bool poke = pointerCaptured_ && (down || tapLeft_ > 0);
    if (poke) {
        const vec3 at = down ? hit : tapSoil_;
        if (std::hypot(at.x - pressSurface_.x, at.z - pressSurface_.z) > .007f) pressSurface_ = at;
        driver_.drive(g, 0, Poke, at, cameraYaw);
        hand = driver_.hand;
        // Start with the round pad barely touching. Reference the pre-stroke surface so a stationary
        // hand cannot follow its own dent all the way to the floor.
        hand.aim.p = g.simToWorld({at.x, pressSurface_.y + .008f - lerpf(.0025f,.011f,strokePressure(digTime_)), at.z});
        hand.grip.p = hand.aim.p + vec3(0,.03f,.05f);
    }
    tapLeft_ = std::max(0.f, tapLeft_ - in.dt);
    if (!down && tapLeft_ == 0) pointerCaptured_ = false;
}
