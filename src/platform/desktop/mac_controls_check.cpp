// Headless desktop input checks. These send pointer events to the same adapter as the Mac window.
#include "platform/desktop/mac_garden_input.h"
#include "platform/desktop/mac_gamepad.h"
#include "platform/desktop/mac_journal.h"
#include "core/log.h"
#include "game/game.h"
#include "game/meshes.h"
#include "render/renderer.h"
#include "game/text.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace {
constexpr float tick = 1.f / 72;
struct Checks {
    int passed = 0, failed = 0;
    void expect(bool condition, const char* action) {
        if (condition) ++passed;
        else ++failed;
        LOGI("maccontrols: %s %s", condition ? "PASS" : "FAIL", action);
    }
};

struct Garden {
    JobPool pool;
    Game game;
    MacGardenInput mouse;
    FrameInput input;
    explicit Garden(bool levels, bool pointer = true) {
        pool.start(2);
        game.pointerGardenTools = pointer;
        game.levelsOn = levels;
        game.freshGarden = true;
        game.setPlot(0);
        game.init(&pool, true, Pose{vec3(0, .75f, 0), quat()}, GameMode::Sandbox, Layout::Garden);
        game.weatherForce = 0;
        game.daySpeed = 0;
        game.timeOfDay = 13;
        game.sim.talusBudgetMs = 1e9f;
        for (int i = 0; i < 600 && game.phase != Phase::Playing; ++i) frame({-1, -1});
    }
    ~Garden() { pool.stop(); }
    void frame(vec2 at, bool down = false, bool pressed = false, bool blocked = false, bool alternate = false) {
        const vec3 origin = game.simToWorld({at.x, .6f, at.y});
        input.dt = tick;
        input.time += tick;
        const vec3 eye = game.tablePose.p + vec3(0, .46f, .50f);
        input.head = {eye, lookRotation(normalize(game.tablePose.p - eye))};
        mouse.update(game, input, origin, {0, -1, 0}, 0, down, pressed, alternate, blocked);
        Haptics haptics;
        game.update(input, haptics);
        game.stepSim(tick);
    }
    void settle(vec2 at, int frames = 60) {
        for (int i = 0; i < frames; ++i) frame(at);
    }
    void click(vec2 at) {
        frame(at, true, true);
        frame(at);
    }
};

float highestAt(const SandSim& sim, const std::vector<float>& values, vec2 at, float radius) {
    float result = 0;
    for (int j = int((at.y - radius) / sim.dx); j <= int((at.y + radius) / sim.dx); ++j)
        for (int i = int((at.x - radius) / sim.dx); i <= int((at.x + radius) / sim.dx); ++i)
            result = std::max(result, values[sim.idx(i, j)]);
    return result;
}

void journalLanguage(Game& g, Checks& checks) {
    const std::string originalLanguage = language();
    const auto originalNotes = g.notes;
    MacJournal menu;
    for (const char* source : {"en", "zh-Hans"}) {
        setLanguage(source);
        g.notes.clear();
        g.addNote(tr("hint.mess"), nullptr);
        g.addNote(tr("hint.bottle.controllers"), nullptr);
        std::string story = tr("kuro.open.1");
        g.addNote(story, nullptr);
        std::replace(story.begin(), story.end(), '\n', ' ');
        for (const char* display : {"en", "zh-Hans"}) {
            setLanguage(display);
            const std::string description = std::string(source) + " field notes displayed in " + display;
            menu.open(g);
            const auto home = menu.view(g);
            const std::string objective = macGardenObjective(g);
            checks.expect(language() == display && objective == tr("mac.garden.stone") &&
                          std::any_of(home.rows.begin(), home.rows.end(), [&](const JournalRow& row) { return row.detail == objective; }),
                          (std::string("journal and garden show the same glowing stone objective in ") + display).c_str());
            menu.activate(g, JournalNotes);
            const auto notes = menu.view(g);
            checks.expect(notes.rows.size() == 3 && notes.rows[0].detail == story && notes.rows[1].detail == tr("mac.action.water") &&
                          notes.rows[2].detail == tr("mac.garden.stone"), description.c_str());
            menu.close(g);
        }
    }
    g.notes = originalNotes;
    setLanguage(originalLanguage);
}

void grassFromToolbelt(Garden& test, vec2 wetPatch, Checks& checks) {
    Game& g = test.game;
    MacJournal journal;
    journal.open(g);
    journal.activate(g, JournalSupplies);
    int seeds = 0;
    bool grassInPouch = false;
    for (const auto& row : journal.view(g).rows) {
        for (const auto& choice : row.choices) {
            if (choice.action < JournalSeed || choice.action >= JournalSeed + kSeedKinds) continue;
            ++seeds;
            grassInPouch |= choice.action == JournalSeed + int(SeedKind::Grass) && choice.enabled;
        }
    }
    checks.expect(seeds == kSeedKinds-1 && !grassInPouch, "the level-three seed pouch offers every individual plant variety");
    journal.close(g);
    const auto& sim = g.sim;
    float nearest = sim.width() + sim.depth();
    vec2 soil{-1, -1};
    for (int j = 9; j < sim.nz - 9; j += 3) {
        for (int i = 9; i < sim.nx - 9; i += 3) {
            const int cell = sim.idx(i, j);
            vec2 at{(i + .5f) * sim.dx, (j + .5f) * sim.dx};
            const float dist = std::hypot(at.x - wetPatch.x, at.y - wetPatch.y);
            if (dist >= nearest || sim.dirt[cell] < .9f || sim.w[cell] > .001f || highestAt(sim, sim.grass, at, .025f) > .001f) continue;
            nearest = dist;
            soil = at;
        }
    }
    checks.expect(soil.x >= 0, "a patch of bare garden soil is available to sow after the Earthworm visits");
    if (soil.x < 0) return;
    checks.expect(test.mouse.choose(g, Tool::Sack+1) && test.mouse.choosePacket(g,kSeedKinds+int(GroundMaterial::Grass)), "the brown ground bag offers grass at level three");
    test.frame(soil);
    checks.expect(test.mouse.selectedPacket() == kSeedKinds+int(GroundMaterial::Grass), "the Ground bag keeps the grass selection while aiming");
    test.click(soil);
    test.settle(soil, 2 * 72);
    const float sprouted = highestAt(sim, sim.grass, soil, .025f);
    checks.expect(sprouted >= .075f, "one Ground bag click spreads grass at the cursor");
    checks.expect(std::none_of(g.world.seeds.begin(), g.world.seeds.end(), [](const PlantedSeed& s) {
        return s.kind == int(SeedKind::Sunbell);
    }), "the grass packet produces grass without dropping a flower seed");
    test.mouse.choose(g, 2);
    for (int frame = 0; frame < 54; ++frame) test.frame(soil, true, frame == 0);
    test.settle(soil, 5 * 72);
    checks.expect(highestAt(sim, sim.grass, soil, .025f) > sprouted + .02f, "watering the new grass grows the actual turf in daylight");
}

void waterForEarthworm(Garden& test, Checks& checks) {
    Game& g = test.game;
    checks.expect(macGardenObjective(g) == trf("mac.garden.clear.xp", {std::to_string(Progress::xpFor(2) - g.progress.xp)}),
                  "the level-one objective shows how much XP is left to unlock the bottle");
    for (int n = 0; n < 2 && g.progress.level == 1; ++n) {
        // These are the small pieces the game outlines at the player's edge after the big stone leaves.
        const Prop* near = nullptr;
        for (const auto& p : g.world.props) {
            if (isMess(p.variant) && !p.held && (!near || p.p.z > near->p.z)) near = &p;
        }
        if (!near) break;
        const vec2 at{near->p.x, near->p.z};
        test.click(at);
        test.settle(at, 90);
    }
    checks.expect(g.progress.messCleared == 3 && g.progress.level == 2 && test.mouse.choose(g, 2),
                  "clicking two highlighted pieces after the glowing stone unlocks the bottle at level two");
    if (g.progress.level != 2) return;
    const Species earthworm = speciesByKey("worm");
    int trace = -1;
    for (int frame = 0; frame < 30 * 72 && trace < 0; ++frame) {
        test.frame({-1, -1});
        trace = g.traceShown();
    }
    checks.expect(trace >= 0 && g.visitors.list[trace].sp == earthworm && !g.traceLocked(earthworm),
                  "the waiting Earthworm points to a watering ring after the bottle unlocks");
    if (trace < 0 || g.visitors.list[trace].sp != earthworm) return;
    checks.expect(macGardenObjective(g) == tr("mac.garden.water"), "the garden objective identifies the visible Earthworm watering ring");
    const vec2 patch = g.visitors.list[trace].target;
    const float before = highestAt(g.sim, g.sim.m, patch, .025f);
    bool waiting = false;
    for (int frame = 0; frame < 60 * 72 && g.progress.level == 2; ++frame) {
        test.frame(patch, true, frame == 0);
        if (!waiting && earthworm < g.visitors.lureMet.size() && g.visitors.lureMet[earthworm])
            waiting = macGardenObjective(g) == tr("mac.garden.worm.wait");
    }
    checks.expect(waiting, "the watering objective changes to waiting once there is enough damp soil");
    test.frame(patch);
    checks.expect(highestAt(g.sim, g.sim.m, patch, .025f) > before + .1f, "holding the bottle over the Earthworm's ring wets the marked patch");
    const auto worm = std::find_if(g.visitors.list.begin(), g.visitors.list.end(), [&](const Visitor& v) { return v.sp == earthworm; });
    checks.expect(worm != g.visitors.list.end() && worm->state != Visitor::Watch && g.progress.level == 3,
                  "watering the marked ground draws the first Earthworm into the garden and unlocks Seeds");
    if (g.progress.level == 3) grassFromToolbelt(test, patch, checks);
}

void firstGarden(Checks& checks) {
    Garden test(true);
    auto& g = test.game;
    checks.expect(g.phase == Phase::Playing && g.levelsOn && g.progress.level == 1, "fresh garden starts on the gardener's path");
    checks.expect(test.mouse.choose(g, 1), "the scoop is available at level one");
    checks.expect(!test.mouse.choose(g, 2) && test.mouse.selectedTool == 1, "a locked watering bottle cannot replace the selected tool");
    checks.expect(test.mouse.choose(g, 0), "switch back to the empty hand");
    const auto rock = std::find_if(g.world.props.begin(), g.world.props.end(), [](const Prop& p) { return p.variant == kBigStoneVariant; });
    checks.expect(rock != g.world.props.end(), "the starting garden contains its glowing stone");
    if (rock == g.world.props.end()) return;
    journalLanguage(g, checks);
    const vec2 target{rock->p.x, rock->p.z};
    test.frame(target);
    checks.expect(test.mouse.overGarden && !test.mouse.hint.empty(), "pointing at the stone offers an action");
    test.frame(target, true, true, true);
    test.frame(target, false, false, true);
    checks.expect(g.progress.messCleared == 0, "clicking a UI panel above the stone leaves it in place");
    test.click(target);
    test.settle(target, 180);
    checks.expect(g.progress.messCleared == 1 && g.progress.xp >= 8, "one mouse click clears the glowing stone and pays its garden XP");
    bool weedFound = false;
    for (int j = 4; j < g.sim.nz - 4 && !weedFound; j += 3) {
        for (int i = 4; i < g.sim.nx - 4 && !weedFound; i += 3) {
            vec2 weed{(i + .5f) * g.sim.dx, (j + .5f) * g.sim.dx};
            if (g.sim.grassAt(weed.x, weed.y) < .8f) continue;
            test.frame(weed);
            if (test.mouse.hint.find(languageIsEnglish() ? "weed" : "拔草") == std::string::npos) continue;
            weedFound = true;
            const int count = g.progress.weedsPulled;
            test.click(weed);
            test.settle(weed, 12);
            checks.expect(g.progress.weedsPulled == count + 1, "one click pulls the weed that the cursor identifies");
        }
    }
    checks.expect(weedFound, "the starting garden has a weed the mouse can target");
    waterForEarthworm(test, checks);
}

