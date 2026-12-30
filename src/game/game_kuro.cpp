// Kuro, the poetic cat guide (2026-11-22, docs/kuro_guide/KURO_GUIDE_DESIGN.md, BATCH_1 & BATCH_2_NARRATION.md).
//
// Sits on the far corner stone (diagonal from the basket) in passthrough, speaks in calm Poe-inspired couplets
// backed by 48 kHz mono OGG clips in assets/sound/kuro/ (and assets/sound/kuro/zh-Hans/ in Chinese), shows a
// matching cream parchment caption card beside him (or signs the Level 2-38 unlock card footer), and remembers
// every heard beat in a small `.kuro` file beside each garden save so nothing ever repeats across reloads.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include "core/assets.h"
#include "core/log.h"
#include "game/game.h"
#include "game/text.h"

namespace {

// Maps a text key like "kuro.open.1" to "sound/kuro/kuro_open_1.ogg" (or "sound/kuro/zh-Hans/kuro_open_1.ogg" in Chinese).
std::string voiceAssetFor(const std::string& key) {
    std::string stem = key;
    std::replace(stem.begin(), stem.end(), '.', '_');
    if (!languageIsEnglish() && trIn(language().c_str(), key.c_str()))
        return "sound/kuro/" + language() + "/" + stem + ".ogg";
    return "sound/kuro/" + stem + ".ogg";
}

// His mouth for a clip: "LIP1", uint16 frames a second, uint16, uint32 count, a byte a frame (tools/make_kuro_lipsync.py).
void loadLip(const std::string& key, std::vector<uint8_t>& lip, int& fps) {
    lip.clear();
    std::string path = voiceAssetFor(key);
    path.replace(path.size() - 4, 4, ".lip");
    std::vector<uint8_t> b;
    if (!loadAsset(path.c_str(), b)) {
        std::string stem = key;
        std::replace(stem.begin(), stem.end(), '.', '_');
        std::string fallback = "sound/kuro/" + stem + ".lip";
        if (fallback == path || !loadAsset(fallback.c_str(), b)) return;
    }
    if (b.size() < 12 || std::memcmp(b.data(), "LIP1", 4) != 0) return;
    uint16_t f = 30;
    uint32_t n = 0;
    std::memcpy(&f, &b[4], 2);
    std::memcpy(&n, &b[8], 4);
    if (f == 0 || b.size() < 12 + size_t(n)) return;
    fps = f;
    lip.assign(b.begin() + 12, b.begin() + 12 + n);
}

// How long Kuro's parchment card stays up so the caption always outlives his unhurried spoken couplet.
float holdFor(const std::string& key, const std::string& text) {
    if (key == "kuro.meet.butterfly") return 10.3f;
    if (key == "kuro.open.1" || key == "kuro.level.5" || key == "kuro.level.7.sick" || key == "kuro.ms.house" ||
        key == "kuro.ms.lantern1")
        return 9.5f;
    int cjk = 0, words = 0;
    bool inWord = false;
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) {
        const uint32_t cp = utf8Next(p, end);
        if (isCjk(cp)) {
            ++cjk;
            inWord = false;
        } else {
            const bool ws = cp == ' ' || cp == '\n' || cp == '\t';
            if (!ws && !inWord) ++words;
            inWord = !ws;
        }
    }
    if (cjk >= 8) return clampf(float(cjk) * 0.26f + 1.4f, 7.6f, 10.2f);
    return clampf(float(words) * 0.56f + 0.5f, 7.2f, 9.6f);
}

bool hasHeard(const std::vector<std::string>& heard, const std::string& key) {
    return std::find(heard.begin(), heard.end(), key) != heard.end();
}

void markHeard(std::vector<std::string>& heard, bool& dirty, const std::string& key) {
    if (key.empty() || hasHeard(heard, key)) return;
    heard.push_back(key);
    dirty = true;
}

const char* lessonKeyFor(int beatIndex) {
    switch (beatIndex) {
        case 0: return "kuro.lesson.intro";
        case 1: return "kuro.lesson.dig";
        case 2: return "kuro.lesson.water";
        case 3: return "kuro.lesson.plant";
        case 4: return "kuro.lesson.meet";
        case 5: return "kuro.lesson.feed";
        case 6: return "kuro.lesson.home";
        case 7: return "kuro.lesson.turn";
        case 8: return "kuro.lesson.handoff";
        default: return nullptr;
    }
}

}  // namespace

