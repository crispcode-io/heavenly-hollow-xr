#include "platform/desktop/mac_journal.h"
#include "platform/desktop/mac_garden_input.h"

#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <utility>

#include "game/game.h"
#include "game/text.h"

namespace {
const char* words(const char* en, const char* zh) { return language() == "zh-Hans" ? zh : en; }

std::string slotName(int k) { return std::string(words("Garden ", "花园 ")) + std::to_string(k); }

std::string slotSummary(const SlotInfo& garden) {
    std::string text;
    if (garden.level > 0) text = std::string(words("Level ", "等级 ")) + std::to_string(garden.level) + " · ";
    return text + std::to_string(garden.nuvlets) + words(garden.nuvlets == 1 ? " Nuvlet · " : " Nuvlets · ", " 只小灵兽 · ") +
           std::to_string(garden.lanterns) + words(garden.lanterns == 1 ? " lantern" : " lanterns", " 盏灯笼");
}

// Game notes contain localized text, sometimes only the first two lines of a plaque. Build
// a lookup for both source languages so a note survives a later change of journal language.
std::string writtenNote(std::string text) {
    const auto first = text.find('\n');
    if (first != std::string::npos) {
        const auto thirdLine = text.find('\n', first + 1);
        if (thirdLine != std::string::npos) text.resize(thirdLine);
    }
    std::replace(text.begin(), text.end(), '\n', ' ');
    return text;
}

using InstructionIndex = std::unordered_map<std::string, std::string>;

InstructionIndex indexInstructions() {
    struct Rewrite { const char* mac; std::initializer_list<const char*> originals; };
    const Rewrite rewrites[] = {
        {"mac.garden.stone", {"hint.mess"}},
        {"mac.garden.resident", {"hint.resident"}},
        {"mac.garden.clear", {"hint.mess.more", "hint.mess.held"}},
        {"mac.garden.water", {"trace.water", "level.do.2"}},
        {"mac.feed.soil", {"feed.soil", "level.do.3"}},
        {"mac.action.tool", {"hint.start.hands", "hint.start.controllers", "hint.later.hands", "hint.later.controllers"}},
        {"mac.action.scoop", {"hint.scoop"}},
        {"mac.action.water", {"hint.bottle.hands", "hint.bottle.controllers"}},
        {"mac.action.bucket", {"hint.bucket.hands", "hint.bucket.controllers"}},
        {"mac.action.hoe", {"hint.hoe"}},
        {"mac.action.rake", {"hint.rake"}},
        {"mac.action.shears", {"hint.shears"}},
        {"mac.action.sack", {"hint.sack"}},
        {"mac.action.prop.move", {"hint.prop.held"}},
        {"mac.action.prop.place", {"hint.prop.tray"}},
        {"mac.action.seed.plant", {"hint.seed.carry", "hint.seed.drop"}},
        {"mac.action.seed.hole", {"hint.seed.nohole"}},
        {"mac.action.friend", {"hint.seed.palm", "hint.feed.palm", "friend.ask"}},
        {"mac.feed.slice", {"feed.slice"}},
        {"mac.feed.seed", {"feed.seed"}},
        {"mac.feed.berry", {"feed.berry"}},
        {"mac.lesson.dig", {"lesson.stuck.dig.hands", "lesson.stuck.dig.controllers"}},
        {"mac.lesson.water", {"lesson.stuck.water.hands", "lesson.stuck.water.controllers"}},
        {"mac.lesson.plant", {"lesson.stuck.plant.hands", "lesson.stuck.plant.controllers", "lesson.stuck.plant.seed", "lesson.stuck.plant.drop"}},
        {"mac.lesson.feed", {"lesson.stuck.feed"}},
        {"mac.lesson.resident", {"lesson.line.now"}},
        {"mac.lesson.home", {"lesson.stuck.home"}},
        {"mac.lesson.turn", {"lesson.stuck.turn.hands", "lesson.stuck.turn.controllers"}}
    };
    InstructionIndex index;
    for (const char* lang : {"en", "zh-Hans"}) {
        for (const Rewrite& row : rewrites) {
            for (const char* key : row.originals) {
                const char* source = trIn(lang, key);
                if (!source) continue;
                const std::string line = writtenNote(source);
                const auto placeholder = line.find("{0}");
                if (placeholder == std::string::npos) {
                    index[line] = row.mac;
                    continue;
                }
                auto with = [&](const char* value) {
                    if (value) index[std::string(line).replace(placeholder, 3, value)] = row.mac;
                };
                if (std::string(key) == "friend.ask") {
                    for (const char* count : {"0", "1", "2"}) with(count);
                } else if (std::string(key) == "hint.sack") {
                    for (const char* kind : {"stuff.sand", "stuff.snow", "stuff.soil"}) with(trIn(lang,kind));
                } else {
                    with(trIn(lang, "species.pottle"));
                }
            }
        }
        for (const std::string& key : textKeys()) {
            if (key.rfind("mac.kuro.", 0) != 0) continue;
            if (const char* source = trIn(lang, key.c_str() + 4)) index[writtenNote(source)] = key;
        }
        // A held seed produces a plaque with its name followed by the single-line how-to.
        for (int i = 0; i < kSeedKinds; ++i) {
            const char* seed = trIn(lang, seedInfo(i).name);
            if (!seed) continue;
            const char* care = trIn(lang, seedInfo(i).needs);
            if (care) index[std::string(seed) + " " + care] = "mac.action.seed.plant";
            for (const char* key : {"hint.seed.carry", "hint.seed.drop", "hint.seed.nohole"}) {
                const char* instruction = trIn(lang, key);
                if (instruction) index[std::string(seed) + " " + instruction] = index[instruction];
            }
        }
    }
    return index;
}

bool canPickSeed(const Game& g, int kind) {
    if (kind <= int(SeedKind::Grass) || kind >= kSeedKinds || g.phase != Phase::Playing) return false;
    if (g.lesson.active()) return (g.lessonTools & (1u << Tool::Seeds)) != 0 && kind == int(SeedKind::Sunbell);
    return g.opened(Unlock::Tool, Tool::Seeds) && g.opened(Unlock::Seed, kind);
}

bool canPickProp(const Game& g, int kind) {
    if (kind < 0 || kind >= Prop::KindCount || g.phase != Phase::Playing) return false;
    if (g.trayLimited || g.lesson.active())
        return std::find(g.trayOnly.begin(), g.trayOnly.end(), Prop::Kind(kind)) != g.trayOnly.end();
    return g.opened(Unlock::Prop, kind);
}

bool canSave(const Game& g) { return g.phase == Phase::Playing && g.layout == Layout::Garden && !g.savePath.empty(); }

void setting(JournalView& result, JSet row, int current, const char* label, std::initializer_list<const char*> choices) {
    JournalRow entry{label, {}, {}};
    int index = 0;
    for (const char* choice : choices) {
        entry.choices.push_back({JournalSetting + 3 * int(row) + index, choice, index == current});
        ++index;
    }
    result.rows.push_back(std::move(entry));
}

// The visitor simulation already measures damp bare soil and decides when a wisp
// may cross. Following its flags keeps the instructions in step as a patch dries.
std::string earthwormGoal(const Game& game, Species worm) {
    const auto& visitors = game.visitors;
    const bool damp = worm < visitors.lureMet.size() && visitors.lureMet[worm];
    const auto visitor = std::find_if(visitors.list.begin(), visitors.list.end(), [worm](const Visitor& v) {
        return v.sp == worm && !v.gone && v.state != Visitor::Leaving;
    });
    if (visitor == visitors.list.end() || visitor->state == Visitor::Watch) {
        if (damp) {
            const bool grass = game.opened(Unlock::Tool, Tool::Sack);
            return tr(grass ? "mac.garden.worm.grass" : "mac.garden.worm.wait");
        }
        if (visitor != visitors.list.end() && (visitor->target.x > 0 || visitor->target.y > 0) &&
            game.traceShown() == std::distance(visitors.list.begin(), visitor)) return tr("mac.garden.water");
        return tr("mac.garden.water.bare");
    }
    if (visitor->resident) return tr("mac.garden.worm.home");
    if (visitor->state == Visitor::Arriving || visitor->spirit > 0.01f) return tr("mac.garden.worm.arriving");
    if (!game.feedLabel(*visitor).empty()) {
        const Tool& scoop = game.tools[Tool::Scoop];
        const bool hasSoil = scoop.load > 1e-7f && scoop.loadDirt > 0.3f;
        return tr(hasSoil ? "mac.garden.worm.pour" : "mac.garden.worm.scoop");
    }
    const bool canStay = worm < visitors.stayMet.size() && visitors.stayMet[worm];
    if (visitor->fed || !visitors.needFood) return tr(canStay ? "mac.garden.worm.settling" : "mac.garden.water.bare");
    return tr("mac.garden.worm.visiting");
}
}  // namespace