void propsAndResidents(Garden& test, Checks& checks) {
    Game& g = test.game;
    MacJournal menu;
    g.visitors.clear();
    g.visitors.onlyRing = 99;
    g.creatures.list.clear();
    g.lanternPoints = 0;
    g.world.props.clear();
    menu.openShop(g);
    const auto stock = menu.view(g);
    checks.expect(!stock.rows.empty() && std::none_of(stock.rows.begin(), stock.rows.end(), [](const JournalRow& row) {
        return row.choices.front().enabled;
    }), "an empty wallet can browse the shop and see prices");
    menu.activate(g, JournalProp + int(Prop::Umbrella));
    checks.expect(menu.isOpen() && menu.takePropRequest() == -1 && !test.mouse.startPlacement(g, Prop::Umbrella),
                  "insufficient points cannot start a purchase through the shop or pointer");
    menu.back(g);
    const Species worm = speciesByKey("worm");
    g.visitors.placeResident(worm, g.sim, {.06f,.09f}, .3f);
    test.settle({-1,-1}, 3);
    checks.expect(g.lanternPoints == 10, "one new resident lantern pays ten points exactly once");
    g.visitors.restNow(0);
    test.settle({-1,-1}, 2);
    checks.expect(g.lanternPoints == 10, "a resident going to sleep keeps its reward without paying again");
    menu.openShop(g);
    menu.activate(g, JournalProp + int(Prop::Umbrella));
    const int item = menu.takePropRequest();
    checks.expect(item == int(Prop::Umbrella) && !menu.isOpen() && test.mouse.startPlacement(g, item),
                  "choose an affordable umbrella from the shop and enter placement");
    const vec2 start{g.sim.width() * .62f, g.sim.depth() * .20f};
    const vec2 destination{start.x - .12f, start.y + .03f};
    test.settle(start, 15);
    test.click({-1,-1});
    checks.expect(g.world.props.empty() && g.lanternPoints == 10 && test.mouse.selectedProp == item,
                  "moving the preview or clicking outside the garden is free");
    test.mouse.choose(g, 0);
    checks.expect(test.mouse.selectedProp == -1 && g.lanternPoints == 10 && g.world.props.empty(), "canceling a purchase is free");
    test.mouse.startPlacement(g, item);
    const auto path = g.savePath;
    g.savePath = "/dev/null/heavenly-hollow";
    test.click(start);
    checks.expect(g.lanternPoints == 10 && g.world.props.empty() && test.mouse.selectedProp == item,
                  "a failed garden save rolls back the purchase and leaves the preview ready to retry");
    g.savePath = path;
    test.click(start);
    test.settle(start, 15);
    checks.expect(g.lanternPoints == 4 && g.world.props.size() == 1 && test.mouse.selectedProp < 0,
                  "confirming places one umbrella and charges six points once");
    const auto findUmbrella = [&] {
        return std::find_if(g.world.props.begin(), g.world.props.end(), [](const Prop& p) { return p.kind == Prop::Umbrella; });
    };
    auto umbrella = findUmbrella();
    checks.expect(umbrella != g.world.props.end(), "click the soil to place the selected prop");
    if (umbrella != g.world.props.end()) {
        test.click({umbrella->p.x, umbrella->p.z});
        test.settle(destination, 30);
        test.click(destination);
        test.settle(destination, 90);
        umbrella = findUmbrella();
        checks.expect(umbrella != g.world.props.end() && !umbrella->held &&
                      std::hypot(umbrella->p.x - destination.x, umbrella->p.z - destination.y) < .03f,
                      "click an existing prop and click again to put it down at a different patch");
    }
    const Species pottle = speciesByKey("snail");
    g.visitors.clear();
    g.visitors.onlyRing = 99;
    g.visitors.placeResident(pottle, g.sim, {.29f, .19f}, .25f);
    test.frame({.29f, .19f}, true, true);
    checks.expect(g.cnote.sp == pottle, "click a resident to open its own field note");
    const int pets = g.visitors.petted;
    for (int frame = 0; frame < 4 * 72 && !g.visitors.list.empty(); ++frame) {
        const Visitor& pet = g.visitors.list.front();
        test.frame({pet.p.x, pet.p.z}, true);
    }
    checks.expect(g.visitors.petted > pets, "holding on a resident pets it through the garden's trust system");
    test.frame({-1, -1});
}

void dryBed(Game& g, vec2 soil, float radius) {
    // A bare bed with the generated soil height. Only the pointer makes holes, covers seeds or waters here.
    g.world.props.clear();
    g.world.decor.clear();
    g.world.seeds.clear();
    const auto& sim = g.sim;
    for (int j = int((soil.y - radius) / sim.dx); j <= int((soil.y + radius) / sim.dx); ++j) {
        for (int i = int((soil.x - radius) / sim.dx); i <= int((soil.x + radius) / sim.dx); ++i) {
            const int cell = sim.idx(i, j);
            g.sim.dirt[cell] = 1;
            g.sim.grass[cell] = g.sim.snow[cell] = g.sim.m[cell] = g.sim.w[cell] = 0;
        }
    }
}

void gardenTools(Garden& test, Checks& checks) {
    Game& g = test.game;
    const auto& sim = g.sim;
    const vec2 soil{sim.width() * .53f, sim.depth() * .79f};
    dryBed(g, soil, .06f);
    g.setTable(Pose{vec3(.13f, .77f, -.22f), quat::axisAngle({0, 1, 0}, .63f)});
    test.frame(soil);
    const vec3 aimed = g.worldToSim(test.mouse.cursorWorld);
    checks.expect(test.mouse.overGarden && std::abs(aimed.x - soil.x) < .005f && std::abs(aimed.z - soil.y) < .005f,
                  "cursor hits the pointed patch after translating and turning the table");
    test.frame({-1, -1}, true, true);
    checks.expect(!test.mouse.overGarden, "a click outside the plot has no soil target");
    checks.expect(test.mouse.choose(g, 1), "select the scoop in free play");
    const float before = g.tools[Tool::Scoop].load;
    test.settle(soil);
    checks.expect(g.tools[Tool::Scoop].load == before, "selecting or hovering the scoop never digs");
    test.click(soil);
    test.settle(soil);
    checks.expect(g.tools[Tool::Scoop].load > before, "a quick click picks up real soil");
    const float tapLoad = g.tools[Tool::Scoop].load;
    const vec2 drop{soil.x - .13f, soil.y - .09f};
    const float beforeDrop = g.sim.sandAt(drop.x, drop.y);
    test.settle(drop, 30);
    checks.expect(g.tools[Tool::Scoop].load == tapLoad, "moving the loaded scoop keeps the dirt until the next press");
    test.frame(drop, false, true); // a complete trackpad click can arrive between two frames
    test.settle(soil, 80);
    checks.expect(g.tools[Tool::Scoop].load <= 1e-8f && g.sim.sandAt(drop.x, drop.y) > beforeDrop &&
                  std::hypot(g.soilPourAt.x - drop.x, g.soilPourAt.y - drop.y) < .005f,
                  "a single ordinary click deposits the complete load at the clicked destination");
    const vec2 longDig{soil.x - .10f, soil.y};
    dryBed(g, longDig, .06f);
    test.frame(longDig, true, true);
    const float smallRing = test.mouse.cursorRadius;
    const vec3 blade = g.worldToSimRot(g.tools[Tool::Scoop].pose.q).rotate({0,0,-1});
    const vec2 drift{longDig.x + .04f, longDig.y + .02f};
    for (int i = 1; i < 24; ++i) test.frame(drift, true);
    const float midRing = test.mouse.cursorRadius;
    for (int i = 24; i < 60; ++i) test.frame(drift, true);
    const vec3 digCenter = g.worldToSim(test.mouse.cursorWorld);
    checks.expect(blade.y < -.4f && std::hypot(blade.x,blade.z) > .45f &&
                  smallRing < midRing && midRing < test.mouse.cursorRadius && test.mouse.cursorRadius > 2 * smallRing &&
                  std::hypot(digCenter.x-longDig.x,digCenter.z-longDig.y) < .002f,
                  "the angled shovel digs at the pressed spot and its ring expands with hold time");
    test.frame(longDig);
    checks.expect(test.mouse.cursorRadius == smallRing, "lifting the shovel resets the digging ring");
    const float heldLoad = g.tools[Tool::Scoop].load;
    checks.expect(heldLoad > 1.5f * tapLoad, "a long press on one patch collects substantially more dirt than a tap");
    test.frame(drop, true, true, true);
    test.frame(drop, true);
    test.frame(drop);
    checks.expect(g.tools[Tool::Scoop].load == heldLoad, "pressing over the toolbar never starts a pour on re-entry");
    for (int i = 0; i < 75; ++i) test.frame(drop, true, i == 0);
    checks.expect(g.tools[Tool::Scoop].load == 0, "holding the deposit click empties the scoop once without digging again");
    test.frame(drop);
    // A very shallow cut may leave less than a full soil clump in the bowl.
    Tool& scoop = g.tools[Tool::Scoop];
    scoop.load = 2.2e-7f;
    scoop.loadDirt = 1.f;
    scoop.pourAccum = 0;
    test.frame(drop, true, true);
    checks.expect(scoop.load == 0 && std::any_of(g.particles.list.begin(),g.particles.list.end(),[](const Particle& p) {
        return p.kind == PKind::Sand && std::abs(p.vol-2.2e-7f) < 1e-10f;
    }), "depositing a shallow bite releases the last partial soil clump");
    test.frame(drop);
    checks.expect(test.mouse.choose(g, 2), "select the bottle");
    const float moisture = highestAt(sim, sim.m, soil, .04f);
    test.click(soil);
    test.settle(soil);
    checks.expect(highestAt(sim, sim.m, soil, .04f) > moisture + .001f || highestAt(sim, sim.w, soil, .04f) > .00001f,
                  "a quick watering click wets the pointed soil");
    test.frame(soil, false, true);
    int sprayFrames = g.tools[Tool::Bottle].trigger > 0;
    for (int i = 0; i < 30; ++i) {
        test.frame(soil);
        sprayFrames += g.tools[Tool::Bottle].trigger > 0;
    }
    checks.expect(sprayFrames > 0 && sprayFrames <= 9, "a between-frame click makes one short squirt");
    bool continuous = true;
    for (int i = 0; i < 50; ++i) {
        test.frame(soil, true, i == 0);
        continuous &= g.tools[Tool::Bottle].trigger > 0;
    }
    test.frame(soil);
    checks.expect(continuous && g.tools[Tool::Bottle].trigger == 0, "the spray stays on through a long press and stops on release");
    checks.expect(test.mouse.choose(g, 5), "select the seed pouch");
    test.mouse.chooseSeed(g, int(SeedKind::Berry));
    test.mouse.choose(g, 1);
    test.mouse.choose(g, 5);
    checks.expect(test.mouse.selectedSeed == int(SeedKind::Berry), "returning to Seeds remembers an explicitly chosen unlocked variety");
    checks.expect(test.mouse.chooseSeed(g, int(SeedKind::Sunbell)), "choose a sunbell from the seed list");
    const vec2 ground{soil.x + .048f, soil.y - .048f};
    test.frame(ground, true, true, false, true);
    test.settle(ground);
    const bool sown = std::any_of(g.world.seeds.begin(), g.world.seeds.end(), [&](const PlantedSeed& s) {
        return !s.inHole && s.kind == int(SeedKind::Sunbell) && std::hypot(s.x - ground.x, s.z - ground.y) < .04f;
    });
    if (!sown) {
        LOGE("maccontrols: sow target %.3f %.3f, seed kind %d, pouch held by %d, seeds on ground %zu", ground.x, ground.y,
             g.tools[Tool::Seeds].species, g.tools[Tool::Seeds].heldBy, g.world.seeds.size());
        for (const auto& seed : g.world.seeds) LOGE("maccontrols: seed %d at %.3f %.3f", seed.kind, seed.x, seed.z);
    }
    checks.expect(sown, "alternate-click drops a loose sunbell seed for wildlife at the cursor");
}

