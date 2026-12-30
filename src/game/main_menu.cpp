// The main menu: the garden journal (main_menu.h). Where the book floats, its pages and their turns, what each choice
// does, and the three kept gardens (slots) it chooses between.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {
bool fileThere(const std::string& f) {
    if (FILE* x = std::fopen(f.c_str(), "rb")) { std::fclose(x); return true; }
    return false;
}
// The files one garden keeps beside its save (besides one per plot size).
// (2026-11-23: "kuro" too, the lines Kuro has said: a garden started again kept the old one's, so his opening never
// played in it.)
const char* const kGardenFiles[] = {"size", "kit", "progress", "director", "turn", "lesson", "meta", "kuro"};
}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The book's geometry, and its pages.

Pose MainMenu::half(int side) const {
    const float s = side == 1 ? 1.f : -1.f;
    // Each half leans in toward the reader about the spine: the right half's outer edge comes forward, as does the left's.
    return book * Pose{vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, -s * kLean)} * Pose{vec3(s * kHalfW * 0.5f, 0, 0), quat()};
}

Pose MainMenu::leaf(float angle) const {
    // Hinged at the spine, lifted a little off the page under it.
    return book * Pose{vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, angle)} * Pose{vec3(kHalfW * 0.5f, 0, 0.0025f), quat()};
}

float MainMenu::leafAngle() const {
    const float t = smoothstep(0.f, 1.f, turn);
    const float right = -kLean, left = kPi + kLean;
    return turnBack ? left + (right - left) * t : right + (left - right) * t;
}

float MainMenu::closeAngle() const {
    const float t = smoothstep(0.f, 1.f, clampf(close / 0.55f, 0.f, 1.f));
    return (kPi + kLean) + (-kLean - (kPi + kLean)) * t;
}

bool MainMenu::goesDeeper(JPage from, JPage to) {
    auto depth = [](JPage p) { return p == JPage::Main ? 0 : p == JPage::Replace ? 2 : 1; };
    return depth(to) > depth(from);
}