void Game::kuroReset() {
    kuro = KuroGuide{};
    sound.hushVoice();
}

void Game::kuroLoad() {
    kuro.loaded = true;
    kuro.loadedSaved = gardenWasSaved;
    const std::string file = kuroFile();
    bool ok = false;
    if (!freshGarden && !file.empty()) {
        if (FILE* f = std::fopen(file.c_str(), "rb")) {
            std::string src;
            char buf[1024];
            for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) src.append(buf, n);
            std::fclose(f);
            std::istringstream lines(src);
            std::string line;
            while (std::getline(lines, line)) {
                std::istringstream words(line);
                std::string label, w;
                words >> label;
                if (label == "kuro") { ok = true; continue; }
                if (!ok) break;
                if (label == "heard") {
                    while (words >> w)
                        if (!hasHeard(kuro.heard, w)) kuro.heard.push_back(w);
                }
            }
        }
    }
    // Pre-Kuro saved gardens: seed already-passed beats so Kuro greets the player with `kuro.ms.return` instead of
    // re-explaining Level 1 stones or already-bloomed neighbours.
    if (!freshGarden && gardenWasSaved && !ok) {
        if (progress.level > 1 || !overgrown) {
            markHeard(kuro.heard, kuro.dirty, "kuro.open.1");
            markHeard(kuro.heard, kuro.dirty, "kuro.open.2");
            markHeard(kuro.heard, kuro.dirty, "kuro.open.3");
            markHeard(kuro.heard, kuro.dirty, "kuro.level.1.more");
            for (int lv = 2; lv <= std::min(progress.level, 38); ++lv)
                markHeard(kuro.heard, kuro.dirty, "kuro.level." + std::to_string(lv));
        }
        const int n = std::min(speciesCount(), kMaxSpecies);
        for (int s = 0; s < n; ++s) {
            if (director.hasBloomed(Species(s))) {
                const std::string mk = "kuro.meet." + speciesDef(Species(s)).key;
                if (trIn("en", mk.c_str())) markHeard(kuro.heard, kuro.dirty, mk);
            }
        }
        if (visitors.lanterns >= 1) markHeard(kuro.heard, kuro.dirty, "kuro.ms.lantern1");
        if (visitors.lanterns >= Visitors::kLegendLanterns) markHeard(kuro.heard, kuro.dirty, "kuro.ms.legends");
        if (lanternNightDone) markHeard(kuro.heard, kuro.dirty, "kuro.ms.lanternnight");
    }
    if (hasHeard(kuro.heard, "kuro.open.3") || progress.level > 1 || !overgrown) kuro.openStep = 4;
    // Snapshot counters already present on load so existing state isn't re-announced as brand new.
    kuro.seenSettled = visitors.settled;
    kuro.seenFriends = visitors.befriended;
    kuro.seenRested = visitors.rested;
    kuro.seenMovedOn = visitors.movedOn;
    kuro.seenLevelUps = progress.levelUps;
    kuro.seenLegends = visitors.lanterns >= Visitors::kLegendLanterns;
    kuro.seenTableFull = visitors.tableFull();
    kuro.seenJournalFull = director.metCount() >= speciesCount();
    kuro.hadLanternNight = lanternNightDone;
    kuro.lastLayout = layout;
    for (const Prop& p : world.props)
        if (p.variant == kBigStoneVariant) kuro.bigStoneWasPresent = true;
    const int n = std::min(speciesCount(), kMaxSpecies);
    for (int s = 0; s < n; ++s) kuro.bloomedSeen[s] = director.hasBloomed(Species(s));
    for (const Visitor& v : visitors.list)
        if (v.resident && v.sp < kMaxSpecies && speciesDef(v.sp).ring == 6) kuro.seenFirstLegend = true;
    for (const Visitor& v : visitors.resting)
        if (v.resident && v.sp < kMaxSpecies && speciesDef(v.sp).ring == 6) kuro.seenFirstLegend = true;
    kuro.dirty = false;
    if (ok) LOGI("Kuro: remembered %zu heard lines from %s", kuro.heard.size(), file.c_str());
}

void Game::kuroSave() {
    const std::string file = kuroFile();
    if (file.empty() || !kuro.loaded) return;
    std::string out = "kuro 1\nheard";
    for (const std::string& h : kuro.heard) out += " " + h;
    out += "\n";
    const std::string tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    std::remove(file.c_str());
    std::rename(tmp.c_str(), file.c_str());
    kuro.dirty = false;
}