void packets(Garden& test, Checks& checks) {
    Game& g = test.game;
    MacGardenInput& input = test.mouse;
    const int grass = int(SeedKind::Grass), sunbell = int(SeedKind::Sunbell), berry = int(SeedKind::Berry);
    const int dirt = kSeedKinds + 2;
    g.levelsOn = true;
    g.progress.level = 3;
    input.chooseSeed(g,sunbell);
    bool fullCatalog = true;
    for (int k = 1; k < kSeedKinds; ++k) fullCatalog &= input.chooseSeed(g,k);
    checks.expect(fullCatalog && input.cyclePacket(g,1) && input.selectedSeed == sunbell &&
                  input.cyclePacket(g,-1) && input.selectedSeed == int(SeedKind::Cucumber) &&
                  !input.choosePacket(g,dirt) && !input.chooseSeed(g,grass) &&
                  Progress::seedLevel(sunbell) == 5 && Progress::seedLevel(berry) == 7,
                  "the red pouch wraps around every plant variety, separate from turf and non-garden progression");
    input.choose(g,Tool::Sack+1);
    checks.expect(input.choosePacket(g,kSeedKinds) && input.cyclePacket(g,-1) &&
                  input.selectedPacket() == kSeedKinds+int(GroundMaterial::TallGrass) &&
                  !input.choosePacket(g,sunbell) && input.cyclePacket(g,1) && input.selectedPacket() == kSeedKinds,
                  "the Ground bag wraps through its own five materials");
    g.levelsOn = false;
    const vec2 bed{g.sim.width()*.46f, g.sim.depth()*.51f};
    dryBed(g,bed,.13f);
    g.particles.list.clear();
    input.chooseSeed(g,sunbell);
    test.settle(bed,25);
    test.frame(bed,true,true);
    auto seesLarge = [&](int kind) {
        return std::any_of(g.particles.list.begin(),g.particles.list.end(),[&](const Particle& p) {
            return p.kind == PKind::Seed && p.tag == kind && p.size >= .006f;
        });
    };
    checks.expect(seesLarge(sunbell), "one large Sunbell seed visibly falls from the selected packet");
    for (int i=0; i<70; ++i) test.frame(bed,true);
    test.frame(bed);
    checks.expect(g.world.seeds.size() == 1 && g.world.seeds.front().kind == sunbell,
                  "holding a plant packet yields exactly one seed");
    input.chooseSeed(g,berry);
    const vec2 next{bed.x+.045f,bed.y};
    test.frame(next,false,true,false,true);
    checks.expect(seesLarge(berry), "a full click between frames releases the chosen Berry even with Shift down");
    test.click({next.x+.042f,next.y});
    test.settle(next,25);
    checks.expect(std::count_if(g.world.seeds.begin(),g.world.seeds.end(),[&](const PlantedSeed& s) {
        return s.kind == berry;
    }) == 2, "two quick clicks place two individual Berry seeds");
    input.choose(g,Tool::Sack+1);
    test.settle(bed,90);
    for (int m=0; m<3; ++m) {
        const vec2 spot{bed.x+float(m-1)*.05f,bed.y-.07f};
        if (!input.choosePacket(g,kSeedKinds+m)) {checks.expect(false,"select an unlocked terrain packet"); continue;}
        test.settle(spot,20);
        const float oldHeight = g.sim.sandAt(spot.x,spot.y);
        test.frame(spot,true,true);
        const bool emitted = std::any_of(g.particles.list.begin(), g.particles.list.end(), [&](const Particle& p) {
            return p.kind == PKind::Sand && (p.dirt > .5f) == (m == 2) && (p.snow > .5f) == (m == 1) &&
                   std::hypot(p.p.x-spot.x,p.p.z-spot.y) < .02f;
        });
        for (int i=0; i<25; ++i) test.frame(spot,true);
        test.settle(spot,35);
        checks.expect(emitted && g.sim.sandAt(spot.x,spot.y) > oldHeight + .0005f,
                      m == 0 ? "sand particles land and raise the selected patch" :
                      m == 1 ? "snow particles land and raise the selected patch" :
                               "dirt particles land and raise the selected patch");
    }
    const vec2 lawn{bed.x+.025f,bed.y+.065f};
    for (auto turf : {GroundMaterial::Grass, GroundMaterial::TallGrass}) {
        input.choosePacket(g,kSeedKinds+int(turf));
        test.click(lawn);
        test.settle(lawn,30);
        const float height = highestAt(g.sim,g.sim.grass,lawn,.017f);
        checks.expect(turf == GroundMaterial::Grass ? height >= .4f && height < .8f : height >= .9f,
                      turf == GroundMaterial::Grass ? "grass lands as a low lawn" : "tall grass grows a meadow over the same lawn");
    }
    input.choose(g,Tool::Seeds+1);
    checks.expect(input.selectedSeed == berry, "switching away from Ground restores the chosen plant");
    input.choose(g,Tool::Sack+1);
    checks.expect(input.groundMaterial == GroundMaterial::TallGrass, "switching back to Ground restores its own material");

}

void bedTools(Checks& checks) {
    Garden test(false);
    Game& g = test.game;
    auto& sim = g.sim;
    const vec2 bed{sim.width() * .5f, sim.depth() * .5f};
    g.levelsOn = true;
    g.progress.level = 3;
    checks.expect(test.mouse.choose(g, Tool::Rake + 1) && test.mouse.choose(g, Tool::Hoe + 1) &&
                  Progress::toolLevel(Tool::Rake) == 6 && Progress::toolLevel(Tool::Hoe) == 19,
                  "garden bed tools unlock with Seeds while non-garden progression stays distinct");
    g.levelsOn = false;
    auto resetBed = [&](bool uneven) {
        dryBed(g, bed, .12f);
        for (int j = 0; j < sim.nz; ++j)
            for (int i = 0; i < sim.nx; ++i) {
                const int c = sim.idx(i,j);
                sim.h[c] = .085f + (uneven ? .008f * std::cos(((i + .5f)*sim.dx - bed.x) * 220.f) : 0.f);
                sim.rock[c] = 0;
            }
    };
    auto input = [&](vec2 p, bool down, bool pressed, bool blocked = false) {
        test.mouse.update(g, test.input, g.simToWorld({p.x, .6f, p.y}), {0,-1,0}, .77f, down, pressed, false, blocked);
    };
    for (auto kind : {Tool::Hoe, Tool::Rake}) {
        resetBed(false);
        test.mouse.choose(g, kind + 1);
        const float before = sim.sandAt(bed.x, bed.y);
        input(bed, true, true);
        checks.expect(sim.sandAt(bed.x,bed.y) == before, "choosing and pressing a bed tool waits for a tap or stroke");
        input(bed, false, false);
        vec3 hole;
        checks.expect(g.seedHoleNear(bed.x, bed.y, .012f, hole), "one quick click with either tool makes a plantable depression");
        test.mouse.chooseSeed(g, int(SeedKind::Sunbell));
        test.click(bed);
        test.settle(bed, 65);
        checks.expect(std::any_of(g.world.seeds.begin(), g.world.seeds.end(), [](const auto& s) {
            return s.inHole && s.kind == int(SeedKind::Sunbell);
        }), "the ordinary Seeds tool plants a Sunbell in the new hole");

        resetBed(false);
        test.mouse.choose(g, kind + 1);
        input(bed,true,true);
        input(bed,true,false,true);
        input(bed,false,false);
        checks.expect(std::abs(sim.sandAt(bed.x,bed.y) - .085f) < 1e-6f, "crossing onto UI cancels a pending hole");
        input(bed,false,true);
        checks.expect(g.seedHoleNear(bed.x, bed.y, .012f, hole), "a complete click arriving between two frames still makes one hole");
    }
    for (auto kind : {Tool::Rake, Tool::Hoe}) {
        resetBed(false);
        test.mouse.choose(g,kind+1);
        test.settle(bed,85);
        test.frame(bed,true,true);
        const vec2 gripTarget{bed.x + .16f, bed.y};
        test.frame(gripTarget,true);
        const vec3 head = g.worldToSim(test.mouse.cursorWorld);
        const vec3 grip = g.worldToSim(g.tools[kind].pose.p);
        checks.expect(grip.x - head.x > .03f && grip.y - head.y > .08f &&
                      std::hypot(grip.x-gripTarget.x,grip.z-gripTarget.y) < .004f,
                      kind == Tool::Hoe ? "the hoe is pulled by its raised handle with the blade trailing" :
                                          "the rake is pulled by its raised handle with the teeth trailing");
        test.frame(gripTarget);
    }
    resetBed(true);
    test.mouse.choose(g, Tool::Hoe + 1);
    auto relief = [&] {
        float lo = 1.f, hi = 0;
        for (int i = -4; i <= 4; ++i) {
            const float y = sim.sandAt(bed.x + i*.003f, bed.y);
            lo = std::min(y,lo);
            hi = std::max(y,hi);
        }
        return hi-lo;
    };
    const float before = relief();
    for (int i=0; i<55; ++i) input(bed,true,i==0);
    const float held = relief();
    input(bed,false,false);
    vec3 hole;
    checks.expect(before > .008f && held < before * .25f && !g.seedHoleNear(bed.x,bed.y,.008f,hole),
                  "holding the hoe levels a rough patch without poking a hole on release");
    resetBed(false);
    test.mouse.choose(g, Tool::Rake + 1);
    const vec2 start{bed.x-.085f,bed.y-.04f}, corner{bed.x+.05f,start.y}, end{corner.x,bed.y+.21f};
    input(start,true,true);
    input(corner,true,false);
    input(end,true,false);
    input(end,false,false);
    auto furrows = [&](vec2 p, vec2 across) {
        int count = 0;
        for (int tine=-2; tine<=2; ++tine) {
            float u = tine * .013f;
            auto sample = [&](float w) {return sim.sandAt(p.x+across.x*w,p.y+across.y*w);};
            if (sample(u) + .00065f < .5f*(sample(u-.0065f)+sample(u+.0065f))) ++count;
        }
        return count;
    };
    checks.expect(furrows({bed.x,start.y},{0,1}) >= 4 && furrows({corner.x,bed.y+.14f},{1,0}) >= 4,
                  "a fast rake stroke leaves separate parallel grooves on both legs of a bend");
    checks.expect(std::abs(sim.sandAt(bed.x,bed.y+.085f)-.085f)<1e-6f, "raking changes only the swept strip");
    const float ridge = sim.sandAt(bed.x,start.y+.0065f) - sim.sandAt(bed.x,start.y);
    test.mouse.choose(g,Tool::Hoe+1);
    input(start,true,true);
    input(corner,true,false);
    input(corner,false,false);
    checks.expect(ridge > .001f && std::abs(sim.sandAt(bed.x,start.y+.0065f)-sim.sandAt(bed.x,start.y)) < ridge * .5f,
                  "dragging the hoe smooths out the rake pattern along the stroke");
}

