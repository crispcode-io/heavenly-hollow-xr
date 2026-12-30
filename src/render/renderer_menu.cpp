// The main menu, drawn: the garden journal (game/main_menu.h; docs/ux/2026-11-22_main_menu). The open book is two
// halves of art leaning in about the spine, the words and stamps are laid on its pages, a turning page is a leaf that
// swings about the spine carrying one page away on its face and bringing the next on its back, and Kuro lies on top.
// Everything goes through the UI batch, in the order it overlaps: halves, pages, the leaf, the leaf's page.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include "render/renderer.h"
#include "game/text.h"
#include "core/log.h"

namespace {
UiStyle tint(vec4 c, float a) { UiStyle s; s.colour = {c.x, c.y, c.z, c.w * a}; return s; }
// The journal's inks (sRGB): warm brown-black for words, a softer brown for small print, sea-green for who is waiting,
// a faint rule round each line, the brass edge of the one bright card, the paper of a chosen setting's words.
const vec4 kInk(0.22f, 0.15f, 0.10f, 1), kInkSoft(0.36f, 0.27f, 0.19f, 1), kTeal(0.13f, 0.39f, 0.35f, 1);
const vec4 kRule(0.40f, 0.29f, 0.19f, 0.45f), kBrassInk(0.68f, 0.48f, 0.17f, 1), kPaper(0.97f, 0.93f, 0.84f, 1), kWhite(1, 1, 1, 1);
constexpr float kLeafW = MainMenu::kHalfW * 0.955f;   // jr_leaf: the right page's parchment alone (696 of the half's 728 px)
constexpr float kSmall = 0.0060f;                     // small print's line height

std::string sep() { return " \xC2\xB7 "; }   // " - " with a middle dot (U+00B7), the same in every language; the old text layout has no rule for it
std::string playedWords(int64_t played) {
    if (played <= 0) return {};
    const std::time_t now = std::time(nullptr), then = std::time_t(played);
    auto midnight = [](std::time_t t) { std::tm m = *std::localtime(&t); m.tm_hour = m.tm_min = m.tm_sec = 0; return std::mktime(&m); };
    const long days = long(std::difftime(midnight(now), midnight(then)) / 86400.0 + 0.5);
    if (days <= 0) return tr("jr.played.today");
    if (days == 1) return tr("jr.played.yesterday");
    return trf("jr.played.days", {std::to_string(days)});
}
std::string gardenWords(int k, const SlotInfo& s) {
    std::string t = trf("jr.garden", {std::to_string(k)});
    if (s.used && s.level > 0) t += sep() + trf("jr.level", {std::to_string(s.level)});
    if (!s.used) t += sep() + tr("jr.empty");
    return t;
}
std::string countWords(const SlotInfo& s) {
    const std::string n = trf(s.nuvlets == 1 ? "jr.nuvlet.one" : "jr.nuvlet.many", {std::to_string(s.nuvlets)});
    const std::string l = trf(s.lanterns == 1 ? "jr.lantern.one" : "jr.lantern.many", {std::to_string(s.lanterns)});
    return n + sep() + l;
}
std::string waitingWords(const SlotInfo& s) {
    if (!s.used) return tr("jr.fresh");
    const Species sp = s.waiting.empty() ? kNoSpecies : speciesByKey(s.waiting.c_str());
    if (sp == kNoSpecies) return tr("jr.resting");
    return trf("jr.waiting", {tr(speciesDef(sp).text.c_str())});
}
bool choiceOn(const Game& g, int row, int i) {
    switch (JSet(row)) {
        case JSet::Language: return language() == (i == 0 ? "en" : "zh-Hans");
        case JSet::Music: return g.musicLevel == i;
        case JSet::Sounds: return g.soundLevel == i;
        case JSet::Hands: return g.handsDig == (i == 1);
        case JSet::Basket: return g.basketLeft == (i == 0);
        case JSet::Room: return g.roomOn == (i == 1);
        case JSet::Narration: return g.narrationOn == (i == 1);
        default: return false;
    }
}
std::string choiceWords(int row, int i) {
    static const char* const kLevels[3] = {"jr.set.off", "jr.set.soft", "jr.set.full"};
    switch (JSet(row)) {
        case JSet::Language: {
            const char* w = trIn(i == 0 ? "en" : "zh-Hans", "language.name");
            std::string t = w ? w : (i == 0 ? "ENGLISH" : "ZH");
            for (char& c : t) if (c >= 'a' && c <= 'z') c = char(c - 32);   // capitals, like every other word in the journal
            return t;
        }
        case JSet::Music: case JSet::Sounds: return tr(kLevels[std::max(0, std::min(2, i))]);
        case JSet::Hands: return tr(i == 0 ? "jr.set.gentle" : "jr.set.dig");
        case JSet::Basket: return tr(i == 0 ? "settings.left" : "settings.right");
        case JSet::Room: return tr(i == 0 ? "jr.set.yours" : "jr.set.lantern");
        case JSet::Narration: return tr(i == 0 ? "jr.set.off" : "jr.set.on");
        default: return {};
    }
}
}  // namespace

