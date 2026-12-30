// sandbox_desktop --script textcheck: does every string fit where it is drawn, in every language?
//
// Each string from assets/text is laid out with the sizes Renderer::buildUi uses (game/ui.h uiText) and measured
// against the room it has: the hint plaque's wrap width and line count, the tagline under the logo, a bench label on
// its button's slate, a banner's words (with every Nuvlet's name in them) inside the painted-out patch of its art or on
// the plain board, the settings panel's and the PLACES board's headings, names and choices, and card lines against the
// widest English card line (cards grow with their text; a translation should
// not make them wider). Templates are filled with their real arguments (every seed, every sack, big tide numbers).
// Missing translations are listed (they fall back to English). English is also laid out by the pre-CJK code, kept
// here, and must match the new layout vertex for vertex.
// Exit code 1 if anything overflows or English differs.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include "core/assets.h"
#include "core/log.h"
#include "game/director.h"
#include "game/text.h"
#include "game/ui.h"
#include "game/world.h"

namespace {

// The text layout as it was before UTF-8 and CJK (2026-11-12), for the English identity check. Quads as x0 y0 x1 y1
// u0 v0 u1 v1 in atlas pixels. (/fp:fast may round the odd sum differently here than in ui.cpp, so positions are
// compared to 0.1 micrometre.)
std::vector<float> legacyText(const UiAtlas& a, const std::string& s, vec2 c, float height, float tracking) {
    std::vector<float> q;
    const float scale = height / a.lineH;
    auto lineWidth = [&](const char* b, const char* e) {
        float w = 0;
        for (const char* p = b; p < e; ++p) {
            const UiAtlas::Glyph* g = a.glyph(uint8_t(*p));
            if (!g) g = a.glyph('?');
            if (g) w += g->adv * scale + tracking;
        }
        return w > 0 ? w - tracking : 0;
    };
    float w = 0;
    int lines = 0;
    const char* end = s.c_str() + s.size();
    for (const char* b = s.c_str(); b <= end;) {
        const char* e = static_cast<const char*>(std::memchr(b, '\n', size_t(end - b)));
        if (!e) e = end;
        w = std::max(w, lineWidth(b, e));
        ++lines;
        b = e + 1;
    }
    vec2 size = {w, lines * height};
    float top = c.y + size.y * 0.5f;
    int line = 0;
    for (const char* b = s.c_str(); b <= end;) {
        const char* e = static_cast<const char*>(std::memchr(b, '\n', size_t(end - b)));
        if (!e) e = end;
        float lw = lineWidth(b, e);
        float x = c.x - lw * 0.5f;
        float yTop = top - line * height;
        for (const char* p = b; p < e; ++p) {
            const UiAtlas::Glyph* g = a.glyph(uint8_t(*p));
            if (!g) g = a.glyph('?');
            if (!g) continue;
            if (*p != ' ') {
                float gx = x + g->xoff * scale, gy = yTop - g->yoff * scale;
                float v[8] = {gx, gy - g->h * scale, gx + g->w * scale, gy, float(g->x), float(g->y), float(g->x + g->w), float(g->y + g->h)};
                q.insert(q.end(), v, v + 8);
            }
            x += g->adv * scale + tracking;
        }
        ++line;
        b = e + 1;
    }
    return q;
}

bool sameAsLegacy(const UiAtlas& a, const std::string& s, float height, float tracking, float maxWidth) {
    UiBatch b;
    b.atlas = &a;
    const vec2 c = {0.013f, -0.021f};
    b.text(Pose{}, s, c, height, {}, 0, 0, tracking, maxWidth);
    std::vector<float> want = legacyText(a, s, c, height, tracking);
    auto near = [](float x, float y) { return std::fabs(x - y) <= 1e-7f; };
    if (b.v.size() != want.size() / 8 * 6) return false;
    for (size_t k = 0; k * 8 < want.size(); ++k) {
        const UiVertex* v = &b.v[k * 6];   // corners 0 1 2 0 2 3: (x0,y0) (x1,y0) (x1,y1) ... (x0,y1)
        const float* w = &want[k * 8];
        if (!near(v[0].x, w[0]) || !near(v[0].y, w[1]) || !near(v[2].x, w[2]) || !near(v[2].y, w[3])) return false;
        const float iw = 1.f / a.W, ih = 1.f / a.H;   // as UiBatch::quad computes them
        if (v[0].u != w[4] * iw || v[2].u != w[6] * iw || v[2].v != w[5] * ih || v[0].v != w[7] * ih) return false;
    }
    return true;
}

std::string fill(const char* tmpl, const std::vector<std::string>& args) {
    std::string out;
    for (const char* p = tmpl; *p; ++p) {
        if (p[0] == '{' && p[1] >= '0' && p[1] <= '9' && p[2] == '}' && size_t(p[1] - '0') < args.size()) { out += args[size_t(p[1] - '0')]; p += 2; }
        else out += *p;
    }
    return out;
}

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

}  // namespace

