// The game's side of the director (game/director.h): what the game reports to it and what it takes back.
//
//   watchEvents()   what the Nuvlets did this frame, reported by name ("the snail bloomed")
//   watchHowTos()   what the player did with a tool, counted toward a how-to being learned
//   offerPlaques()  what the plaque could say this frame; the director picks one, or none
//   updateDirector() runs the director once a frame and puts its choices where the renderer reads them
//   journalCard()   the journal's words
//
// Nothing here decides whether a message is shown. That is the director's job, and its rules are in one place.
#include <algorithm>
#include "core/log.h"
#include "game/game.h"
#include "game/meshes.h"   // ToolGeo::kScoopCapacity
#include "game/text.h"

void Game::updateDirector(float dt) {
    if (!directorLoaded_) {
        directorLoaded_ = true;
        if (!freshGarden) director.load(directorFile());   // a new garden starts with nothing met and nothing learned
    }
    if (phase == Phase::Playing) {
        watchEvents();
        eventsQuiet_ = std::max(0.f, eventsQuiet_ - dt);
        watchHowTos(dt);
    } else {
        eventsQuiet_ = 3.f;   // a plot being built: whoever is on it when play starts was there already
    }
    director.update(dt);
    sound.chime += director.chimes;
    sound.bloom += director.bloomSounds;
    director.chimes = director.bloomSounds = 0;

    // The plaque. (While the table is being placed the placing code writes its own prompt.)
    if (phase == Phase::Playing) {
        if (director.plaqueOn()) hint = director.plaque();
        // How-to plaques step back while a banner, the level-up card or Kuro's parchment card has the player's attention.
        const bool quiet = director.banner() != nullptr || levelCardShow > 0.05f || kuro.show > 0.05f;
        hintAlpha += ((director.plaqueOn() && !quiet ? 1.f : 0.f) - hintAlpha) * std::min(1.f, dt * 4);
    }
    // The cards fade in and out with the director's say.
    for (int c = 0; c < 2; ++c) {
        const bool open = phase == Phase::Playing && director.cardOpen(Card(c));
        cardShow[c] = open ? std::min(1.f, cardShow[c] + dt * 5.f) : std::max(0.f, cardShow[c] - dt * 6.f);
    }
    directorSaveIn_ -= dt;
    if (director.dirty && directorSaveIn_ <= 0) {
        director.save(directorFile());
        directorSaveIn_ = 5.f;
    }
}