void toolSizeAndPlantCatalog(Garden& test, Checks& checks) {
    using namespace ToolGeo;
    // Verify the actual draw transform, including the moving shovel lip and bag outlets.
    bool contactsMatch = true;
    Tool tool{};
    tool.appear = tool.size = 1.f;
    tool.heldBy = 1;
    tool.pose = {{.32f,.64f,.47f},quat::axisAngle({0,0,1},.72f)};
    for (const auto& [kind, tip] : std::vector<std::pair<Tool::Kind,vec3>>{
        {Tool::Scoop,{0,kBowlYc-kBowlR,kBowlFront}}, {Tool::Bottle,kNozzle},
        {Tool::Rake,{0,kRakeTineY,kRakeHeadZ}}, {Tool::Hoe,{0,kHoeBladeY,kHoeBladeZ}},
        {Tool::Seeds,{0,.05f,0}}, {Tool::Sack,{0,.085f,0}}, {Tool::Shears,{0,0,-.075f}},
        {Tool::Bucket,{0,kBucketRimY,0}}
    }) {
        tool.kind = kind;
        const vec3 contact = tool.pose.transform(tip);
        const mat4 normal = pointerToolFrame(tool,.83f,false), close = pointerToolFrame(tool,.48f,false);
        contactsMatch &= length(normal.transformPoint(tip)-contact) < 1e-5f && length(close.transformPoint(tip)-contact) < 1e-5f &&
                         length(close.transformPoint({})-contact) < length(normal.transformPoint({})-contact);
    }
    tool.kind = Tool::Scoop;
    const vec3 lip = tool.pose.q.conj().rotate(lowestScoopRim(tool.pose.q));
    contactsMatch &= length(pointerToolFrame(tool,.48f,true).transformPoint(lip)-tool.pose.transform(lip)) < 1e-5f;
    checks.expect(contactsMatch,"zoom reduces held tools without moving a blade, nozzle or bag mouth off its target");

    Game& g = test.game;
    const vec2 bed{g.sim.width()*.46f,g.sim.depth()*.51f};
    dryBed(g,bed,.12f);
    World plants;
    for (int k=1; k<kSeedKinds; ++k) plants.addSeed(g.sim,bed.x,bed.y,k,true);
    for (int i=0; i<4*72; ++i) plants.update(g.sim,g.particles,tick,float(i)*tick,true);
    bool allSprouted = true;
    for (int k=1; k<kSeedKinds; ++k) allSprouted &= std::any_of(plants.decor.begin(),plants.decor.end(),[k](const Decor& plant) {
        return plant.state == 0 && plant.kind == uint8_t(seedInfo(k).plant) && plant.grow > 0;
    });
    checks.expect(allSprouted, "all pouch varieties produce their first growth without covering or watering");
    World physicalGarden;
    physicalGarden.addSeed(g.sim,bed.x,bed.y,int(SeedKind::Sunbell),true);
    physicalGarden.update(g.sim,g.particles,4.f,4.f);
    checks.expect(physicalGarden.seeds.size()==1 && !physicalGarden.seeds.front().buried && physicalGarden.decor.empty(),
                  "a plain sandbox still needs cover and suitable conditions for a Sunbell");
}

void growSunbell(Checks& checks) {
    Garden test(false);
    Game& g = test.game;
    const vec2 bed{.33f, .32f};
    dryBed(g, bed, .11f);
    test.mouse.choose(g, 0);
    std::fill(g.sim.h.begin(), g.sim.h.end(), .085f);
    std::fill(g.sim.rock.begin(), g.sim.rock.end(), 0);
    std::fill(g.sim.w.begin(), g.sim.w.end(), 0);
    test.click(bed);
    test.settle(bed, 32);
    const float tapDepth = .085f - g.sim.sandAt(bed.x,bed.y);
    checks.expect(tapDepth > .0001f && tapDepth < .004f, "a quick hand pat leaves a visible impression under four millimeters");
    for (int frame = 0; frame < 80; ++frame) test.frame(bed, true, frame == 0);
    test.frame(bed);
    const float holdDepth = .085f - g.sim.sandAt(bed.x,bed.y);
    checks.expect(holdDepth > tapDepth + .002f && holdDepth < .015f, "a sustained hand press deepens gradually and stops near the original surface");
    vec3 hole;
    if (!g.seedHoleNear(bed.x, bed.y, .020f, hole)) LOGE("maccontrols: hand tap %.5f hold %.5f water %.5f",tapDepth,holdDepth,g.sim.waterAt(bed.x,bed.y));
    checks.expect(g.seedHoleNear(bed.x, bed.y, .020f, hole), "a deliberate hand press prepares a usable planting hole");
    test.mouse.chooseSeed(g, int(SeedKind::Sunbell));
    test.click(bed);
    test.settle(bed, 55);
    const auto seed = std::find_if(g.world.seeds.begin(), g.world.seeds.end(), [&](const PlantedSeed& s) {
        return s.inHole && s.kind == int(SeedKind::Sunbell) && std::hypot(s.x - bed.x, s.z - bed.y) < .025f;
    });
    checks.expect(seed != g.world.seeds.end(), "clicking the hole places the selected sunbell seed inside");
    if (seed == g.world.seeds.end()) return;
    const vec2 at{seed->x, seed->z};
    test.settle(at,32);
    checks.expect(std::any_of(g.world.signs.begin(),g.world.signs.end(),[&](const World::Sign& sign) {
        return sign.kind == uint8_t(DecorKind::Sunbell) && sign.draw == kDecorVariants && std::hypot(sign.x-at.x,sign.z-at.y)<.02f;
    }), "an unwatered seed in a prepared hole shows a sprout within two seconds");
    test.settle(at,3*72);
    auto plantAt = [&] {
        return std::find_if(g.world.decor.begin(),g.world.decor.end(),[&](const Decor& d) {
            return d.state == 0 && d.kind == uint8_t(DecorKind::Sunbell) && std::hypot(d.x-at.x,d.z-at.y) < .025f;
        });
    };
    const auto young = plantAt();
    checks.expect(young != g.world.decor.end(), "the seed establishes itself without a covering scoop or watering click");
    if (young == g.world.decor.end()) return;
    const float beforeWater = young->grow;
    test.click(at);
    test.settle(at,30);
    checks.expect(g.world.seeds.empty(), "an established sprout occupies its planting hole");
    test.mouse.choose(g, 2);
    for (int frame = 0; frame < 60; ++frame) test.frame(at, true, frame == 0);
    test.settle(at, 5 * 72);
    checks.expect(plantAt() != g.world.decor.end() && plantAt()->grow > beforeWater,
                  "watering the new sprout progresses it toward a mature Sunbell");
}

void growCucumber(Checks& checks, const std::string& directory) {
    Garden test(false);
    Game& g = test.game;
    const vec2 bed{.33f, .32f};
    dryBed(g, bed, .12f);
    g.visitors.list.clear();
    g.creatures.nextArrivalIn = 300;
    std::fill(g.sim.h.begin(), g.sim.h.end(), .085f);
    std::fill(g.sim.rock.begin(), g.sim.rock.end(), 0);
    MacJournal menu;
    menu.open(g);
    menu.activate(g, JournalSupplies);
    const int cucumber = int(SeedKind::Cucumber);
    const auto catalog = menu.view(g);
    checks.expect(!catalog.rows.empty() && catalog.rows.front().choices.front().action == JournalSeed + cucumber &&
                  catalog.rows.front().detail == MacGardenInput::plantCare(cucumber), "the seed catalog leads with the cucumber recipe and an equip action");
    menu.activate(g, JournalSeed + cucumber);
    checks.expect(test.mouse.chooseSeed(g,menu.takeSeedRequest()), "the seed catalog equips cucumber seeds");
    std::fill(g.sim.dirt.begin(), g.sim.dirt.end(), 0);
    test.click(bed);
    test.settle(bed, 55);
    checks.expect(g.world.seeds.size() == 1 && !g.world.seeds.front().inHole && !g.world.seeds.front().buried &&
                  test.mouse.hint.find(language()=="en" ? "Dirt" : "泥土") != std::string::npos,
                  "a cucumber dropped on sand stays loose and shows its required bed");
    test.mouse.choose(g, 0);
    test.click(bed);
    checks.expect(g.world.carriedSeed && g.world.carriedSeed->kind == cucumber && g.world.seeds.empty(),
                  "Hand picks up the misplaced seed without changing its variety");
    dryBed(g, bed, .12f);
    test.click(bed);
    checks.expect(!g.world.carriedSeed && g.world.seeds.size() == 1 && g.world.seeds.front().inHole,
                  "Hand plants the carried cucumber in suitable dirt");
    test.mouse.chooseSeed(g,cucumber);
    test.click(bed);
    test.settle(bed, 4 * 72);
    auto vines = [&]() {
        return std::count_if(g.world.decor.begin(),g.world.decor.end(),[](const Decor& plant) {
            return plant.state == 0 && plant.kind == uint8_t(DecorKind::CucumberVine);
        });
    };
    checks.expect(vines() == 1 && g.world.seeds.empty(), "a click on flat dirt sprouts a cucumber without a hole, cover or duplicate");
    if (vines() != 1) return;
    auto vine = [&]() -> Decor& { return *std::find_if(g.world.decor.begin(),g.world.decor.end(),[](const Decor& plant) {
        return plant.state == 0 && plant.kind == uint8_t(DecorKind::CucumberVine);
    }); };
    checks.expect(test.mouse.hoverNeed == PlantNeed::Water &&
                  test.mouse.plantStatus.find(language()=="en" ? "Needs water" : "需要浇水") != std::string::npos,
                  "hover identifies a thirsty young vine");
    const float young = vine().grow;
    test.mouse.choose(g, Tool::Bottle + 1);
    for (int frame = 0; frame < 80; ++frame) test.frame(bed, true, frame == 0);
    test.settle(bed, 50);
    checks.expect(test.mouse.hoverNeed == PlantNeed::None &&
                  test.mouse.plantStatus.find(language()=="en" ? "Watered" : "水分充足") != std::string::npos,
                  "the hover indicator updates after watering through the same pointer");
    checks.expect(vine().grow > young, "watering the planted cucumber starts its vine growing");
    for (int i = 0; i < 50*72; ++i) g.world.update(g.sim,g.particles,tick,i*tick,true);
    checks.expect(plantStage(vine()) == 3, "a watered vine forms ripe fruit in daylight");
    test.mouse.choose(g, 0);
    test.click(bed);
    test.click(bed);
    const auto slices = std::count_if(g.world.props.begin(),g.world.props.end(),[](const Prop& p) { return p.kind == Prop::Cucumber; });
    checks.expect(slices == 1 && plantStage(vine()) == 2, "Hand harvests one edible slice and leaves the vine flowering for another crop");
    if (slices == 1) {
        const Prop& slice = *std::find_if(g.world.props.begin(),g.world.props.end(),[](const Prop& p) { return p.kind == Prop::Cucumber; });
        test.click({slice.p.x,slice.p.z});
        const vec2 destination{bed.x-.11f,bed.y-.06f};
        test.settle(destination,32);
        checks.expect(g.heldProp[1] >= 0 && g.world.props[size_t(g.heldProp[1])].kind == Prop::Cucumber,
                      "Hand picks up the harvested cucumber");
        test.click(destination);
        test.settle(destination,70);
        checks.expect(g.heldProp[1] < 0 && std::any_of(g.world.props.begin(),g.world.props.end(),[&](const Prop& p) {
            return p.kind == Prop::Cucumber && std::hypot(p.p.x-destination.x,p.p.z-destination.y)<.03f;
        }), "Hand sets the cucumber down in a new spot");
    }
    g.slotBase = directory + "/cucumbers";
    g.savePath = Game::slotPath(g.slotBase, 1);
    const bool saved = g.saveGarden();
    g.playJournalGarden(2, false);
    test.settle({-1,-1}, 250);
    g.playJournalGarden(1, false);
    test.settle({-1,-1}, 250);
    checks.expect(saved && g.slot == 1 && vines() == 1 && plantStage(vine()) == 2 &&
                  std::any_of(g.world.props.begin(),g.world.props.end(),[](const Prop& p) { return p.kind == Prop::Cucumber; }),
                  "a harvested vine and its edible slice survive saving and reopening the garden");
}