void Renderer::journalPage(const Game& g, JPage page, int side, const Pose& f, float a, const std::vector<JLine>* live) {
    using namespace uiText;
    UiBatch& b = uiBatch_;
    const MainMenu& m = g.mainMenu;
    std::vector<JLine> tmp;
    const std::vector<JLine>* lines = live;
    if (!lines) { MainMenu::layout(page, m.slots, m.anySaved(), tmp); lines = &tmp; }
    const float W = MainMenu::kPageW, top = MainMenu::kPageH * 0.5f;
    auto stamp = [&](const char* name, vec2 c, float w, float al, float z = 0.0004f) {
        if (uiSrc_->sprite(name)) b.sprite(f, name, c, w, tint(kWhite, al), z);
    };
    auto box = [&](vec2 c, vec2 h, vec4 col, float t, float al, float z) {
        b.rect(f, {c.x, c.y + h.y}, {2 * h.x, t}, tint(col, al), z);
        b.rect(f, {c.x, c.y - h.y}, {2 * h.x, t}, tint(col, al), z);
        b.rect(f, {c.x - h.x, c.y}, {t, 2 * h.y}, tint(col, al), z);
        b.rect(f, {c.x + h.x, c.y}, {t, 2 * h.y}, tint(col, al), z);
    };
    auto heading = [&](const std::string& s) {
        const float lh = b.fitLine(s, {W - 0.006f, 0.0104f * 2.6f}, 0.0104f);
        b.text(f, s, {0.f, top - 0.020f}, lh, tint(kInk, a), 0, 0.0006f, kNoteTrack, W - 0.006f);
    };
    auto note = [&](const std::string& s, float y) { b.text(f, s, {0.f, y}, kSmall * 1.08f, tint(kInkSoft, a), 0, 0.0006f, kNoteTrack, W - 0.008f); };
    // A line of small print in a given width, shrunk to fit on one line.
    auto print = [&](const std::string& s, vec2 at, float w, vec4 col, float al, float z, float lh0 = kSmall) {
        if (s.empty()) return;
        const float lh = b.fitLine(s, {w, lh0 * 1.3f}, lh0);
        b.text(f, s, at, lh, tint(col, al), -1, z, kNoteTrack, w);
    };

    // What is on the page besides its lines.
    if (side == 0) {
        switch (page) {
            case JPage::Main:
                // The logo with a soft ink shadow (cream letters on cream paper), the tagline, a pressed lily and a lantern.
                b.sprite(f, "jr_logo", {0.0011f, 0.019f - 0.0011f}, 0.104f, tint({0, 0, 0, 0.26f}, a), 0.0003f);
                b.sprite(f, "jr_logo", {0.f, 0.019f}, 0.104f, tint(kWhite, a), 0.0005f);
                b.text(f, tr("title.tagline"), {0.f, -0.050f}, 0.0060f, tint(kTeal, a), 0, 0.0006f, kNoteTrack * 1.2f, W);
                stamp("jr_ic_lily", {-0.045f, -0.075f}, 0.026f, a * 0.92f);
                stamp("jr_ic_lantern", {0.046f, -0.073f}, 0.019f, a * 0.92f);
                break;
            case JPage::Load:
                heading(tr("jr.gardens"));
                note(tr("jr.loadhint"), top - 0.040f);
                stamp("jr_ic_load", {0.f, -0.012f}, 0.078f, a);
                break;
            case JPage::NewPick:
                heading(tr("jr.fullhead"));
                note(tr("jr.fullhint"), top - 0.042f);
                stamp("jr_ic_empty", {0.f, -0.014f}, 0.062f, a);
                break;
            case JPage::Replace: {
                heading(trf("jr.replacehead", {std::to_string(m.replaceSlot)}));
                note(tr("jr.replacehint"), top - 0.044f);
                stamp("jr_vig_garden", {0.f, -0.016f}, 0.070f, a);
                break;
            }
            case JPage::Settings:
                heading(tr("jr.settings"));
                stamp("jr_ic_settings", {0.f, 0.006f}, 0.072f, a);
                stamp("jr_ic_music", {-0.030f, -0.040f}, 0.026f, a * 0.85f);
                stamp("jr_ic_hand", {0.028f, -0.040f}, 0.030f, a * 0.85f);
                break;
        }
    } else if (page == JPage::Settings) {
        static const char* const kNames[int(JSet::Count)] = {"jr.set.language", "jr.set.music", "jr.set.sounds", "jr.set.narration",
                                                             "jr.set.hands", "jr.set.basket", "jr.set.room"};
        for (int r = 0; r < int(JSet::Count); ++r)
            b.text(f, tr(kNames[r]), {-W * 0.5f, MainMenu::kSetTop - float(r) * MainMenu::kSetStep + 0.0040f}, 0.0070f, tint(kInk, a), -1, 0.0006f,
                   kNoteTrack);
    }

    // The lines.
    for (const JLine& l : *lines) {
        if (l.side != side) continue;
        const float press = std::max(l.press.sink, 0.003f * l.flash);
        const float al = a * (l.on ? 1.f : 0.38f);
        const float z = 0.0008f - press;
        if (l.on && (l.hover > 0.01f || l.flash > 0.01f))
            b.sprite(f, "glow", l.c, std::max(l.half.x, l.half.y) * 3.0f, tint({1.0f, 0.80f, 0.48f, 0.38f * l.hover + 0.35f * l.flash}, a), 0.0002f);
        switch (l.act) {
            case JLine::Continue: {
                // The one bright thing: a paler card with a brass edge and a slow warm glow, the garden's view, and its words.
                const int k = m.lastSlot;
                const SlotInfo& s = m.slots[k];
                const float pulse = 0.72f + 0.28f * std::sin(g.time * 2.0f);
                b.sprite(f, "glow", l.c, 0.19f, tint({1.0f, 0.76f, 0.40f, 0.26f * pulse}, a), 0.0001f);
                b.rect(f, l.c, {2 * l.half.x, 2 * l.half.y}, tint({1.0f, 0.95f, 0.84f, 0.50f}, al), 0.0003f - press);
                box(l.c, l.half, kBrassInk, 0.0012f, al, 0.0005f - press);
                const vec2 vc{l.c.x - l.half.x + 0.0040f + 0.020f, l.c.y + 0.004f};
                stamp(s.used ? "jr_vig_garden" : "jr_vig_empty", vc, 0.040f, al, z);
                const float tx = vc.x + 0.020f + 0.005f, tw = l.c.x + l.half.x - 0.004f - tx;
                // Its title (two lines if it needs them: BEGIN YOUR / GARDEN), then the garden's words under it.
                const std::string title = tr(s.used ? "jr.continue" : "jr.begin");
                int tl = 1;
                b.textSize(title, 0.0118f, kNoteTrack, tw, &tl);
                const float th = tl > 1 ? 0.0100f : b.fitLine(title, {tw, 0.0118f * 1.3f}, 0.0118f);
                b.text(f, title, {tx, l.c.y + (tl > 1 ? 0.017f : 0.020f)}, th, tint(kInk, al), -1, z, kNoteTrack, tw);
                const float y0 = l.c.y + (tl > 1 ? 0.0010f : 0.0055f);
                print(gardenWords(k, s), {tx, y0}, tw, kInkSoft, al, z);
                if (s.used) {
                    print(countWords(s), {tx, y0 - 0.0100f}, tw, kInkSoft, al, z);
                    print(playedWords(s.played), {tx, y0 - 0.0200f}, tw, kInkSoft, al, z);
                }
                print(waitingWords(s), {tx, s.used ? y0 - 0.0305f : y0 - 0.0115f}, tw, kTeal, al, z, kSmall * 1.05f);
                break;
            }
            case JLine::New:
            case JLine::Load:
            case JLine::Settings: {
                box(l.c, l.half, kRule, 0.0007f, al, z);
                const char* ic = l.act == JLine::New ? "jr_ic_new" : l.act == JLine::Load ? "jr_ic_load" : "jr_ic_settings";
                stamp(ic, {l.c.x - l.half.x + 0.017f, l.c.y}, l.act == JLine::Load ? 0.031f : 0.025f, al, z);
                const std::string w = tr(l.act == JLine::New ? "jr.new" : l.act == JLine::Load ? "jr.load" : "jr.settings");
                b.text(f, w, {l.c.x - l.half.x + 0.037f, l.c.y}, 0.0090f, tint(kInk, al), -1, z, kNoteTrack);
                break;
            }
            case JLine::Back:
                stamp("jr_ic_back", {l.c.x - 0.011f, l.c.y}, 0.027f, al, z);
                b.text(f, tr("jr.back"), {l.c.x + 0.005f, l.c.y}, 0.0076f, tint(kInk, al), -1, z, kNoteTrack);
                break;
            case JLine::Slot: {
                const SlotInfo& s = m.slots[l.arg];
                box(l.c, l.half, l.arg == m.lastSlot && s.used ? kBrassInk : kRule, 0.0008f, al, z);
                stamp(s.used ? "jr_vig_garden" : "jr_vig_empty", {l.c.x - l.half.x + 0.0035f + 0.020f, l.c.y}, 0.040f, al, z);
                const float tx = l.c.x - l.half.x + 0.048f, tw = l.c.x + l.half.x - 0.004f - tx;
                print(gardenWords(l.arg, s), {tx, l.c.y + 0.011f}, tw, kInk, al, z, 0.0080f);
                if (s.used) {
                    print(countWords(s), {tx, l.c.y + 0.0005f}, tw, kInkSoft, al, z);
                    print(playedWords(s.played), {tx, l.c.y - 0.0095f}, tw, kInkSoft, al, z);
                } else {
                    print(tr("jr.emptyhint"), {tx, l.c.y - 0.004f}, tw, kInkSoft, al, z);
                }
                if (l.arg == m.lastSlot && s.used) stamp("jr_ic_lantern", {l.c.x + l.half.x - 0.008f, l.c.y + l.half.y - 0.009f}, 0.012f, al, z);
                break;
            }
            case JLine::Replace:
            case JLine::Keep: {
                box(l.c, l.half, l.act == JLine::Replace ? kBrassInk : kRule, l.act == JLine::Replace ? 0.0011f : 0.0007f, al, z);
                stamp(l.act == JLine::Replace ? "jr_ic_new" : "jr_ic_back", {l.c.x - l.half.x + 0.019f, l.c.y}, 0.028f, al, z);
                b.text(f, tr(l.act == JLine::Replace ? "jr.replace" : "jr.keep"), {l.c.x - l.half.x + 0.040f, l.c.y}, 0.0094f, tint(kInk, al), -1, z,
                       kNoteTrack);
                break;
            }
            case JLine::Choice: {
                const int row = l.arg / 8, i = l.arg % 8;
                const bool on = choiceOn(g, row, i);
                const std::string w = choiceWords(row, i);
                if (on) b.rect(f, l.c, {2 * l.half.x, 2 * l.half.y}, tint(kInk, al * 0.86f), z);
                else box(l.c, l.half, kRule, 0.0006f, al, z);
                const float lh = b.fitLine(w, {2 * l.half.x - 0.004f, 0.0062f * 1.3f}, 0.0062f);
                b.text(f, w, l.c, lh, tint(on ? kPaper : kInk, al), 0, z + 0.0002f, kNoteTrack);
                break;
            }
        }
    }
}

