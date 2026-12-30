// Exercise the native XR garden with direct joints, relaxed hands, a controller and gaze dwell.
#include "core/log.h"
#include "game/demo.h"
#include "game/garden_walk.h"
#include "game/garden_lanterns.h"
#include <chrono>
#include <filesystem>
#include <memory>

int checkThumbNavigation(Game&, GardenWalk, FrameInput, int&);

int runGardenWalkCheck() {
    JobPool pool;
    pool.start(2);
    Game g;
    g.setPlot(0);
    g.freshGarden = true;
    g.init(&pool, true, {{0, .72f, 0}, quat()}, GameMode::Sandbox, Layout::Garden);
    g.daySpeed = 0;
    g.weatherForce = 0;
    g.timeOfDay = 13;
    GardenWalk walk;
    FrameInput raw;
    raw.dt = 1.f / 72;
    raw.hasTrackedFloor = true;
    raw.trackingFloorY = .08f;
    raw.head = {{0, 1.18f, .33f}, quat()};
    int ok = 0, failed = 0;
    auto check = [&](bool passed, const char* desc) {
        if (passed)
            ++ok;
        else
            ++failed;
        LOGI("gardenwalk: %s %s", passed ? "PASS" : "FAIL", desc);
    };
    auto frame = [&](bool focus = true) {
        raw.time += raw.dt;
        auto out = walk.update(g, raw, focus);
        Haptics hp;
        if (!walk.resting) {
            g.update(out, hp);
            g.stepSim(raw.dt);
        }
        return out;
    };
    auto wait = [&](int n) {
        while (n-- > 0)
            frame();
    };
    auto touch = [&](int h, vec3 at, bool pinch = false) {
        float curl[5] = {};
        auto sk = makeHand({{}, quat()}, h == 1, curl);
        const vec3 offset = at - sk.p[HJ_IndexTip];
        for (auto& joint : sk.p)
            joint += offset;
        if (pinch)
            sk.p[HJ_ThumbTip] = at + vec3{.008f, 0, 0};
        auto& hand = raw.hands[h];
        hand.valid = hand.bare = sk.valid = true;
        hand.skel = sk;
        hand.grip = gripFromHand(sk, h == 1);
    };
    auto clear = [&](int h) {
        touch(h, raw.head.p + vec3{h ? .30f : -.30f, -.22f, -.15f});
        frame();
    };
    auto press = [&](int h, int id) {
        clear(h);
        touch(h, walk.marker(id).p);
        wait(int(GardenWalk::pressTime * 72.f) + 5);   // a fingertip rests on the label a moment
        clear(h);
    };
    // Seed only the fixture. Merely looking around a customer's garden must never populate or clear it.
    wait(500);
    // Exercise initialization a second time so the snapshots bracket only the visit setup.
    walk = GardenWalk{};
    auto props = g.world.props.size(), plants = g.world.decor.size(), visitors = g.visitors.list.size();
    auto version = g.sim.grassVersion;
    const auto dirt = g.sim.dirt;
    walk.prepareGarden(g);
    check(g.world.props.size() == props && g.world.decor.size() == plants && g.visitors.list.size() == visitors &&
              g.sim.dirt == dirt && g.sim.grassVersion == version,
          "opening a visit preserves the player's terrain, props, plants and residents");
    g.visitors.placeResident(speciesByKey("snail"), g.sim, {.66f * g.sim.width(), .46f * g.sim.depth()}, .35f);
    // Water the test bed so the ordinary growth rule can advance.
    for (int j = 0; j < g.sim.nz; ++j)
        for (int i = 0; i < g.sim.nx; ++i) {
            if (std::hypot((i + .5f) * g.sim.dx - walk.bed.x, (j + .5f) * g.sim.dx - walk.bed.y) < .035f)
                g.sim.m[g.sim.idx(i, j)] = .85f;
        }
    g.sim.wakeAll();
    wait(500);
    check(walk.ready && walk.stop == GardenWalk::Table, "the player starts in the current tabletop garden");
    {
        int shown = 0;
        for (int id = 0; id < GardenWalk::ButtonCount; ++id) shown += walk.visible(id) ? 1 : 0;
        check(shown == 0 && !walk.menuShown(), "nothing of the visit's menu floats in front of the player until asked for");
    }
    // VISIT on the tabletop's lantern-post menu asks for the trail map; here the menu's first page is opened directly.
    walk.openMenu(raw.head);
    frame();
    check(walk.menuShown() && walk.visible(GardenWalk::Map) && walk.visible(GardenWalk::CloseMenu),
          "the menu opens on request with a way to close it");
    touch(1, walk.marker(GardenWalk::Map).p, true);
    wait(25);
    check(!walk.open, "hand acquired on top of the map cannot activate it");
    clear(1);
    touch(1, walk.marker(GardenWalk::Map).p, true);
    wait(25);
    check(!walk.open, "a closed pinch over the badge cannot be mistaken for travel");
    clear(1);
    g.tools[Tool::Bottle].heldBy = 1;
    touch(1, walk.marker(GardenWalk::Map).p, true);
    for (int n = 0; n < 24; ++n)
        walk.update(g, raw, true);
    check(!walk.open, "held bottle keeps navigation locked while the trigger finger moves");
    g.tools[Tool::Bottle].heldBy = -1;
    clear(1);
    touch(1, walk.marker(GardenWalk::Map).p);
    wait(7);
    raw.hands[1] = {};
    frame();
    touch(1, walk.marker(GardenWalk::Map).p);
    wait(22);
    check(!walk.open, "tracking loss cancels partial contact and reacquiring over the badge does not press it");
    clear(1);
    touch(1, walk.marker(GardenWalk::Map).p);
    const bool obscuredTip[2] = {true, false};
    for (int i=0; i<30; ++i) walk.update(g,raw,true,obscuredTip);
    check(walk.shownHand(1).valid && !walk.open && walk.highlight < 0,
          "a valid glove stays visible through inferred fingertip positions without pressing a label");
    clear(1);
    press(0, GardenWalk::Map);
    check(walk.open, "one left index finger opens the trail map");
    touch(0, walk.marker(GardenWalk::Bed).p);
    wait(8);
    frame(false);
    clear(0);
    check(!walk.open && walk.stop == GardenWalk::Table, "focus loss cancels pending travel");
    check(!walk.menuShown(), "and folds the menu away");
    walk.openMenu(raw.head);
    press(0, GardenWalk::Map);
    raw.hasTrackedFloor = false;
    frame();
    check(!walk.visible(GardenWalk::Bed) && walk.stop == GardenWalk::Table,
          "a head-relative tracking origin cannot enter a floor-level visit");
    raw.hasTrackedFloor = true;
    frame();
    press(0, GardenWalk::Bed);
    wait(20);
    check(!walk.open && walk.stop == GardenWalk::Bed, "left hand enters the cucumber bed after a blink");
    {
        GardenWalk kit = walk;
        FrameInput in = raw;
        in.hands[0] = in.hands[1] = {};
        auto tick = [&]() {
            auto o = kit.update(g,in,true);
            Haptics hp;
            g.update(o, hp);
            g.stepSim(in.dt);
        };
        auto menu = [&]() { if (!kit.menuShown()) { kit.openMenu(in.head); tick(); } };
        auto trigger = [&](Pose aim) {
            auto& hand = in.hands[0];
            hand.valid = hand.aimValid = true;
            hand.grip.p = in.head.p + vec3{-.16f,-.32f,-.07f};
            hand.aim = aim;
            hand.use = 0; tick();
            hand.use = 1; tick();
            hand = {}; tick();
        };
        auto select = [&](int id) {
            const vec3 palm = in.head.p + vec3{-.16f,-.32f,-.07f};
            trigger({palm,lookRotation(normalize(kit.marker(id).p-palm))});
        };
        auto groundHeight = [&]() {
            vec3 eye = g.worldToSim(kit.view(in.head).p);
            return (eye.y - g.sim.sandAt(eye.x,eye.z)) * kit.scale();
        };
        check(std::fabs(groundHeight() - (in.head.p.y - in.trackingFloorY)) < .001f,
              "seated eye height matches the calibrated floor at the feet, including a nonzero tracking origin");
        const vec3 landing = g.worldToSim(kit.view(in.head).p);
        check(landing.x >= .024f && landing.x <= g.sim.width()-.024f && landing.z >= .024f && landing.z <= g.sim.depth()-.024f,
              "the terrain actually extends under both feet on a rim-adjacent landing");
        in.head.p.y += .54f;
        tick();
        check(std::fabs(groundHeight() - (in.head.p.y - in.trackingFloorY)) < .001f,
              "standing up changes eye height one for one while the garden stays grounded");
        const Pose palm = {{in.head.p.x-.12f,in.trackingFloorY+.67f,in.head.p.z}, {}};
        const Pose floor = {{palm.p.x,in.trackingFloorY,palm.p.z}, {}};
        check(std::fabs((kit.view(palm).p.y-kit.view(floor).p.y)*kit.scale()-.67f) < .001f,
              "the glove and the user's floor use the same metre scale");
        in.head.p.y -= .54f;
        const Pose beforeMove = kit.view(in.head);
        menu();
        select(GardenWalk::MoveGarden);
        check(kit.kitPage == GardenWalk::KitPage::Position && !kit.visible(GardenWalk::Raise) &&
              length(kit.view(in.head).p-beforeMove.p) < .00001f,
              "opening immersive placement leaves the viewpoint still and offers only floor-level moves");
        select(GardenWalk::ShiftRight);
        check(std::fabs(dot(beforeMove.p-kit.view(in.head).p,beforeMove.q.rotate({1,0,0}))*kit.scale()-.08f) < .001f &&
              std::fabs(groundHeight() - (in.head.p.y-in.trackingFloorY)) < .001f,
              "one placement tap brings the garden eight centimetres right and keeps the floor at the feet");
        select(GardenWalk::BringHere);
        for (int i=0; i<22; ++i) tick();
        check(kit.stop == GardenWalk::Bed && length(kit.view(in.head).p-beforeMove.p) < .001f,
              "Bring Here refits the current bed without exiting immersive mode");
        g.tilt = .23f;
        g.applyBox();
        select(GardenWalk::BringHere);
        for (int i=0; i<22; ++i) tick();
        const vec3 virtualUp = kit.view({}).q.rotate({0,1,0});
        check(dot(virtualUp,g.boxPose.q.rotate({0,1,0})) > .9999f &&
              std::fabs(groundHeight()-(in.head.p.y-in.trackingFloorY)) < .001f,
              "tilting the miniature leaves the immersive player upright on the terrain");
        g.tilt = 0;
        g.applyBox();
        select(GardenWalk::BringHere);
        for (int i=0; i<22; ++i) tick();
        select(GardenWalk::Done);
        check(!kit.menuShown(), "DONE folds the menu away again");
        menu();
        select(GardenWalk::Kit);
        select(GardenWalk::Packets);
        unsigned kinds = 0;
        for (int n=0; n<kSeedKinds-1; ++n) {
            kinds |= 1u << kit.item;
            select(GardenWalk::NextItem);
        }
        check(kinds == (1u<<kSeedKinds)-2 && kit.item == int(SeedKind::Cucumber),
              "the immersive pouch offers all fifteen plant packets once it unlocks, with grass in the ground bag");
        select(GardenWalk::NextItem);
        select(GardenWalk::ChooseItem);
        check(kit.packet == int(SeedKind::Sunbell) && g.tools[Tool::Seeds].species == kit.packet,
              "a rested-hand packet selection updates the real pouch used at the tabletop");
        const auto savedSeeds = g.world.seeds;
        // LOOK TO TEND keeps the care labels up at the bed (hands-free); with it off nothing floats there.
        check(!kit.visible(GardenWalk::Next) && !kit.visible(GardenWalk::Sow), "with Look to Tend off the bed shows no labels");
        g.dwellCare = true;
        tick();
        select(GardenWalk::Next);
        for (int n=0;n<22;++n) tick();
        select(GardenWalk::Sow);
        g.dwellCare = false;
        check(g.world.seeds.size()==savedSeeds.size()+1 && g.world.seeds.back().kind==uint8_t(SeedKind::Sunbell),
              "sowing inside the garden creates the chosen sunbell seed in the shared simulation");
        const vec3 plantedAt = g.simToWorld({kit.bed.x,g.sim.surfaceAt(kit.bed.x,kit.bed.y)+.003f,kit.bed.y});
        auto above = [&](vec3 world) {
            return Pose{in.head.p+kit.view({}).q.conj().rotate(world-kit.view(in.head).p)*kit.scale()+vec3{0,.16f,0},quat::axisAngle({1,0,0},-kPi/2.f)};
        };
        in.eyeAimValid=true;
        in.eyeAim=above(plantedAt);
        tick();
        check(kit.aimedPlant==int(SeedKind::Sunbell),"a rooted seed exposes its own crop care before the sprout appears");
        std::vector<BorderLantern> lamps;
        gardenBorderLanterns(g,lamps);
        if (!lamps.empty()) {
            in.eyeAim=above(g.simToWorld(lamps.front().center));
            tick();
            check(kit.aimedLantern && kit.aimedSpecies==lamps.front().species,"looking at a border lantern identifies its resident");
            trigger(in.eyeAim);
            check(kit.inspecting==lamps.front().species,"tapping the lantern opens its owner's notes from garden level");
            select(GardenWalk::CloseNote);
        } else check(false,"the resident fixture has a border lantern");
        in.eyeAimValid=false;
        g.world.seeds=savedSeeds;
        menu();
        select(GardenWalk::Kit);
        select(GardenWalk::Props);
        const auto oldBalance = g.lanternPoints;
        const auto count = g.world.props.size();
        g.lanternPoints = 0;
        select(GardenWalk::ChooseItem);
        check(kit.placingProp < 0 && g.world.props.size() == count && !kit.kitMessage.empty(),
              "an unaffordable immersive shop preview leaves the wallet and garden intact");
        g.lanternPoints = Game::kLanternReward;
        select(GardenWalk::ChooseItem);
        check(kit.placingProp == Prop::Stone && g.lanternPoints == Game::kLanternReward,
              "choosing a shop preview spends nothing until a patch is confirmed");
        const vec3 soil = g.simToWorld({kit.bed.x,g.sim.surfaceAt(kit.bed.x,kit.bed.y),kit.bed.y});
        trigger({in.head.p,lookRotation(normalize(kit.view({}).q.conj().rotate(soil-kit.view(in.head).p)))});
        for (int n=0;n<3;++n) tick();
        check(kit.placingProp == -1 && g.world.props.size() == count+1 && g.world.props.back().kind == Prop::Stone &&
              g.lanternPoints == Game::kLanternReward-Game::propPrice(Prop::Stone),
              "a confirmed immersed placement creates the desktop shop prop and charges its price exactly once");
        g.lanternPoints = oldBalance;
        g.world.props.resize(count);
        ++g.world.version;
        // The cultivator's tools inside the garden: TOOLS in the Garden Kit, the sprayer, then a tap on the soil.
        {
            auto dropCount = [&]() {
                int c = 0;
                for (const auto& q : g.particles.list) if (q.kind == PKind::Water && q.life > 0) ++c;
                return c;
            };
            menu();
            select(GardenWalk::Kit);
            check(kit.visible(GardenWalk::Tools), "the Garden Kit inside a visit offers the tool belt");
            select(GardenWalk::Tools);
            int guard = 0;
            while (kit.item != Tool::Bottle + 1 && guard++ < 12) select(GardenWalk::NextItem);
            select(GardenWalk::ChooseItem);
            check(kit.currentTool() == Tool::Bottle + 1 && !kit.menuShown(), "choosing the sprayer puts it to work and folds the menu");
            const vec3 bedSoil = g.simToWorld({kit.bed.x,g.sim.surfaceAt(kit.bed.x,kit.bed.y),kit.bed.y});
            const Pose atBed{in.head.p,lookRotation(normalize(kit.view({}).q.conj().rotate(bedSoil-kit.view(in.head).p)))};
            auto& c = in.hands[0];
            c.valid = c.aimValid = true;
            c.grip.p = in.head.p + vec3{-.16f,-.32f,-.07f};
            c.aim = atBed;
            c.use = 0;
            for (int n=0;n<30;++n) tick();   // the sprayer comes out of the basket into the pointer's hand
            bool wet = false;
            c.use = 1;
            for (int n=0;n<40;++n) { tick(); wet |= dropCount() > 0; }
            c.use = 0;
            for (int n=0;n<4;++n) tick();
            check(wet && g.tools[Tool::Bottle].heldBy == 1, "a held trigger in a visit sprays the bottle's real water where it is aimed");
            // Back to the empty hand, which taps a patch to work rather than denting it.
            menu();
            select(GardenWalk::Kit);
            select(GardenWalk::Tools);
            guard = 0;
            while (kit.item != 0 && guard++ < 12) select(GardenWalk::PreviousItem);
            select(GardenWalk::ChooseItem);
            c = {};
            tick();
            check(kit.currentTool() == 0, "the hand can be chosen back from the belt");
        }
        g.tools[Tool::Seeds].species = int(SeedKind::Cucumber);
        menu();
        select(GardenWalk::Kit);
        select(GardenWalk::Basket);
        for (int n=0;n<22;++n) tick();
        check(kit.stop==GardenWalk::Table && g.fanOpen,"tabletop tools from inside the garden opens the real equipment basket");
        check(!g.pointerGardenTools && g.tools[Tool::Bottle].heldBy < 0, "back at the table the visit's tools go home and the table's hands take over");
        g.fanOpen = false;
        g.openShop(true);
        tick();
        check(g.shopOpen && !g.propTray.empty(), "the basket's PROPS opens the prop shop with props on its tiles");
        g.openShop(false);
        g.propTrayT=0;
        g.fanOpen=false;
    }
    failed += checkThumbNavigation(g, walk, raw, ok);
    const auto eye = walk.view(raw.head);
    const auto lateral = walk.view({raw.head.p + vec3{.10f, 0, 0}, raw.head.q});
    check(std::fabs(length(lateral.p - eye.p) * walk.scale() - .10f) < .0001f,
          "ten centimetres of physical lean stay ten apparent centimetres inside");
    check(std::fabs(length(walk.view({raw.head.p + vec3{.063f, 0, 0}, raw.head.q}).p - eye.p) * walk.scale() - .063f) <
              .0001f,
          "both eyes retain the tracked stereo separation at garden scale");
    auto physical = [&](vec3 p) { return raw.head.p + walk.view({}).q.conj().rotate(p - walk.view(raw.head).p) * walk.scale(); };
    clear(1);
    touch(1, physical(walk.seedPosition(g)), true);
    frame();
    check(walk.seedHand == 1, "right thumb and forefinger pick up one seed");
    for (int i = 0; i < 24; ++i) {
        touch(0, walk.marker(GardenWalk::Map).p);
        frame();
    }
    check(!walk.open && walk.seedHand == 1, "a carried seed locks travel on both hands");
    raw.hands[1] = {};
    frame();
    check(!walk.planted && walk.seedHand < 0, "tracking loss returns the seed to the bed without sowing");
    clear(1);
    touch(1, physical(walk.seedPosition(g)), true);
    frame();
    touch(1, physical(walk.seedPosition(g)) + vec3{.19f, .26f, 0}, true);
    frame();
    touch(1, raw.hands[1].skel.p[HJ_IndexTip]);
    frame();
    check(!walk.planted && walk.seedHand < 0, "releasing away from the prepared soil returns the seed for another try");
    clear(1);
    touch(1, physical(walk.seedPosition(g)), true);
    frame();
    const vec3 soil = g.simToWorld({walk.bed.x, g.sim.sandAt(walk.bed.x, walk.bed.y), walk.bed.y});
    touch(1, physical(soil), true);
    frame();
    touch(1, physical(soil));
    frame();
    check(walk.planted, "releasing the seed over the bed sows a cucumber using the garden's real planting rules");
    auto vineCount = [&]() {
        int n = 0;
        for (const auto& d : g.world.decor)
            if (d.kind == uint8_t(DecorKind::CucumberVine) && d.state == 0 &&
                std::hypot(d.x - walk.bed.x, d.z - walk.bed.y) < .015f)
                ++n;
        return n;
    };
    wait(350);
    check(vineCount() > 0, "planted seed grows into a cucumber vine");
    walk.openMenu(raw.head);
    press(1, GardenWalk::Map);
    press(1, GardenWalk::Shelter);
    wait(24);
    check(walk.stop == GardenWalk::Shelter, "right hand can land beside the resident");
    const auto sp = speciesByKey("snail");
    auto findResident = [&]() -> Visitor* {
        for (auto& v : g.visitors.list)
            if (v.sp == sp && v.resident && !v.gone)
                return &v;
        return nullptr;
    };
    auto* resident = findResident();
    check(resident != nullptr, "the shelter encounter has a living resident");
    if (resident) {
        // Capture a moving-world target at contact. Head aim stays level as eye aim moves away.
        auto inspect = walk;
        auto input = raw;
        const vec3 mid = g.simToWorld(resident->p + vec3{0,speciesDef(resident->sp).height*resident->size*.52f,0});
        input.eyeAimValid = true;
        input.eyeAim = {input.head.p,lookRotation(normalize(inspect.view({}).q.conj().rotate(mid-inspect.view(input.head).p)))};
        auto inspectStep = [&](int n) { while(n-->0) inspect.update(g,input,true); };
        touch(0,raw.head.p+vec3{-.15f,-.33f,-.12f}); input.hands[0]=raw.hands[0]; inspectStep(6);
        check(inspect.aimedSpecies==resident->sp && inspect.inspecting==kNoSpecies,"looking at a Nuvlet only shows its name");
        touch(0,raw.hands[0].skel.p[HJ_IndexTip],true); input.hands[0]=raw.hands[0]; inspectStep(4);
        input.eyeAim.q = lookRotation(normalize(inspect.marker(GardenWalk::Table).p-input.head.p));
        touch(0,raw.hands[0].skel.p[HJ_IndexTip]); input.hands[0]=raw.hands[0]; inspectStep(8);
        check(inspect.inspecting==resident->sp && inspect.visible(GardenWalk::CloseNote),"tap locks the Nuvlet's notes at contact even when the eyes shift to Home");
        // Model an undisturbed observation, away from a job or another resident greeting.
        resident->state = Visitor::Eat;
        for (int tick = 0; tick < 530; ++tick)
            walk.update(g, raw, true);
        resident->state = Visitor::Idle;
        resident->wait = 8;
        resident->jobIn = 12;
        resident->faceFor = 0;
        const vec3 face = g.simToWorld(resident->p + vec3{0, .026f, 0});
        raw.head.q = lookRotation(normalize(walk.view({}).q.conj().rotate(face - walk.view(raw.head).p)));
        wait(78);
        resident = findResident();
        if (!resident) {
            pool.stop();
            return 1;
        }
        vec3 p = g.worldToSim(walk.view(raw.head).p);
        check(resident->faceFor > 0 &&
                  std::fabs(std::remainder(resident->faceYaw - std::atan2(p.x - resident->p.x, p.z - resident->p.z),
                                           2 * kPi)) < .2f,
              "calm Pottle acknowledges the actual viewing position");
        const vec3 palmAt = physical(face) + vec3{.15f, 0, .05f};
        clear(1);
        resident = findResident();
        if (!resident) {
            pool.stop();
            return 1;
        }
        touch(1, palmAt);
        auto& sk = raw.hands[1].skel;
        const vec3 offset = palmAt - sk.p[HJ_Palm];
        for (auto& joint : sk.p)
            joint += offset;
        resident->state = Visitor::Eat;
        resident->faceFor = 0;
        for (int n = 0; n < 540; ++n)
            walk.update(g, raw, true);
        check(resident->state == Visitor::Eat && resident->faceFor == 0, "an offered hand leaves Pottle to finish eating");
        resident->state = Visitor::Idle;
        resident->wait = 3;
        for (int n = 0; n < 48; ++n)
            walk.update(g, raw, true);
        const vec3 palmSim = g.worldToSim(walk.view({palmAt, quat()}).p);
        check(resident->faceFor > 0 &&
                  std::fabs(std::remainder(
                      resident->faceYaw - std::atan2(palmSim.x - resident->p.x, palmSim.z - resident->p.z), 2 * kPi)) < .1f,
              "a quiet open palm to one side gets a turn toward that hand");
        clear(1);
    }
    walk.openMenu(raw.head);
    press(1, GardenWalk::Map);
    press(1, GardenWalk::Pond);
    wait(24);
    check(walk.stop == GardenWalk::Pond, "the pond is reachable without a physical step");
    raw.head.q = quat::axisAngle({0, 1, 0}, kPi) * raw.head.q;
    frame();
    // The wrist button: a free hand turned palm-up toward the eyes shows MENU off its wrist; the other hand's finger
    // opens the menu where the player now faces.
    {
        clear(0);
        clear(1);
        const vec3 fwd = raw.head.q.rotate({0, 0, -1});
        const vec3 at = raw.head.p + fwd * .32f + vec3{0, -.20f, 0};
        // Palm up, toward the eyes: the hand's +Y (the back of the hand) points away from them and down.
        const vec3 toEye = normalize(raw.head.p - at);
        const vec3 backOfHand = toEye * -1.f;
        const vec3 fingers = normalize(cross(backOfHand, vec3{1, 0, 0}) * -1.f);
        const vec3 x = cross(backOfHand, fingers * -1.f);
        float curl[5] = {.1f, .05f, .05f, .08f, .1f};
        auto sk = makeHand({at, quatFromBasis(x, backOfHand, fingers * -1.f)}, false, curl);
        raw.hands[0].valid = raw.hands[0].bare = true;
        raw.hands[0].skel = sk;
        raw.hands[0].grip = gripFromHand(sk, false);
        wait(30);
        check(walk.visible(GardenWalk::MenuChip), "a palm turned up toward the eyes shows MENU on that wrist");
        touch(1, walk.marker(GardenWalk::MenuChip).p);
        wait(30);
        check(walk.menuOpen && dot(walk.marker(GardenWalk::Map).p - raw.head.p, fwd) > .1f,
              "touching the wrist's MENU opens the menu in front of where the player now faces");
        clear(0);
        clear(1);
        walk.closeMenu();
    }
    // A controller's menu button opens and closes it as well.
    {
        auto& pad = raw.hands[0];
        pad = {};
        pad.valid = pad.aimValid = true;
        pad.grip = pad.aim = {raw.head.p + vec3{-.15f, -.35f, -.10f}, quat()};
        frame();
        pad.menu = true;
        frame();
        pad.menu = false;
        frame();
        check(walk.menuOpen, "the controller's menu button opens the menu during a visit");
        pad.menu = true;
        frame();
        pad = {};
        frame();
        check(!walk.menuShown(), "and closes it again");
    }
    const Pose delta = {{.30f, .13f, -.13f}, quat::axisAngle({0, 1, 0}, .5f)};
    const Pose before = walk.view(raw.head);
    g.applySpaceChange(delta);
    walk.recenter(delta);
    raw.head = delta * raw.head;
    raw.trackingFloorY += delta.p.y;
    check(length(walk.view(raw.head).p - delta.transform(before.p)) < .0002f,
          "a tracking-origin change preserves the viewpoint relative to the garden");
    walk.openMenu(raw.head);
    press(0, GardenWalk::Table);
    wait(24);
    check(walk.stop == GardenWalk::Table && length(walk.view(raw.head).p - raw.head.p) < 1e-5f && vineCount() > 0,
          "return restores the tracked viewpoint and keeps the same vine");
    const vec3 seatedHead = raw.head.p;
    raw.hands[0] = raw.hands[1] = {};
    auto look = [&](int id) { raw.head.q = lookRotation(normalize(walk.marker(id).p - raw.head.p)); };
    auto away = [&]() {
        raw.head.q = quat::axisAngle({1, 0, 0}, .30f) * walk.marker(GardenWalk::Map).q;
        wait(3);
    };
    auto dwell = [&](int id) {
        away();
        look(id);
        wait(90);
    };
    dwell(GardenWalk::Map);
    check(!walk.open, "watching a map label with resting hands never triggers travel");
    const vec3 armrest = raw.head.p + vec3{-.17f, -.40f, -.10f};
    auto tap = [&](int id) {
        look(id);
        touch(0, armrest); wait(5);
        touch(0, armrest, true); wait(4);
        touch(0, armrest); wait(5);
    };
    // VISIT on the lantern-post menu.
    g.walkAsk = Game::WalkAsk::Map;
    frame();
    check(walk.open && walk.visible(GardenWalk::Bed), "VISIT on the tabletop menu opens the trail map");
    // A slow, careful pinch (most of a second) still chooses.
    {
        auto slow = walk;
        auto in2 = raw;
        in2.head.q = lookRotation(normalize(slow.marker(GardenWalk::Map).p - in2.head.p));
        auto put = [&](bool pinch) {
            float curl[5] = {};
            auto sk = makeHand({{}, quat()}, false, curl);
            const vec3 off = armrest - sk.p[HJ_IndexTip];
            for (auto& j : sk.p) j += off;
            if (pinch) sk.p[HJ_ThumbTip] = armrest + vec3{.008f, 0, 0};
            in2.hands[0].valid = in2.hands[0].bare = sk.valid = true;
            in2.hands[0].skel = sk;
            in2.hands[0].grip = gripFromHand(sk, false);
        };
        put(false); for (int n = 0; n < 6; ++n) slow.update(g, in2, true);
        put(true);  for (int n = 0; n < 65; ++n) slow.update(g, in2, true);   // 0.9 s
        put(false); for (int n = 0; n < 4; ++n) slow.update(g, in2, true);
        check(!slow.open && slow.menuOpen, "a slow 0.9 second pinch still selects the label looked at");
    }
    tap(GardenWalk::Bed);
    wait(22);
    check(walk.stop == GardenWalk::Bed, "seated gardener enters a bed without moving the headset position");
    const vec3 soil2 = g.simToWorld({walk.bed.x, g.sim.sandAt(walk.bed.x, walk.bed.y), walk.bed.y});
    const vec3 slope = (soil2 - walk.view(raw.head).p) * walk.scale();
    check(std::atan2(std::fabs(slope.y), std::hypot(slope.x, slope.z)) < 50 * kPi / 180 && slope.y < -.75f,
          "the ground-level bed is ahead of a seated player and visible without leaning forward");
    check(!walk.visible(GardenWalk::Sow) && !walk.menuShown(), "arriving at the bed leaves the view clear of labels");
    raw.hands[0] = {};
    walk.openMenu(raw.head);
    tap(GardenWalk::DwellCare);
    check(g.dwellCare, "hands-free care is explicitly enabled from the menu");
    tap(GardenWalk::CloseMenu);
    tap(GardenWalk::Next);
    wait(22);
    check(walk.visible(GardenWalk::Sow), "next patch offers suitable unoccupied soil in the live garden");
    // The palm stays down by the chair arm, outside every button and well away from the soil.
    touch(0, armrest);
    frame();
    look(GardenWalk::Sow);
    touch(0, armrest, true);
    wait(4);
    touch(0, armrest);
    frame();
    check(!walk.visible(GardenWalk::Sow) && g.world.plantOccupies(walk.bed.x, walk.bed.y),
          "one brief relaxed-hand pinch sows without reaching");
    raw.hands[0] = {};
    tap(GardenWalk::Next);
    wait(22);
    dwell(GardenWalk::Sow);
    check(g.world.plantOccupies(walk.bed.x, walk.bed.y), "dwell care sows one seed with both hands down");
    auto dropCount = [&]() {
        int count = 0;
        for (const auto& q : g.particles.list)
            if (q.kind == PKind::Water && q.life > 0)
                ++count;
        return count;
    };
    away();
    look(GardenWalk::Water);
    bool mist = false;
    for (int n = 0; n < 95; ++n) {
        auto out = walk.update(g, raw, true);
        mist |= dropCount() > 0;
        Haptics hp;
        g.update(out, hp);
        g.stepSim(raw.dt);
    }
    check(mist, "hands-free watering emits the bottle's real water droplets");
    g.setDwellCare(false);
    walk.openMenu(raw.head);
    tap(GardenWalk::Rest);
    auto beforeRest = g.time;
    wait(150);
    check(walk.resting && beforeRest == g.time,
          "taking a break freezes the garden clock while seated controls keep responding");
    tap(GardenWalk::Rest);
    check(!walk.resting && beforeRest < g.time, "resume continues the same running garden");
    walk.openMenu(raw.head);
    tap(GardenWalk::Table);
    wait(22);
    check(walk.stop == GardenWalk::Table && length(seatedHead - raw.head.p) == 0,
          "return home completes the entire care route with zero head translation");
    // Aim the controller from the armrest with a level head and no touch.
    away();
    walk.openMenu(raw.head);
    auto& ctrl = raw.hands[1];
    ctrl.valid = ctrl.aimValid = true;
    ctrl.grip.p = armrest;
    ctrl.aim = {armrest, lookRotation(normalize(walk.marker(GardenWalk::Map).p - armrest))};
    frame();
    ctrl.use = 1;
    frame();
    check(walk.open, "a controller trigger from the armrest opens the same map");
    ctrl = {};
    frame();
    walk.closeMenu();
    g.phase = Phase::Menu;
    frame();
    check(!walk.ready && walk.stop == GardenWalk::Table, "leaving or changing gardens clears the old visit state");
    // Start through the actual journal and table placement flow in a private, disposable save slot.
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() /
               ("hh-seated-check-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(dir)) {
        pool.stop();
        return 1;
    }
    auto fresh = std::make_unique<Game>();
    fresh->slotBase = (dir / "garden").string();
    fresh->savePath = Game::slotPath(fresh->slotBase, 1);
    fresh->xrRestedInput = true;
    fresh->menuFirst = true;
    fresh->levelsOn = true;
    fresh->setPlot(0);
    fresh->init(&pool, false, {}, GameMode::Sandbox, Layout::Garden);
    GardenWalk first;
    FrameInput seated;
    seated.dt = 1.f / 72;
    seated.hasTrackedFloor = true;
    seated.head = {{0, 1.02f, .35f}, quat()};
    auto steps = [&](int count) {
        for (int n = 0; n < count; ++n) {
            auto adapted = first.update(*fresh, seated, true);
            Haptics hp;
            if (!first.resting) {
                fresh->update(adapted, hp);
                fresh->stepSim(seated.dt);
            }
            seated.time += seated.dt;
        }
    };
    steps(64);
    const auto& m = fresh->mainMenu;
    const auto& line = m.lines.front();
    const Pose enter = m.half(line.side) * Pose{{line.c.x, line.c.y, .002f}, quat()};
    auto& hand = seated.hands[0];
    hand.valid = hand.aimValid = true;
    hand.grip.p = seated.head.p + vec3{-.15f, -.35f, -.08f};
    hand.aim = {hand.grip.p, lookRotation(normalize(enter.p - hand.grip.p))};
    steps(3);
    hand.use = 1;
    steps(2);
    hand = {};
    steps(80);
    check(fresh->phase == Phase::Placing && !first.visible(GardenWalk::Place) && !first.menuShown(),
          "opening journal accepts one armrest trigger on Continue, and nothing of the visit's covers the placement");
    auto lookFirst = [&](int id) {
        seated.head.q = lookRotation(normalize(first.marker(id).p - seated.head.p));
        hand.valid = hand.aimValid = true;
        hand.aim = seated.head;
        steps(3);
        hand.use = 1;
        steps(2);
        hand = {};
        steps(3);
    };
    // The table follows the hand (a controller here) and sets down where the trigger is pulled.
    auto placeAt = [&](vec3 at) {
        hand.valid = hand.aimValid = true;
        hand.grip = hand.aim = {at, quat()};
        steps(4);
        check(fresh->phase == Phase::Placing && std::fabs(fresh->tablePose.p.y - (at.y + Game::kFloorT)) < .002f,
              "while placing, the table follows the hand that holds it");
        hand.use = 1;
        steps(2);
        hand = {};
        steps(3);
    };
    seated.head.q = quat();
    placeAt(seated.head.p + vec3{0, -.30f, -.30f});
    steps(500);
    check(fresh->phase == Phase::Playing && first.ready, "the hand sets the table down from a chair");
    check(fresh->seatedLayout && std::fabs(fresh->basketLocal().p.x) > Game::kW * .5f && std::fabs(fresh->postLocal().p.x) > Game::kW * .5f &&
              fresh->basketLocal().p.z < 0 && fresh->postLocal().p.z < 0,
          "the basket and MENU's post stand beside the plot at its near corners, not in front of it");
    check(fresh->headAnchorSet && std::fabs(fresh->headAnchorP.y - (-.30f + Game::kFloorT)) < .003f,
          "where the table was set from the player is kept");
    const auto keptProps=fresh->world.props.size();
    const auto tableBefore = fresh->tablePose;
    first.openMenu(seated.head);
    lookFirst(GardenWalk::MoveGarden);
    check(fresh->phase == Phase::Placing && !first.menuShown(), "MOVE GARDEN at the table hands the table to the hand again");
    seated.head.q = quat();
    placeAt(tableBefore.p + vec3{0, .08f - Game::kFloorT, 0});
    steps(20);
    check(fresh->phase == Phase::Playing && std::fabs(fresh->tablePose.p.y - tableBefore.p.y - .08f) < .003f && fresh->placementSaved &&
              fresh->world.props.size() == keptProps,
          "moving the table by hand keeps the garden and remembers the new height");
    // A launch or resume from somewhere else: the table comes back where it sits from the player.
    const Pose anchoredFrom = fresh->tablePose;
    const vec3 rel = Pose{seated.head.p, quat()}.inverse().transform(anchoredFrom.p);
    Pose elsewhere{seated.head.p + vec3{1.4f, -.05f, -.6f}, quat::axisAngle({0, 1, 0}, kPi * .5f)};
    check(fresh->anchorTableToHead(elsewhere), "a resume from another seat moves the table");
    const vec3 relNow = elsewhere.inverse().transform(fresh->tablePose.p);
    check(length(relNow - rel) < .003f && fresh->world.props.size() == keptProps,
          "the table comes back at the same reach in front of the player, wherever they sit and face");
    check(!fresh->anchorTableToHead(elsewhere), "a resume where nobody moved leaves the table be");
    seated.head = elsewhere;
    seated.head.p.y -= .12f;
    const float tableY = fresh->tablePose.p.y;
    first.openMenu(seated.head);
    lookFirst(GardenWalk::Refit);
    check(!first.open && std::fabs(fresh->tablePose.p.y-(tableY-.12f))<.003f &&
          fresh->world.props.size()==keptProps,"BRING TABLE HERE brings it to the new chair height and preserves its contents");
    {
        // Pinch a near corner and draw it in: the table comes with the hand (a controller's grip here).
        const Pose before = fresh->tablePose;
        const vec3 corner = fresh->cornerWorld(1).p;
        hand = {};
        hand.valid = hand.aimValid = true;
        hand.grip = hand.aim = {corner, quat()};
        steps(3);
        hand.grab = 1;
        steps(3);
        const bool took = fresh->cornerDrag == 0;
        for (int k = 1; k <= 20; ++k) {
            hand.grip.p = corner + vec3{0, 0, .006f * float(k)};
            hand.aim = hand.grip;
            steps(1);
        }
        steps(2);
        fresh->placementSaved = false;
        hand.grab = 0;
        steps(3);
        hand = {};
        steps(2);
        const vec3 moved = fresh->tablePose.p - before.p;
        // (The first 1.5 cm of the pinch moves nothing: a brush at a corner is not a drag.)
        check(took && fresh->cornerDrag < 0 && moved.z > .09f && moved.z < .111f && std::fabs(moved.x) < .005f && std::fabs(moved.y) < .005f &&
                  fresh->world.props.size() == keptProps && fresh->placementSaved,
              "pinching a near corner and drawing it in brings the table closer (all but the first 1.5 cm), garden and all, and keeps it there");
    }
    fresh->walkAsk = Game::WalkAsk::Map;
    steps(1);
    check(!first.visible(GardenWalk::Shelter), "an unvisited garden offers no invented Pottle");
    fresh->setDwellCare(true);
    lookFirst(GardenWalk::Bed);
    steps(25);
    check(first.visible(GardenWalk::Clear) && !first.visible(GardenWalk::Sow) && !first.visible(GardenWalk::Water),
          "fresh gardens offer debris clearing and respect locked pouch and bottle");
    auto clickFirst = [&](int id) {
        hand.valid = hand.aimValid = true;
        hand.grip.p = seated.head.p + vec3{-.12f, -.32f, -.09f};
        hand.aim = {hand.grip.p, lookRotation(normalize(first.marker(id).p - hand.grip.p))};
        steps(2);
        hand.use = 1;
        steps(2);
        hand = {};
        steps(2);
    };
    auto messBefore = fresh->progress.messCleared;
    auto xpBefore = fresh->progress.xp;
    clickFirst(GardenWalk::Clear);
    check(fresh->progress.messCleared == messBefore + 1 && fresh->progress.xp > xpBefore,
          "seated clearing awards the same progress as putting away that piece by hand");
    fresh->setDwellCare(true);
    const auto savedCount = fresh->world.props.size();
    check(fresh->saveGarden(), "seated play saves into the existing garden slot");
    auto reopened = std::make_unique<Game>();
    reopened->slotBase = fresh->slotBase;
    reopened->savePath = fresh->savePath;
    reopened->levelsOn = true;
    reopened->setPlot(0);
    reopened->init(&pool, true, fresh->tablePose, GameMode::Sandbox, Layout::Garden);
    check(reopened->world.props.size() == savedCount && reopened->progress.messCleared == messBefore + 1 &&
              reopened->dwellCare && reopened->seatedLayout,
          "reopening the same slot restores the changed garden, earned progress and hands-free preference");
    fs::remove_all(dir);
    pool.stop();
    LOGI("gardenwalk: %d passed, %d failed", ok, failed);
    return failed ? 1 : 0;
}
