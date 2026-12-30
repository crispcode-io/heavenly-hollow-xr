#include "game/director.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include "core/log.h"
#include "game/text.h"

// ---------------------------------------------------------------------------------------------
// The trigger table: what each event is to the player. Change what fires here, not in the systems.
//
// Banner-worthy (GAMEPLAY_LOOP.md section 6): a kind seen for the first time, a kind's first bloom, a Nuvlet
// settling (a lantern), a new friend, a resident moving on, a ring opening, the legends. Everything else is a sound
// and a change on a card. Trouble, Dawn and Lantern Night have rows but nothing reports them yet (build step 6); they
// stay quiet until their words and art exist.
namespace {
const Trigger kTriggers[] = {
    // event            name          voice          once          text key          art            cue         rank
    {Ev::Seen,         "seen",        Voice::Banner, Once::Kind,   "banner.seen",    "evt_wanders", Cue::None,  2},
    {Ev::Bloomed,      "bloomed",     Voice::Banner, Once::Kind,   "banner.bloomed", "evt_bloomed", Cue::Bloom, 4},
    {Ev::Fed,          "fed",         Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::Settled,      "settled",     Voice::Banner, Once::Nuvlet, "banner.settled", "",            Cue::None,  6},
    {Ev::Friend,       "friend",      Voice::Banner, Once::Nuvlet, "banner.friend",  "",            Cue::None,  5},
    {Ev::Grey,         "grey",        Voice::Quiet,  Once::Nuvlet, "",               "",            Cue::None,  0},
    {Ev::MovedOn,      "movedon",     Voice::Banner, Once::Nuvlet, "banner.movedon", "",            Cue::None,  5},
    {Ev::Job,          "job",         Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::Petted,       "petted",      Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::Rested,       "rested",      Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::Woken,        "woken",       Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::RingOpened,   "ring",        Voice::Banner, Once::Number, "banner.ring",    "",            Cue::None,  8},
    {Ev::LegendsStir,  "legends",     Voice::Banner, Once::Ever,   "banner.legends", "",            Cue::None,  7},
    {Ev::TableFull,    "tablefull",   Voice::Plaque, Once::Ever,   "guide.full",     "",            Cue::None,  0},
    {Ev::Trouble,      "trouble",     Voice::Quiet,  Once::Number, "",               "",            Cue::None,  0},
    {Ev::Dawn,         "dawn",        Voice::Quiet,  Once::Always, "",               "",            Cue::None,  0},
    {Ev::LanternNight, "lanternnight", Voice::Banner, Once::Ever,  "banner.lanternnight", "",       Cue::None,  9},
};
const int kTriggerCount = int(sizeof(kTriggers) / sizeof(kTriggers[0]));

const char* const kHowToNames[size_t(HowTo::Count)] = {"pickup", "putdown", "scoop", "bottle", "bucket", "rake", "hoe", "shears", "sack",
                                                       "pouch", "plant", "offer", "proptake", "propset"};
const char* const kWhyNames[] = {"none", "new", "stuck", "lesson", "asked", "status"};
const char* const kCardNames[] = {"guide", "journal"};

std::string oneLine(std::string s) {
    std::replace(s.begin(), s.end(), '\n', '|');
    return s;
}

// The id an announcement is remembered by: the kind, the number, or nothing.
uint32_t announceKey(const Trigger& t, Species who, int number) {
    const uint32_t id = t.once == Once::Number ? uint32_t(number) & 0xffffu : t.once == Once::Ever ? 0u : uint32_t(who);
    return (uint32_t(t.ev) << 16) | id;
}
}  // namespace

int triggerCount() { return kTriggerCount; }
const Trigger& triggerAt(int k) { return kTriggers[k]; }
const Trigger& triggerFor(Ev ev) {
    for (const Trigger& t : kTriggers) if (t.ev == ev) return t;
    return kTriggers[0];
}
const char* howToName(HowTo h) { return size_t(h) < size_t(HowTo::Count) ? kHowToNames[size_t(h)] : "none"; }

// ---------------------------------------------------------------------------------------------
bool Director::announced(const Trigger& t, Species who, int number) const {
    const uint32_t key = announceKey(t, who, number);
    return std::find(announced_.begin(), announced_.end(), key) != announced_.end();
}

void Director::markAnnounced(const Trigger& t, Species who, int number, bool on) {
    const uint32_t key = announceKey(t, who, number);
    auto it = std::find(announced_.begin(), announced_.end(), key);
    if (on && it == announced_.end()) { announced_.push_back(key); dirty = true; }
    if (!on && it != announced_.end()) { announced_.erase(it); dirty = true; }
}