void Renderer::buildMenuUi(const Game& g) {
    UiBatch& b = uiBatch_;
    const MainMenu& m = g.mainMenu;
    if (!m.placed) return;
    const float a = smoothstep(0.f, 1.f, m.appear) * (1.f - smoothstep(0.58f, 1.f, m.close));
    if (a <= 0.002f) return;
    const bool closing = m.close > 0;
    // A soft shadow behind the book, so it stands off the room.
    b.sprite(m.book, "glow", {0.f, -0.010f}, 0.50f, tint({0, 0, 0, 0.40f}, a), -0.020f);
    // The halves (while the book closes, the left half is the leaf that swings shut).
    if (!closing) b.sprite(m.half(0), "jr_book_l", {0, 0}, MainMenu::kHalfW, tint(kWhite, a), 0);
    b.sprite(m.half(1), "jr_book_r", {0, 0}, MainMenu::kHalfW, tint(kWhite, a), 0);
    // The pages that stay put while a leaf turns over them.
    JPage leftPage = m.page, rightPage = m.page;
    if (m.turning()) {
        leftPage = m.turnBack ? m.page : m.from;
        rightPage = m.turnBack ? m.from : m.page;
    }
    const bool still = !m.turning();
    if (!closing) journalPage(g, leftPage, 0, m.half(0), a, still ? &m.lines : nullptr);
    journalPage(g, rightPage, 1, m.half(1), a, still && !closing ? &m.lines : nullptr);
    // The turning leaf: on its face the page it carries away, on its back the page it brings.
    if (m.turning()) {
        const float ang = m.leafAngle();
        const Pose L = m.leaf(ang);
        const bool faceShows = dot(L.q.rotate({0, 0, 1}), uiEye_ - L.p) > 0;
        const float shade = 0.78f + 0.22f * std::fabs(std::cos(ang));
        b.sprite(L, "jr_leaf", {0.002f, 0.f}, kLeafW, tint({shade, shade, shade * 0.97f, 1}, a), 0);
        if (faceShows) journalPage(g, m.turnBack ? m.page : m.from, 1, L, a, nullptr);
        else journalPage(g, m.turnBack ? m.from : m.page, 0, L * Pose{vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, kPi)}, a, nullptr);
    }
    // Closing on a choice: the left half swings over onto the right, its page showing until it turns away, then its
    // leather back; the book fades as it shuts.
    if (closing) {
        const Pose face = m.leaf(m.closeAngle()) * Pose{vec3(0, 0, 0.001f), quat::axisAngle({0, 1, 0}, kPi)};
        const bool pageShows = dot(face.q.rotate({0, 0, 1}), uiEye_ - face.p) > 0;
        if (pageShows) {
            b.sprite(face, "jr_book_l", {0, 0}, MainMenu::kHalfW, tint(kWhite, a), 0);
            journalPage(g, m.page, 0, face, a, nullptr);
        } else {
            b.sprite(face, "jr_book_l", {0, 0}, MainMenu::kHalfW, tint({0.36f, 0.23f, 0.15f, 1}, a), 0);
        }
    }
    // Kuro, lying along the top of the spine, upright in the room and turned to the reader, breathing slowly.
    const vec3 top = m.book.transform({0.f, MainMenu::kHalfH * 0.5f - 0.006f, 0.010f});
    vec3 d = uiEye_ - top;
    d.y = 0;
    const Pose kp{top, quat::axisAngle({0, 1, 0}, std::atan2(d.x, d.z))};
    const float kw = 0.088f, kh = kw * 436.f / 686.f, breathe = 1.f + 0.010f * std::sin(g.time * 1.7f);
    b.sprite(kp, "jr_kuro_lie", {0.f, kh * 0.5f * breathe}, kw * (2.f - breathe), tint(kWhite, a), 0);
}