// The visitors keep counters of what happened (and the last kind it happened to). Two things can happen in one
// frame, so who it happened to is read from a head count by kind, this frame against the last.
void Game::watchEvents() {
    uint8_t here[kMaxSpecies] = {}, bloomed[kMaxSpecies] = {}, resident[kMaxSpecies] = {}, friendly[kMaxSpecies] = {};
    int lanterns = 0;
    auto tally = [&](const Visitor& v) {
        if (v.gone || v.sp >= kMaxSpecies) return;
        ++here[v.sp];
        if (v.blooming || v.spirit < 1.f) ++bloomed[v.sp];
        if (v.resident) { ++resident[v.sp]; ++lanterns; }
        if (v.friendly) ++friendly[v.sp];
    };
    for (const Visitor& v : visitors.list) tally(v);
    for (const Visitor& v : visitors.resting) tally(v);   // asleep in the Lantern House: still here, its lantern still lit
    // The Scuttlebugs live by their own rules (creatures.cpp): solid from the start, a burrow for a home.
    const Species crab = speciesByKey("crab");
    int burrows = 0;
    for (const Critter& k : creatures.list) burrows += k.hasHome ? 1 : 0;
    if (crab != kNoSpecies && crab < kMaxSpecies) {
        here[crab] = uint8_t(std::min<size_t>(creatures.list.size(), 255));
        resident[crab] = uint8_t(std::min(burrows, 255));
    }
    lanterns += burrows;

    if (layout == Layout::Garden && lanterns >= 5) director.unlockPlaces();   // Ring I done: the PLACES board opens for good

    const bool news = eventsQuiet_ <= 0;
    const int n = std::min(speciesCount(), kMaxSpecies);
    // One kind of event: everyone whose count went up, or (if the head count missed it) the kind the visitors named.
    auto each = [&](Ev ev, int now, int& seen, const uint8_t* count, const uint8_t* was, int number) {
        const bool up = now > seen;
        seen = now;
        if (!news) return;
        int told = 0;
        for (int s = 0; s < n; ++s) {
            const bool critter = Species(s) == crab;   // no counter of its own: its head count is the news
            if (count[s] > was[s] && (up || critter) && (ev == Ev::Seen || ev == Ev::Settled || !critter)) { director.report(ev, Species(s), number); ++told; }
        }
        if (up && !told) director.report(ev, visitors.lastEventSp, number);
    };
    each(Ev::Seen, visitors.arrivals, seenArrivals_, here, wasHere_, 0);
    each(Ev::Bloomed, visitors.blooms, seenBlooms_, bloomed, wasBloomed_, 0);
    each(Ev::Settled, visitors.settled, seenSettled_, resident, wasResident_, lanterns);
    each(Ev::Friend, visitors.befriended, seenFriends_, friendly, wasFriend_, 0);
    if (crab != kNoSpecies && here[crab] > 0) director.unlockJournal();
    // Whoever is here is met, announced or not (a saved garden's residents were met before the journal kept count).
    for (int s = 0; s < n; ++s)
        if (here[s] && Species(s) != crab) director.meet(Species(s), bloomed[s] > 0);
        else if (here[s]) director.meet(Species(s), false);
    // These happen to one Nuvlet at a time.
    auto one = [&](Ev ev, int now, int& seen) {
        const bool up = now > seen;
        seen = now;
        if (up && news) director.report(ev, visitors.lastEventSp);
    };
    one(Ev::MovedOn, visitors.movedOn, seenMovedOn_);
    one(Ev::Fed, visitors.fedEvents, seenFed_);
    one(Ev::Job, visitors.jobsDone, seenJobs_);
    one(Ev::Petted, visitors.petted, seenPets_);
    one(Ev::Rested, visitors.rested, seenRested_);
    one(Ev::Woken, visitors.woken, seenWoken_);
    // The Hollow itself.
    if (news) {
        for (int r = seenRing_ + 1; r <= visitors.ring; ++r) director.report(Ev::RingOpened, kNoSpecies, r);
        if (visitors.lanterns >= Visitors::kLegendLanterns && !seenLegends_) director.report(Ev::LegendsStir);
        if (visitors.tableFull() && !seenFull_) director.report(Ev::TableFull);
    }
    seenRing_ = visitors.ring;
    seenLegends_ = visitors.lanterns >= Visitors::kLegendLanterns;
    seenFull_ = visitors.tableFull();
    std::copy(here, here + kMaxSpecies, wasHere_);
    std::copy(bloomed, bloomed + kMaxSpecies, wasBloomed_);
    std::copy(resident, resident + kMaxSpecies, wasResident_);
    std::copy(friendly, friendly + kMaxSpecies, wasFriend_);
}

