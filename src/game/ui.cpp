#include "game/ui.h"
#include <algorithm>
#include <cstring>
#include "core/log.h"
#include "game/text.h"

bool UiAtlas::load(const std::vector<uint8_t>& b) {
    if (b.size() < 32 || std::memcmp(b.data(), "UIA1", 4) != 0) { LOGE("UI: not a UIA1 atlas"); return false; }
    size_t o = 4;
    auto rd = [&](void* dst, size_t n) { if (o + n <= b.size()) std::memcpy(dst, b.data() + o, n); o += n; };
    uint32_t hdr[4];
    rd(hdr, 16);
    float f[3];
    rd(f, 12);
    fontPx = f[0]; ascent = f[1]; lineH = f[2];
    sprites.resize(hdr[2]);
    for (Sprite& s : sprites) { rd(s.name, 24); rd(&s.x, 16); s.name[23] = 0; }
    glyphs.resize(hdr[3]);
    for (Glyph& g : glyphs) { rd(&g.cp, 4); rd(&g.x, 8); rd(&g.xoff, 12); }
    size_t px = size_t(hdr[0]) * hdr[1] * 4;
    if (o + px != b.size()) { LOGE("UI: atlas size mismatch (%zu + %zu != %zu)", o, px, b.size()); sprites.clear(); glyphs.clear(); return false; }
    rgba.assign(b.begin() + o, b.end());
    for (int16_t& a : ascii) a = -1;
    wide.clear();
    for (size_t k = 0; k < glyphs.size(); ++k) {
        if (glyphs[k].cp < 128) ascii[glyphs[k].cp] = int16_t(k);
        else wide.push_back({glyphs[k].cp, uint16_t(k)});
    }
    std::sort(wide.begin(), wide.end());
    W = int(hdr[0]); H = int(hdr[1]);
    LOGI("UI: atlas %dx%d, %zu sprites, %zu glyphs", W, H, sprites.size(), glyphs.size());
    return true;
}

const UiAtlas::Sprite* UiAtlas::sprite(const char* name) const {
    for (const Sprite& s : sprites)
        if (std::strcmp(s.name, name) == 0) return &s;
    return nullptr;
}

const UiAtlas::Glyph* UiAtlas::glyph(uint32_t cp) const {
    if (cp < 128) return ascii[cp] >= 0 ? &glyphs[size_t(ascii[cp])] : nullptr;
    auto it = std::lower_bound(wide.begin(), wide.end(), std::make_pair(cp, uint16_t(0)));
    return it != wide.end() && it->first == cp ? &glyphs[it->second] : nullptr;
}

void UiBatch::quad(const Pose& f, float x0, float y0, float x1, float y1, float z, float u0, float v0, float u1, float v1, const UiStyle& st) {
    auto col = [](float c) { return uint8_t(clampf(c, 0.f, 1.f) * 255.f + 0.5f); };
    UiVertex base{};
    base.r = col(st.colour.x); base.g = col(st.colour.y); base.b = col(st.colour.z); base.a = col(st.colour.w);
    base.sel = col(st.sel); base.glow = col(st.glow);
    const float iw = 1.f / atlas->W, ih = 1.f / atlas->H;
    const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
    const float us[4] = {u0, u1, u1, u0}, vs[4] = {v1, v1, v0, v0};   // v0 is the top row of the sprite, y1 the top edge
    UiVertex q[4];
    for (int k = 0; k < 4; ++k) {
        vec3 w = f.transform({xs[k], ys[k], z});
        q[k] = base;
        q[k].x = w.x; q[k].y = w.y; q[k].z = w.z;
        q[k].u = us[k] * iw; q[k].v = vs[k] * ih;
    }
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int k : order) v.push_back(q[k]);
}

void UiBatch::sprite(const Pose& f, const char* name, vec2 c, float width, const UiStyle& st, float z) {
    const UiAtlas::Sprite* s = atlas ? atlas->sprite(name) : nullptr;
    if (!s) return;
    float hw = width * 0.5f, hh = hw * float(s->h) / float(s->w);
    quad(f, c.x - hw, c.y - hh, c.x + hw, c.y + hh, z, float(s->x), float(s->y), float(s->x + s->w), float(s->y + s->h), st);
}

void UiBatch::rect(const Pose& f, vec2 c, vec2 size, const UiStyle& st, float z) {
    const UiAtlas::Sprite* s = atlas ? atlas->sprite("white") : nullptr;
    if (!s) return;
    quad(f, c.x - size.x * 0.5f, c.y - size.y * 0.5f, c.x + size.x * 0.5f, c.y + size.y * 0.5f, z, s->x + 2.f, s->y + 2.f, s->x + s->w - 2.f, s->y + s->h - 2.f, st);
}