int Director::metCount() const {
    int n = 0;
    for (bool m : met_) n += m ? 1 : 0;
    return n;
}

void Director::meet(Species s, bool solid) {
    if (s >= kMaxSpecies) return;
    if (!met_[s]) { met_[s] = true; dirty = true; }
    if (solid && !bloomed_[s]) { bloomed_[s] = true; dirty = true; }
    if (solid) anyBloomed_ = true;
}

void Director::unlockPlaces() {
    if (placesUnlocked) return;
    placesUnlocked = true;
    dirty = true;
    LOGI("Director %8.1f s: the PLACES board is open from now on", now);
}

void Director::report(Ev ev, Species who, int number) {
    const Trigger& t = triggerFor(ev);
    const bool named = who != kNoSpecies && who < kMaxSpecies && int(who) < speciesCount();
    // What it remembers, whatever is shown.
    if (named) {
        if (!met_[who]) { met_[who] = true; dirty = true; }
        if (ev == Ev::Bloomed && !bloomed_[who]) { bloomed_[who] = true; dirty = true; }
        if (ev == Ev::Bloomed) anyBloomed_ = true;
        // One of each kind lives here, so a kind that has moved on and comes again is a new Nuvlet: its settling and
        // its friendship may be told again, once.
        if (ev == Ev::MovedOn) {
            markAnnounced(triggerFor(Ev::Settled), who, 0, false);
            markAnnounced(triggerFor(Ev::Friend), who, 0, false);
            markAnnounced(triggerFor(Ev::Grey), who, 0, false);
        }
        if (ev == Ev::Settled) markAnnounced(triggerFor(Ev::MovedOn), who, 0, false);
    }
    // No chime on banners any more (Justin, 2026-11-18, after the first headset try: "the dinging sound is too much").
    if (t.cue == Cue::Chime) ++chimes;
    if (t.cue == Cue::Bloom) ++bloomSounds;

    const char* outcome = "quiet";
    if (t.voice != Voice::Quiet) {
        const bool needsWho = t.once == Once::Kind || t.once == Once::Nuvlet;
        if (needsWho && !named) outcome = "quiet (nobody to name)";
        else if (t.once != Once::Always && announced(t, who, number)) outcome = "quiet (already told)";
        else {
            if (t.once != Once::Always) markAnnounced(t, who, number, true);   // it has had its turn, shown or not
            if (lesson) outcome = "silenced (the lesson is running)";
            else if (t.voice == Voice::Banner) {
                std::string name = named ? tr(speciesDef(who).text.c_str()) : std::string();
                if (ev == Ev::RingOpened) name = tr(("ring.name." + std::to_string(number)).c_str());
                std::string key = t.text;
                if (number == 1 && trIn("en", (key + ".one").c_str())) key += ".one";
                Banner b;
                b.text = trf(key.c_str(), {name, std::to_string(number)});
                b.art = t.art;
                b.ev = ev; b.who = who; b.number = number; b.rank = t.rank;
                queue(b);
                outcome = "banner waiting its turn";
            } else {
                notice_ = tr(t.text);
                noticeId_ = t.name;
                noticeT_ = rules.noticeFor;
                outcome = "plaque";
            }
        }
    }
    LOGI("Director %8.1f s: event %-9s %-18s %s", now, t.name,
         named ? speciesDef(who).key.c_str() : number ? std::to_string(number).c_str() : "-", outcome);
}

void Director::queue(Banner b) {
    b.serial = ++serial_;
    b.t = b.waited = 0;
    queue_.push_back(std::move(b));
}

void Director::showNow(const std::string& text, const char* art) {
    shown_ = Banner{};
    shown_.text = text;
    shown_.art = art ? art : "";
    shown_.serial = ++serial_;
    showing_ = true;
    lastStart_ = now;
    ++bannersShown;
    LOGI("Director %8.1f s: banner \"%s\" (put up by a test)", now, oneLine(text).c_str());
}

bool Director::lessonBanner(const char* textKey, std::initializer_list<std::string> args, const char* art) {
    Banner b;
    b.text = trf(textKey, args);
    if (std::find(said_.begin(), said_.end(), b.text) != said_.end()) {
        LOGI("Director %8.1f s: lesson banner \"%s\" refused (already shown)", now, oneLine(b.text).c_str());
        return false;
    }
    said_.push_back(b.text);
    b.art = art ? art : "";
    b.rank = 10;
    LOGI("Director %8.1f s: lesson banner \"%s\" waiting its turn", now, oneLine(b.text).c_str());
    queue(b);
    return true;
}