// "Done the thing": read off what each tool is doing, without the tools knowing they are watched.
void Game::watchHowTos(float dt) {
    uint32_t held = 0;
    for (int k = 0; k < kTools; ++k) if (tools[k].heldBy >= 0) held |= 1u << k;
    if (held & ~wasHeld_) director.did(HowTo::PickUp);
    // A stone or a piece of mess lifted is the same grip (2026-11-19 polish): the messy start teaches it, so the
    // "squeeze grip to lift a tool" plaque is not shown again to someone who has cleared stones that way.
    for (int h = 0; h < 2; ++h) {
        if (heldProp[h] >= 0 && !wasHeldProp_[h]) director.did(HowTo::PickUp);
        wasHeldProp_[h] = heldProp[h] >= 0;
    }
    if (wasHeld_ & ~held) director.did(HowTo::PutDown);
    const bool anything = held || heldProp[0] >= 0 || heldProp[1] >= 0;
    heldFor_ = held ? heldFor_ + dt : 0.f;
    emptyFor_ = anything ? 0.f : emptyFor_ + dt;
    wasHeld_ = held;

    // The scoop: filled, then poured out.
    {
        const Tool& t = tools[0];
        if (t.heldBy < 0) scoopPeak_ = 0;
        else {
            scoopPeak_ = std::max(scoopPeak_, t.load);
            if (scoopPeak_ > 0.25f * ToolGeo::kScoopCapacity && t.load < 0.05f * ToolGeo::kScoopCapacity) { director.did(HowTo::Scoop); scoopPeak_ = 0; }
        }
    }
    // The bottle: each squeeze.
    {
        const float trig = tools[1].heldBy >= 0 ? tools[1].trigger : 0.f;
        if (trig > 0.5f && wasTrigger_ <= 0.5f) director.did(HowTo::Bottle);
        wasTrigger_ = trig;
    }
    // The bucket: each tower turned out.
    if (tools[2].stampCool > wasStamp_ + 1e-4f) director.did(HowTo::Bucket);
    wasStamp_ = tools[2].stampCool;
    // The rake and the hoe: two seconds with the head in the ground. The shears: four snips. The sack: two seconds tipped.
    for (int k : {3, 5}) {
        const Tool& t = tools[k];
        if (t.heldBy >= 0 && t.prevValid && sim.inside(t.prevSim.x, t.prevSim.z) && t.prevSim.y < sim.sandAt(t.prevSim.x, t.prevSim.z) + 0.006f) workT_[k] += dt;
    }
    if (tools[6].heldBy >= 0 && tools[6].snipCool > wasSnip_ + 1e-4f) workT_[6] += 0.5f;
    wasSnip_ = tools[6].snipCool;
    if (tools[7].heldBy >= 0 && tools[7].pose.q.rotate({0, 1, 0}).y < 0.3f) workT_[7] += dt;
    // The pouch: a seed pinched from its mouth, or shaken out (grass seed comes in a stream: twenty grains count as one).
    {
        const Tool& pouch = tools[4];
        for (int h = 0; h < 2; ++h) {
            const bool pinching = pinchSeed[h] >= 0;
            if (pinching && !wasPinch_[h] && pouch.heldBy >= 0 && pouch.heldBy != h) workT_[4] += 2.f;
            wasPinch_[h] = pinching;
        }
        if (pouch.heldBy >= 0 && pouch.seedCool > wasSeedCool_ + 1e-4f) workT_[4] += pouch.species == int(SeedKind::Grass) ? 0.1f : 2.f;
        wasSeedCool_ = pouch.seedCool;
    }
    static const HowTo kWork[kTools] = {HowTo::Count, HowTo::Count, HowTo::Count, HowTo::Rake, HowTo::Pouch, HowTo::Hoe, HowTo::Shears, HowTo::Sack};
    for (int k = 0; k < kTools; ++k)
        if (kWork[k] != HowTo::Count && workT_[k] >= 2.f) { workT_[k] -= 2.f; director.did(kWork[k]); }
    // Planting: a seed covered in ground that suits it.
    if (world.planted > wasPlanted_) director.did(HowTo::Plant);
    wasPlanted_ = world.planted;
    // Offering: someone ate from a hand.
    {
        bool eating = false;
        for (const Critter& k : creatures.list) eating |= k.state == Critter::Eating && k.eatFromHand;
        for (const Visitor& v : visitors.list) eating |= v.state == Visitor::Eat && v.hand >= 0;
        if (eating && !wasOffer_) director.did(HowTo::Offer);
        wasOffer_ = eating;
    }
    // Props: one taken from the tray (a new prop, already in the hand), one set down on the plot.
    {
        const int props = int(world.props.size());
        for (int h = 0; h < 2; ++h) {
            const bool has = heldProp[h] >= 0;
            if (has && !wasPropHeld_[h] && props > wasProps_) director.did(HowTo::PropTake);
            if (!has && wasPropHeld_[h] && props >= wasProps_) director.did(HowTo::PropSet);   // (fewer: it was put away off the edge)
            wasPropHeld_[h] = has;
        }
        wasProps_ = props;
    }
}