void UiBatch::panel(const Pose& f, const char* name, vec2 c, vec2 size, float mPerPx, const UiStyle& st, float z) {
    const UiAtlas::Sprite* s = atlas ? atlas->sprite(name) : nullptr;
    if (!s) return;
    // Corner sizes in metres, shrunk together if the panel is smaller than its corners.
    float l = s->bl * mPerPx, r = s->br * mPerPx, t = s->bt * mPerPx, b = s->bb * mPerPx;
    float kx = std::min(1.f, size.x / std::max(l + r, 1e-6f)), ky = std::min(1.f, size.y / std::max(t + b, 1e-6f));
    l *= kx; r *= kx; t *= ky; b *= ky;
    const float x[4] = {c.x - size.x * 0.5f, c.x - size.x * 0.5f + l, c.x + size.x * 0.5f - r, c.x + size.x * 0.5f};
    const float y[4] = {c.y - size.y * 0.5f, c.y - size.y * 0.5f + b, c.y + size.y * 0.5f - t, c.y + size.y * 0.5f};
    const float u[4] = {float(s->x), float(s->x + s->bl), float(s->x + s->w - s->br), float(s->x + s->w)};
    const float vv[4] = {float(s->y + s->h), float(s->y + s->h - s->bb), float(s->y + s->bt), float(s->y)};   // bottom .. top
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            if (x[i + 1] - x[i] < 1e-6f || y[j + 1] - y[j] < 1e-6f) continue;
            quad(f, x[i], y[j], x[i + 1], y[j + 1], z, u[i], vv[j + 1], u[i + 1], vv[j], st);
        }
}

bool UiBatch::spritePart(const Pose& f, const char* parent, const char* part, vec2 c, float width, const UiStyle& st, float z, vec2* pc, vec2* ps) {
    const UiAtlas::Sprite* P = atlas ? atlas->sprite(parent) : nullptr;
    const UiAtlas::Sprite* Q = atlas ? atlas->sprite(part) : nullptr;
    if (!P || !Q) return false;
    const float k = width / float(P->w);   // metres per pixel of the parent
    const float left = c.x - width * 0.5f, top = c.y + width * 0.5f * float(P->h) / float(P->w);
    const float x0 = left + Q->bl * k, y1 = top - Q->bt * k, x1 = x0 + Q->w * k, y0 = y1 - Q->h * k;
    quad(f, x0, y0, x1, y1, z, float(Q->x), float(Q->y), float(Q->x + Q->w), float(Q->y + Q->h), st);
    if (pc) *pc = {(x0 + x1) * 0.5f, (y0 + y1) * 0.5f};
    if (ps) *ps = {x1 - x0, y1 - y0};
    return true;
}

namespace {
// Line breaking around CJK punctuation: never start a line with a closing mark, never end one with an opening mark.
bool noLineStart(uint32_t c) {
    switch (c) {
        case 0xFF0C: case 0x3002: case 0x3001: case 0xFF1A: case 0xFF1B: case 0xFF01: case 0xFF1F: case 0xFF09: case 0x300D:
        case 0x300F: case 0x300B: case 0x3009: case 0x3011: case 0x2026: case 0x00B7: case 0xFF5E: case 0x201D: case 0x2019:
        case ',': case '.': case '!': case '?': case ':': case ';': case ')': case '%':
            return true;
    }
    return false;
}
bool noLineEnd(uint32_t c) { return c == 0xFF08 || c == 0x300C || c == 0x300E || c == 0x300A || c == 0x3008 || c == 0x3010 || c == 0x201C || c == 0x2018 || c == '('; }
}  // namespace

// The width of [b, e). Letter spacing goes between two glyphs unless one of them is CJK; the sums are done in the same
// order as before CJK support, so Latin text measures (and draws) exactly as it did.
float UiBatch::lineWidth(const char* b, const char* e, float scale, float tracking) const {
    float w = 0;
    const UiAtlas::Glyph* g = nullptr;
    uint32_t cp = 0;
    for (const char* p = b; p < e || g;) {
        const UiAtlas::Glyph* ng = nullptr;
        uint32_t ncp = 0;
        while (p < e && !ng) {
            ncp = utf8Next(p, e);
            ng = atlas->glyph(ncp);
            if (!ng) ng = atlas->glyph('?');
        }
        if (g) w += g->adv * scale + (ng && (isCjk(cp) || isCjk(ncp)) ? 0.f : tracking);
        g = ng;
        cp = ncp;
    }
    return w > 0 ? w - tracking : 0;
}