void Renderer::drawMenuScene(const Game& g, const mat4& tableM) {
    const vec4 noTint(0, 0, 0, 0);
    use(mesh_);
    if (!opt_.passthrough) {
        // The desktop's stand-in for the room.
        drawMesh(floor_, tableM, 0, noTint, {1, 1, 0, 0});
        drawMesh(table_, tableM, 1, noTint, {1, 1, 0, 0.0f});
    }
    // A controller's tip, as a small cursor (a bare hand needs none).
    for (int h = 0; h < 2; ++h)
        if (!opt_.desktopPointer && g.handValid[h] && !g.handBare[h])
            drawMesh(sphere_, mat4::translation(g.handTip[h]) * mat4::scaling({0.7f, 0.7f, 0.7f}), 0, {1.f, 0.55f, 0.15f, 0.8f}, {1, 1, 0, 0});
    if (!(opt_.passthrough && opt_.handCutout))
        for (int h = 0; h < 2; ++h)
            if (handMesh_[h].count) drawMesh(handMesh_[h], mat4::identity(), 5, noTint, {1, 1, 0, 0});
    drawUi();
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    if (opt_.passthrough && opt_.handCutout && (handMesh_[0].count || handMesh_[1].count)) {
        use(mesh_);
        for (int h = 0; h < 2; ++h)
            if (handMesh_[h].count) drawMesh(handMesh_[h], mat4::identity(), 6, noTint, {1, 1, 0, 0});
    }
    glBindVertexArray(0);
}