std::string macGardenObjective(const Game& game) {
    if (game.phase == Phase::Building) return tr("mac.garden.building");
    if (game.phase != Phase::Playing) return {};
    switch (game.lesson.beat) {
        case Beat::Intro: return tr("mac.lesson.intro");
        case Beat::Dig: return tr("mac.lesson.dig");
        case Beat::Water: return tr("mac.lesson.water");
        case Beat::Plant: return tr("mac.lesson.plant");
        case Beat::Meet: return tr("mac.lesson.meet");
        case Beat::Feed: return tr("mac.lesson.feed");
        case Beat::Home: return tr("mac.lesson.home");
        case Beat::Turn: return tr("mac.lesson.turn");
        case Beat::Handoff: return tr("mac.lesson.handoff");
        default: break;
    }
    if (game.layout == Layout::Garden && game.levelsOn && game.progress.level <= 3) {
        if (game.overgrown) {
            for (const Prop& p : game.world.props)
                if (p.variant == kBigStoneVariant) return tr("mac.garden.stone");
            if (game.progress.level == 1) {
                const int remaining = Progress::xpFor(Progress::toolLevel(Tool::Bottle)) - game.progress.xp;
                return trf("mac.garden.clear.xp", {std::to_string(std::max(0, remaining))});
            }
        }
        const Species worm = speciesByKey("worm");
        if (game.progress.level >= 2 && worm != kNoSpecies) return earthwormGoal(game, worm);
    }

    for (const Visitor& v : game.visitors.list) {
        if (v.gone) continue;
        std::string food = game.feedLabel(v);
        if (!food.empty()) {
            if (food == tr("feed.slice")) food = tr("mac.feed.slice");
            else if (food == tr("feed.seed")) food = tr("mac.feed.seed");
            else if (food == tr("feed.soil")) food = tr("mac.feed.soil");
            else if (food == tr("feed.berry")) food = tr("mac.feed.berry");
            return std::string(tr(speciesDef(v.sp).text.c_str())) + " · " + food;
        }
        const std::string home = game.homeLabel(v);
        if (!home.empty()) return home;
    }
    const int trace = game.traceShown();
    if (trace >= 0 && trace < int(game.visitors.list.size())) return game.traceLabel(game.visitors.list[size_t(trace)].sp);
    for (const Visitor& v : game.visitors.list)
        if (!v.gone && !game.friendLabel(v).empty()) return trf("mac.garden.friend", {tr(speciesDef(v.sp).text.c_str())});
    return {};
}