void Game::setNarration(bool on) {
    narrationOn = on;
    savePrefs();
    if (!on) {   // quiet at once; what was waiting to be said stays unsaid (and so unheard) until it is on again
        kuroDismiss(false);
        kuro.queue.clear();
    }
    LOGI("Settings: narration %s", on ? "on" : "off (Kuro stays quiet; lines not yet heard wait)");
}

void Game::kuroSpeak(const char* key, int rank, float maxWait, Species who, bool immediate, bool onLevelCard) {
    if (!key || !key[0]) return;
    if (!narrationOn) return;   // NARRATION off: nothing said, nothing marked heard
    const std::string k(key);
    const bool lessonBeat = k.rfind("kuro.lesson.", 0) == 0;
    if (!lessonBeat && hasHeard(kuro.heard, k)) return;
    if (!trIn("en", key)) return;
    const std::string text = tr(key);
    if (text.empty() || text == k) return;

    auto startNow = [&] {
        if (!lessonBeat) {
            markHeard(kuro.heard, kuro.dirty, k);
            kuroSave();   // claim before showing so a mid-line reload never repeats it
        }
        kuro.key = k;
        kuro.text = text;
        kuro.t = 0;
        kuro.hold = holdFor(k, text);
        kuro.levelFooter = onLevelCard;
        kuro.who = who;
        sound.speak(voiceAssetFor(k).c_str());
        loadLip(k, kuro.lip, kuro.lipFps);   // so that his mouth moves with the words
        if (!kuro.lip.empty() && kuro.lipFps > 0)
            kuro.hold = std::max(kuro.hold, float(kuro.lip.size()) / float(kuro.lipFps) + 0.5f);
        // Record in NOTES (except lesson replay beats) so missed lines can always be reread.
        if (!lessonBeat) addNote(text, "jr_kuro_sit", who);
        LOGI("Kuro: speaks %s (%.1f s)%s", k.c_str(), kuro.hold, onLevelCard ? " [level footer]" : "");
    };

    if (immediate) {
        startNow();
        return;
    }
    // Avoid duplicate queued copy.
    if (kuro.key == k) return;
    for (const KuroGuide::Pending& p : kuro.queue)
        if (p.key == k) return;
    KuroGuide::Pending p;
    p.key = k;
    p.text = text;
    p.hold = holdFor(k, text);
    p.maxWait = maxWait;
    p.rank = rank;
    p.levelFooter = onLevelCard;
    p.who = who;
    kuro.queue.push_back(std::move(p));
}

void Game::kuroDismiss(bool skipOpening) {
    if (skipOpening && kuro.openStep < 4) {
        kuro.openStep = 4;
        markHeard(kuro.heard, kuro.dirty, "kuro.open.1");
        markHeard(kuro.heard, kuro.dirty, "kuro.open.2");
        markHeard(kuro.heard, kuro.dirty, "kuro.open.3");
    }
    if (!kuro.key.empty()) {
        LOGI("Kuro: dismissed %s (at %.1f s)", kuro.key.c_str(), kuro.t);
        kuro.key.clear();
        kuro.t = 0;
        kuro.levelFooter = false;
        kuro.quiet = 1.8f;
        sound.hushVoice();
    }
}

void Game::kuroLessonBeat(int beatIndex) {
    const char* key = lessonKeyFor(beatIndex);
    if (!key) return;
    kuroSpeak(key, 12, 10.f, beatIndex == 4 ? speciesByKey("snail") : kNoSpecies, true, false);
}