void forageGarden(Checks& checks, bool pointer = true) {
    Garden test(false,pointer);
    Game& g = test.game;
    const vec2 start{.06f,.18f}, food{g.sim.width()-.07f,.18f};
    g.world.clear();
    std::fill(g.sim.h.begin(),g.sim.h.end(),.07f);
    std::fill(g.sim.rock.begin(),g.sim.rock.end(),0);
    std::fill(g.sim.w.begin(),g.sim.w.end(),0);
    std::fill(g.sim.snow.begin(),g.sim.snow.end(),0);
    std::fill(g.sim.grass.begin(),g.sim.grass.end(),0);
    std::fill(g.sim.dirt.begin(),g.sim.dirt.end(),0);
    const auto bedAllows = [&](SeedKind seed) { return g.world.canSowAt(g.sim,int(seed),food.x,food.y); };
    checks.expect(bedAllows(SeedKind::Cactus) && !bedAllows(SeedKind::Cucumber) && !bedAllows(SeedKind::Lotus),
                  "dry sand accepts cactus and leaves dirt and pond seeds loose");
    std::fill(g.sim.snow.begin(),g.sim.snow.end(),1);
    checks.expect(bedAllows(SeedKind::Frostbloom) && !bedAllows(SeedKind::Cactus), "snow accepts frostbloom");
    std::fill(g.sim.snow.begin(),g.sim.snow.end(),0);
    std::fill(g.sim.w.begin(),g.sim.w.end(),.015f);
    checks.expect(bedAllows(SeedKind::Lotus) && !bedAllows(SeedKind::Rice) && !bedAllows(SeedKind::Cucumber),
                  "deep water accepts lotus but rejects rice and land crops");
    std::fill(g.sim.w.begin(),g.sim.w.end(),.004f);
    std::fill(g.sim.dirt.begin(),g.sim.dirt.end(),1);
    checks.expect(bedAllows(SeedKind::Rice) && !bedAllows(SeedKind::Cucumber), "shallow water over dirt accepts rice");
    std::fill(g.sim.w.begin(),g.sim.w.end(),0);
    std::fill(g.sim.dirt.begin(),g.sim.dirt.end(),0);
    CritterCtx ctx;
    ctx.sim = &g.sim;
    ctx.world = &g.world;
    ctx.parts = &g.particles;
    ctx.dt = .05f;
    auto guest = [&](const char* species) {
        g.visitors.clear();
        g.visitors.nextArrival = 1000;
        g.visitors.noLeaving = true;
        Visitor v;
        v.sp = speciesByKey(species);
        v.spirit = 0;
        v.state = Visitor::Idle;
        v.p = {start.x,g.sim.surfaceAt(start.x,start.y),start.y};
        g.visitors.list.push_back(v);
    };
    auto reachesFood = [&](float reach = .055f) {
        for (int i=0; i<2400 && !g.visitors.list.front().fed; ++i) {
            ctx.time += ctx.dt;
            g.visitors.update(ctx);
        }
        const Visitor& diner = g.visitors.list.front();
        if (!diner.fed || std::hypot(diner.p.x-food.x,diner.p.z-food.y) >= reach)
            LOGI("maccontrols: forage %s fed %d at %.3f,%.3f target %.3f,%.3f food %.3f,%.3f soil enabled %d",
                 speciesDef(diner.sp).key.c_str(),diner.fed,diner.p.x,diner.p.z,diner.target.x,diner.target.y,food.x,food.y,g.visitors.soilFood);
        return diner.fed && std::hypot(diner.p.x-food.x,diner.p.z-food.y) < reach;
    };
    guest("snail");
    g.world.addProp(g.sim,Prop::Cucumber,start.x+.02f,start.y);
    g.world.props.back().held = true;
    g.world.addProp(g.sim,Prop::Berries,start.x+.03f,start.y);
    g.world.addPlant(g.sim,DecorKind::CucumberVine,food.x,food.y,1.f);
    checks.expect(reachesFood() && g.world.decor.back().grow < .9f && g.visitors.eaten.empty(),
                  "Pottle walks across the garden to a ripe vine, leaves held food and berries alone and eats once");
    g.world.clear();
    guest("sparrow");
    g.world.addSeed(g.sim,start.x+.01f,start.y,int(SeedKind::Sunbell),true);
    g.world.addSeed(g.sim,food.x,food.y,int(SeedKind::Sunbell),false);
    checks.expect(reachesFood() && g.visitors.eatenSeeds.size() == 1 && g.visitors.eatenSeeds.front().x == food.x,
                  "a seed-eating guest passes a planted seed to forage for a distant loose one");
    guest("butterfly");
    g.world.addProp(g.sim,Prop::AppleFruit,food.x,food.y);
    checks.expect(reachesFood() && g.visitors.eaten.size() == 1,
                  "a fruit-eating guest finds a picked apple on its own");
    g.world.clear();
    guest("worm");
    dryBed(g,food,.035f);
    // The worm bites the nearest edge of the 7 cm patch, within mouth reach of its target cell.
    checks.expect(reachesFood(.075f) && g.sim.dirtAt(g.visitors.list.front().target.x,g.visitors.list.front().target.y) > .5f,
                  "an Earthworm travels to a patch of bare rich dirt without a feeding gesture");
    guest("snail");
    g.world.clear();
    g.world.addProp(g.sim,Prop::Cucumber,start.x,start.y);
    g.visitors.list.push_back(g.visitors.list.front());
    g.visitors.update(ctx);
    checks.expect(g.visitors.eaten.size() == 1 && std::count_if(g.visitors.list.begin(),g.visitors.list.end(),
                  [](const Visitor& v) { return v.fed; }) == 1, "two nearby guests can claim a loose slice only once");
}