std::string macGardenInstruction(const std::string& text) {
    static const InstructionIndex instructions = indexInstructions();
    const std::string line = writtenNote(text);
    auto it = instructions.find(line);
    if (it != instructions.end()) return tr(it->second.c_str());
    // The visitor's name prefixes historical requests in the Field Notes.
    const auto separator = line.find(": ");
    if (separator != std::string::npos) {
        it = instructions.find(line.substr(separator + 2));
        if (it != instructions.end()) return line.substr(0, separator + 2) + tr(it->second.c_str());
    }
    return text;
}

std::string macGardenCaption(const std::string& key, const std::string& text) {
    if (key.empty()) return text;
    const std::string desktopKey = "mac." + key;
    if (const char* caption = trIn(language(), desktopKey.c_str())) return caption;
    return text;
}

std::string macControlPrompt(const std::string& text, bool usingPad) {
    if (!usingPad || text.empty()) return text;
    // Keep the gardening verb and the live visitor name. Translate just the physical gesture.
    struct Gesture { const char* pointer; const char* pad; };
    static const Gesture gestures[] = {
        {"Click a tool in the toolbar", "Use the bumpers to choose a tool"},
        {"Shift-click to", "X/□ to"}, {"Shift-click here", "press X/□ here"},
        {"Shift-click ", "use X/□ on "}, {"shift-click ", "use X/□ on "},
        {"Hold Shift", "Hold X/□"}, {"hold the mouse button", "hold A/×"},
        {"Hold the mouse button", "Hold A/×"}, {"Hold and drag", "Hold A/× and steer"},
        {"Click or drag", "Press A/× or hold it and steer"}, {"Drag across", "Hold A/× and steer across"},
        {"Drag to", "Hold A/× and steer to"}, {"Hold to", "Hold A/× to"},
        {" · Drag to", " · Hold A/× and steer to"}, {"Click for a seed hole", "Tap A/× for a seed hole"},
        {"双击放大阅读", "按 A/× 放大阅读"}, {"点击挖种穴", "轻按 A/× 挖种穴"},
        {"Double-click to read", "A/× to read"},
        {"Tap to", "Tap A/× to"}, {"Click to", "A/× to"}, {"Click ", "Use A/× on "}, {"click ", "use A/× on "},
        {"按住 Shift 点击", "按 X/□"}, {"Shift+点击", "按 X/□"}, {"按住鼠标按钮", "按住 A/×"},
        {"按住鼠标", "按住 A/×"}, {"点击或拖动", "按 A/× 或按住并移动摇杆"}, {"点击", "按 A/×"},
        {"按住并拖动", "按住 A/× 并移动摇杆"}, {"拖动浇水", "按住 A/× 并移动摇杆浇水"}
    };
    std::string out = text;
    for (const auto& [pointer, pad] : gestures) {
        const std::string_view from(pointer), to(pad);
        size_t start = 0;
        while ((start = out.find(from, start)) != std::string::npos) {
            out.replace(start, from.size(), to);
            start += to.size();
        }
    }
    return out;
}

int MacJournal::takeSeedRequest() { return std::exchange(seedRequest_, -1); }
int MacJournal::takePropRequest() { return std::exchange(propRequest_, -1); }

void MacJournal::open(Game& g) {
    directShop_ = false;
    g.readSlots();
    fromTitle_ = false;
    page_ = JournalPage::Home;
    message_.clear();
    seedRequest_ = propRequest_ = -1;
}

void MacJournal::openCreature(Game& g, const MacCreatureRequest& request) {
    if (request.profile.species == kNoSpecies || request.page == MacCreaturePage::None) return;
    profile_ = request.profile;
    fromTitle_ = false;
    page_ = JournalPage::Creature;
    message_.clear();
    if (request.page == MacCreaturePage::Notes) activate(g, JournalNotes);
}

void MacJournal::openShop(Game& g) {
    open(g);
    directShop_ = true;
    page_ = JournalPage::Shop;
}

void MacJournal::openTitle(Game& g) {
    open(g);
    fromTitle_ = true;
    page_ = JournalPage::Title;
}