int runTextCheck() {
    UiAtlas atlas;
    std::vector<uint8_t> bytes;
    if (!loadAsset("ui/atlas.bin", bytes) || !atlas.load(bytes)) { LOGE("textcheck: no UI atlas"); return 1; }
    UiBatch b;
    b.atlas = &atlas;
    const std::vector<std::string>& keys = textKeys();
    int problems = 0, checked = 0;
    auto patch = [&](const char* sprite, vec2& size) {
        const UiAtlas::Sprite* P = atlas.sprite(sprite);
        const UiAtlas::Sprite* Q = atlas.sprite((std::string(sprite) + "_blank").c_str());
        if (!P || !Q) return false;
        float w = std::strncmp(sprite, "btn_", 4) == 0 ? uiText::kButtonW : uiText::kToastW;
        size = {Q->w * w / P->w, Q->h * w / P->w};
        return true;
    };
    auto report = [&](const char* lang, const std::string& key, const std::string& s, const char* what, float got, float room) {
        std::string one = s;
        std::replace(one.begin(), one.end(), '\n', '|');
        LOGW("textcheck %-7s %-26s %s: %.1f mm, room %.1f mm  \"%s\"", lang, key.c_str(), what, got * 1000, room * 1000, one.c_str());
        ++problems;
    };

    // English identity: every English string, laid out at the hint's size and the title's, old code against new.
    int same = 0, total = 0;
    for (const std::string& k : keys) {
        const char* s = trIn("en", k.c_str());
        if (!s) continue;
        ++total;
        bool ok = sameAsLegacy(atlas, s, uiText::kHintLine, uiText::kHintTrack, uiText::kHintMaxW) &&
                  sameAsLegacy(atlas, s, uiText::kTitleLine, uiText::kTitleTrack, 0) && sameAsLegacy(atlas, s, uiText::kGuideLine, uiText::kCardTrack, 0);
        if (ok) ++same;
        else {
            LOGW("textcheck en      %-26s lays out differently from before (hint %d title %d card %d)", k.c_str(),
                 sameAsLegacy(atlas, s, uiText::kHintLine, uiText::kHintTrack, uiText::kHintMaxW), sameAsLegacy(atlas, s, uiText::kTitleLine, uiText::kTitleTrack, 0),
                 sameAsLegacy(atlas, s, uiText::kGuideLine, uiText::kCardTrack, 0));
            ++problems;
        }
    }
    LOGI("textcheck: English laid out exactly as before for %d of %d strings", same, total);

    // The widest English card lines: the room a translation has on the journal and guide cards.
    auto cardLines = [&](const char* lang, bool guide) {
        auto t = [&](const char* k) { const char* s = trIn(lang, k); return std::string(s ? s : trIn("en", k) ? trIn("en", k) : k); };
        std::vector<std::pair<std::string, std::string>> out;   // (key, line as drawn)
        static const char* sp[] = {"cloverbun", "pipmouse", "croakle", "grasswhip", "russet", "pottle"};
        if (guide) {
            out.push_back({"guide.title", t("guide.title")});
            for (const char* s : sp) {
                std::string n = std::string("species.") + s;
                for (const char* note : {"guide.two", "guide.here", "guide.coming"}) out.push_back({note, t(n.c_str()) + "  " + t(note)});
                for (int w = 0; w < 3; ++w) {
                    std::string wk = n + ".want" + char('0' + w);
                    if (trIn("en", wk.c_str())) out.push_back({wk, "   " + t(wk.c_str())});   // the tick's indent: about three spaces
                }
            }
        } else {
            for (const char* k : {"species.scuttlebug", "scuttlebug.coming", "scuttlebug.notyet", "scuttlebug.lives", "scuttlebug.visiting",
                                  "scuttlebug.trusts", "scuttlebug.wary", "scuttlebug.shy", "journal.garden", "journal.title", "journal.locked"})
                out.push_back({k, t(k)});
            for (const char* k : {"scuttlebug.want.sand", "scuttlebug.want.burrow"}) out.push_back({k, "+ " + t(k)});
            // A list entry right after its label (the list wraps itself at 28 columns).
            std::vector<std::string> names = {"species.scuttlebug.many", "journal.seeds.many", "prop.umbrella", "prop.torch"};
            for (int s = 1; s < kSeedKinds; ++s) names.push_back(seedInfo(s).name);
            for (const char* label : {"journal.residents", "journal.plants", "journal.props"})
                for (const std::string& n : names) out.push_back({n, t(label) + fill(t("journal.item").c_str(), {"12", t(n.c_str())})});
        }
        return out;
    };
    float cardRoom[2] = {0, 0};
    for (int c = 0; c < 2; ++c)
        for (auto& l : cardLines("en", c == 1)) cardRoom[c] = std::max(cardRoom[c], b.textSize(l.second, c ? uiText::kGuideLine : uiText::kJournalLine, uiText::kCardTrack).x);

    for (const char* lang : {"en", "zh-Hans"}) {
        const bool en = std::strcmp(lang, "en") == 0;
        int missing = 0;
        for (const std::string& k : keys) if (!trIn(lang, k.c_str())) { LOGW("textcheck %-7s %-26s missing (English is shown)", lang, k.c_str()); ++missing; }
        auto t = [&](const std::string& k) { const char* s = trIn(lang, k.c_str()); return std::string(s ? s : trIn("en", k.c_str()) ? trIn("en", k.c_str()) : k.c_str()); };
        int wrapped = 0;
        for (const std::string& k : keys) {
            std::string s = t(k);
            // Hints and Tide messages: the plaque wraps at kHintMaxW; fill templates with their real arguments.
            if (startsWith(k, "hint.") || startsWith(k, "tide.") || startsWith(k, "lesson.stuck.") || k == "lesson.line.next") {
                std::vector<std::string> variants;
                if (startsWith(k, "hint.pouch"))
                    for (int sd = 0; sd < kSeedKinds; ++sd) variants.push_back(fill(s.c_str(), {t(seedInfo(sd).name), t(seedInfo(sd).needs)}));
                else if (startsWith(k, "hint.sack"))
                    for (const char* st : {"stuff.sand", "stuff.snow", "stuff.soil"}) variants.push_back(fill(s.c_str(), {t(st)}));
                else if (k == "hint.places.locked") variants.push_back(fill(s.c_str(), {"4", "5"}));
                else if (startsWith(k, "hint.seed.") && k != "hint.seed.palm")
                    for (int sd = 0; sd < kSeedKinds; ++sd) variants.push_back(t(seedInfo(sd).name) + "\n" + s);
                else if (startsWith(k, "tide.")) variants.push_back(fill(s.c_str(), {"100", "100", "100"}));
                else if (startsWith(k, "lesson.stuck.")) variants.push_back(fill(s.c_str(), {t("species.pottle")}));
                else if (k == "lesson.line.next") variants.push_back(fill(s.c_str(), {"4", t("ring.name.2")}));
                else variants.push_back(s);
                for (const std::string& v : variants) {
                    int lines = 0, hard = 1 + int(std::count(v.begin(), v.end(), '\n'));
                    vec2 sz = b.textSize(v, uiText::kHintLine, uiText::kHintTrack, uiText::kHintMaxW, &lines);
                    ++checked;
                    if (sz.x > uiText::kHintMaxW + 1e-6f) report(lang, k, v, "wider than the hint plaque", sz.x, uiText::kHintMaxW);
                    if (lines > uiText::kHintMaxLines) report(lang, k, v, "too many lines for the hint plaque", float(lines) * uiText::kHintLine, uiText::kHintMaxLines * uiText::kHintLine);
                    if (lines > hard) {
                        ++wrapped;
                        if (en) report(lang, k, v, "English wraps (it must not: it would look different)", sz.x, uiText::kHintMaxW);
                    }
                }
            } else if (k == "title.tagline") {
                int lines = 0;
                vec2 sz = b.textSize(s, uiText::kTitleLine, uiText::kTitleTrack, uiText::kTitleMaxW, &lines);
                ++checked;
                if (sz.x > uiText::kTitleMaxW || lines > 1) report(lang, k, s, "wider than the logo", sz.x, uiText::kTitleMaxW);
            } else if (startsWith(k, "bench.")) {
                // Drawn in every language on its button's slate, right of the icon; made smaller if it must be.
                const float lh = b.fitLine(s, {uiText::kLabelMaxW, uiText::kLabelLine * 1.2f}, uiText::kLabelLine);
                vec2 sz = b.textSize(s, lh, 0);   // one line, unwrapped
                ++checked;
                if (sz.x > uiText::kLabelMaxW * 1.001f) report(lang, k, s, "wider than its button's label, even at its smallest", sz.x, uiText::kLabelMaxW);
            } else if (k == "places.closed") {
                vec2 sz = b.textSize(s, uiText::kNoteLine, uiText::kNoteTrack);
                ++checked;
                if (sz.x > uiText::kLabelMaxW) report(lang, k, s, "wider than its room under PLACES", sz.x, uiText::kLabelMaxW);
            } else if (startsWith(k, "lesson.intro.")) {
                // The First Lantern's intro card: three pictures' words, and its two buttons (each made smaller if it must be).
                const bool button = k == "lesson.intro.begin" || k == "lesson.intro.skip";
                const float room = button ? (k == "lesson.intro.begin" ? uiText::kIntroBeginW : uiText::kIntroSkipW) - 0.010f : uiText::kIntroWordMaxW;
                const float line = k == "lesson.intro.begin" ? uiText::kIntroButtonLine : k == "lesson.intro.skip" ? uiText::kIntroSkipLine : uiText::kIntroLine;
                const float lh = b.fitLine(s, {room, line * 1.2f}, line, button ? 0.f : uiText::kCardTrack);
                vec2 sz = b.textSize(s, lh, button ? 0.f : uiText::kCardTrack);
                ++checked;
                if (sz.x > room * 1.001f) report(lang, k, s, "wider than its room on the intro card, even at its smallest", sz.x, room);
            } else if (startsWith(k, "banner.") || k == "lesson.banner.noticed") {
                // A banner names who: laid out with every kind's name (or every ring's), as the renderer does it.
                const char* art = "";
                bool ring = false;
                for (int e = 0; e < triggerCount(); ++e) {
                    const Trigger& tg = triggerAt(e);
                    if (k == tg.text || k == std::string(tg.text) + ".one") { art = tg.art; ring = tg.ev == Ev::RingOpened; }
                }
                if (k == "banner.ate") art = "evt_ate";
                if (k == "lesson.banner.noticed") art = "evt_wanders";
                std::vector<std::string> names;
                if (ring) { for (int r = 1; r <= 5; ++r) names.push_back(t("ring.name." + std::to_string(r))); }
                else for (const std::string& sk : keys)
                    if (startsWith(sk, "species.") && sk.find('.', 8) == std::string::npos) names.push_back(t(sk));
                if (s.find("{0}") == std::string::npos) names.assign(1, "");
                vec2 room;
                const bool onArt = art[0] && patch(art, room);
                for (const std::string& name : names) {
                    const std::string v = fill(s.c_str(), {name, "24"});
                    ++checked;
                    if (onArt) {
                        room = {room.x * 1.06f, room.y * 1.25f};   // as the renderer: a little past the painted words' patch
                        float lh = b.fitLine(v, room, uiText::kToastLine);
                        const int written = 1 + int(std::count(v.begin(), v.end(), '\n'));
                        for (int q = 0, lines = 0; q < 10; ++q, lh *= 0.94f) {
                            b.textSize(v, lh, 0, room.x, &lines);
                            if (lines <= written || lh < uiText::kToastLine * 0.55f) break;
                        }
                        vec2 sz = b.textSize(v, lh, 0, room.x);
                        if (sz.x > room.x * 1.001f) report(lang, k, v, "wider than its banner's scroll, even at its smallest", sz.x, room.x);
                        else if (sz.y > room.y * 1.001f) report(lang, k, v, "taller than its banner's scroll, even at its smallest", sz.y, room.y);
                    } else {
                        int lines = 0;
                        vec2 sz = b.textSize(v, uiText::kBoardLine, 0.0005f, uiText::kBoardMaxW, &lines);
                        if (sz.x > uiText::kBoardMaxW * 1.001f) report(lang, k, v, "wider than the banner board", sz.x, uiText::kBoardMaxW);
                        if (lines > 3) report(lang, k, v, "more than three lines on the banner board", sz.y, 3 * uiText::kBoardLine);
                    }
                }
            } else if (k == "settings.title") {
                vec2 sz = b.textSize(s, uiText::kSetHeadLine, 0.0006f);
                ++checked;
                if (sz.x > uiText::kSetHeadMaxW) report(lang, k, s, "wider than the settings panel's heading", sz.x, uiText::kSetHeadMaxW);
            } else if (k == "settings.on" || k == "settings.off" || k == "settings.move.go" || k == "settings.sun.skip" || k == "settings.lesson.play" ||
                       k == "settings.lesson.stop") {
                // A choice on the panel.
                int lines = 0;
                vec2 sz = b.textSize(s, uiText::kSetLine, 0, uiText::kSetChipTextMaxW, &lines);
                ++checked;
                if (sz.x > uiText::kSetChipTextMaxW || lines > 1) report(lang, k, s, "wider than its choice on the settings panel", sz.x, uiText::kSetChipTextMaxW);
            } else if (startsWith(k, "settings.")) {
                // A setting's name: left of its choices, or (the plot size, whose four choices stand under it) on a line of its own.
                const float room = k == "settings.size" ? uiText::kSetTallLabelMaxW : uiText::kSetLabelMaxW;
                vec2 sz = b.textSize(s, uiText::kSetLine, uiText::kCardTrack);
                ++checked;
                if (sz.x > room) report(lang, k, s, "wider than its room on the settings panel", sz.x, room);
            } else if (k == "language.name") {
                // Shown on a choice on the Language row, in its own language.
                int lines = 0;
                vec2 sz = b.textSize(s, uiText::kSetLine, 0, uiText::kSetChipTextMaxW, &lines);
                ++checked;
                if (sz.x > uiText::kSetChipTextMaxW || lines > 1) report(lang, k, s, "wider than its choice on the settings panel", sz.x, uiText::kSetChipTextMaxW);
            } else if (startsWith(k, "plot.") && k != "plot.giant") {
                // One of four choices across the panel, under PLOT SIZE.
                const float chip = std::min(uiText::kSetChipW, (uiText::kSetW - 2 * uiText::kSetMargin - 3 * uiText::kSetChipGap) / 4) - 0.010f;
                int lines = 0;
                vec2 sz = b.textSize(s, uiText::kSetLine, 0, chip, &lines);
                ++checked;
                if (sz.x > chip || lines > 1) report(lang, k, s, "wider than its choice under PLOT SIZE", sz.x, chip);
            } else if (k == "places.title") {
                vec2 sz = b.textSize(s, uiText::kSetHeadLine, 0.0006f);
                ++checked;
                if (sz.x > uiText::kSetHeadMaxW) report(lang, k, s, "wider than the PLACES board's heading", sz.x, uiText::kSetHeadMaxW);
            } else if (k == "places.kept" || startsWith(k, "places.ask")) {
                // A line across the board: the "kept" line, and the question with each place's name in it.
                const float line = k == "places.kept" ? uiText::kPlaceNoteLine : uiText::kSetLine;
                std::vector<std::string> variants;
                if (k == "places.ask") { for (const char* pl : {"place.garden", "place.beach", "place.creek", "place.island", "place.sandbox"}) variants.push_back(fill(s.c_str(), {t(pl)})); }
                else variants.push_back(s);
                for (const std::string& v : variants) {
                    int lines = 0;
                    vec2 sz = b.textSize(v, line, uiText::kCardTrack, uiText::kPlaceLineMaxW, &lines);
                    ++checked;
                    if (sz.x > uiText::kPlaceLineMaxW || lines > 1) report(lang, k, v, "wider than the PLACES board", sz.x, uiText::kPlaceLineMaxW);
                }
            } else if (startsWith(k, "place.") || k == "places.go" || k == "places.stay") {
                // A chip on the board (made smaller if it must be).
                const float lh = b.fitLine(s, {uiText::kPlaceChipTextMaxW, uiText::kSetLine * 1.2f}, uiText::kSetLine);
                vec2 sz = b.textSize(s, lh, 0);
                ++checked;
                if (sz.x > uiText::kPlaceChipTextMaxW * 1.001f) report(lang, k, s, "wider than its chip on the PLACES board, even at its smallest", sz.x, uiText::kPlaceChipTextMaxW);
            }
        }
        for (int c = 0; c < 2; ++c)
            for (auto& l : cardLines(lang, c == 1)) {
                float w = b.textSize(l.second, c ? uiText::kGuideLine : uiText::kJournalLine, uiText::kCardTrack).x;
                ++checked;
                if (w > cardRoom[c] * 1.0001f) report(lang, l.first, l.second, c ? "widens the guide card" : "widens the journal card", w, cardRoom[c]);
            }
        LOGI("textcheck %s: %d missing, %d hint variants wrapped by the plaque", lang, missing, wrapped);
    }
    LOGI("textcheck: %d layouts checked, %d problems", checked, problems);
    return problems ? 1 : 0;
}