void Director::lessonPlaque(const char* id, const std::string& text) {
    lessonPlaqueId_ = id ? id : "";
    lessonPlaque_ = text;
}

void Director::offer(Why why, const char* id, const std::string& text, HowTo h) {
    if (text.empty() || why == Why::None) return;
    if (lesson && why != Why::Lesson) return;                // the lesson speaks alone
    if (h != HowTo::Count && learned(h)) return;             // done twice: not shown again
    if (why > best_.why) best_ = {why, id ? id : "", text};  // the first of equal standing keeps its place
}

void Director::did(HowTo h) {
    if (size_t(h) >= size_t(HowTo::Count)) return;
    int& n = done_[size_t(h)];
    if (n >= 99) return;
    ++n;
    dirty = true;
    if (n == rules.learnAfter) LOGI("Director %8.1f s: how-to %s learned (done %d times): its plaque is not shown again", now, howToName(h), n);
}

void Director::openCard(Card c, bool open, bool byPlayer) {
    bool& o = open_[size_t(c)];
    if (o == open) return;
    o = open;
    if (open) { ++cardOpens; cardOpensByPlayer += byPlayer ? 1 : 0; }
    LOGI("Director %8.1f s: card %s %s by %s", now, kCardNames[size_t(c)], open ? "opened" : "closed", byPlayer ? "the player" : "the lesson");
}

void Director::pressGuide() {
    // Closed -> the short card -> the whole list -> closed.
    const bool isOpen = open_[size_t(Card::Guide)] || open_[size_t(Card::Journal)];
    // (2026-11-18) The first press opens the guide alone (one surface at a time: a picture card of one Nuvlet); the
    // second shows the whole list with the journal beside it; the third shuts both.
    if (isOpen && !guideFull) { guideFull = true; openCard(Card::Journal, true, true); LOGI("Director %8.1f s: the guide shows everyone", now); return; }
    guideFull = false;
    openCard(Card::Guide, !isOpen, true);
    if (isOpen) openCard(Card::Journal, false, true);
}

void Director::closeCards() {
    openCard(Card::Guide, false, true);
    openCard(Card::Journal, false, true);
}

void Director::lessonCard(Card c, bool open) { openCard(c, open, false); }

void Director::update(float dt) {
    now += dt;
    // ---- banners: one at a time, spaced, and nothing waits for ever ----
    if (showing_) {
        shown_.t += dt;
        if (shown_.t >= rules.bannerLife) showing_ = false;
    }
    for (Banner& b : queue_) b.waited += dt;
    const float gap = lesson ? rules.gapLesson : rules.gapFree;
    if (!showing_ && !queue_.empty() && now - lastStart_ >= gap) {
        size_t best = 0;
        for (size_t k = 1; k < queue_.size(); ++k)
            if (queue_[k].rank > queue_[best].rank || (queue_[k].rank == queue_[best].rank && queue_[k].serial < queue_[best].serial)) best = k;
        shown_ = queue_[best];
        queue_.erase(queue_.begin() + long(best));
        showing_ = true;
        const double since = now - lastStart_;
        lastStart_ = now;
        ++bannersShown;
        LOGI("Director %8.1f s: banner \"%s\" shown (waited %.1f s; %s since the last one)", now, oneLine(shown_.text).c_str(), shown_.waited,
             since > 1e8 ? "none" : (std::to_string(int(since)) + " s").c_str());
    }
    for (size_t k = 0; k < queue_.size();) {
        if (queue_[k].waited < rules.maxWait) { ++k; continue; }
        LOGI("Director %8.1f s: banner \"%s\" dropped (it waited %.0f s)", now, oneLine(queue_[k].text).c_str(), queue_[k].waited);
        ++bannersDropped;
        queue_.erase(queue_.begin() + long(k));
    }

    // ---- the plaque: the best thing offered this frame, or none ----
    if (lesson) {
        best_ = {};
        if (!lessonPlaque_.empty()) best_ = {Why::Lesson, lessonPlaqueId_, lessonPlaque_};
    } else if (noticeT_ > 0) {
        noticeT_ -= dt;
        offer(Why::New, noticeId_.c_str(), notice_);
    }
    const bool on = best_.why != Why::None;
    if (on && (!plaqueOn_ || best_.id != plaqueId_))
        LOGI("Director %8.1f s: plaque %s (%s) \"%s\"", now, best_.id.c_str(), kWhyNames[size_t(best_.why)], oneLine(best_.text).c_str());
    else if (!on && plaqueOn_)
        LOGI("Director %8.1f s: plaque %s taken down", now, plaqueId_.c_str());
    if (on) { plaque_ = best_.text; plaqueId_ = best_.id; plaqueWhy_ = best_.why; }
    plaqueOn_ = on;
    best_ = {};
}