void MainMenu::layout(JPage p, const SlotInfo* slots, bool anySaved, std::vector<JLine>& out) {
    out.clear();
    auto add = [&](JLine::Act a, int arg, int side, vec2 c, vec2 h, bool on = true) {
        JLine l;
        l.act = a; l.arg = arg; l.side = side; l.c = c; l.half = h; l.on = on;
        out.push_back(l);
    };
    const vec2 back{-0.036f, -0.071f}, backHalf{0.027f, 0.012f};
    switch (p) {
        case JPage::Main:
            // The one bright choice at the top, then three quiet rows.
            add(JLine::Continue, 0, 1, {0.f, 0.046f}, {0.063f, 0.034f});
            add(JLine::New, 0, 1, {0.f, -0.010f}, {0.062f, 0.0135f});
            add(JLine::Load, 0, 1, {0.f, -0.041f}, {0.062f, 0.0135f}, anySaved);
            add(JLine::Settings, 0, 1, {0.f, -0.072f}, {0.062f, 0.0135f});
            break;
        case JPage::Load:
        case JPage::NewPick:
            add(JLine::Back, 0, 0, back, backHalf);
            for (int k = 1; k <= 3; ++k)
                add(JLine::Slot, k, 1, {0.f, 0.054f - float(k - 1) * 0.0545f}, {0.063f, 0.0245f}, p == JPage::Load || slots[k].used);
            break;
        case JPage::Replace:
            add(JLine::Back, 0, 0, back, backHalf);
            add(JLine::Replace, 0, 1, {0.f, 0.030f}, {0.060f, 0.022f});
            add(JLine::Keep, 0, 1, {0.f, -0.030f}, {0.060f, 0.022f});
            break;
        case JPage::Settings: {
            add(JLine::Back, 0, 0, back, backHalf);
            static const int kChoices[int(JSet::Count)] = {2, 3, 3, 2, 2, 2, 2};
            for (int r = 0; r < int(JSet::Count); ++r) {
                const float y = kSetTop - float(r) * kSetStep - 0.0068f;   // the choices sit under the setting's name
                const int n = kChoices[r];
                const float gap = 0.004f, w = (kPageW - gap * float(n - 1)) / float(n);
                for (int i = 0; i < n; ++i)
                    add(JLine::Choice, r * 8 + i, 1, {-kPageW * 0.5f + w * 0.5f + float(i) * (w + gap), y}, {w * 0.5f - 0.0005f, 0.0062f});
            }
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The kept gardens.

int Game::migrateLegacySave(const std::string& base) {
    // Before the journal there was one garden (garden.bin.*, one save per plot size), and on the headset a second, the
    // gardener's path garden (garden.bin.path.*, debug.sandbox.newgarden). Each moves into the first empty garden, the
    // first one into Garden 1. Returns the garden the path garden moved to (0: none).
    std::vector<std::string> sfx;
    for (int i = 0; i < kPlots; ++i) sfx.push_back(plotInfo(i).name);
    for (const char* s : kGardenFiles) sfx.push_back(s);
    auto used = [&](const std::string& prefix) {
        for (const std::string& s : sfx) if (fileThere(prefix + "." + s)) return true;
        return false;
    };
    int pathSlot = 0;
    const char* const legacies[2] = {".bin", ".bin.path"};
    for (int q = 0; q < 2; ++q) {
        const std::string legacy = base + legacies[q];
        if (!used(legacy)) continue;
        int k = 1;
        while (k <= kSlots && used(slotPath(base, k))) ++k;
        if (k > kSlots) { LOGW("Slots: no empty garden for %s.*; left where it is", legacy.c_str()); continue; }
        int moved = 0;
        for (const std::string& s : sfx)
            if (fileThere(legacy + "." + s) && std::rename((legacy + "." + s).c_str(), (slotPath(base, k) + "." + s).c_str()) == 0) ++moved;
        LOGI("Slots: %s from before the journal is now Garden %d (%d files)", q == 0 ? "the garden" : "the gardener's path garden", k, moved);
        if (q == 1) pathSlot = k;
    }
    return pathSlot;
}

int Game::lastSlotOf(const std::string& base) {
    int k = 1;
    if (FILE* f = std::fopen((base + ".last").c_str(), "rb")) {
        if (std::fscanf(f, "%d", &k) != 1) k = 1;
        std::fclose(f);
    }
    return std::max(1, std::min(kSlots, k));
}

void Game::writeLastSlot() const {
    if (slotBase.empty()) return;
    if (FILE* f = std::fopen((slotBase + ".last").c_str(), "wb")) { std::fprintf(f, "%d\n", slot); std::fclose(f); }
}

SlotInfo Game::slotNow() const {
    SlotInfo s;
    s.used = true;
    s.level = levelsOn ? progress.level : 0;
    s.played = int64_t(std::time(nullptr));
    s.nuvlets = int(creatures.list.size());
    for (const Critter& c : creatures.list) if (c.hasHome) ++s.lanterns;
    const Visitor* waiting = nullptr;
    const Visitor* newest = nullptr;
    for (const Visitor& v : visitors.list) {
        if (v.gone) continue;
        ++s.nuvlets;
        if (v.resident && v.state != Visitor::Leaving) { ++s.lanterns; newest = &v; }
        if (!waiting && v.state == Visitor::Watch) waiting = &v;
    }
    for (const Visitor& v : visitors.resting) {
        ++s.nuvlets;
        if (v.resident) ++s.lanterns;
    }
    const Visitor* who = waiting ? waiting : newest;
    if (who && who->sp < speciesCount()) s.waiting = speciesDef(who->sp).key;
    else if (!creatures.list.empty()) s.waiting = "crab";
    return s;
}

void Game::writeSlotMeta() const {
    if (slotBase.empty() || savePath.empty()) return;
    const SlotInfo s = slotNow();
    if (FILE* f = std::fopen((savePath + ".meta").c_str(), "wb")) {
        std::fprintf(f, "meta 1\nlevel %d\nnuvlets %d\nlanterns %d\nplayed %lld\nwaiting %s\n", s.level, s.nuvlets, s.lanterns,
                     (long long)s.played, s.waiting.empty() ? "-" : s.waiting.c_str());
        std::fclose(f);
    }
    writeLastSlot();
}

void Game::readSlots() {
    MainMenu& m = mainMenu;
    for (int k = 1; k <= kSlots; ++k) {
        SlotInfo s;
        const std::string p = slotBase.empty() ? savePath : slotPath(slotBase, k);
        if (slotBase.empty() && k != slot) { m.slots[k] = s; continue; }   // no slots here: the one garden is Garden 1
        bool any = false;
        for (int i = 0; i < kPlots; ++i) any |= fileThere(p + "." + plotInfo(i).name);
        for (const char* f : kGardenFiles) any |= fileThere(p + "." + f);
        s.used = any;
        if (FILE* f = std::fopen((p + ".meta").c_str(), "rb")) {
            char key[32], val[64];
            while (std::fscanf(f, "%31s %63s", key, val) == 2) {
                const std::string kk = key;
                if (kk == "level") s.level = std::atoi(val);
                else if (kk == "nuvlets") s.nuvlets = std::atoi(val);
                else if (kk == "lanterns") s.lanterns = std::atoi(val);
                else if (kk == "played") s.played = std::atoll(val);
                else if (kk == "waiting") s.waiting = std::string(val) == "-" ? std::string() : std::string(val);
            }
            std::fclose(f);
        } else if (any) {
            Progress pr;
            if (pr.load(p + ".progress")) s.level = pr.onPath ? pr.level : 0;
        }
        // The garden the game booted into is loaded already: as it really is.
        if (k == slot && any && gardenWasSaved) {
            const int64_t played = s.played;
            s = slotNow();
            if (played) s.played = played;
        }
        m.slots[k] = s;
    }
    m.lastSlot = slot;
}

void Game::clearSlot(int k) const {
    if (slotBase.empty()) return;
    const std::string p = slotPath(slotBase, k);
    for (int i = 0; i < kPlots; ++i) {
        std::remove((p + "." + plotInfo(i).name).c_str());
        std::remove((p + "." + plotInfo(i).name + ".tmp").c_str());
    }
    for (const char* f : kGardenFiles) std::remove((p + "." + f).c_str());
    LOGI("Slots: Garden %d cleared to start again", k);
}

void Game::switchSlot(int k, bool fresh) {
    // A different garden than the one the game booted into: forget what boot loaded for that one, then load this one
    // the way a change of plot size does (resizePlot), before anything has been played.
    if (fresh) clearSlot(k);
    slot = k;
    if (!slotBase.empty()) savePath = slotPath(slotBase, k);
    freshGarden = false;   // its files are what it is: none, for a fresh one
    progress = Progress();
    progressPeeked_ = progressLoaded_ = progressCredited_ = false;
    // A garden chosen during play begins with its own level, tool history and pending discoveries.
    levelSeen_ = -1;
    cardLevelUps_ = 0;
    growPending_ = messTouched_ = bottleUsed_ = pondSeen_ = false;
    cardT_ = growT = giftT_ = finaleT = -1;
    stoneIdle_ = bottleIdle_ = seepClock_ = aliveClock_ = 0;
    basinAt = {-1, -1};
    toolsTaken = 0;
    basketTakes = 0;
    seedsTried = 1;
    soilPourT = -1e9f;
    timeOfDay = 10.5f;   // a saved garden restores its own clock in rebuildLayout
    weather = Weather{};
    poofs.clear();
    seals.clear();
    director.reset();
    directorLoaded_ = false;
    kuroReset();
    gardenWasSaved = false;
    returnCue_ = false;
    notes.clear();
    for (std::string& w : noteWant_) w.clear();
    noteBanner_ = -1;
    notePlaque_.clear();
    noteNewT = 0;
    grownBaseSet_ = false;
    for (float& f : surfacePour_) f = 0;
    propsHigh_ = -1;
    waterHeldFor_ = 0;
    wish = WishCard{};
    lanternNightDone = false;
    menuTaught = notesTaught = false;
    basketLeft = false;
    loadKit();
    turn = turnGoal_ = loadTurn();
    turnVel = 0;
    tickNotch_ = int(std::lround(turn / kNotch));
    const int was = plot;
    setPlot(-1);   // the size this garden was last played at
    const int want = plot;
    plot = was;
    kW = plotInfo(was).w; kD = plotInfo(was).d;
    applyPlot(want);
    rebuildLayout(seed_);
    buildMenu();
    setToolRests();
    particles.clear();
    sim.applyBuildProgress(0);
    resetTools();
    writeLastSlot();
    LOGI("Slots: Garden %d %s (%s)", k, fresh ? "started fresh" : "opened", savePath.c_str());
}

// ---------------------------------------------------------------------------------------------------------------
// Preferences kept for every garden (beside the language): music, sounds, bare hands, the basket's side.

void Game::loadPrefs() {
    const std::string b = langBase();
    if (b.empty()) return;
    FILE* f = std::fopen((b + ".prefs").c_str(), "rb");
    if (!f) return;
    char key[32];
    int v = 0;
    while (std::fscanf(f, "%31s %d", key, &v) == 2) {
        const std::string k = key;
        if (k == "music") musicLevel = std::max(0, std::min(2, v));
        else if (k == "sounds") soundLevel = std::max(0, std::min(2, v));
        else if (k == "hands") handsDig = v != 0;
        else if (k == "basket") { prefsBasket_ = v != 0; prefsBasketSet_ = true; basketLeft = prefsBasket_; }
        else if (k == "seated") seatedLayout = v != 0;
        else if (k == "dwellcare") dwellCare = v != 0;
        else if (k == "room") roomOn = v != 0;
        else if (k == "narration") narrationOn = v != 0;
        else if (k == "walktaught") walkTaught = uint8_t(std::max(0, std::min(15, v)));
        else if (k == "anchor") headAnchorSet = v != 0;   // where the table sits from the player, in mm and milliradians
        else if (k == "anchorx") headAnchorP.x = float(v) * .001f;
        else if (k == "anchory") headAnchorP.y = float(v) * .001f;
        else if (k == "anchorz") headAnchorP.z = float(v) * .001f;
        else if (k == "anchoryaw") headAnchorYaw = float(v) * .001f;
    }
    std::fclose(f);
}

void Game::savePrefs() const {
    const std::string b = langBase();
    if (b.empty()) return;
    if (FILE* f = std::fopen((b + ".prefs").c_str(), "wb")) {
        std::fprintf(f, "music %d\nsounds %d\nhands %d\nroom %d\nnarration %d\n", musicLevel, soundLevel, handsDig ? 1 : 0,
                     roomOn ? 1 : 0, narrationOn ? 1 : 0);
        std::fprintf(f, "dwellcare %d\nseated %d\nwalktaught %d\n", dwellCare ? 1 : 0, seatedLayout ? 1 : 0, int(walkTaught));
        if (prefsBasketSet_) std::fprintf(f, "basket %d\n", prefsBasket_ ? 1 : 0);
        if (headAnchorSet)
            std::fprintf(f, "anchor 1\nanchorx %d\nanchory %d\nanchorz %d\nanchoryaw %d\n", int(std::lround(headAnchorP.x * 1000.f)),
                         int(std::lround(headAnchorP.y * 1000.f)), int(std::lround(headAnchorP.z * 1000.f)), int(std::lround(headAnchorYaw * 1000.f)));
        std::fclose(f);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Running it.

void Game::openMainMenu() {
    MainMenu& m = mainMenu;
    m.placed = false;
    m.recentre = false;
    m.page = m.from = JPage::Main;
    m.turn = 1;
    m.close = 0;
    m.pending = -1;
    m.appear = 0;
    m.awayT = 0;
    readSlots();
    MainMenu::layout(m.page, m.slots, m.anySaved(), m.lines);
    LOGI("Menu: the journal is open (gardens kept: %d %d %d; Garden %d last)", m.slots[1].used, m.slots[2].used, m.slots[3].used, slot);
}

void Game::menuTurnTo(JPage p) {
    MainMenu& m = mainMenu;
    if (p == m.page) return;
    m.turnBack = !MainMenu::goesDeeper(m.page, p);
    m.from = m.page;
    m.page = p;
    m.turn = 0;
    MainMenu::layout(m.page, m.slots, m.anySaved(), m.lines);
    sound.hit(SoundEv::Plop, m.book.p);
    LOGI("Menu: the page turns %s to %d", m.turnBack ? "back" : "on", int(p));
}

void Game::menuChoose(int act, int k) {
    MainMenu& m = mainMenu;
    m.pending = act;
    m.pendingSlot = k;
    m.close = 1e-4f;
    LOGI("Menu: %s Garden %d", act == JLine::Continue ? "continue" : act == JLine::Load ? "open" : "start", k);
}

void Game::resumeJournalGarden() {
    if (phase == Phase::Menu) {
        menuChoose(JLine::Continue, slot);
        menuFinish();
    }
}

bool Game::playJournalGarden(int which, bool restart) {
    if (which < 1 || which > kSlots || slotBase.empty()) return false;
    if (which == slot && !restart) { resumeJournalGarden(); return true; }
    // Mid-session slot changes keep the outgoing garden. A failed write leaves the player in it.
    if (phase == Phase::Playing && layout == Layout::Garden && !saveGarden()) return false;
    lesson.leaveGarden(*this);
    openSettings(false);
    openPlaces(false);
    openBasket(false);
    notesOpen = false;
    notesFilter = kNoSpecies;
    cnote = CreatureNote{};
    layout = Layout::Garden;
    mode = GameMode::Sandbox;
    switchSlot(which, restart);
    buildT = 0;
    phase = boxPlacedOnce ? Phase::Building : Phase::Placing;
    return true;
}

void Game::menuSetting(int row, int i) {
    switch (JSet(row)) {
        case JSet::Language: chooseLanguage(i == 0 ? "en" : "zh-Hans"); break;
        case JSet::Music: musicLevel = i; break;
        case JSet::Sounds: soundLevel = i; break;
        case JSet::Hands: handsDig = i == 1; break;
        case JSet::Room: roomOn = i == 1; break;   // (saved just below)
        case JSet::Narration: setNarration(i == 1); break;
        case JSet::Basket:
            basketLeft = i == 0;
            prefsBasket_ = basketLeft;
            prefsBasketSet_ = true;
            buildMenu();
            break;
        default: break;
    }
    savePrefs();
    LOGI("Menu: setting %d -> %d", row, i);
}

void Game::menuPress(JLine& l) {
    MainMenu& m = mainMenu;
    switch (l.act) {
        case JLine::Continue: menuChoose(JLine::Continue, slot); break;
        case JLine::New: {
            const int e = m.firstEmpty();
            if (e) menuChoose(JLine::New, e);
            else menuTurnTo(JPage::NewPick);   // every garden is in use: which one starts again?
            break;
        }
        case JLine::Load: menuTurnTo(JPage::Load); break;
        case JLine::Settings: menuTurnTo(JPage::Settings); break;
        case JLine::Back: menuTurnTo(m.page == JPage::Replace ? JPage::NewPick : JPage::Main); break;
        case JLine::Slot:
            if (m.page == JPage::Load) menuChoose(m.slots[l.arg].used ? JLine::Load : JLine::New, l.arg);
            else { m.replaceSlot = l.arg; menuTurnTo(JPage::Replace); }   // asks once more before it does
            break;
        case JLine::Replace: menuChoose(JLine::New, m.replaceSlot); break;
        case JLine::Keep: menuTurnTo(JPage::Main); break;
        case JLine::Choice: menuSetting(l.arg / 8, l.arg % 8); break;
    }
}

void Game::menuFinish() {
    MainMenu& m = mainMenu;
    const int act = m.pending, k = m.pendingSlot;
    m.pending = -1;
    if (act == JLine::Load && k != slot) switchSlot(k, false);
    else if (act == JLine::New && !(k == slot && !m.slots[k].used)) switchSlot(k, true);   // (the booted garden is new already)
    else writeLastSlot();
    // On as the game would have gone without the journal: the garden grows on the table, or the table is placed first.
    phase = menuNext_;
    buildT = 0;
    resetTools();
    LOGI("Menu: closed; Garden %d, %s", slot, phase == Phase::Building ? "the garden grows on the table" : "place the table");
}

void Game::updateMainMenu(const FrameInput& in, Haptics& out, float dt) {
    MainMenu& m = mainMenu;
    for (int h = 0; h < 2; ++h) {
        const HandInput& hi = in.hands[h];
        handValid[h] = hi.valid;
        handGrip[h] = hi.grip;
        if (handBare[h]) handGrip[h].p = handPose[h].palm;
        handPress[h] = 0;
        handPoke[h] = false;
        handTip[h] = hi.aimValid ? hi.aim.p : hi.grip.p;   // a controller's tip, drawn as a small cursor
    }
    // Where it floats: in front of the eyes, a forearm away and a little below them, facing them. If the player looks
    // well away (or walks off) for a while, it drifts back in front of them.
    vec3 fwd = in.head.q.rotate({0, 0, -1});
    fwd.y = 0;
    fwd = length(fwd) > 1e-3f ? normalize(fwd) : vec3(0, 0, -1);
    const vec3 want = in.head.p + fwd * 0.42f + vec3(0, xrRestedInput ? -0.065f : -0.17f, 0);
    auto facing = [&](vec3 at) {
        const vec3 d = normalize(in.head.p - at);
        return quat::axisAngle({0, 1, 0}, std::atan2(d.x, d.z)) * quat::axisAngle({1, 0, 0}, -std::asin(clampf(d.y, -1.f, 1.f)));
    };
    if (!m.placed) {
        m.book = {want, facing(want)};
        m.placed = true;
    } else {
        vec3 to = m.book.p - in.head.p;
        const float dist = length(to);
        to.y = 0;
        const float along = length(to) > 1e-3f ? dot(normalize(to), fwd) : 1.f;
        m.awayT = (along < 0.5f || dist > 1.2f) ? m.awayT + dt : 0.f;
        if (m.awayT > 2.0f && m.close <= 0) m.recentre = true;
        if (m.recentre) {
            const float k = std::min(1.f, dt * 4.f);
            m.book.p = lerp(m.book.p, want, k);
            m.book.q = normalize(slerp(m.book.q, facing(want), k));
            if (length(m.book.p - want) < 0.01f) m.recentre = false;
        }
    }
    m.appear = std::min(1.f, m.appear + dt / MainMenu::kAppearTime);
    if (m.turn < 1.f) m.turn = std::min(1.f, m.turn + dt / MainMenu::kTurnTime);
    if (m.close > 0) {
        m.close = std::min(1.f, m.close + dt / MainMenu::kCloseTime);
        if (m.close >= 1.f) menuFinish();
        return;
    }
    bool confirm[2] = {};
    for (int h = 0; h < 2; ++h) {
        const auto& hand = in.hands[h];
        if (!xrRestedInput || !hand.valid || m.busy()) {
            m.confirmArmed[h] = false;
            continue;
        }
        const float squeeze = handBare[h] ? handPose[h].pinch : hand.use;
        if (squeeze < .35f)
            m.confirmArmed[h] = true;
        if (squeeze > .72f && m.confirmArmed[h]) {
            confirm[h] = true;
            m.confirmArmed[h] = false;
        }
    }
    // The current page's lines take presses (a fingertip, or a controller's tip), not while a page is turning.
    for (JLine& l : m.lines) {
        l.flash = std::max(0.f, l.flash - dt * 3.f);
        if (m.busy()) {
            l.hover = std::max(0.f, l.hover - dt * 6.f);
            l.press = Press{};
            continue;
        }
        const Pose at = m.half(l.side) * Pose{vec3(l.c.x, l.c.y, 0.002f), quat()};
        bool pressed = pokeButton(in, at, l.half, l.press, l.hover, dt);
        for (int h = 0; xrRestedInput && h < 2; ++h) {
            const auto& hand = in.hands[h];
            if (!hand.valid)
                continue;
            const Pose& pointer = !handBare[h] && hand.aimValid ? hand.aim : in.selectionAim();
            if (pointsAtButton(pointer, at, l.half)) {
                l.hover = 1;
                pressed |= confirm[h];
            }
        }
        if (pressed && l.on && l.flash <= 0) {
            l.flash = 1;
            sound.hit(SoundEv::Click, at.p);
            for (int h = 0; h < 2; ++h) { out.amplitude[h] = std::max(out.amplitude[h], 0.45f); out.seconds[h] = 0.04f; }
            menuPress(l);
            break;   // the page may have changed under us
        }
    }
}
