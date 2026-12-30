// Notes on a creature, drawn (game.h, CreatureNote; docs/ux/2026-11-22_creature_notes, option B): the name tag over a
// Nuvlet a fingertip lingers at, and its page from the garden journal beside it. The page is the journal's parchment
// leaf; the Nuvlet itself stands in its top left corner (a figure the game adds); then its name, its ring and how it
// is, what it wants as three pictures in ink frames (ticked as met), its trust as paw prints, its last two notes, SEE
// ALL NOTES, a close button and a wax seal. A dotted leader runs from the page to its feet.
#include <algorithm>
#include <cmath>
#include "render/renderer.h"
#include "game/text.h"

namespace {
UiStyle tint(vec4 c, float a) { UiStyle s; s.colour = {c.x, c.y, c.z, c.w * a}; return s; }
const vec4 kInk(0.22f, 0.15f, 0.10f, 1), kInkSoft(0.36f, 0.27f, 0.19f, 1), kTeal(0.13f, 0.39f, 0.35f, 1);
const vec4 kRule(0.40f, 0.29f, 0.19f, 0.50f), kWhite(1, 1, 1, 1), kParch(0.96f, 0.91f, 0.80f, 1);
const char* romanRing(int r) {
    static const char* const k[] = {"I", "II", "III", "IV", "V"};
    return r >= 1 && r <= 5 ? k[r - 1] : nullptr;
}
}  // namespace