// ---------------------------------------------------------------------------------------------
// What it remembers, as text beside the garden save. Kinds are written by their cast key, so the file survives the
// species table being regenerated.
void Director::reset() {
    const Rules r = rules;
    const bool l = lesson;
    *this = Director();
    rules = r;
    lesson = l;
}

void Director::save(const std::string& file) {
    if (file.empty()) return;
    std::string out = "director 1\n";
    auto kinds = [&](const char* label, const bool* flags) {
        out += label;
        for (int s = 0; s < speciesCount() && s < kMaxSpecies; ++s)
            if (flags[s]) out += " " + speciesDef(Species(s)).key;
        out += "\n";
    };
    kinds("met", met_);
    kinds("bloomed", bloomed_);
    out += "told";
    for (uint32_t key : announced_) {
        const Ev ev = Ev(key >> 16);
        const Trigger& t = triggerFor(ev);
        const uint32_t id = key & 0xffffu;
        if (t.once == Once::Kind || t.once == Once::Nuvlet) {
            if (int(id) < speciesCount()) out += std::string(" ") + t.name + ":" + speciesDef(Species(id)).key;
        } else {
            out += std::string(" ") + t.name + ":#" + std::to_string(id);
        }
    }
    out += "\nhowto";
    for (size_t h = 0; h < size_t(HowTo::Count); ++h)
        if (done_[h]) out += std::string(" ") + kHowToNames[h] + ":" + std::to_string(done_[h]);
    out += "\nplaces " + std::to_string(placesUnlocked ? 1 : 0);
    out += "\njournal " + std::to_string(journalUnlocked() ? 1 : 0) + "\n";
    const std::string tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    std::remove(file.c_str());
    std::rename(tmp.c_str(), file.c_str());
    dirty = false;
}

bool Director::load(const std::string& file) {
    FILE* f = file.empty() ? nullptr : std::fopen(file.c_str(), "rb");
    if (!f) return false;
    std::string src;
    char buf[1024];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) src.append(buf, n);
    std::fclose(f);
    std::istringstream lines(src);
    std::string line;
    bool ok = false;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string label, w;
        words >> label;
        if (label == "director") { ok = true; continue; }
        if (!ok) break;
        while (words >> w) {
            if (label == "met" || label == "bloomed") {
                const Species s = speciesByKey(w.c_str());
                if (s == kNoSpecies) continue;
                (label == "met" ? met_ : bloomed_)[s] = true;
                if (label == "bloomed") anyBloomed_ = true;
            } else if (label == "told" || label == "howto") {
                const size_t colon = w.find(':');
                if (colon == std::string::npos) continue;
                const std::string name = w.substr(0, colon), arg = w.substr(colon + 1);
                if (label == "howto") {
                    for (size_t h = 0; h < size_t(HowTo::Count); ++h)
                        if (name == kHowToNames[h]) done_[h] = std::max(0, std::atoi(arg.c_str()));
                    continue;
                }
                for (const Trigger& t : kTriggers) {
                    if (name != t.name) continue;
                    if (!arg.empty() && arg[0] == '#') announced_.push_back((uint32_t(t.ev) << 16) | (uint32_t(std::atoi(arg.c_str() + 1)) & 0xffffu));
                    else if (const Species s = speciesByKey(arg.c_str()); s != kNoSpecies) announced_.push_back((uint32_t(t.ev) << 16) | uint32_t(s));
                }
            } else if (label == "places") {
                placesUnlocked = w == "1";
            } else if (label == "journal") {
                journalForced_ = w == "1";
            }
        }
    }
    dirty = false;
    if (ok) {
        int learnt = 0;
        for (size_t h = 0; h < size_t(HowTo::Count); ++h) learnt += learned(HowTo(h)) ? 1 : 0;
        LOGI("Director: remembered from %s: %d kinds met, %zu things already told, %d how-tos learned, PLACES %s", file.c_str(), metCount(),
             announced_.size(), learnt, placesUnlocked ? "open" : "closed");
    }
    return ok;
}