void xrGarden(Checks& checks, const std::string& directory) {
    Garden test(false,false);
    Game& g = test.game;
    const vec2 bed{.30f,.26f};
    const int cucumber = int(SeedKind::Cucumber);
    g.visitors.clear();
    g.visitors.nextArrival = 300;
    dryBed(g,bed,.08f);
    std::fill(g.sim.h.begin(),g.sim.h.end(),.08f);
    std::fill(g.sim.w.begin(),g.sim.w.end(),0);
    std::fill(g.sim.rock.begin(),g.sim.rock.end(),0);
    g.savePath = directory+"/xr-garden";
    FrameInput frame{};
    frame.dt = tick;
    frame.head = test.input.head;
    Haptics feedback;
    const auto step = [&](vec2 pos, float height, float grab, float trigger, bool primary=false) {
        HandInput& hand = frame.hands[1];
        hand.valid = hand.aimValid = true;
        hand.grip = hand.aim = {g.simToWorld({pos.x,g.sim.surfaceAt(pos.x,pos.y)+height,pos.y}),quat()};
        hand.grab = grab; hand.use = trigger; hand.primary = primary;
        frame.time += tick;
        g.update(frame,feedback);
    };
    checks.expect(g.world.cropsGrowThroughCover && g.visitors.forageGarden, "XR garden loads shared crop and guest rules");
    const auto model = [&](WorldModel m) { return g.worldAssets[size_t(m)].inToolGripSpace(); };
    checks.expect(model(WorldModel::ToolHoe) && model(WorldModel::ToolRake) && model(WorldModel::ToolPouch) &&
                  model(WorldModel::ToolScoop) && model(WorldModel::ToolSack) && model(WorldModel::ToolBottle),
                  "XR loads all six Blender tools in the physical grip frame");
    g.world.addSeed(g.sim,bed.x-.11f,bed.y,cucumber,false);
    step({bed.x-.11f,bed.y},.009f,0,1);
    checks.expect(g.pinchSeed[1] == cucumber && g.world.seeds.empty(), "XR trigger picks up a loose cucumber from sand");
    step({bed.x-.11f,bed.y},.015f,0,1);
    checks.expect(g.seedAim[1].valid && !g.seedAim[1].suits, "XR indicates unsuitable sand while carrying the seed");
    step(bed,.027f,0,1);
    step(bed,.027f,0,0);
    checks.expect(g.world.seeds.size()==1 && !g.world.seeds.front().inHole && g.world.seeds.front().age < 0,
                  "XR release over flat dirt sets one seed down loose, to root by itself in two minutes (a seed-eater may come first)");
    if (g.world.seeds.size()==1) {
        g.sim.deposit(bed.x,bed.y,.36f*g.sim.dx*g.sim.dx,.4f,1.f);
        for (int i=0; i<300; ++i) g.world.update(g.sim,g.particles,tick,i*tick,true);
        checks.expect(g.world.seeds.empty() && g.world.decor.size()==1, "XR sprout survives a deep covering of dirt");
    }
    if (!g.world.decor.empty()) {
        std::fill(g.sim.m.begin(),g.sim.m.end(),0);
        step(bed,.015f,0,0);
        checks.expect(g.gardenHoverThirsty && g.gardenHover.find(tr("garden.crop.thirsty"))!=std::string::npos,
                      "an XR controller near a thirsty plant shows its water status");
        std::fill(g.sim.m.begin(),g.sim.m.end(),.7f);
        step(bed,.015f,0,0);
        checks.expect(!g.gardenHoverThirsty && g.gardenHover.find(tr("garden.crop.watered"))!=std::string::npos,
                      "XR hover switches to watered when the soil is damp");
        g.world.decor.front().grow = 1;
        step(bed,.014f,1,0);
        checks.expect(g.heldProp[1]>=0 && g.world.props[size_t(g.heldProp[1])].kind==Prop::Cucumber,
                      "a physical grip harvests ripe fruit into the XR hand");
        step({bed.x+.09f,bed.y},.024f,1,0);
        step({bed.x+.09f,bed.y},.024f,0,0);
        checks.expect(g.heldProp[1]<0 && !g.world.props.empty() && !g.world.props.front().held, "releasing places the XR harvest");
    }
    g.levelsOn = true;
    g.progress.level = 3;
    checks.expect(g.opened(Unlock::Tool,Tool::Hoe) && g.opened(Unlock::Tool,Tool::Sack) && g.opened(Unlock::Seed,cucumber),
                  "the XR equipment and cucumber packet are available at the same garden level");
    g.levelsOn = false;
    Tool& pouch = g.tools[Tool::Seeds];
    pouch.heldBy = 1; pouch.holdBlend = 1; pouch.species = int(SeedKind::Parasol);
    step(bed,.13f,1,0,true);
    checks.expect(pouch.species==cucumber && g.seedTagKind==cucumber, "A cycles the XR pouch to the cucumber packet");
    size_t emitted = 0;
    for (int i=0; i<100; ++i) {
        step(bed,.13f,1,1);
        for (const Particle& p : g.particles.list) if (p.kind == PKind::Seed && p.tag == cucumber) ++emitted;
        g.particles.list.clear();
    }
    checks.expect(emitted==1,"holding the XR pouch trigger dispenses exactly one plant seed");
    step(bed,.13f,1,0);
    step(bed,.13f,1,1);
    checks.expect(std::any_of(g.particles.list.begin(),g.particles.list.end(),[&](const Particle& p) {
        return p.kind==PKind::Seed && p.tag==cucumber;
    }), "a new XR trigger press releases the next seed of the selected variety");
    step(bed,.13f,0,0);
    Tool& sack = g.tools[Tool::Sack];
    sack.heldBy = 1; sack.holdBlend = 1; sack.species = int(GroundMaterial::Snow);
    step(bed,.12f,1,0,true);
    checks.expect(sack.species==int(GroundMaterial::Grass) && g.tagTool==Tool::Sack && g.tagCount==5, "XR Ground offers all five selectable materials");
    step(bed,.12f,1,0);
    step(bed,.12f,1,0,true);
    for (int i=0; i<10; ++i) step(bed,.12f,1,1);
    checks.expect(sack.species==int(GroundMaterial::TallGrass) && std::any_of(g.particles.list.begin(),g.particles.list.end(),
                  [](const Particle& p){return p.kind==PKind::Turf && p.tag==1;}), "the XR Ground bag pours tall grass particles");
    step(bed,.13f,0,0);
    const vec2 tile{.13f,.15f};
    const auto offer = [&] {
        g.propTray = {{Prop::Umbrella,g.simToWorld({tile.x,g.sim.surfaceAt(tile.x,tile.y)+.025f,tile.y}),0}};
        step(tile,.025f,1,0);
    };
    g.lanternPoints = 10;
    offer();
    checks.expect(g.shopPending[1] && g.lanternPoints==10, "lifting an XR shop preview reserves no points");
    step(bed,.033f,1,0);
    step(bed,.033f,0,0);
    checks.expect(!g.shopPending[1] && g.lanternPoints==4 && g.heldProp[1]<0, "placing the XR parasol buys it for six points");
    g.lanternPoints=10;
    offer();
    step({-.085f,tile.y},.05f,1,0);
    step({-.085f,tile.y},.05f,0,0);
    checks.expect(!g.shopPending[1] && g.lanternPoints==10 && std::count_if(g.world.props.begin(),g.world.props.end(),
                  [](const Prop& p){ return p.kind==Prop::Umbrella; })==1, "releasing outside the garden cancels the XR purchase");
    g.visitors.placeResident(speciesByKey("worm"),g.sim,{.12f,.08f},.3f);
    step(tile,.04f,0,0);
    step(tile,.04f,0,0);
    checks.expect(g.lanternPoints==20, "a new XR resident credits exactly ten points");
    std::vector<BorderLantern> lamps;
    gardenBorderLanterns(g,lamps);
    if (!lamps.empty()) {
        const vec3 lamp = lamps.front().center;
        step({lamp.x,lamp.z},lamp.y-g.sim.surfaceAt(lamp.x,lamp.z),0,0);
        checks.expect(g.gardenHover.find(tr(speciesDef(lamps.front().species).text.c_str()))!=std::string::npos,
                      "an XR hand at the stone border identifies the lantern owner");
    } else checks.expect(false,"the resident has a border lantern");
    g.visitors.clear();
    dryBed(g,bed,.10f);
    std::fill(g.sim.h.begin(),g.sim.h.end(),.08f);
    using namespace ToolGeo;
    for (Tool::Kind kind : {Tool::Hoe, Tool::Rake, Tool::Scoop}) {
        std::fill(g.sim.h.begin(),g.sim.h.end(),.08f);
        const vec3 tip = kind==Tool::Hoe ? vec3{0,kHoeBladeY,kHoeBladeZ} : kind==Tool::Rake ?
            vec3{0,kRakeTineY,kRakeHeadZ} : vec3{0,kBowlYc-kBowlR,kBowlFront+.009f};
        Tool& tool = g.tools[kind];
        tool.heldBy=1; tool.holdBlend=1; tool.holdAsGrabbed=false;
        const auto touch = [&](float height, float grab) {
            const vec3 grip = g.simToWorld(vec3(bed.x,height,bed.y)-tip);
            tool.pose = {grip,g.boxPose.q};
            HandInput& hand = frame.hands[1];
            hand.grip = hand.aim = {grip,g.boxPose.q*quat::axisAngle({1,0,0},.6f)};
            hand.grab=grab; hand.use=0; hand.primary=false;
            frame.time+=tick; g.update(frame,feedback);
        };
        touch(.084f,1); touch(.076f,1);
        if (kind==Tool::Scoop) {
            const float first = tool.scoopRadius;
            for (int i=0;i<45;++i) touch(.069f,1);
            checks.expect(first > 0 && tool.scoopRadius > first+.01f && tool.load > 0,
                          "a sustained angled XR dig widens its guide and collects a scoop of soil");
        } else {
            touch(.11f,1);
            vec3 hole;
            checks.expect(g.seedHoleNear(bed.x,bed.y,.02f,hole),kind==Tool::Hoe ?
                          "a quick physical hoe tap prepares a seed hole" : "a quick physical rake tap prepares a seed hole");
        }
        touch(.13f,0);
    }
}

void coverSeeds(Checks& checks) {
    Garden test(false);
    Game& g = test.game;
    const vec2 bed{.33f, .32f};
    dryBed(g, bed, .12f);
    std::fill(g.sim.h.begin(), g.sim.h.end(), .06f);
    std::fill(g.sim.rock.begin(), g.sim.rock.end(), 0);
    std::fill(g.sim.w.begin(), g.sim.w.end(), 0);
    g.visitors.list.clear();
    g.creatures.nextArrivalIn = 300;
    const int cucumber = int(SeedKind::Cucumber);
    test.mouse.chooseSeed(g,cucumber);
    test.settle(bed, 45);
    test.click(bed);
    test.settle(bed, 24);
    if (g.world.seeds.size() != 1) { checks.expect(false, "plant one cucumber for the burial check"); return; }
    const PlantedSeed seed = g.world.seeds.front();
    // Apply a deep, damp load through the same soil deposition used by the shovel and ground bag.
    g.sim.deposit(seed.x, seed.z, .36f * g.sim.dx * g.sim.dx, .4f, 1.f);
    const float cover = g.sim.sandAt(seed.x,seed.z) - seed.restY;
    g.world.update(g.sim, g.particles, .5f, g.time, true);
    checks.expect(cover > .03f && g.world.seeds.size() == 1 && g.world.seeds.front().age > seed.age &&
                  std::any_of(g.world.signs.begin(), g.world.signs.end(), [](const World::Sign& s) {
                      return s.kind == uint8_t(DecorKind::CucumberVine) && s.draw == kDecorVariants;
                  }), "a planted cucumber continues germinating and shows its sprout under more than 3 cm of dirt");
    for (int i = 0; i < 4 * 72; ++i) g.world.update(g.sim, g.particles, tick, g.time + i*tick, true);
    checks.expect(g.world.seeds.empty() && g.world.sprouted == 1, "deeply covered seed becomes exactly one plant at its original spot");

    if (g.world.decor.size() == 1) {
        std::fill(g.sim.h.begin(), g.sim.h.end(), seed.restY + .002f);
        g.world.update(g.sim, g.particles, tick, g.time, true);
        checks.expect(g.world.decor.front().state == 0 &&
                      std::abs(g.world.decorBaseY(g.sim,g.world.decor.front()) - g.sim.sandAt(seed.x,seed.z)) < 1e-5f,
                      "a mound settling back toward planting depth keeps the stem at the soil surface");
    }
    World loose, physical;
    loose.cropsGrowThroughCover = true;
    for (World* world : {&loose, &physical}) world->addSeed(g.sim, bed.x, bed.y, cucumber);
    loose.update(g.sim, g.particles, tick, g.time, true);
    checks.expect(!loose.seeds.front().buried && loose.seeds.front().age == 0, "an uncovered loose seed stays available to wildlife");
    g.sim.deposit(bed.x, bed.y, .36f * g.sim.dx * g.sim.dx, .4f, 1.f);
    loose.update(g.sim, g.particles, 6.f, g.time, true);
    physical.update(g.sim, g.particles, 6.f, g.time);
    checks.expect(loose.seeds.empty() && loose.decor.size() == 1 &&
                  physical.seeds.size() == 1 && physical.seeds.front().age == 0,
                  "a garden seed grows through deep damp dirt and a plain sandbox keeps its depth limit");

    // An already established sprout can also be covered while waiting for daylight.
    dryBed(g, bed, .12f);
    std::fill(g.sim.h.begin(), g.sim.h.end(), .06f);
    g.world.addPlant(g.sim, DecorKind::CucumberVine, bed.x, bed.y, .12f);
    g.timeOfDay = 22;
    const float before = g.sim.sandAt(bed.x,bed.y);
    test.mouse.choose(g,Tool::Sack+1);
    test.mouse.choosePacket(g,kSeedKinds+int(GroundMaterial::Dirt));
    test.settle(bed, 60);
    for (int i = 0; i < 105; ++i) test.frame(bed, true, i == 0);
    test.settle(bed, 60);
    const Decor& plant = g.world.decor.front();
    checks.expect(g.sim.sandAt(bed.x,bed.y) > before + .005f && plant.state == 0 && plant.grow == .12f,
                  "pouring dirt from the ground bag at night leaves the waiting sprout alive");
    g.world.daylight = true;
    for (int i = 0; i < 45 * 72; ++i) g.world.update(g.sim, g.particles, tick, g.time+i*tick, true);
    checks.expect(plant.state == 0 && plantStage(plant) == 3, "the covered sprout grows ripe after daylight returns");
    std::fill(g.sim.h.begin(), g.sim.h.end(), before - .012f);
    g.world.update(g.sim, g.particles, tick, g.time, true);
    checks.expect(plant.state == 1, "removing soil beneath the original roots still uproots the plant");
}