void MacJournal::close(Game& g) {
    if (isOpen()) g.resumeJournalGarden();
    page_ = JournalPage::Closed;
    replaceSlot_ = 0;
    message_.clear();
}

void MacJournal::back(Game& g) {
    message_.clear();
    if (page_ == JournalPage::Home || page_ == JournalPage::Title || page_ == JournalPage::Creature ||
        (page_ == JournalPage::Shop && directShop_)) close(g);
    else if (page_ == JournalPage::CreatureNotes) page_ = JournalPage::Creature;
    else if (page_ == JournalPage::Replace) { page_ = JournalPage::Gardens; replaceSlot_ = 0; }
    else if (page_ == JournalPage::Lesson) page_ = JournalPage::Settings;
    else if (isOpen()) page_ = fromTitle_ ? JournalPage::Title : JournalPage::Home;
}

void MacJournal::activate(Game& g, int action) {
    if (!isOpen()) return;
    message_.clear();
    if (action == JournalBack) { back(g); return; }
    if (action == JournalResume) { close(g); return; }
    if (page_ == JournalPage::Creature && action == JournalSeed + int(SeedKind::Cucumber) &&
        mealOf(profile_.species) == Meal::Slice && canPickSeed(g, int(SeedKind::Cucumber))) {
        seedRequest_ = int(SeedKind::Cucumber);
        close(g);
        return;
    }
    if (page_ == JournalPage::Creature && action == JournalNotes) {
        page_ = JournalPage::CreatureNotes;
        for (auto& note : g.notes) if (note.who == profile_.species) note.unread = false;
        if (g.notesUnread() == 0) g.noteNewT = 0;
        return;
    }
    if (page_ == JournalPage::Home || page_ == JournalPage::Title) {
        switch (action) {
            case JournalGardens: g.readSlots(); page_ = JournalPage::Gardens; break;
            case JournalSupplies: page_ = JournalPage::Supplies; break;
            case JournalShop: page_ = JournalPage::Shop; break;
            case JournalSettings: page_ = JournalPage::Settings; break;
            case JournalFieldGuide: page_ = JournalPage::FieldGuide; guideDevice_ = 0; break;
            case JournalNotes:
                page_ = JournalPage::Notes;
                if (g.phase == Phase::Playing && !g.notesTaught) { g.notesTaught = true; g.saveKit(); }
                for (Game::Note& n : g.notes) n.unread = false;
                g.noteNewT = 0;
                break;
            case JournalSave:
                if (canSave(g)) {
                    message_ = g.saveGarden() ? words("Garden saved.", "花园已保存。") :
                                               words("The garden could not be saved.", "花园未能保存。");
                    g.readSlots();
                }
                break;
            default: break;
        }
        return;
    }
    if (page_ == JournalPage::FieldGuide) {
        if (action >= JournalGuideTrackpad && action <= JournalGuideTouch) guideDevice_ = action;
        return;
    }
    if (page_ == JournalPage::Shop) {
        const int kind = action - JournalProp;
        if (MacGardenInput::stocked(g, kind) && MacGardenInput::propPrice(kind) <= g.lanternPoints) {
            propRequest_ = kind;
            close(g);
        }
        return;
    }
    if (page_ == JournalPage::Supplies) {
        if (canPickSeed(g, action - JournalSeed)) { seedRequest_ = action - JournalSeed; close(g); }
        else if (action == JournalProp + Prop::Cucumber && canPickProp(g, Prop::Cucumber)) { propRequest_ = action - JournalProp; close(g); }
        return;
    }
    if (page_ == JournalPage::Settings) {
        if (action == JournalLesson && g.phase == Phase::Playing && g.layout == Layout::Garden) { page_ = JournalPage::Lesson; return; }
        const int choice = action - JournalSetting;
        if (choice < 0 || choice >= int(JSet::Count) * 3) return;
        const JSet row = JSet(choice / 3);
        const int selected = choice % 3;
        if (row == JSet::Music || row == JSet::Sounds || ((row == JSet::Language || row == JSet::Narration) && selected < 2))
            g.menuSetting(int(row), selected);
        return;
    }
    if (page_ == JournalPage::Lesson && action == JournalConfirmLesson) {
        if (g.phase == Phase::Playing && g.layout == Layout::Garden) {
            if (g.lesson.active()) g.lesson.skip(g, "Garden journal");
            else g.lesson.begin(g, "Garden journal");
            close(g);
        }
        return;
    }
    if (page_ == JournalPage::Gardens && action > JournalReplaceSlot && action <= JournalReplaceSlot + Game::kSlots) {
        const int which = action - JournalReplaceSlot;
        if (g.mainMenu.slots[which].used) { replaceSlot_ = which; page_ = JournalPage::Replace; }
        return;
    }
    const bool replace = page_ == JournalPage::Replace && action == JournalConfirmReplace;
    const bool openSlot = page_ == JournalPage::Gardens && action > JournalOpenSlot && action <= JournalOpenSlot + Game::kSlots;
    if (replace || openSlot) {
        if (g.playJournalGarden(replace ? replaceSlot_ : action - JournalOpenSlot, replace)) close(g);
        else message_ = words("The current garden could not be saved. It is still open.", "当前花园未能保存，仍保持打开。");
    }
}