// What a plaque could say this frame. A how-to is offered when the player is holding something new (Why::New) or
// looks stuck (Why::Stuck), and the director refuses it once that how-to is learned. Called from updatePlaying,
// before this frame's watchHowTos, so wasHeld_ still says what was held last frame.
void Game::offerPlaques(float dt, Haptics& out, bool anyBare) {
    using Why = Director::Why;
    const bool garden = layout == Layout::Garden && !lesson.active();
    // Tide mode's scoreboard is always up.
    if (mode == GameMode::Tide) {
        updateTide(dt, out);
        director.offer(Why::Status, "tide", hint);
    }
    // PLACES was pressed while shut: say when it opens.
    if (lockedNote_ > 0) director.offer(Why::Asked, "places.locked", trf("hint.places.locked", {std::to_string(visitors.lanterns), "5"}));

    // One seed in the fingers: where it will go. Ground that does not suit it, or no hole, is the player stuck.
    if (pinchSeed[0] >= 0 || pinchSeed[1] >= 0) {
        const int ph = pinchSeed[0] >= 0 ? 0 : 1;
        const SeedAim& a = seedAim[ph];
        // (2026-11-22) A seed pinched and held out still beside a Nuvlet does nothing: they eat only from an open hand.
        // Held there a second (and not over a hole, where it is being planted), say how it is done.
        bool offering = false;
        const HandSense& hs = handSense_[ph];
        if (hs.valid && hs.still > 1.f && !(a.valid && a.inHole))
            for (const Visitor& v : visitors.list) {
                const float dx = hs.p.x - v.p.x, dz = hs.p.z - v.p.z;
                offering |= v.spirit < 0.5f && v.state != Visitor::Leaving && dx * dx + dz * dz < 0.10f * 0.10f;
            }
        const char* key = !a.valid ? "hint.seed.carry" : !a.suits ? "hint.seed.unsuited" : garden ? "garden.seed.release" : a.inHole ? "hint.seed.drop" : "hint.seed.nohole";
        const std::string text = std::string(tr(seedInfo(pinchSeed[ph]).name)) + "\n" + tr(key);
        if (offering) director.offer(Why::Stuck, "hint.feed.palm", tr(garden ? "hint.garden.feed" : "hint.feed.palm"));
        else if (a.valid && (!a.suits || !a.inHole)) director.offer(Why::Stuck, key, text);
        else director.offer(Why::New, key, text, HowTo::Plant);
    } else if ((handSeed[0] >= 0 || handSeed[1] >= 0) && !creatures.list.empty()) {
        director.offer(Why::New, "hint.seed.palm", tr("hint.seed.palm"), HowTo::Offer);
    }
    // The seed pouch: what is in it and where that grows, for a few seconds after it is picked up or the seed is
    // changed; how to take a seed, until that has been done twice.
    {
        const Tool& pouch = tools[4];
        if (pouch.heldBy < 0) pouchNew_ = 0;
        else {
            if (!(wasHeld_ & (1u << 4)) || pouchKind_ != pouch.species) pouchNew_ = 8.f;
            pouchKind_ = pouch.species;
            pouchNew_ = std::max(0.f, pouchNew_ - dt);
            const SeedInfo& si = seedInfo(pouch.species);
            if (!director.learned(HowTo::Pouch))
                director.offer(Why::New, "hint.pouch", trf(handBare[pouch.heldBy] ? "hint.pouch.hands" : "hint.pouch.controllers", {tr(si.name), tr(si.needs)}));
            else if (pouchNew_ > 0)
                director.offer(Why::New, "hint.pouch.known", trf("hint.pouch.known", {tr(si.name), tr(si.needs)}));
        }
    }
    const int heldP = heldProp[0] >= 0 ? heldProp[0] : heldProp[1];
    if (heldP >= 0 && heldP < int(world.props.size()) && isMess(world.props[size_t(heldP)].variant)) {
        // (the words stand at the rim itself while it is held: renderer, "mess.drop")
    } else if (heldProp[0] >= 0 || heldProp[1] >= 0) director.offer(Why::New, "hint.prop.held", tr(shopPending[0] || shopPending[1] ? "hint.garden.shop.held" : "hint.prop.held"), HowTo::PropSet);
    else if (propTrayT > 0) director.offer(Why::New, "hint.prop.tray", tr(garden && !trayLimited ? "hint.garden.shop" : "hint.prop.tray"), HowTo::PropTake);
    // The first spirit to move in (2026-11-22; the lesson says it itself): what a lit lantern means, and what to do
    // now. Up until it has been stroked or fed from the hand, or for half a minute.
    {
        int residents = 0;
        for (const Visitor& v : visitors.list) residents += v.resident ? 1 : 0;
        if (residentsSeen_ < 0) residentsSeen_ = residents;   // (a garden opened with residents already knows)
        if (residentsSeen_ == 0 && residents > 0 && !lesson.active()) {
            residentTeachT_ = 30.f;
            residentKindAt_ = visitors.petted + visitors.fedEvents;
            LOGI("Director: the first spirit moved in: what a lantern means, and how to befriend it");
        }
        residentsSeen_ = std::max(residentsSeen_, residents);
        if (residentTeachT_ > 0) {
            residentTeachT_ -= dt;
            if (visitors.petted + visitors.fedEvents > residentKindAt_) residentTeachT_ = 0;
            else director.offer(Why::New, "hint.resident", tr(garden ? "hint.garden.resident" : "hint.resident"));
        }
    }
    // Level 9: until the first pond holds water, how to make one.
    if (levelsOn && overgrown && progress.seed(int(SeedKind::Reed)) && !(progress.beats & 2u) && heldProp[0] < 0 && heldProp[1] < 0)
        director.offer(Why::New, "hint.pond", tr("hint.pond"));
    // The overgrown start (docs/LEVELS.md section 4.2): the glowing stone first, then the rest of the mess, at level 1.
    if (levelsOn && overgrown && progress.level == 1 && heldProp[0] < 0 && heldProp[1] < 0 && playTime_ > 6.f) {
        bool big = false;
        for (const Prop& p : world.props) big |= p.variant == kBigStoneVariant;
        director.offer(Why::New, big ? "hint.mess" : "hint.mess.more", tr(big ? "hint.mess" : "hint.mess.more"));
    }
    // The sack, the same way.
    {
        const Tool& sack = tools[7];
        if (sack.heldBy < 0) sackNew_ = 0;
        else {
            if (!(wasHeld_ & (1u << 7)) || sackKind_ != sack.species) sackNew_ = 8.f;
            sackKind_ = sack.species;
            sackNew_ = std::max(0.f, sackNew_ - dt);
            static const char* kStuff[] = {"stuff.sand", "stuff.snow", "stuff.soil", "stuff.grass", "stuff.tallgrass"};
            const char* stuff = tr(kStuff[sack.species < 0 || sack.species >= int(GroundMaterial::Count) ? 0 : sack.species]);
            if (!director.learned(HowTo::Sack)) director.offer(Why::New, "hint.sack", trf("hint.sack", {stuff}));
            else if (sackNew_ > 0) director.offer(Why::New, "hint.sack.known", trf("hint.sack.known", {stuff}));
        }
    }
    // The tool just picked up: its how-to, for nine seconds.
    if (firstGrab_ && sinceGrab_ < 9.f) {
        struct T { int tool; HowTo h; const char* hands; const char* controllers; };
        static const T ts[] = {{0, HowTo::Scoop, "hint.scoop", "hint.scoop"},
                               {1, HowTo::Bottle, "hint.bottle.hands", "hint.bottle.controllers"},
                               {2, HowTo::Bucket, "hint.bucket.hands", "hint.bucket.controllers"},
                               {3, HowTo::Rake, "hint.rake", "hint.rake"},
                               {5, HowTo::Hoe, "hint.hoe", "hint.hoe"},
                               {6, HowTo::Shears, "hint.shears", "hint.shears"}};
        for (const T& t : ts) {
            if (tools[t.tool].heldBy < 0 || lastGrabbedKind_ != int(tools[t.tool].kind)) continue;
            const char* key = handBare[tools[t.tool].heldBy] ? t.hands : t.controllers;
            director.offer(Why::New, key, tr(garden && t.tool == Tool::Scoop ? "hint.garden.scoop" : key), t.h);
        }
    }
    // Stuck: a tool held a long while by someone who has never put one down; nothing picked up at all.
    if (heldFor_ > 20.f) director.offer(Why::Stuck, "hint.later", tr(anyBare ? "hint.later.hands" : "hint.later.controllers"), HowTo::PutDown);
    // (On the overgrown start's first level the stone's own hint is the one to give.)
    if (emptyFor_ > 10.f && propTrayT <= 0 && !settingsOpen && !placesOpen && !(levelsOn && overgrown && progress.level == 1))
        director.offer(Why::Stuck, "hint.start", tr(anyBare ? "hint.start.hands" : "hint.start.controllers"), HowTo::PickUp);
}