void firstLantern(Garden& test, Checks& checks) {
    Game& g = test.game;
    MacJournal menu;
    menu.open(g);
    menu.activate(g, JournalSettings);
    menu.activate(g, JournalLesson);
    menu.activate(g, JournalConfirmLesson);
    checks.expect(!menu.isOpen() && g.lesson.beat == Beat::Intro, "begin the First Lantern lesson from the settings page");
    test.settle({-1, -1}, 90);
    test.mouse.beginLesson();
    Beat observed = Beat::Off;
    int framesInBeat = 0;
    for (int frame = 0; frame < 220 * 72 && !g.lesson.done; ++frame) {
        const Beat beat = g.lesson.beat;
        if (beat != observed) { observed = beat; framesInBeat = 0; }
        ++framesInBeat;
        vec2 at{-1, -1};
        bool down = false, pressed = false;
        switch (beat) {
            case Beat::Dig: case Beat::Water: case Beat::Plant: {
                const int tool = beat == Beat::Dig ? 1 : beat == Beat::Water ? 2 : 5;
                if (test.mouse.selectedTool != tool) test.mouse.choose(g, tool);
                at = g.lesson.spot;
                // Follow the journal: hold the Scoop for a hollow, hold Water to wet it, then tap Seeds.
                if (framesInBeat > 36) {
                    pressed = beat == Beat::Plant ? (framesInBeat - 37) % 48 == 0 : framesInBeat == 37;
                    down = beat != Beat::Plant || pressed;
                }
                break;
            }
            case Beat::Feed: case Beat::Home:
                if (test.mouse.selectedTool != 0) test.mouse.choose(g, 0);
                at = g.lesson.outline;
                pressed = down = framesInBeat == 100;
                break;
            case Beat::Turn:
                at = g.lesson.spot;
                pressed = down = framesInBeat == 100;
                break;
            default: break;
        }
        test.frame(at, down, pressed);
    }
    for (Beat beat : {Beat::Intro, Beat::Dig, Beat::Water, Beat::Plant, Beat::Meet, Beat::Feed, Beat::Home, Beat::Turn, Beat::Handoff}) {
        std::string name = std::string("desktop input completes First Lantern step: ") + Tutorial::beatName(beat);
        checks.expect(g.lesson.beatsFired[int(beat)] == 1, name.c_str());
    }
    checks.expect(g.lesson.done && !g.lesson.skipped, "the desktop playthrough reaches free gardening after lighting the First Lantern");
    if (!g.lesson.done) LOGE("maccontrols: lesson stopped at %s", Tutorial::beatName(g.lesson.beat));
}

void controller(Checks& checks) {
    MacGamepad pad;
    GLFWgamepadstate state{};
    state.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1;
    pad.sample(0, state, true);
    state.axes[GLFW_GAMEPAD_AXIS_LEFT_X] = .12f;
    checks.expect(!pad.sample(0, state, true).active, "stick drift leaves the pointer device in control");
    state.axes[GLFW_GAMEPAD_AXIS_LEFT_X] = .5f;
    state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = 1.f;
    GardenPadFrame move = pad.sample(0, state, true);
    checks.expect(move.aimX > 0 && move.aimX < .5f && move.zoom > .99f, "half tilt permits precise aim while the trigger zooms");
    vec2 at = steerGardenPointer({.5f, .5f}, {0, 0, 1}, move, .6f, .4f, .1f);
    checks.expect(at.y > .5f && at.x == .5f, "aim follows screen right after a quarter-turn of the garden camera");
    at = steerGardenPointer({.5f, .99f}, {0, 0, 1}, move, .6f, .4f, 2);
    checks.expect(at.y > 1.f && at.y <= 1.25f, "controller ring can reach the border lanterns and stops at the tabletop margin");
    state.buttons[GLFW_GAMEPAD_BUTTON_Y] = GLFW_PRESS;
    checks.expect(pad.sample(0, state, true).shop && !pad.sample(0, state, true).shop, "Y opens the shop once per press");
    state.buttons[GLFW_GAMEPAD_BUTTON_Y] = GLFW_RELEASE;
    state.buttons[GLFW_GAMEPAD_BUTTON_DPAD_RIGHT] = GLFW_PRESS;
    const auto nextPacket = pad.sample(0,state,true);
    checks.expect(nextPacket.active && nextPacket.packetStep == 1 && !pad.sample(0,state,true).packetStep,
                  "D-pad right cycles one packet per press");
    state.buttons[GLFW_GAMEPAD_BUTTON_DPAD_RIGHT] = GLFW_RELEASE;
    state.buttons[GLFW_GAMEPAD_BUTTON_DPAD_LEFT] = GLFW_PRESS;
    checks.expect(pad.sample(0,state,true).packetStep == -1, "D-pad left cycles back to the previous packet");
    state.buttons[GLFW_GAMEPAD_BUTTON_DPAD_LEFT] = GLFW_RELEASE;
    state.buttons[GLFW_GAMEPAD_BUTTON_A] = GLFW_PRESS;
    auto click = pad.sample(0, state, true);
    checks.expect(click.use && click.confirm && click.pressed && !click.alternate, "south button is the garden action and menu confirm");
    checks.expect(!pad.sample(0, state, true).pressed, "holding to pet never produces a second click");
    pad.waitForRelease();
    checks.expect(!pad.sample(0, state, true).use, "the confirm press that closes a sheet cannot act on soil");
    state.buttons[GLFW_GAMEPAD_BUTTON_A] = GLFW_RELEASE;
    pad.sample(0, state, true);
    state.buttons[GLFW_GAMEPAD_BUTTON_X] = GLFW_PRESS;
    click = pad.sample(0, state, true);
    checks.expect(click.pressed && click.alternate && !click.confirm, "west button offers food or pours without confirming a menu");
    checks.expect(!pad.sample(-1, state, false).use && !pad.sample(1, state, true).use && !pad.sample(1, state, true).use,
                  "disconnect or reconnect with a held button cannot repeat an action");
    state.buttons[GLFW_GAMEPAD_BUTTON_X] = GLFW_RELEASE;
    pad.sample(1, state, true);
    state.buttons[GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] = state.buttons[GLFW_GAMEPAD_BUTTON_DPAD_DOWN] = GLFW_PRESS;
    state.buttons[GLFW_GAMEPAD_BUTTON_B] = state.buttons[GLFW_GAMEPAD_BUTTON_START] = GLFW_PRESS;
    move = pad.sample(1, state, true);
    checks.expect(move.toolStep == 1 && move.focusStep == 1 && move.back && move.journal,
                  "tool belt, menu focus, back and journal use distinct edge presses");
    checks.expect(macControlPrompt("Shift-click to feed", true).find("X/□") != std::string::npos &&
                  macControlPrompt("点击查看", true).find("A/×") != std::string::npos, "English and Chinese controller hints show the face button");
}

void cameraAndCards(Checks& checks) {
    Garden test(false);
    Game& g = test.game;
    g.lesson.leaveGarden(g);
    const Species pottle = speciesByKey("snail"), worm = speciesByKey("worm");
    g.visitors.clear();
    g.creatures.list.clear();
    g.visitors.placeResident(pottle, g.sim, {.25f, .21f}, .75f);
    g.visitors.placeResident(worm, g.sim, {.11f, .13f}, .4f);

    const vec2 up = macPanGarden(g, {}, 0, {0, 1}, .08f);
    const vec2 left = macPanGarden(g, {}, 0, {-1, 0}, .08f);
    const vec2 diag = macPanGarden(g, {}, 0, {1, -1}, .08f);
    checks.expect(up.y < -.079f && left.x < -.079f && diag.x > 0 && diag.y > 0, "WASD moves in screen-relative directions");
    checks.expect(std::abs(std::hypot(diag.x, diag.y) - .08f) < .0001f, "diagonal panning keeps the same speed");
    const vec2 rotated = macPanGarden(g, {}, kPi * .5f, {0, 1}, .08f);
    const vec2 edge = macPanGarden(g, {}, 0, {1, 0}, 4.f);
    checks.expect(rotated.x < -.079f && std::abs(edge.x - .5f*g.sim.width()) < .0001f, "camera pan follows the orbit and stops at the garden edge");

    g.cnote.sp = pottle;
    g.cnote.at = g.visitors.list[0].p;
    g.cnote.appear = 1;
    g.cnote.pose = {g.simToWorld({.25f, .16f, .21f}), quat::axisAngle({1, 0, 0}, -.65f)};
    test.mouse.choose(g, Tool::Scoop + 1);
    auto pressCard = [&](vec2 spot, bool twice = false, bool blocked = false) {
        const Pose pose = g.cnote.pose;
        test.mouse.update(g, test.input, pose.transform({spot.x, spot.y, .2f}), pose.q.rotate({0, 0, -1}),
                          0, true, true, false, blocked, twice);
        return test.mouse.takeCreatureRequest();
    };
    checks.expect(pressCard({}).page == MacCreaturePage::None && g.cnote.sp == pottle && test.input.scoop == ScoopAction::Carry,
                  "a single click on the card consumes the click and keeps the scoop idle");
    checks.expect(pressCard({}, true, true).page == MacCreaturePage::None, "an overlay blocks a card double-click");
    const auto expanded = pressCard({}, true);
    checks.expect(expanded.page == MacCreaturePage::Profile && expanded.profile.species == pottle && expanded.profile.trust == .75f,
                  "double-clicking the angled card opens the right creature in reading view");
    const auto notes = pressCard(Game::cnoteMoreAt());
    checks.expect(notes.page == MacCreaturePage::Notes && notes.profile.species == pottle, "See all notes hits the button on the drawn page");
    g.notes = {{"old Pottle note", {}, 0, pottle}, {"Earthworm note", {}, 0, worm}, {"new Pottle note", {}, 0, pottle}};
    MacJournal journal;
    journal.openCreature(g, notes);
    const auto page = journal.view(g);
    checks.expect(journal.page() == JournalPage::CreatureNotes && page.rows.size() == 2 && page.rows.front().detail == "new Pottle note"
                  && page.rows.back().detail == "old Pottle note" && g.notesUnread() == 1 && g.notes[1].unread,
                  "only this species' notes appear, newest first, and other notes stay unread");
    journal.back(g);
    checks.expect(journal.page() == JournalPage::Creature && journal.view(g).title == tr(speciesDef(pottle).text.c_str()),
                  "Back from creature notes restores the enlarged profile");
    journal.back(g);
    checks.expect(!journal.isOpen(), "Back from an enlarged profile resumes the garden");
    pressCard(Game::cnoteCloseAt(), true);
    checks.expect(g.cnote.sp == kNoSpecies && test.input.scoop == ScoopAction::Carry, "the card's X closes it even on a double-click");
    test.frame({.25f, .21f}, true);
    checks.expect(test.input.scoop == ScoopAction::Carry, "holding the closing click over the exposed soil cannot dig");

    Critter crab;
    crab.hasHome = true;
    crab.home = {.3f,.18f};
    crab.trust = .59f;
    g.creatures.list.push_back(crab);
    std::vector<BorderLantern> lamps;
    gardenBorderLanterns(g, lamps);
    const auto findLamp = [&](Species sp) { return std::find_if(lamps.begin(), lamps.end(), [&](const auto& l){return l.species == sp;}); };
    const auto awake = findLamp(pottle);
    checks.expect(awake != lamps.end() && lamps.size() == 3 && g.slotNow().lanterns == int(lamps.size()), "awake residents and a Scuttlebug burrow each get one lantern");
    if (awake == lamps.end()) return;
    const vec3 original = awake->center;
    g.visitors.list[0].p.x += .09f;
    g.visitors.restNow(0);
    g.time += 24;
    g.finaleT = 25;
    gardenBorderLanterns(g, lamps);
    const auto asleep = findLamp(pottle);
    checks.expect(asleep != lamps.end() && length(asleep->center - original) < .0001f && asleep->sleeping,
                  "a sleeping resident keeps its lantern in place during Lantern Night");
    bool grounded = true, owned = true;
    for (const auto& l : lamps) {
        grounded &= std::abs(l.center.y - .0104f*l.scale + Game::kFloorT) < 1e-6f &&
                    (l.center.z >= g.sim.depth() || l.center.z <= 0 || l.center.x >= g.sim.width() || l.center.x <= 0);
        test.mouse.update(g, test.input, g.simToWorld(l.center + vec3(0,.3f,0)), {0,-1,0}, 0, true,true,false,false);
        const auto owner = test.mouse.takeCreatureRequest();
        owned &= owner.page == MacCreaturePage::Profile && owner.profile.species == l.species && owner.profile.ownsLantern &&
                 owner.profile.sleeping == l.sleeping && owner.profile.burrow == bool(l.critter) && test.input.scoop == ScoopAction::Carry;
        journal.openCreature(g, owner);
        owned &= journal.view(g).description.find(tr(speciesDef(l.species).text.c_str())) != std::string::npos;
        journal.close(g);
    }
    checks.expect(grounded, "each lantern cap rests on the tabletop outside the stones");
    checks.expect(owned, "clicking each border lantern with Scoop selected identifies its actual awake, sleeping or burrow owner");

    test.mouse.choose(g,0);
    auto& watcher = g.visitors.list.front();
    watcher.state = Visitor::Watch;
    watcher.resident = false;
    watcher.p = {.21f,.02f,-.03f};
    test.mouse.update(g, test.input, g.simToWorld(watcher.p+vec3(0,.4f,0)), {0,-1,0}, 0,true,true,false,false);
    checks.expect(!test.mouse.overGarden && g.cnote.sp == watcher.sp, "a Nuvlet waiting outside the soil can still be inspected");
}