JournalView MacJournal::view(const Game& g, bool usingPad) const {
    JournalView v;
    v.close = words("Return to garden", "返回花园");
    if (page_ != JournalPage::Home && page_ != JournalPage::Creature) v.back = words("Back", "返回");
    switch (page_) {
        case JournalPage::Closed: break;
        case JournalPage::Title: {
            v.title = "Heavenly Hollow";
            v.description = slotName(g.slot) + " · " + slotSummary(g.slotNow());
            v.close.clear();
            v.back.clear();
            const bool saved = g.gardenWasSaved;
            v.rows.push_back({{}, {}, {{JournalResume, saved ? words("Continue garden", "继续游玩")
                                                             : words("Enter garden", "进入花园")},
                                       {JournalGardens, words("Choose garden", "选择花园")},
                                       {JournalFieldGuide, words("Field guide", "游玩指南")}}});
            break;
        }
        case JournalPage::Home: {
            v.title = words("Garden journal", "花园手记");
            v.description = message_.empty() ? slotName(g.slot) + " · " + slotSummary(g.slotNow()) : message_;
            const std::string goal = macControlPrompt(macGardenObjective(g), usingPad);
            if (!goal.empty()) v.rows.push_back({words("In your garden", "花园近况"), goal, {}});
            v.rows.push_back({words("Seeds & food", "种子和食物"), words("Choose a plant for your garden or a meal for a visitor.", "为花园挑选植物，或给访客准备食物。"),
                              {{JournalSupplies, words("Browse", "浏览")}}});
            v.rows.push_back({words("Prop shop", "摆件商店"), std::to_string(g.lanternPoints) + words(" coins", " 金币"),
                              {{JournalShop, words("Shop", "逛商店")}}});
            const int unread = g.notesUnread();
            v.rows.push_back({words("Field notes", "观察笔记"), unread ? std::to_string(unread) + words(" unread", " 条未读") : "",
                              {{JournalNotes, words("Read", "阅读")}}});
            v.rows.push_back({words("Your gardens", "你的花园"), {}, {{JournalGardens, words("Choose garden", "选择花园")}}});
            v.rows.push_back({words("Settings", "设置"), {}, {{JournalSettings, words("Adjust", "调整")}}});
            v.rows.push_back({words("Field guide", "游玩指南"), {}, {{JournalFieldGuide, words("Open guide", "打开指南")}}});
            if (canSave(g)) v.rows.push_back({slotName(g.slot), {}, {{JournalSave, words("Save now", "立即保存")}}});
            break;
        }
        case JournalPage::FieldGuide: {
            v.title = words("Garden field guide", "花园游玩指南");
            const int device = guideDevice_ ? guideDevice_ : usingPad ? JournalGuidePad : JournalGuideTrackpad;
            v.rows.push_back({words("Choose your controls", "选择操作方式"), {},
                              {{JournalGuideTrackpad, words("Trackpad", "触控板"), device == JournalGuideTrackpad},
                               {JournalGuideMouse, words("Mouse & keys", "键鼠"), device == JournalGuideMouse},
                               {JournalGuidePad, words("Controller", "手柄"), device == JournalGuidePad},
                               {JournalGuideTouch, words("Touch (planned)", "触屏（规划中）"), device == JournalGuideTouch}}});
            const auto tip = [&](const char* name, const char* cnName, const char* text, const char* cnText) {
                v.rows.push_back({words(name, cnName), words(text, cnText), {}});
            };
            if (device != JournalGuideTouch)
                tip("Grow a cucumber", "种黄瓜", "Choose Cucumber seeds in the red pouch. Plant one in dirt, then water it in daylight. After the yellow flowers, use Hand on the green fruit to pick a slice.", "在红色种子袋中选择黄瓜籽，种在泥土里，白天浇水。黄花结出绿果后，用手采摘黄瓜片。");
            if (device == JournalGuidePad) {
                tip("Garden", "园艺", "Aim with the left stick. A / × uses, inspects or places. Hold and steer to water. X / □ pours, mists or feeds.", "用左摇杆瞄准。A / × 使用工具、查看或放置，按住并移动可浇水。X / □ 倒土、喷雾或喂食。");
                tip("Seed bag", "种子袋", "D-pad left or right chooses a plant. Tap A / × on soil to plant one seed. X / □ drops a loose seed for wildlife.", "用方向键左右选择植物。在土上按 A / × 播种。按 X / □ 撒一粒种子喂访客。");
                tip("Ground bag", "地料袋", "Choose sand, dirt, snow, grass or tall grass with the D-pad. Hold A / × and steer to spread.", "用方向键选择沙、泥土、雪、草坪或高草。按住 A / × 并移动摇杆铺开。");
                tip("Hoe and rake", "锄头与耙子", "Tap A / × for a seed hole. Hold with Hoe to flatten. Hold and steer with Rake to comb curved or straight lines.", "轻按 A / × 挖种穴。使用锄头时按住可整平花床。使用耙子时按住并移动摇杆，可耙出直线或弧形纹路。");
                tip("Cards and lanterns", "卡片与灯笼", "Aim at a card and press A / × to enlarge it. Aim at a lantern by the stones and press A / × to see its owner.", "瞄准卡片并按 A / × 放大阅读。瞄准石头边的灯笼，再按 A / × 查看主人。");
                tip("Tools and camera", "工具与镜头", "Cycle tools with the bumpers. Right stick orbits, triggers zoom, and clicking the right stick resets the view.", "用肩键切换工具。右摇杆旋转，扳机键缩放，按下右摇杆重置视角。");
                tip("Journal and help", "手记与操作指南", "Menu / Options opens Journal. View / Share opens Controls. D-pad moves focus, A / × chooses, B / ○ backs out. Right stick scrolls.", "Menu / Options 打开手记，View / Share 打开操作指南。方向键移动焦点，A / × 确认，B / ○ 返回，右摇杆滚动。");
            } else if (device == JournalGuideTouch) {
                tip("Phone and iPad · planned", "手机和平板 · 规划中", "Tap to inspect or use a tool. Hold and sweep to water. Feed and Pet sit on the visitor card. Pinch to zoom and drag with two fingers to orbit.", "轻点查看或使用工具，按住滑动来浇水。访客卡片提供喂食和抚摸按钮。双指捏合缩放，双指拖动旋转。");
                tip("Place a home", "摆放居所", "Drag the preview from above your finger, then tap Place or Cancel. Phone uses a bottom sheet and iPad keeps the plot beside the panel.", "通过手指上方的把手拖动预览，然后轻点放置或取消。手机使用底部面板，平板把面板放在花园旁。");
            } else {
                tip("Seed bag", "种子袋", "Choose any plant from the red pouch, or cycle with [ and ]. Click soil to plant one seed. A prepared hole works too. Shift-click drops a loose seed for wildlife.", "从红色种子袋选择植物，或用 [ 和 ] 切换。点击泥土或种穴播下一粒种子。按住 Shift 点击可撒一粒种子喂访客。");
                tip("Ground bag", "地料袋", "Open Ground on the belt. Pick sand, dirt, snow, grass or tall grass. Click to sprinkle or hold and drag to spread.", "选择工具栏上的地料袋。选择沙、土、雪、草坪或高草。点击撒下一撮，按住拖动铺开。");
                tip("Scoop", "小铲", "Click soil for a small bite. Hold as the ring widens to dig deeper. Lift, aim at another spot and click to drop the dirt.", "点击工具栏的小铲，再点击泥土挖一小铲。按住时光圈扩大，小铲挖得更深。松开后指向另一处，点击放下泥土。");
                tip("Water", "浇水", "Click Water on the belt. Click soil for one squirt, or hold to spray until you lift. Move while holding to water a strip. Shift-click gives a light mist.", "点击工具栏的喷水瓶。点击泥土喷一下，按住持续喷洒，松开即停。按住并移动可浇一整条。Shift 加点击可轻轻喷雾。");
                v.rows.push_back({words("Hoe", "锄头"), tr("mac.action.hoe"), {}});
                v.rows.push_back({words("Rake", "耙子"), tr("mac.action.rake"), {}});
                tip("Meet a visitor", "认识访客", "With Hand, click to inspect, hold to pet or Shift-click to offer food when a visitor is hungry.", "选择空手，点击可查看访客，按住可抚摸，访客饥饿时按住 Shift 点击可喂食。");
                tip("Read a Nuvlet card", "阅读小灵兽卡片", "Double-click the card to enlarge it. See all notes opens that Nuvlet’s notes. Click × to close the small card.", "双击卡片放大阅读。点击查看全部笔记可阅读这只小灵兽的笔记，点击 × 关闭小卡片。");
                tip("Resident lanterns", "居民的灯笼", "Click a lantern beside the stone border to meet its owner.", "点击石头边缘旁的灯笼，看看它属于哪只小灵兽。");
                if (device == JournalGuideTrackpad)
                    tip("Frame the plot", "调整视角", "WASD pans. Swipe sideways with two fingers to orbit, or vertically to zoom. Option-drag also orbits. F returns to the starting view.", "WASD 平移镜头。双指左右滑动旋转视角，上下滑动缩放。按住 Option 拖动也可旋转。F 恢复初始视角。");
                else
                    tip("Frame the plot", "调整视角", "WASD pans. Right-drag or use arrow keys to orbit, scroll to zoom, and press F to reset the view.", "WASD 平移镜头。右键拖动或按方向键旋转，滚轮缩放，按 F 重置视角。");
                tip("Tools and menus", "工具与菜单", "Choose a tool on the belt or use keys 0–8. J opens Journal, H opens Controls, and Esc goes back or returns to Hand.", "点击工具栏或按 0–8 切换工具。J 打开手记，H 显示操作指南，Esc 返回上一级或切换到手。");
            }
            tip("Your first visitor", "第一位访客", "Clear the glowing stone with Hand. Clear more debris to unlock Water. Water the bare soil by the ring, then watch for the Earthworm.", "用手清除发光的石头。继续清理杂物以解锁浇水。给光圈旁的裸土浇水，然后等待蚯蚓来访。");
            tip("From visitor to resident", "从访客到居民", "Inspect a visitor, read its request, tend its habitat and offer the meal. Its first lantern marks its new home.", "查看访客的愿望，照料它的栖息地并提供食物。第一盏灯亮起时，它就在这里安家了。");
            tip("Prop shop", "摆件商店", "Each resident lantern earns 10 points. Open Shop with B or Y / △. Preview a prop, then click or press A / × on the plot to buy it. Esc or B / ○ cancels.", "每盏居民灯笼可赚取 10 点。按 B 键或手柄 Y / △ 打开商店。预览摆件，再点击花园或按 A / × 购买并放置。按 Esc 或手柄 B / ○ 取消。");
            break;
        }
        case JournalPage::Gardens:
            v.title = words("Your gardens", "你的花园");
            v.description = message_;
            for (int k = 1; k <= Game::kSlots; ++k) {
                const bool current = k == g.slot;
                const SlotInfo& slot = g.mainMenu.slots[k];
                JournalRow r{slotName(k) + (current ? words(" · Current", " · 当前") : ""),
                             current ? slotSummary(g.slotNow()) : slot.used ? slotSummary(slot) : words("An empty plot", "一片空地"), {}};
                r.choices.push_back({JournalOpenSlot+k, current ? words("Return", "返回") : slot.used ? words("Open", "打开") : words("Start garden", "开辟花园")});
                if (slot.used) r.choices.push_back({JournalReplaceSlot+k, words("Start over…", "重新开始…")});
                v.rows.push_back(std::move(r));
            }
            break;
        case JournalPage::Replace:
            v.title = words("Start this garden over?", "重新开辟这个花园？");
            v.description = message_.empty() ? slotName(replaceSlot_) + words(" will lose its plants, residents and progress.", "的植物、居民和进度将被删除。") : message_;
            v.rows.push_back({{}, {}, {{JournalBack, words("Keep garden", "保留花园")}, {JournalConfirmReplace, words("Replace garden", "替换花园")}}});
            break;
        case JournalPage::Creature: {
            const auto& def = speciesDef(profile_.species);
            const std::string name = tr(def.text.c_str());
            v.title = name;
            v.description = profile_.ownsLantern ? std::string(words("This lantern belongs to ", "这盏灯笼的主人是")) + name + words(".", "。")
                                                 : std::string(tr(profile_.status));
            if (profile_.ownsLantern)
                v.rows.push_back({words("At home", "在家"), profile_.sleeping ? words("Asleep in the Lantern House", "正在灯笼屋里睡觉") :
                                  profile_.burrow ? words("Has a burrow in this garden", "在这座花园里有自己的洞穴") : tr(profile_.status), {}});
            v.rows.push_back({words("What brings it here", "什么吸引它前来"), tr((def.text + ".lure").c_str()), {}});
            v.rows.push_back({words("What makes it stay", "它喜欢的家"), tr((def.text + ".stay").c_str()), {}});
            if (g.visitors.needFood && !profile_.burrow) {
                const char* meal = nullptr;
                switch (mealOf(profile_.species)) {
                    case Meal::Soil: meal = words("Soil", "泥土"); break;
                    case Meal::Seed: meal = words("A seed", "一粒种子"); break;
                    case Meal::Berry: meal = words("Berries or apples", "浆果或苹果"); break;
                    case Meal::Slice: meal = words("A cucumber slice", "一片黄瓜"); break;
                }
                JournalRow food{words("Favorite food", "喜欢的食物"), meal, {}};
                food.detail += words(" · Finds its own food in the garden.", " · 会自己在花园里觅食。");
                if (mealOf(profile_.species) == Meal::Slice && canPickSeed(g, int(SeedKind::Cucumber))) {
                    food.detail += words(" · It can eat straight from a ripe vine.", " · 它可以直接吃藤上成熟的黄瓜。");
                    food.choices.push_back({JournalSeed + int(SeedKind::Cucumber), words("Plant cucumbers", "种黄瓜")});
                }
                v.rows.push_back(food);
            }
            const int paws = profile_.friendOfGarden ? 3 : std::min(2, int(profile_.trust / .34f + .01f));
            v.rows.push_back({words("Trust", "信任"), std::to_string(paws) + words(" of 3 paw prints", " / 3 个爪印"), {}});
            const auto latest = std::find_if(g.notes.rbegin(), g.notes.rend(), [&](const Game::Note& n) { return n.who == profile_.species; });
            v.rows.push_back({words("Latest field note", "最新观察笔记"),
                              latest != g.notes.rend() ? macControlPrompt(macGardenInstruction(latest->text), usingPad) : tr("cn.nonotes"),
                              {{JournalNotes, tr("cn.more")}}});
            break;
        }
        case JournalPage::CreatureNotes:
            v.title = std::string(tr(speciesDef(profile_.species).text.c_str())) + words(" · Field notes", " · 观察笔记");
            for (auto it = g.notes.rbegin(); it != g.notes.rend(); ++it)
                if (it->who == profile_.species) v.rows.push_back({{}, macControlPrompt(macGardenInstruction(it->text), usingPad), {}});
            if (v.rows.empty()) v.description = tr("cn.nonotes");
            break;
        case JournalPage::Notes:
            v.title = words("Field notes", "观察笔记");
            if (g.notes.empty()) v.description = words("Visitor requests and discoveries will appear here.", "访客的请求和新发现会记录在这里。");
            for (auto it = g.notes.rbegin(); it != g.notes.rend(); ++it) v.rows.push_back({{}, macControlPrompt(macGardenInstruction(it->text), usingPad), {}});
            break;
        case JournalPage::Settings:
            v.title = words("Settings", "设置");
            setting(v,JSet::Language,language() == "zh-Hans",words("Language","语言"),{"English","简体中文"});
            setting(v,JSet::Music,g.musicLevel,words("Music","音乐"),{words("Off","关"),words("Soft","轻声"),words("Full","全音量")});
            setting(v,JSet::Sounds,g.soundLevel,words("Sound effects","音效"),{words("Off","关"),words("Soft","轻声"),words("Full","全音量")});
            setting(v,JSet::Narration,g.narrationOn,words("Kuro’s voice","小黑的声音"),{words("Off","关"),words("On","开")});
            if (g.phase == Phase::Playing && g.layout == Layout::Garden)
                v.rows.push_back({words("First Lantern lesson", "第一盏灯教学"), {},
                                  {{JournalLesson, g.lesson.active() ? words("End lesson…", "结束教学…") : words("Play lesson…", "开始教学…")}}});
            break;
        case JournalPage::Lesson:
            if (g.lesson.active()) {
                v.title = words("End the lesson?", "结束教学？");
                v.description = words("Return to free gardening. You can start the lesson again from Settings.", "回到自由园艺。你可以在设置中重新开始教学。");
                v.rows.push_back({{}, {}, {{JournalBack, words("Keep learning", "继续学习")}, {JournalConfirmLesson, words("End lesson", "结束教学")}}});
            } else {
                v.title = words("Play the First Lantern lesson?", "开始第一盏灯教学？");
                v.description = words("The lesson brings its own Pottle. If Pottle already lives here, the lesson replaces it.", "教学会带来自己的蜗牛。如果这里已经有蜗牛居民，教学会将其替换。");
                v.rows.push_back({{}, {}, {{JournalBack, words("Keep garden", "保留花园")}, {JournalConfirmLesson, words("Begin lesson", "开始教学")}}});
            }
            break;
        case JournalPage::Shop: {
            v.title = words("Prop shop", "摆件商店");
            if (directShop_) v.back.clear();
            v.description = std::to_string(g.lanternPoints) + words(" coins · Each resident lantern earns 10.", " 金币 · 每盏居民灯笼可赚取 10 金币。");
            if (g.lesson.active()) {
                v.description += words(" Finish the First Lantern lesson to shop.", " 完成第一盏灯教学后即可购买摆件。");
                break;
            }
            v.description += usingPad ? words(" Preview a prop, then press A / × on the garden to buy it.", " 预览摆件，再在花园中按 A / × 购买。")
                                      : words(" Preview a prop, then click its spot in the garden to buy it.", " 预览摆件，再点击花园里的位置购买。");
            std::vector<int> stock;
            for (int k = 0; k < Prop::KindCount; ++k) if (MacGardenInput::stocked(g, k)) stock.push_back(k);
            std::stable_sort(stock.begin(), stock.end(), [](int a, int b) {
                return MacGardenInput::propPrice(a) < MacGardenInput::propPrice(b);
            });
            for (int k : stock) {
                const int price = MacGardenInput::propPrice(k);
                const bool afford = g.lanternPoints >= price;
                std::string detail = std::to_string(price) + words(" points", " 点");
                if (!afford) detail += words(" · Need ", " · 还差 ") + std::to_string(price - g.lanternPoints) + words(" more", " 点");
                v.rows.push_back({MacGardenInput::propName(k), detail,
                                  {{JournalProp + k, words("Preview", "预览"), false, afford}}});
            }
            break;
        }
        case JournalPage::Supplies: {
            v.title = words("Seeds & food", "种子和食物");
            v.description = usingPad ? words("Choose a packet, aim at soil and tap A / × to plant. A sprout appears on its own.", "选好种子包，瞄准土壤按 A / × 播种，嫩芽会自行长出。")
                                     : words("Choose a packet, then click soil to plant. A sprout appears on its own.", "选好种子包，点击泥土播种，嫩芽会自行长出。");
            const auto offerSeed = [&](int k) {
                if (canPickSeed(g,k))
                    v.rows.push_back({MacGardenInput::packetName(k), MacGardenInput::plantCare(k), {{JournalSeed+k, words("Equip seeds", "选用种子")}}});
            };
            offerSeed(int(SeedKind::Cucumber));
            for (int k = 0; k < kSeedKinds; ++k) if (k != int(SeedKind::Cucumber)) offerSeed(k);
            if (canPickProp(g, Prop::Cucumber))
                v.rows.push_back({words("Cucumber slice", "黄瓜片"), words("Ready to offer to a hungry visitor.", "可以直接喂给饥饿的访客。"), {{JournalProp+Prop::Cucumber, words("Offer", "喂食")}}});
            if (v.rows.empty()) v.description = words("The red seed pouch opens at garden level 3.", "花园达到 3 级即可打开红色种子袋。");
            break;
        }
    }
    return v;
}