void UiBatch::layout(const std::string& s, float scale, float tracking, float maxWidth, std::vector<Line>& out) const {
    out.clear();
    const char* b = s.c_str();
    const char* end = b + s.size();
    struct Cand { const char* end; const char* next; };
    std::vector<Cand> cands;
    while (b <= end) {
        const char* e = static_cast<const char*>(std::memchr(b, '\n', size_t(end - b)));
        if (!e) e = end;
        float w = lineWidth(b, e, scale, tracking);
        if (maxWidth <= 0 || w <= maxWidth) {
            out.push_back({b, e, w});
        } else {
            // Where this line may break, in order; the end of the line is the last place.
            cands.clear();
            uint32_t prev = 0;
            for (const char* p = b; p < e;) {
                const char* at = p;
                uint32_t cp = utf8Next(p, e);
                if (cp == ' ') {
                    const char* q = p;
                    while (q < e && *q == ' ') ++q;
                    if (at > b) cands.push_back({at, q});
                    p = q;
                    prev = ' ';
                    continue;
                }
                if (at > b && prev != ' ' && (isCjk(prev) || isCjk(cp)) && !noLineStart(cp) && !noLineEnd(prev)) cands.push_back({at, at});
                prev = cp;
            }
            cands.push_back({e, e});
            const char* start = b;
            int best = -1;
            size_t i = 0;
            while (i < cands.size() && start < e) {
                const Cand& c = cands[i];
                if (c.end <= start) { ++i; continue; }
                float cw = lineWidth(start, c.end, scale, tracking);
                if (cw <= maxWidth) {
                    best = int(i);
                    if (i + 1 == cands.size()) { out.push_back({start, c.end, cw}); start = e; }
                    ++i;
                } else if (best >= 0) {
                    const Cand& bc = cands[size_t(best)];
                    out.push_back({start, bc.end, lineWidth(start, bc.end, scale, tracking)});
                    start = bc.next;
                    best = -1;
                } else {   // nothing fits: an unbreakable run
                    out.push_back({start, c.end, cw});
                    start = c.next;
                    ++i;
                }
            }
        }
        b = e + 1;
    }
}

vec2 UiBatch::textSize(const std::string& s, float height, float tracking, float maxWidth, int* lines) const {
    if (lines) *lines = 0;
    if (!atlas || !atlas->ok()) return {0, 0};
    const float scale = height / atlas->lineH;
    layout(s, scale, tracking, maxWidth, lines_);
    float w = 0;
    for (const Line& l : lines_) w = std::max(w, l.w);
    if (lines) *lines = int(lines_.size());
    return {w, float(lines_.size()) * height};
}

float UiBatch::fitLine(const std::string& s, vec2 room, float height, float tracking) const {
    const float least = height * uiText::kFitMin;
    float lh = height;
    for (int k = 0; k < 12; ++k) {
        const vec2 sz = textSize(s, lh, tracking, room.x);
        if ((sz.x <= room.x * 1.001f && sz.y <= room.y * 1.001f) || lh <= least) break;
        lh = std::max(least, lh * 0.94f);
    }
    return lh;
}

vec2 UiBatch::text(const Pose& f, const std::string& s, vec2 c, float height, const UiStyle& st, int align, float z, float tracking, float maxWidth) {
    if (!atlas || !atlas->ok() || s.empty()) return {0, 0};
    const float scale = height / atlas->lineH;
    vec2 size = textSize(s, height, tracking, maxWidth);
    float top = c.y + size.y * 0.5f;
    int line = 0;
    for (const Line& l : lines_) {
        float x = align < 0 ? c.x : align > 0 ? c.x - l.w : c.x - l.w * 0.5f;
        float yTop = top - line * height;
        const UiAtlas::Glyph* g = nullptr;
        uint32_t cp = 0;
        for (const char* p = l.b; p < l.e || g;) {
            const UiAtlas::Glyph* ng = nullptr;
            uint32_t ncp = 0;
            while (p < l.e && !ng) {
                ncp = utf8Next(p, l.e);
                ng = atlas->glyph(ncp);
                if (!ng) ng = atlas->glyph('?');
            }
            if (g) {
                if (cp != ' ') {
                    float gx = x + g->xoff * scale, gy = yTop - g->yoff * scale;
                    quad(f, gx, gy - g->h * scale, gx + g->w * scale, gy, z, float(g->x), float(g->y), float(g->x + g->w), float(g->y + g->h), st);
                }
                x += g->adv * scale + (ng && (isCjk(cp) || isCjk(ncp)) ? 0.f : tracking);
            }
            g = ng;
            cp = ncp;
        }
        ++line;
    }
    return size;
}
