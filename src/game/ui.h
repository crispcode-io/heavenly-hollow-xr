// The branded UI: one atlas of sprites cut from the art sheets plus the brand font (tools/make_ui_atlas.py), and a
// batch of textured quads placed in the world (bench buttons, plaques, cards, the title, toasts). The game decides what
// is shown; Renderer::buildUi lays it out into a UiBatch each frame and draws it in one call.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "core/math.h"

struct UiAtlas {
    struct Sprite { char name[24]; uint16_t x, y, w, h, bl, bt, br, bb; };
    struct Glyph { uint32_t cp; uint16_t x, y, w, h; float xoff, yoff, adv; };
    int W = 0, H = 0;
    float fontPx = 56, ascent = 40, lineH = 60;
    std::vector<Sprite> sprites;
    std::vector<Glyph> glyphs;
    std::vector<uint8_t> rgba;       // W x H, premultiplied, sRGB-encoded, top row first
    int16_t ascii[128];              // glyph index by ASCII code, -1 if missing
    std::vector<std::pair<uint32_t, uint16_t>> wide;   // (codepoint, glyph index) for the rest, sorted
    bool ok() const { return W > 0; }
    bool load(const std::vector<uint8_t>& bytes);
    const Sprite* sprite(const char* name) const;
    const Glyph* glyph(uint32_t cp) const;
};

// The sizes Renderer::buildUi sets text at (metres), shared with the text-fit check (desktop --script textcheck).
namespace uiText {
constexpr float kTitleLine = 0.0135f, kTitleTrack = 0.0016f, kTitleMaxW = 0.30f;   // the tagline, under the 0.30 m logo
constexpr float kHintLine = 0.0168f, kHintTrack = 0.0005f;
constexpr float kHintMaxW = 0.50f;      // the hint plaque wraps longer lines (the widest English line is 0.49 m)
constexpr int kHintMaxLines = 6;
constexpr float kJournalLine = 0.0118f, kGuideLine = 0.0108f, kCardTrack = 0.0003f;
constexpr float kButtonW = 0.0705f;     // a bench button
// A bench label: drawn in every language over the art with its painted word taken out, on the slate right of the
// icon. It is set at kLabelLine and made smaller (to kFitMin of that at most) if it is wider than kLabelMaxW.
constexpr float kLabelLine = 0.0110f, kLabelMaxW = 0.0325f;
constexpr float kFitMin = 0.60f;        // the smallest a label or a banner's words may be shrunk to fit their room
constexpr float kNoteLine = 0.0056f, kNoteTrack = 0.0003f;   // the small word under PLACES while it is shut
constexpr float kMedalW = 0.0215f, kMedalX = -0.0135f;       // a round icon set over a button's own (GUIDE, SETTINGS)
// A banner: its art with the painted words taken out and the banner's words drawn in their place (shrunk to fit, as a
// label is), or, for a banner that has no art yet, a plain wooden board made to the words' size.
constexpr float kToastW = 0.190f, kToastLine = 0.0200f;   // 2026-11-19 polish: the words read from the bench
constexpr float kBoardLine = 0.0150f, kBoardMaxW = 0.200f;
// The First Lantern's intro card (game/tutorial.h): three pictures, each with its words under it, and two buttons.
constexpr float kIntroPicW = 0.070f, kIntroLine = 0.0118f, kIntroWordMaxW = 0.090f;
constexpr float kIntroButtonLine = 0.0140f, kIntroSkipLine = 0.0100f;
constexpr float kIntroBeginW = 0.104f, kIntroSkipW = 0.092f;   // the buttons' widths (the words are fitted inside, less 10 mm)
// The settings panel (Game::settingsLayout places things, Renderer::buildUi draws them).
constexpr float kSetW = 0.280f, kSetMargin = 0.016f;          // the panel's width, and its margin
constexpr float kSetHeadLine = 0.0150f, kSetHeadH = 0.034f;   // the heading, and its band (the rule under it included)
constexpr float kSetRowH = 0.036f, kSetLine = 0.0118f;        // one setting's row, and the size of its words
constexpr float kSetTallH = 0.062f;                           // a row whose choices stand on a second line under its name
constexpr float kSetChipW = 0.060f, kSetChipH = 0.025f, kSetChipGap = 0.006f;   // a choice
constexpr float kSetCloseW = 0.024f;                          // the close button (round)
constexpr float kSetHeadMaxW = kSetW - 2 * kSetMargin - kSetCloseW - 0.008f;    // room for the heading
constexpr float kSetLabelMaxW = kSetW - 2 * kSetMargin - 2 * kSetChipW - kSetChipGap - 0.008f;   // a setting's name, beside two choices
constexpr float kSetChipTextMaxW = kSetChipW - 0.010f;        // a choice's words
constexpr float kSetTallLabelMaxW = kSetW - 2 * kSetMargin;   // a tall row's name has the whole line
// The PLACES board (Game::buildPlaces places things, Renderer::buildUi draws them): the settings panel's frame, a
// line that says the garden is kept, two rows of three places, the question, and GO / STAY.
constexpr float kPlaceChipW = 0.076f, kPlaceChipH = 0.027f, kPlaceGap = 0.008f;
constexpr float kPlaceNoteH = 0.026f, kPlaceNoteLine = 0.0100f;   // the "kept" line's band and its words
constexpr float kPlaceAskH = 0.034f;                              // the question's band (set at kSetLine)
constexpr float kPlaceChipTextMaxW = kPlaceChipW - 0.010f, kPlaceLineMaxW = kSetW - 2 * kSetMargin;
}  // namespace uiText