void Game::updateKuro(const FrameInput& in, Haptics& out, float dt) {
    if (!kuro.loaded) kuroLoad();

    if (phase != Phase::Playing) {
        kuro.cornerAppear = std::max(0.f, kuro.cornerAppear - dt * 4.f);
        kuro.show = std::max(0.f, kuro.show - dt * 5.f);
        kuro.mouth = 0;
        kuro.playT = 0;
        return;
    }

    kuro.playT += dt;
    kuro.cornerAppear = std::min(1.f, kuro.cornerAppear + dt * 2.f);
    kuro.quiet = std::max(0.f, kuro.quiet - dt);
    kuro.openGap = std::max(0.f, kuro.openGap - dt);
    kuro.stuckCool = std::max(0.f, kuro.stuckCool - dt);

    // ---- 1. Position Kuro on the far corner stone (diagonal from the basket) and his parchment card beside him ----
    {
        const float side = basketLeft ? 1.f : -1.f;   // far-left when basket is near-right; far-right for left-handers
        // On a garden slab, his plank beside the plot (kuroPlank, option D); in the wooden sandbox, the wall's far corner.
        const vec3 cornerLocal = slab ? kuroPlank().seat
                                      : vec3{side * (kW * 0.5f + kWallT * 0.45f), kWallH + 0.002f, -(kD * 0.5f + kWallT * 0.45f)};
        const vec3 catP = tablePose.transform(cornerLocal);
        vec3 toHead = in.head.p - catP;
        toHead.y = 0;
        const float catYaw = length(toHead) > 0.05f ? std::atan2(toHead.x, toHead.z) : 0.f;
        kuro.catPose = {catP, quat::axisAngle({0, 1, 0}, catYaw)};

        // Parchment card: floats cleanly above his corner (or above his sill perch in the cozy room, clear of his ears).
        vec3 cardLocal{side * (kW * 0.5f - 0.03f), slab ? 0.215f : kWallH + 0.155f, -(kD * 0.5f + 0.02f)};
        if (roomShown()) {
            const RoomLayout r = roomLayout();
            cardLocal = {r.kuro.x - 0.34f, r.kuro.y + 0.31f, r.kuro.z + 0.14f};
        }
        const vec3 cardP = tablePose.transform(cardLocal);
        vec3 ct = in.head.p - cardP;
        const float dist = length(ct);
        kuro.cardScale = clampf(dist / 0.78f, 0.90f, 1.50f);
        ct.y = 0;
        const float cardYaw = length(ct) > 0.05f ? std::atan2(ct.x, ct.z) : catYaw;
        kuro.cardPose = {cardP, quat::axisAngle({0, 1, 0}, cardYaw) * quat::axisAngle({1, 0, 0}, -0.12f)};
    }

    // ---- 2. Active card lifetime, dismissal on close-mark poke or garden action ----
    const bool handsBusy = holding(0) || holding(1) || rimGrip >= 0 || rimGrip2 >= 0;
    const bool uiBusy = settingsOpen || placesOpen || notesOpen || director.cardOpen(Card::Guide);
    if (kuro.active()) {
        kuro.t += dt;
        // Pokeable close mark in the top-right corner of the parchment card.
        if (!kuro.levelFooter && kuro.show > 0.5f) {
            const float s = kuro.cardScale;
            const Pose closePose = kuro.cardPose * Pose{vec3(0.164f * s, 0.027f * s, 0.002f), quat()};
            if (pokeButton(in, closePose, {0.018f * s, 0.018f * s}, kuro.closePress, kuro.closeHover, dt)) {
                for (int h = 0; h < 2; ++h) {
                    out.amplitude[h] = std::max(out.amplitude[h], 0.25f);
                    out.seconds[h] = std::max(out.seconds[h], 0.025f);
                }
                sound.hit(SoundEv::Click, closePose.p);
                // Poking close on an opening card steps smoothly to the next card, or closes after card 3.
                const bool inOpening = kuro.key == "kuro.open.1" || kuro.key == "kuro.open.2";
                kuroDismiss(!inOpening);
                if (inOpening) kuro.openGap = 0.35f;
            }
        } else {
            kuro.closeHover = 0;
            kuro.closePress = Press{};
        }
        // Acting on the garden folds a stuck nudge right away (it is no longer needed). The opening is not cut off any more
        // (2026-11-23, Justin: a new game "doesn't start the naration but i want to hear it": the first thing picked up
        // folded it and marked all three lines heard). He finishes the line he is saying, and the next one waits until the
        // hands are free (section 3c).
        if (handsBusy && kuro.key.rfind("kuro.stuck.", 0) == 0) kuroDismiss(false);
        // Opening cards step cleanly after holding; other cards close cleanly once finished.
        if (kuro.active() && kuro.t >= kuro.hold) {
            const bool wasOpen = kuro.key == "kuro.open.1" || kuro.key == "kuro.open.2";
            kuro.key.clear();
            kuro.t = 0;
            kuro.levelFooter = false;
            if (wasOpen) kuro.openGap = 0.55f;
            else kuro.quiet = 2.0f;
        }
    } else {
        kuro.closeHover = 0;
        kuro.closePress = Press{};
    }

    // ---- 3. Watch game beats and trigger matching Batch 1 lines ----
    const bool inGarden = layout == Layout::Garden;
    const bool freePlay = !lesson.active();

    // (a) Outings to Beach or Island (Levels 32 / 34).
    if (layout != kuro.lastLayout) {
        kuro.lastLayout = layout;
        kuro.playT = 0;
    }
    if (layout == Layout::Beach && kuro.playT > 1.5f) kuroSpeak("kuro.ms.beach", 6, 18.f);
    if (layout == Layout::Island && kuro.playT > 1.5f) kuroSpeak("kuro.ms.island", 6, 18.f);

    // (b) Garden Return (once per saved garden, spoken 2 s after load).
    if (inGarden && freePlay && kuro.loadedSaved && kuro.playT > 2.0f) {
        kuroSpeak("kuro.ms.return", 4, 15.f);
    }

    // (c) Opening sequence (fresh overgrown garden on the Gardener's Path, Level 1).
    if (narrationOn && inGarden && freePlay && levelsOn && overgrown && progress.level == 1 && kuro.openStep < 4 && !handsBusy && !uiBusy) {
        if (kuro.openStep == 0 && kuro.playT > 1.0f && !kuro.active()) {
            kuro.openStep = 1;
            kuroSpeak("kuro.open.1", 9, 20.f, kNoSpecies, true);
        } else if (kuro.openStep == 1 && !kuro.active() && kuro.openGap <= 0.f) {
            kuro.openStep = 2;
            kuroSpeak("kuro.open.2", 9, 20.f, kNoSpecies, true);
        } else if (kuro.openStep == 2 && !kuro.active() && kuro.openGap <= 0.f) {
            kuro.openStep = 3;
            kuroSpeak("kuro.open.3", 9, 20.f, kNoSpecies, true);
        } else if (kuro.openStep == 3 && !kuro.active()) {
            kuro.openStep = 4;
        }
    }

    // (d) Level 1 bridge beat right after clearing the big glowing stone (`kuro.level.1.more`).
    bool bigStoneNow = false;
    for (const Prop& p : world.props)
        if (p.variant == kBigStoneVariant) bigStoneNow = true;
    if (bigStoneNow) kuro.bigStoneWasPresent = true;
    if (inGarden && freePlay && levelsOn && overgrown && progress.level == 1 && kuro.bigStoneWasPresent && !bigStoneNow) {
        kuro.openStep = 4;
        kuroSpeak("kuro.level.1.more", 8, 18.f);
    }

    // (e) Level 2-38 unlock card footers (including combined footers for Lv 4 + lantern, Lv 6 + friend, Lv 7 + sick).
    bool anySick = visitors.keepSick;
    bool anyWilt = false;
    for (const Decor& d : world.decor) {
        if (d.state == 0 && d.health == 1) {
            if (visitors.keepSick || progress.level <= 11) anySick = true;
            else anyWilt = true;
        }
    }
    if (inGarden && freePlay && levelsOn && levelCardShow > 0.02f && progress.level >= 2 && progress.level <= 38 &&
        kuro.levelFooterFor != progress.level) {
        kuro.levelFooterFor = progress.level;
        std::string key = "kuro.level." + std::to_string(progress.level);
        if (progress.level == 4 && !hasHeard(kuro.heard, "kuro.ms.lantern1") &&
            (visitors.settled > kuro.seenSettled || visitors.lanterns >= 1)) {
            key = "kuro.level.4.lantern";
            markHeard(kuro.heard, kuro.dirty, "kuro.ms.lantern1");
        } else if (progress.level == 6 && !hasHeard(kuro.heard, "kuro.ms.friend1") &&
                   (visitors.befriended > kuro.seenFriends || visitors.befriended >= 1)) {
            key = "kuro.level.6.friend";
            markHeard(kuro.heard, kuro.dirty, "kuro.ms.friend1");
        } else if (progress.level == 7 && anySick && !hasHeard(kuro.heard, "kuro.ms.sick")) {
            key = "kuro.level.7.sick";
            markHeard(kuro.heard, kuro.dirty, "kuro.ms.sick");
        }
        if (trIn("en", key.c_str())) {
            kuro.levelFooterKey = key;
            kuro.levelFooterText = tr(key.c_str());
            kuroSpeak(key.c_str(), 10, 25.f, kNoSpecies, true, true);
        }
    }
    if (levelCardShow < 0.02f && kuro.levelFooter) {
        kuro.levelFooter = false;
    }

    // (f) Built milestones (only in Garden free play, after garden is settled in).
    if (inGarden && freePlay) {
        if (visitors.settled > kuro.seenSettled) {
            kuro.seenSettled = visitors.settled;
            if (visitors.lanterns >= 1 && !hasHeard(kuro.heard, "kuro.level.4.lantern") && progress.level != 4)
                kuroSpeak("kuro.ms.lantern1", 8, 22.f);
            if (!kuro.seenFirstLegend) {
                for (const Visitor& v : visitors.list)
                    if (v.resident && v.sp < kMaxSpecies && speciesDef(v.sp).ring == 6) {
                        kuro.seenFirstLegend = true;
                        kuroSpeak("kuro.ms.legend1", 8, 22.f, v.sp);
                        break;
                    }
            }
        }
        if (visitors.befriended > kuro.seenFriends) {
            kuro.seenFriends = visitors.befriended;
            if (!hasHeard(kuro.heard, "kuro.level.6.friend") && progress.level != 6)
                kuroSpeak("kuro.ms.friend1", 7, 22.f);
        }
        if (anySick && !kuro.seenSick) {
            kuro.seenSick = true;
            if (!hasHeard(kuro.heard, "kuro.level.7.sick") && progress.level != 7)
                kuroSpeak("kuro.ms.sick", 8, 20.f);
        }
        if (anyWilt && !kuro.seenWilt) {
            kuro.seenWilt = true;
            kuroSpeak("kuro.ms.wilt", 7, 20.f);
        }
        if (visitors.rested > kuro.seenRested) {
            kuro.seenRested = visitors.rested;
            kuroSpeak("kuro.ms.house", 6, 20.f);
        }
        if (visitors.movedOn > kuro.seenMovedOn) {
            kuro.seenMovedOn = visitors.movedOn;
            kuroSpeak("kuro.ms.movedon", 6, 20.f);
        }
        if (visitors.tableFull() && !kuro.seenTableFull) {
            kuro.seenTableFull = true;
            kuroSpeak("kuro.ms.tablefull", 6, 20.f);
        }
        if (visitors.lanterns >= Visitors::kLegendLanterns && !kuro.seenLegends) {
            kuro.seenLegends = true;
            kuroSpeak("kuro.ms.legends", 8, 22.f);
        }
        if (nightAmount() > 0.5f && !kuro.seenNight && kuro.playT > 5.f && finaleT < 0) {
            kuro.seenNight = true;
            kuroSpeak("kuro.ms.night", 5, 20.f);
        }
        if (weather.rain > 0.08f && !kuro.seenRain && kuro.playT > 5.f && finaleT < 0) {
            kuro.seenRain = true;
            kuroSpeak("kuro.ms.rain", 5, 20.f);
        }
        if (!lanternNightDone && finaleT < 0 && lanternNightReady() && (timeOfDay < 18.0f || timeOfDay >= 21.f)) {
            kuroSpeak("kuro.ms.arch", 8, 22.f);
        }
        if (finaleT >= 27.f) {
            kuro.hadLanternNight = true;
            kuroSpeak("kuro.ms.lanternnight", 11, 20.f, kNoSpecies, !hasHeard(kuro.heard, "kuro.ms.lanternnight"));
        }
        if (lanternNightDone && finaleT < 0 && kuro.hadLanternNight && timeOfDay >= 6.f && timeOfDay < 12.f) {
            kuroSpeak("kuro.ms.after", 6, 20.f);
        }
        if (director.metCount() >= speciesCount() && speciesCount() > 0 && !kuro.seenJournalFull) {
            kuro.seenJournalFull = true;
            kuroSpeak("kuro.ms.journalfull", 8, 25.f);
        }

        // (g) First meetings for all 92 Nuvlets (on first bloom, or first visible Scuttlebug arrival).
        const int nSp = std::min(speciesCount(), kMaxSpecies);
        const Species crab = speciesByKey("crab");
        for (int s = 0; s < nSp; ++s) {
            const bool metSolid = Species(s) == crab ? !creatures.list.empty() : director.hasBloomed(Species(s));
            if (metSolid && !kuro.bloomedSeen[s]) {
                kuro.bloomedSeen[s] = true;
                const std::string mk = "kuro.meet." + speciesDef(Species(s)).key;
                if (trIn("en", mk.c_str())) kuroSpeak(mk.c_str(), 6, 24.f, Species(s));
            }
        }

        // (h) Gentle stuck nudges after free-hand hesitation (once per level 1..38 with a task, then generic 1..3).
        const bool progressed = progress.levelUps != kuro.seenLevelUps;
        if (progressed) {
            kuro.seenLevelUps = progress.levelUps;
            kuro.stuckT = 0;
        }
        if (handsBusy || uiBusy || levelCardShow > 0.05f || finaleT >= 0 || kuro.active() ||
            (progress.level == 1 && kuro.openStep < 4)) {
            kuro.stuckT = 0;
        } else {
            kuro.stuckT += dt;
            if (kuro.stuckT >= 22.f && kuro.stuckCool <= 0.f) {
                kuro.stuckT = 0;
                const std::string sk = "kuro.stuck." + std::to_string(progress.level);
                if (levelsOn && progress.level >= 1 && progress.level <= 38 && trIn("en", sk.c_str()) && !hasHeard(kuro.heard, sk)) {
                    kuroSpeak(sk.c_str(), 4, 10.f);
                    kuro.stuckCool = 30.f;
                } else if (kuro.genericStuckIdx < 3) {
                    ++kuro.genericStuckIdx;
                    const std::string gk = "kuro.stuck.generic." + std::to_string(kuro.genericStuckIdx);
                    kuroSpeak(gk.c_str(), 3, 10.f);
                    kuro.stuckCool = 45.f;
                }
            }
        }
    }

    // ---- 4. Drain queued Kuro lines politely under the common gate (one speaking turn at a time) ----
    for (KuroGuide::Pending& p : kuro.queue) p.wait += dt;
    for (size_t i = 0; i < kuro.queue.size();) {
        if (kuro.queue[i].wait > kuro.queue[i].maxWait) {
            LOGI("Kuro: queued %s expired after %.0f s (saved to NOTES)", kuro.queue[i].key.c_str(), kuro.queue[i].wait);
            markHeard(kuro.heard, kuro.dirty, kuro.queue[i].key);
            addNote(kuro.queue[i].text, "jr_kuro_sit", kuro.queue[i].who);
            kuro.queue.erase(kuro.queue.begin() + long(i));
        } else {
            ++i;
        }
    }
    bool ceremony = false;
    for (const Visitor& v : visitors.list) ceremony |= v.settledFor < 2.6f;
    const bool gateClear = !kuro.active() && kuro.quiet <= 0.f && !handsBusy && !uiBusy && !ceremony &&
                           levelCardShow < 0.05f && director.banner() == nullptr && !(growT >= 0 && growT < 3.f);
    if (gateClear && !kuro.queue.empty()) {
        size_t best = 0;
        for (size_t i = 1; i < kuro.queue.size(); ++i)
            if (kuro.queue[i].rank > kuro.queue[best].rank) best = i;
        KuroGuide::Pending next = std::move(kuro.queue[best]);
        kuro.queue.erase(kuro.queue.begin() + long(best));
        kuroSpeak(next.key.c_str(), next.rank, next.maxWait, next.who, true, next.levelFooter);
    }

    // ---- 5. Smooth visual blends for corner Kuro and his parchment card ----
    const bool wantCard = kuro.active() && !kuro.levelFooter;
    const bool wantSit = kuro.active() || levelCardShow > 0.2f;
    kuro.show += ((wantCard ? 1.f : 0.f) - kuro.show) * std::min(1.f, dt * (wantCard ? 6.f : 5.f));
    kuro.sit += ((wantSit ? 1.f : 0.f) - kuro.sit) * std::min(1.f, dt * 4.f);
    // His mouth follows his voice, read a touch behind the clip's clock (what the headset's audio takes to be heard).
    float mouthGoal = 0;
    if (kuro.active() && !kuro.lip.empty()) {
        const float f = std::max(0.f, (kuro.t - 0.06f) * float(kuro.lipFps));
        const size_t i = size_t(f);
        if (i + 1 < kuro.lip.size()) mouthGoal = (float(kuro.lip[i]) + (float(kuro.lip[i + 1]) - float(kuro.lip[i])) * (f - float(i))) / 255.f;
    }
    kuro.mouth += (mouthGoal - kuro.mouth) * std::min(1.f, dt * 22.f);

    kuro.saveIn -= dt;
    if (kuro.dirty && kuro.saveIn <= 0.f) {
        kuroSave();
        kuro.saveIn = 4.f;
    }
}
