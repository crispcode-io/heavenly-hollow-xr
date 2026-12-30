// The director: the one part of the game that speaks to the player (docs/GAMEPLAY_LOOP.md section 6).
//
// Systems report what happened ("this Nuvlet bloomed"); the director decides what is shown, when, and whether at
// all. It owns the three voices that use words:
//
//   Banners  a moment worth stopping for. One at a time, at least 8 s apart, at most one a minute outside the
//            lesson. Every banner names who. The same event for the same Nuvlet is never shown twice. A banner that
//            has waited 20 s is dropped. Only the events marked Voice::Banner in the trigger table get one; the rest
//            are a sound and a change on a card.
//   Plaques  a how-to on the slate by the plot. One at a time, only when the player is stuck or holding something
//            new. A how-to is learned once the player has done the thing twice, and is then not shown again.
//   Cards    the guide and the journal. They never open by themselves: only the player's press on GUIDE (or the
//            lesson, once, at its end) opens one. The journal stays shut until the first Nuvlet has bloomed.
//
// What fires is data: one row per event in kTriggers (director.cpp). Every firing is logged with its time.
//
// The lesson (the guided first ten minutes, the next build step) drives it through `lesson`: while that is set,
// nothing is shown but what the lesson asks for with lessonBanner(), lessonPlaque() and lessonCard(). Events are
// still taken in, so nothing the lesson covered is announced again afterwards.
//
// What it remembers (kinds met, first blooms, what has been announced, how-tos learned, whether PLACES has opened)
// is kept in a small text file beside the garden save: save() / load().
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>
#include "game/species.h"

// What a system can report.
enum class Ev : uint8_t {
    Seen,          // a Nuvlet came in (a wisp at the plot edge, or a Scuttlebug)
    Bloomed,       // a wisp turned solid
    Fed,           // it ate
    Settled,       // its home is here: a lantern lit (number: lanterns lit now)
    Friend,        // full trust
    Grey,          // its home is missing: it is going grey
    MovedOn,       // grey for a day: it left
    Job,           // it did its job for the garden
    Petted,        // it leaned into a hand
    Rested,        // it went into the Lantern House
    Woken,         // it came out again
    RingOpened,    // number: the ring (2..5)
    LegendsStir,   // twenty lanterns
    TableFull,     // 24 on the table
    Trouble,       // a trouble's warning (number: which)
    Dawn,          // a new morning
    LanternNight,  // the ending
    Count
};

enum class Voice : uint8_t { Quiet, Banner, Plaque };   // Quiet: a sound and a change on a card, no words
// How often an event may be announced.
enum class Once : uint8_t {
    Always,
    Kind,     // the first time ever for this kind (a kind seen for the first time, a kind's first bloom)
    Nuvlet,   // once for this Nuvlet (one of each kind lives here, so: once for the kind until it moves on)
    Number,   // once for this number (a ring)
    Ever      // once
};
enum class Cue : uint8_t { None, Chime, Bloom };

struct Trigger {
    Ev ev;
    const char* name;     // for the log and the save
    Voice voice;
    Once once;
    const char* text;     // text key: {0} who (or the ring's name), {1} the number
    const char* art;      // banner art (a sprite with a "<name>_blank" label patch), or "" for the plain board
    Cue cue;              // played every time, announced or not
    int rank;             // when two wait together, the higher goes first
};
int triggerCount();
const Trigger& triggerAt(int k);
const Trigger& triggerFor(Ev ev);

// The things a plaque can teach. Each is learned once done twice.
enum class HowTo : uint8_t { PickUp, PutDown, Scoop, Bottle, Bucket, Rake, Hoe, Shears, Sack, Pouch, Plant, Offer, PropTake, PropSet, Count };
const char* howToName(HowTo h);

enum class Card : uint8_t { Guide, Journal, Count };

class Director {
public:
    struct Rules {
        float gapLesson = 8;     // seconds between the start of one banner and the next
        float gapFree = 60;      // the same, outside the lesson (at most one a minute)
        float maxWait = 20;      // a banner that has waited this long is dropped
        float bannerLife = 5;    // seconds a banner is up
        int learnAfter = 2;      // a how-to is learned once done this many times
        float noticeFor = 8;     // seconds a plaque raised by an event stays offered
    };
    Rules rules;
    double now = 0;              // seconds it has been running (the time in its log lines)

    // Once a frame, after the frame's reports and offers.
    void update(float dt);

    // ---- events ----
    void report(Ev ev, Species who = kNoSpecies, int number = 0);
    // Sounds the game owes the player for this frame's events (the game adds them to its cues and zeroes them).
    int chimes = 0, bloomSounds = 0;