// The journal: shut until the first Nuvlet has bloomed. Then the kinds of the newest ring that is open, those met by
// name (with how they stand with you) and those not yet met as a mark with no name (a line that is just " ?": the
// renderer draws the silhouette), and under them what is in the garden.
std::string Game::journalCard() const {
    std::string s = std::string(tr("journal.title")) + "\n";
    if (!director.journalUnlocked()) return s + tr("journal.locked");
    int kinds = 0;
    for (int k = 0; k < speciesCount(); ++k) kinds += speciesDef(Species(k)).lure != Lure::None ? 1 : 0;
    s += trf("journal.met", {std::to_string(director.metCount()), std::to_string(kinds)}) + "\n\n";
    const int ring = std::max(1, std::min(visitors.ring, 5));
    s += std::string(tr(("ring.name." + std::to_string(ring)).c_str())) + "\n";
    for (int k = 0; k < speciesCount(); ++k) {
        const SpeciesDef& d = speciesDef(Species(k));
        if (d.ring != ring || d.lure == Lure::None) continue;
        if (!director.met(Species(k))) { s += " ?\n"; continue; }
        s += tr(d.text.c_str());
        const Visitor* here = nullptr;
        for (const Visitor& v : visitors.list) if (v.sp == Species(k) && v.state != Visitor::Leaving) here = &v;
        for (const Visitor& v : visitors.resting) if (v.sp == Species(k)) here = &v;
        const char* note = !here ? nullptr
                           : here->friendly ? "guide.friend" : here->resident ? (here->grey > 0.3f ? "guide.grey" : "guide.resident")
                           : here->spirit > 0.5f ? "guide.wisp" : "guide.here";
        if (note) { s += "  "; s += tr(note); }
        s += "\n";
    }
    // The Scuttlebug's own lines, once one has been met.
    const Species crab = speciesByKey("crab");
    if (crab != kNoSpecies && director.met(crab)) s += "\n" + creatures.journal();
    return s + gardenListCache_;
}