struct UiVertex {
    float x, y, z, u, v;
    uint8_t r, g, b, a;
    uint8_t sel, glow, pad0, pad1;   // sel: slate turns teal (the chosen button); glow: warm lantern light (hover)
};

struct UiStyle {
    vec4 colour{1, 1, 1, 1};         // rgb tint and alpha
    float sel = 0, glow = 0;
};

class UiBatch {
public:
    const UiAtlas* atlas = nullptr;
    std::vector<UiVertex> v;
    void clear() { v.clear(); }
    // Everything is laid out on the XY plane of `frame` (world pose): +X right, +Y up, +Z toward the viewer.
    // A sprite `width` metres wide (height from its aspect), centred at c, z metres in front of the plane.
    void sprite(const Pose& frame, const char* name, vec2 c, float width, const UiStyle& st = {}, float z = 0);
    // A nine-slice panel of the given size; mPerPx sets how big the corners are drawn.
    void panel(const Pose& frame, const char* name, vec2 c, vec2 size, float mPerPx, const UiStyle& st = {}, float z = 0);
    // A solid rectangle (the atlas's white texel).
    void rect(const Pose& frame, vec2 c, vec2 size, const UiStyle& st, float z = 0);
    // A part of a sprite drawn over it: `part` was cut from `parent` (its borderL/T hold where it sits inside the
    // parent, in the parent's pixels) and is placed where it sits on `parent` drawn at (c, width). Gives its centre and
    // size in metres through pc/ps. Used for the bench and banner labels: the art with its English words painted out.
    bool spritePart(const Pose& frame, const char* parent, const char* part, vec2 c, float width, const UiStyle& st = {}, float z = 0,
                    vec2* pc = nullptr, vec2* ps = nullptr);
    // Text (UTF-8): `height` is the line height in metres; align -1 left (c is the left end), 0 centred, +1 right.
    // Lines are split at '\n' and centred vertically on c. `tracking` is extra space between letters (none next to a
    // CJK character). With maxWidth > 0 a longer line wraps: after a space, or between two characters where one is CJK
    // (never before closing CJK punctuation or after opening). Returns the size it took; `lines` gets the line count.
    vec2 text(const Pose& frame, const std::string& s, vec2 c, float height, const UiStyle& st = {}, int align = 0, float z = 0, float tracking = 0,
              float maxWidth = 0);
    vec2 textSize(const std::string& s, float height, float tracking = 0, float maxWidth = 0, int* lines = nullptr) const;
    // The line height to set `s` at so that it fits `room` (wrapping at its width): `height` if it fits, otherwise
    // smaller, down to uiText::kFitMin of it. For labels and banners, whose words are of any length (a Nuvlet's name).
    float fitLine(const std::string& s, vec2 room, float height, float tracking = 0) const;

private:
    struct Line { const char* b; const char* e; float w; };
    void quad(const Pose& f, float x0, float y0, float x1, float y1, float z, float u0, float v0, float u1, float v1, const UiStyle& st);
    float lineWidth(const char* b, const char* e, float scale, float tracking) const;
    void layout(const std::string& s, float scale, float tracking, float maxWidth, std::vector<Line>& out) const;
    mutable std::vector<Line> lines_;
};