    // ---- banners ----
    struct Banner {
        std::string text;
        std::string art;         // "" = the plain board
        float t = 0;             // seconds it has been up
        float waited = 0;        // seconds it waited first
        Ev ev = Ev::Count;       // Count: asked for by the lesson (or a test)
        Species who = kNoSpecies;
        int number = 0, rank = 0, serial = 0;
    };
    const Banner* banner() const { return showing_ ? &shown_ : nullptr; }
    int bannersShown = 0, bannersDropped = 0;
    int bannersWaiting() const { return int(queue_.size()); }
    // Tests and stills: put a banner up now, whatever the budget says.
    void showNow(const std::string& text, const char* art = "");

    // ---- plaques ----
    enum class Why : uint8_t { None, New, Stuck, Lesson, Asked, Status };   // rising: the highest offered wins
    // Offer a plaque for this frame. `id` names it in the log. With a how-to it is refused once that is learned.
    void offer(Why why, const char* id, const std::string& text, HowTo h = HowTo::Count);
    bool plaqueOn() const { return plaqueOn_; }
    const std::string& plaque() const { return plaque_; }
    const std::string& plaqueId() const { return plaqueId_; }
    // The player did the thing once.
    void did(HowTo h);
    int done(HowTo h) const { return done_[size_t(h)]; }
    bool learned(HowTo h) const { return done_[size_t(h)] >= rules.learnAfter; }

    // ---- cards ----
    bool cardOpen(Card c) const { return open_[size_t(c)]; }
    bool journalUnlocked() const { return anyBloomed_ || journalForced_; }
    // A Nuvlet that is solid from the start (the Scuttlebug) opens the journal as a bloom does.
    void unlockJournal() { if (!journalUnlocked()) { journalForced_ = true; dirty = true; } }
    // The player pressed GUIDE: both cards open, or both close. (The journal shows its shut cover until unlocked.)
    void pressGuide();
    bool guideFull = false;   // GUIDE steps through closed, the short card, the whole list (2026-11-18)
    void closeCards();
    int cardOpens = 0;           // times a card has opened, and how many of those were the player's press
    int cardOpensByPlayer = 0;

    // ---- what it remembers ----
    bool met(Species s) const { return s < kMaxSpecies && met_[s]; }
    bool hasBloomed(Species s) const { return s < kMaxSpecies && bloomed_[s]; }
    int metCount() const;
    // Someone who is simply here (a saved garden's residents): met, and bloomed if solid, with nothing announced.
    void meet(Species s, bool solid);
    bool placesUnlocked = false; // Ring I has been finished once: the PLACES board opens
    void unlockPlaces();
    bool dirty = false;          // something worth saving changed
    void save(const std::string& file);
    bool load(const std::string& file);
    void reset();                // forget everything (a new garden)

    // ---- the lesson ----
    bool lesson = false;         // silence everything but what the lesson asks for
    // A banner the lesson asks for. It keeps the banner rules (8 s apart, never the same words twice); false if refused.
    bool lessonBanner(const char* textKey, std::initializer_list<std::string> args = {}, const char* art = "");
    void lessonPlaque(const char* id, const std::string& text);   // stays until set again; "" takes it down
    void lessonCard(Card c, bool open);
    void lessonReset() { said_.clear(); }   // the lesson starts again: its banners may be shown again

private:
    bool announced(const Trigger& t, Species who, int number) const;
    void markAnnounced(const Trigger& t, Species who, int number, bool on);
    void queue(Banner b);
    void openCard(Card c, bool open, bool byPlayer);
    std::vector<Banner> queue_;
    Banner shown_;
    bool showing_ = false;
    double lastStart_ = -1e9;
    int serial_ = 0;
    std::vector<std::string> said_;         // lesson banners already put up (never the same words twice)
    // plaques
    struct Offer { Why why = Why::None; std::string id, text; };
    Offer best_;
    std::string plaque_, plaqueId_;
    bool plaqueOn_ = false;
    Why plaqueWhy_ = Why::None;
    std::string notice_, noticeId_;          // a plaque raised by an event (the table is full)
    float noticeT_ = 0;
    std::string lessonPlaque_, lessonPlaqueId_;
    int done_[size_t(HowTo::Count)] = {};
    // cards
    bool open_[size_t(Card::Count)] = {false, false};
    bool journalForced_ = false;
    // memory
    bool met_[kMaxSpecies] = {}, bloomed_[kMaxSpecies] = {};
    bool anyBloomed_ = false;
    std::vector<uint32_t> announced_;       // (event << 16) | who or number
};