void Renderer::buildCreatureNoteUi(const Game& g) {
    using namespace uiText;
    UiBatch& b = uiBatch_;
    // The name tag: a small parchment label over the Nuvlet.
    if (g.chover.appear > 0.01f && g.chover.sp != kNoSpecies) {
        const float a = smoothstep(0.f, 1.f, g.chover.appear);
        const std::string name = tr(speciesDef(g.chover.sp).text.c_str());
        const float lh = 0.0100f;
        const vec2 ts = b.textSize(name, lh, kNoteTrack, 0.12f);
        const vec2 sz{ts.x + 0.012f, ts.y + 0.008f};
        b.rect(g.chover.tag, {0, 0}, sz, tint(kParch, a), 0);
        const float t = 0.0007f;
        b.rect(g.chover.tag, {0, sz.y * 0.5f}, {sz.x, t}, tint(kRule, a), 0.0002f);
        b.rect(g.chover.tag, {0, -sz.y * 0.5f}, {sz.x, t}, tint(kRule, a), 0.0002f);
        b.text(g.chover.tag, name, {0, 0}, lh, tint(kInk, a), 0, 0.0004f, kNoteTrack);
    }
    // (2026-11-22) Through the lesson Pottle wears a small tag: its name and what is going on with it, so nobody wonders
    // who it is or what it wants (coming to your flower, hungry, wants shade, lives here now).
    if (g.lesson.active() && g.phase == Phase::Playing) {
        const Species snail = speciesByKey("snail");
        const int beatI = int(g.lesson.beat);
        const char* state = beatI <= int(Beat::Meet) ? "tag.coming" : beatI == int(Beat::Feed) ? "tag.hungry"
                          : beatI == int(Beat::Home) ? "tag.shade" : "tag.lives";
        for (const Visitor& v : g.visitors.list) {
            if (v.sp != snail || (v.spirit > 0.99f && beatI < int(Beat::Meet))) continue;
            const float ht = speciesDef(v.sp).height * std::max(0.6f, v.size);
            const vec3 top = g.simToWorld(v.p + vec3(0, ht + 0.030f, 0));
            vec3 d = g.headNow.p - top;
            d.y = 0;
            const Pose tag{top, quat::axisAngle({0, 1, 0}, std::atan2(d.x, d.z))};
            const std::string nm = tr("species.pottle"), st = tr(state);
            const float lh = 0.0105f, lh2 = 0.0074f;
            const vec2 t1 = b.textSize(nm, lh, kNoteTrack, 0.20f), t2 = b.textSize(st, lh2, kNoteTrack, 0.20f);
            const vec2 sz{std::max(t1.x, t2.x) + 0.014f, t1.y + t2.y + 0.010f};
            b.rect(tag, {0, 0}, sz, tint(kParch, 1.f), 0);
            b.rect(tag, {0, sz.y * 0.5f}, {sz.x, 0.0007f}, tint(kRule, 1.f), 0.0002f);
            b.rect(tag, {0, -sz.y * 0.5f}, {sz.x, 0.0007f}, tint(kRule, 1.f), 0.0002f);
            b.text(tag, nm, {0, sz.y * 0.5f - 0.005f - t1.y * 0.5f}, lh, tint(kInk, 1.f), 0, 0.0004f, kNoteTrack);
            b.text(tag, st, {0, -sz.y * 0.5f + 0.005f + t2.y * 0.5f}, lh2, tint(kTeal, 1.f), 0, 0.0004f, kNoteTrack);
            break;
        }
    }
    // The page.
    const Game::CreatureNote& cn = g.cnote;
    if (cn.sp == kNoSpecies || cn.appear <= 0.01f) return;
    const int vi = g.cnoteVisitor();
    if (vi < 0) return;
    const Visitor& v = g.visitors.list[size_t(vi)];
    const float a = smoothstep(0.f, 1.f, cn.appear);
    const Pose& f = cn.pose;
    const vec2 S = Game::kCNote;
    const float k = S.x / 0.100f;   // the layout was drawn for a 10 cm page
    const float top = S.y * 0.5f, W = S.x;
    b.sprite(f, "glow", {0.f, -0.004f * k}, S.x * 2.2f, tint({0, 0, 0, 0.30f}, a), -0.004f * k);   // a soft shadow behind it
    b.sprite(f, "jr_leaf", {0, 0}, S.x, tint(kWhite, a), 0);
    // The leader: a dotted line of cool light from the page's inner edge down to its feet.
    {
        const vec3 t = f.q.conj().rotate(cn.feet - f.p);
        const vec3 s0{t.x > 0 ? W * 0.5f : -W * 0.5f, -top * 0.6f, 0.f};
        for (int q = 1; q < 7; ++q) {
            const float u = (float(q) + std::fmod(g.time * 1.2f, 1.f)) / 7.f;
            const vec3 p = s0 + (t - s0) * u;
            b.sprite(f, "glow", {p.x, p.y}, 0.0100f * k, tint({0.92f, 0.97f, 1.0f, 0.9f * std::sin(kPi * u)}, a), p.z);
        }
    }
    // Its name, its ring and how it is (the Nuvlet stands left of the name).
    const SpeciesDef& sd = speciesDef(cn.sp);
    const std::string name = tr(sd.text.c_str());
    const float nx = -W * 0.5f + 0.040f * k, nw = W * 0.5f - 0.020f * k - nx;
    const float nlh = b.fitLine(name, {nw, 0.0112f * k * 1.3f}, 0.0112f * k);
    b.text(f, name, {nx, top - 0.017f * k}, nlh, tint(kInk, a), -1, 0.0006f * k, kNoteTrack);
    const char* status = v.state == Visitor::Leaving ? "cn.leaving"
                       : v.resident ? (v.grey > 0.3f ? "cn.grey" : v.friendly ? "cn.friend" : "cn.lives")
                       : v.state == Visitor::Watch ? "cn.waiting"
                       : !g.feedLabel(v).empty() ? "cn.hungry"
                       : v.spirit < 0.05f * k ? "cn.bloomed" : "cn.visiting";
    const char* rr = romanRing(sd.ring);
    const std::string ring = rr ? trf("cn.ring", {rr}) : std::string(tr("cn.legend"));
    // The ring and how it is, on one line under the name.
    const float slh = b.fitLine(ring + "   " + tr(status), {nw, 0.0060f * k * 1.3f}, 0.0060f * k);
    const vec2 rs = b.textSize(ring + "   ", slh, kNoteTrack, 1.f);
    b.text(f, ring, {nx, top - 0.029f * k}, slh, tint(kInkSoft, a), -1, 0.0006f * k, kNoteTrack);
    b.text(f, tr(status), {nx + rs.x, top - 0.029f * k}, slh, tint(kTeal, a), -1, 0.0006f * k, kNoteTrack);
    // What it needs, a line each with a tick when it is met (2026-11-28, Justin: "I had no idea if its requirements were
    // met, we should have a check mark system"): what brings it, what makes it stay, and a meal from the hand.
    {
        const bool stay = size_t(cn.sp) < g.visitors.stayMet.size() && g.visitors.stayMet[size_t(cn.sp)];
        const bool lured = v.state != Visitor::Watch || (size_t(cn.sp) < g.visitors.lureMet.size() && g.visitors.lureMet[size_t(cn.sp)]);
        const char* lp[3];
        const char* sp[3];
        const int nl = wantPictures(cn.sp, false, lp), ns = wantPictures(cn.sp, true, sp);
        struct Need { const char* pic; std::string words; bool met; };
        Need w[3];
        int n = 0;
        const std::string lureKey = sd.text + ".lure", stayKey = sd.text + ".stay";
        const std::string lureW = tr(lureKey.c_str()), stayW = tr(stayKey.c_str());
        if (nl > 0 || lureW != lureKey) w[n++] = {nl > 0 ? lp[0] : nullptr, lureW != lureKey ? lureW : std::string(tr("cn.need.come")), lured};
        if (ns > 0 || stayW != stayKey) w[n++] = {ns > 0 ? sp[0] : nullptr, stayW != stayKey ? stayW : std::string(tr("cn.need.stay")), stay || v.resident};
        if (g.visitors.needFood) {
            const Meal meal = mealOf(cn.sp);
            const char* mp = meal == Meal::Soil ? "pic_land" : meal == Meal::Seed ? "pic_grow" : meal == Meal::Berry ? "seed_berry" : "mood_hungry";
            w[n++] = {mp, tr("cn.need.meal"), v.fed || v.resident};
        }
        const float x0 = -W * 0.5f + 0.012f * k, rowH = 0.0118f * k, box = 0.0072f * k, pic = 0.0098f * k;
        for (int q = 0; q < n; ++q) {
            const float y = top - 0.043f * k - rowH * float(q);
            const vec2 bc{x0 + box * 0.5f, y};
            if (w[q].met) {
                b.sprite(f, "ic_confirm", bc, box * 1.35f, tint(kWhite, a), 0.0009f * k);
            } else {   // an empty box: still to do
                const float t = 0.0006f * k;
                b.rect(f, {bc.x, bc.y + box * 0.5f}, {box, t}, tint(kInkSoft, a), 0.0004f * k);
                b.rect(f, {bc.x, bc.y - box * 0.5f}, {box, t}, tint(kInkSoft, a), 0.0004f * k);
                b.rect(f, {bc.x - box * 0.5f, bc.y}, {t, box}, tint(kInkSoft, a), 0.0004f * k);
                b.rect(f, {bc.x + box * 0.5f, bc.y}, {t, box}, tint(kInkSoft, a), 0.0004f * k);
            }
            const float px = x0 + box + 0.004f * k + pic * 0.5f;
            if (w[q].pic && uiSrc_->sprite(w[q].pic))
                b.sprite(f, w[q].pic, {px, y}, pic, tint(w[q].met ? kWhite : vec4(0.80f, 0.80f, 0.80f, 0.95f), a), 0.0006f * k);
            const float tx = px + pic * 0.5f + 0.003f * k, tw = W * 0.5f - 0.008f * k - tx;
            const float lh = b.fitLine(w[q].words, {tw, rowH * 0.95f}, 0.0050f * k);
            b.text(f, w[q].words, {tx, y}, lh, tint(w[q].met ? kInk : kInkSoft, a), -1, 0.0006f * k, kNoteTrack, tw);
        }
    }
    // Its trust: three paw prints, filled as far as it has come (a friend has all three).
    {
        const int filled = v.friendly ? 3 : std::min(2, int(v.trust / 0.34f + 0.01f * k));
        for (int q = 0; q < 3; ++q)
            b.sprite(f, q < filled ? "jr_paw_full" : "jr_paw_empty", {(float(q) - 1.f) * 0.016f * k, -0.020f * k}, 0.010f * k, tint(kWhite, a), 0.0006f * k);
    }
    // Its last two notes.
    {
        const std::string* last[2] = {nullptr, nullptr};
        int got = 0;
        for (int k = int(g.notes.size()) - 1; k >= 0 && got < 1; --k)   // the latest one (room for one line)
            if (g.notes[size_t(k)].who == cn.sp) last[got++] = &g.notes[size_t(k)].text;
        const float lw = W - 0.016f * k;
        if (got == 0) b.text(f, tr("cn.nonotes"), {0.f, -0.034f * k}, 0.0052f * k, tint(kInkSoft, a), 0, 0.0006f * k, kNoteTrack, lw);
        for (int q = 0; q < got; ++q) {
            const float lh = b.fitLine(*last[q], {lw, 0.0052f * k * 1.3f}, 0.0052f * k);
            b.text(f, *last[q], {-lw * 0.5f, -0.034f * k - 0.0085f * k * float(q)}, lh, tint(kInkSoft, a), -1, 0.0006f * k, kNoteTrack, lw);
        }
    }
    // SEE ALL NOTES, the close button and the seal.
    {
        const vec2 mc = Game::cnoteMoreAt(), mh = Game::kCNoteMoreHalf;
        const float press = std::max(cn.morePress.sink, 0.003f * k * cn.moreFlash);
        if (cn.moreHover > 0.01f) b.sprite(f, "glow", mc, 0.08f * k, tint({1.0f, 0.80f, 0.48f, 0.35f * cn.moreHover}, a), 0.0002f * k);
        b.rect(f, mc, {2 * mh.x, 2 * mh.y}, tint({0.30f, 0.21f, 0.14f, 0.88f}, a), 0.0006f * k - press);
        const std::string more = tr("cn.more");
        const float mlh = b.fitLine(more, {2 * mh.x - 0.006f * k, 0.0058f * k * 1.3f}, 0.0058f * k);
        b.text(f, more, mc, mlh, tint(kParch, a), 0, 0.0009f * k - press, kNoteTrack);
        UiStyle cs = tint(kWhite, a);
        cs.glow = clampf(cn.closeHover * 0.9f + cn.closeFlash, 0.f, 1.f);
        const vec2 ca = Game::cnoteCloseAt();
        b.sprite(f, "ic_close", ca, 0.019f * k, cs, 0.0008f * k - cn.closePress.sink);
        b.sprite(f, "jr_seal", {W * 0.5f - 0.014f * k, -top + 0.014f * k}, 0.016f * k, tint(kWhite, a), 0.0007f * k);
    }
}