void journal(Garden& test, const std::string& base, Checks& checks) {
    Game& g = test.game;
    g.slotBase = base;
    g.savePath = Game::slotPath(base, g.slot);
    MacJournal menu;
    menu.openTitle(g);
    checks.expect(menu.page() == JournalPage::Title && menu.view(g).rows.front().choices.front().action == JournalResume,
                  "title focuses a safe entry action for the selected garden");
    menu.activate(g, JournalGardens);
    menu.back(g);
    checks.expect(menu.page() == JournalPage::Title, "back from the launch slot picker returns to the title");
    menu.activate(g, JournalFieldGuide);
    checks.expect(menu.page() == JournalPage::FieldGuide && menu.view(g, true).rows.front().choices[2].selected,
                  "a controller opens the native field guide on its own layout");
    for (int action = JournalGuideTrackpad; action <= JournalGuideTouch; ++action) {
        menu.activate(g, action);
        const auto guide = menu.view(g);
        checks.expect(guide.rows.front().choices[action - JournalGuideTrackpad].selected && !guide.rows[1].detail.empty(),
                      "each guide device shows a selectable layout with readable instructions");
    }
    menu.back(g);
    checks.expect(menu.page() == JournalPage::Title, "the in-game field guide returns to the launch screen");
    menu.activate(g, JournalResume);
    checks.expect(!menu.isOpen() && g.phase == Phase::Playing, "entering from the title resumes the same garden");
    menu.open(g);
    checks.expect(menu.isOpen() && menu.page() == JournalPage::Home, "open the journal from the garden");
    menu.activate(g, JournalFieldGuide);
    menu.back(g);
    checks.expect(menu.page() == JournalPage::Home, "the field guide reopens the journal when entered during play");
    menu.activate(g, JournalNotes);
    checks.expect(menu.page() == JournalPage::Notes && !menu.view(g).title.empty(), "open the notes page");
    menu.back(g);
    menu.activate(g, JournalSettings);
    menu.activate(g, JournalSetting + int(JSet::Music) * 3 + 1);
    checks.expect(menu.page() == JournalPage::Settings && g.musicLevel == 1, "choose quieter music from the settings page");
    menu.back(g);
    menu.activate(g, JournalSave);
    const std::string original = Game::slotPath(base, 1) + ".SMALL";
    const int savedPoints = g.lanternPoints;
    checks.expect(std::filesystem::exists(original), "save writes the active garden to its slot");
    if (!menu.isOpen()) menu.open(g);
    menu.activate(g, JournalGardens);
    checks.expect(menu.page() == JournalPage::Gardens, "garden slots have a dedicated page");
    menu.activate(g, JournalConfirmReplace);
    checks.expect(menu.page() == JournalPage::Gardens && std::filesystem::exists(original), "unprompted confirmation cannot erase a saved garden");
    menu.activate(g, JournalReplaceSlot + 1);
    checks.expect(menu.page() == JournalPage::Replace && std::filesystem::exists(original), "replacing an occupied garden asks before touching its save");
    menu.back(g);
    checks.expect(menu.page() == JournalPage::Gardens && std::filesystem::exists(original), "cancel keeps the saved garden");
    menu.activate(g, JournalOpenSlot + 2);
    checks.expect(!menu.isOpen() && g.slot == 2 && g.savePath == Game::slotPath(base, 2), "choose an empty slot and enter its new garden");
    test.settle({-1, -1}, 250);
    checks.expect(g.lanternPoints == Game::kStarterCoins, "a new garden starts with its own wallet of starting coins");
    menu.open(g);
    menu.activate(g, JournalGardens);
    menu.activate(g, JournalOpenSlot + 1);
    checks.expect(!menu.isOpen() && g.slot == 1 && g.savePath == Game::slotPath(base, 1), "load the first garden again");
    test.settle({-1, -1}, 250);
    checks.expect(g.lanternPoints == savedPoints, "the garden restores its wallet without paying existing resident lanterns twice");
    const int legacyLanterns = g.slotNow().lanterns;
    g.playJournalGarden(2, false);
    // The previous format ends immediately before the four wallet words (WLT2).
    std::filesystem::resize_file(original, std::filesystem::file_size(original) - 4 * sizeof(uint32_t));
    g.playJournalGarden(1, false);
    test.settle({-1, -1}, 250);
    checks.expect(legacyLanterns > 0 && g.lanternPoints == legacyLanterns * Game::kLanternReward + Game::kStarterCoins,
                  "pre-shop garden saves credit each existing resident lantern on first load, with the starting coins once");
    const auto actualSave = g.savePath;
    g.savePath = base + "/missing-parent/garden1.bin";
    menu.open(g);
    menu.activate(g, JournalGardens);
    menu.activate(g, JournalOpenSlot + 2);
    checks.expect(menu.page() == JournalPage::Gardens && g.slot == 1 && g.phase == Phase::Playing,
                  "a failed save leaves the current garden open rather than switching slots");
    g.savePath = actualSave;
    menu.back(g);
    menu.open(g);
    menu.activate(g, JournalResume);
    checks.expect(!menu.isOpen() && g.phase == Phase::Playing, "resume the loaded garden with one click");
}
}  // namespace

int runMacControlsCheck() {
    char directory[] = "/tmp/heavenly-hollow-maccontrols-XXXXXX";
    if (!mkdtemp(directory)) { LOGE("maccontrols: could not create a temporary save directory"); return 1; }
    Checks checks;
    cameraAndCards(checks);
    controller(checks);
    firstGarden(checks);
    bedTools(checks);
    growSunbell(checks);
    growCucumber(checks, directory);
    forageGarden(checks);
    forageGarden(checks,false);
    xrGarden(checks,directory);
    coverSeeds(checks);
    {
        Garden freePlay(false);
        for (WorldModel model : {WorldModel::ToolScoop, WorldModel::ToolBottle, WorldModel::ToolPouch,
                                 WorldModel::ToolRake, WorldModel::ToolHoe, WorldModel::ToolSack}) {
            const CreatureAsset& asset = freePlay.game.worldAssets[size_t(model)];
            checks.expect(asset.ok() && asset.inToolGripSpace(), worldModelFile(int(model)));
        }
        const CreatureAsset& bottle = freePlay.game.worldAssets[size_t(WorldModel::ToolBottle)];
        const auto glass = std::find_if(bottle.idx.begin(), bottle.idx.end(), [&](uint16_t i) { return bottle.verts[i].u >= 1.f; });
        checks.expect(glass != bottle.idx.begin() && glass != bottle.idx.end() &&
                      (glass - bottle.idx.begin()) % 3 == 0 &&
                      std::all_of(glass, bottle.idx.end(), [&](uint16_t i) { return bottle.verts[i].u >= 1.f; }),
                      "the cobalt vessel has a separate translucent draw range after the opaque pump and pickup tube");
        const int squeeze = bottle.clip("Squeeze");
        if (squeeze >= 0 && bottle.bones.size() == 2) {
            AnimState pose;
            pose.clip = squeeze;
            pose.loop = false;
            pose.t = bottle.duration(squeeze);
            mat4 palette[kMaxCreatureBones];
            animPalette(pose, bottle, palette);
            const vec3 pivot = bottle.bones[1].rest.p;
            float fingerTravel = 0;
            for (const auto& v : bottle.verts) if (v.joints[0] == 1 && v.weights[0] == 255) {
                const vec3 rest(v.px, v.py, v.pz);
                fingerTravel = std::max(fingerTravel, palette[1].transformPoint(rest).z - rest.z);
            }
            checks.expect(length(palette[1].transformPoint(pivot) - pivot) < 1e-5f && fingerTravel > .01f &&
                          length(palette[0].transformPoint(ToolGeo::kNozzle) - ToolGeo::kNozzle) < 1e-5f,
                          "the Blender lever pulls toward the bottle around its fixed pin while the nozzle stays put");
        } else {
            checks.expect(false, "the sprayer contains its articulated trigger and squeeze clip");
        }
        gardenTools(freePlay, checks);
        packets(freePlay, checks);
        toolSizeAndPlantCatalog(freePlay, checks);
        propsAndResidents(freePlay, checks);
        journal(freePlay, std::string(directory) + "/garden", checks);
    }
    {
        Garden tutorial(false);
        firstLantern(tutorial, checks);
    }
    std::filesystem::remove_all(directory);
    LOGI("maccontrols: %d passed, %d failed", checks.passed, checks.failed);
    return checks.failed ? 1 : 0;
}
